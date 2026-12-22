// SPDX-License-Identifier: GPL-2.0-or-later
#include "ltm-client.hpp"

#include <obs-module.h>
#include <obs.hpp>
#include <plugin-support.h>
#include <util/platform.h>

#include <windows.h>
#include <winhttp.h>

#include <chrono>
#include <cstdlib>

namespace {

constexpr int DEFAULT_PORT = 7990;
constexpr auto RETRY_DELAY = std::chrono::seconds(3);
constexpr size_t MAX_MESSAGE = 4 * 1024 * 1024;

struct Handle {
	HINTERNET h = nullptr;
	explicit Handle(HINTERNET handle) : h(handle) {}
	~Handle()
	{
		if (h)
			WinHttpCloseHandle(h);
	}
	Handle(const Handle &) = delete;
	Handle &operator=(const Handle &) = delete;
	explicit operator bool() const { return h != nullptr; }
};

struct BridgeFile {
	int port = DEFAULT_PORT;
	std::string token;
};

std::wstring widen(const std::string &text)
{
	return std::wstring(text.begin(), text.end()); // the token is plain ASCII
}

std::string utf8(const wchar_t *wide)
{
	char *value = nullptr;
	std::string out;
	if (os_wcs_to_utf8_ptr(wide, 0, &value))
		out = value;
	bfree(value);
	return out;
}

// %APPDATA%\NestrisLTM\obs-bridge.json, written by NestrisLTM on every start.
// NESTRIS_LTM_OBS_BRIDGE names another file (development, tests).
std::string bridgePath()
{
	const wchar_t *path = _wgetenv(L"NESTRIS_LTM_OBS_BRIDGE");
	if (path && *path)
		return utf8(path);
	const wchar_t *appdata = _wgetenv(L"APPDATA");
	return appdata ? utf8(appdata) + "\\NestrisLTM\\obs-bridge.json" : std::string();
}

BridgeFile readBridgeFile()
{
	BridgeFile out;
	const std::string path = bridgePath();
	if (path.empty() || !os_file_exists(path.c_str()))
		return out;
	OBSDataAutoRelease data = obs_data_create_from_json_file(path.c_str());
	if (!data)
		return out;
	const long long port = obs_data_get_int(data, "port");
	if (port > 0 && port < 65536)
		out.port = (int)port;
	out.token = obs_data_get_string(data, "token");
	return out;
}

} // namespace

void runOnUi(std::function<void()> fn)
{
	auto *copy = new std::function<void()>(std::move(fn));
	obs_queue_task(
		OBS_TASK_UI,
		[](void *param) {
			auto *task = static_cast<std::function<void()> *>(param);
			(*task)();
			delete task;
		},
		copy, false);
}

LtmClient &LtmClient::instance()
{
	static LtmClient client;
	return client;
}

void LtmClient::start()
{
	if (thread_.joinable())
		return;
	stopping_ = false;
	thread_ = std::thread([this] {
		SetThreadDescription(GetCurrentThread(), L"nestrisltm-client");
		run();
	});
}

void LtmClient::stop()
{
	{
		std::lock_guard lock(mutex_);
		stopping_ = true;
		if (active_) {
			WinHttpCloseHandle(active_);
			active_ = nullptr;
		}
	}
	wake_.notify_all();
	if (thread_.joinable())
		thread_.join();
}

// From here on stop() may close the handle; false = stopping already.
bool LtmClient::activate(void *handle)
{
	std::lock_guard lock(mutex_);
	if (stopping_)
		return false;
	active_ = handle;
	return true;
}

// Close the handle unless stop() did.
void LtmClient::release(void *handle)
{
	std::lock_guard lock(mutex_);
	if (active_ != handle)
		return;
	active_ = nullptr;
	WinHttpCloseHandle(handle);
}

std::string LtmClient::baseUrl() const
{
	std::lock_guard lock(mutex_);
	return base_;
}

std::vector<CatalogItem> LtmClient::catalog() const
{
	std::lock_guard lock(mutex_);
	return catalog_;
}

bool LtmClient::findItem(const std::string &id, CatalogItem &out) const
{
	std::lock_guard lock(mutex_);
	for (const CatalogItem &item : catalog_) {
		if (item.id == id) {
			out = item;
			return true;
		}
	}
	return false;
}

void LtmClient::send(std::string json)
{
	{
		std::lock_guard lock(out_mutex_);
		if (!out_open_)
			return;
		out_.push_back(std::move(json));
	}
	out_wake_.notify_one();
}

void LtmClient::retryNow()
{
	{
		std::lock_guard lock(mutex_);
		retry_ = true;
	}
	wake_.notify_all();
}

void LtmClient::setStatus(LtmStatus status)
{
	if (status_.exchange(status) == status)
		return;
	static const char *names[] = {"offline", "connected", "incompatible", "refused"};
	obs_log(LOG_INFO, "connection to NestrisLTM: %s", names[(int)status]);
	if (!stopping_)
		runOnUi([this] {
			if (onStatus)
				onStatus();
		});
}

void LtmClient::setReachable(const std::string &base)
{
	bool changed;
	{
		std::lock_guard lock(mutex_);
		changed = base_ != base;
		base_ = base;
	}
	if ((!reachable_.exchange(true) || changed) && !stopping_)
		runOnUi([this] {
			if (onCatalog)
				onCatalog();
		});
}

void LtmClient::run()
{
	while (!stopping_) {
		runSession();
		std::unique_lock lock(mutex_);
		wake_.wait_for(lock, RETRY_DELAY, [this] { return stopping_ || retry_; });
		retry_ = false;
	}
}

// A handle the thread blocks on, registered with stop().
struct LtmClient::Active {
	LtmClient &client;
	HINTERNET h;
	Active(LtmClient &owner, HINTERNET handle) : client(owner), h(handle)
	{
		if (h && !client.activate(h)) {
			WinHttpCloseHandle(h);
			h = nullptr;
		}
	}
	~Active() { close(); }
	Active(const Active &) = delete;
	Active &operator=(const Active &) = delete;
	void close()
	{
		if (h)
			client.release(h);
		h = nullptr;
	}
	explicit operator bool() const { return h != nullptr; }
};

void LtmClient::runSession()
{
	const BridgeFile bridge = readBridgeFile();
	const std::string base = "http://127.0.0.1:" + std::to_string(bridge.port);

	Handle session(WinHttpOpen(L"obs-nestrisltm", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME,
				   WINHTTP_NO_PROXY_BYPASS, 0));
	if (!session)
		return;
	WinHttpSetTimeouts(session.h, 2000, 2000, 5000, 5000);
	Handle connection(WinHttpConnect(session.h, L"127.0.0.1", (INTERNET_PORT)bridge.port, 0));
	if (!connection)
		return;
	const std::wstring path = L"/ws/obs?protocol=" + std::to_wstring(LTM_PROTOCOL);
	Active request(*this, WinHttpOpenRequest(connection.h, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
					  WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
	if (!request || !WinHttpSetOption(request.h, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0))
		return;
	const std::wstring headers = L"Authorization: Bearer " + widen(bridge.token);
	if (!WinHttpSendRequest(request.h, headers.c_str(), (DWORD)-1, nullptr, 0, 0, 0) ||
	    !WinHttpReceiveResponse(request.h, nullptr)) {
		setStatus(LtmStatus::Offline);
		return;
	}
	DWORD code = 0, size = sizeof(code);
	WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
			    WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX);
	setReachable(base);
	if (code != HTTP_STATUS_SWITCH_PROTOCOLS) {
		setStatus(LtmStatus::Refused);
		return;
	}
	HINTERNET upgraded = WinHttpWebSocketCompleteUpgrade(request.h, 0);
	request.close();
	Active socket(*this, upgraded);
	if (!socket)
		return;
	DWORD no_timeout = 0; // silence is normal here; a dead server closes the connection
	WinHttpSetOption(socket.h, WINHTTP_OPTION_RECEIVE_TIMEOUT, &no_timeout, sizeof(no_timeout));

	{
		std::lock_guard lock(out_mutex_);
		out_.clear();
		out_open_ = true;
	}
	std::thread writer([this, &socket] { sender(socket.h); });

	std::string message;
	std::vector<char> buffer(16 * 1024);
	LtmStatus after = LtmStatus::Offline;
	while (!stopping_) {
		DWORD read = 0;
		WINHTTP_WEB_SOCKET_BUFFER_TYPE type{};
		if (WinHttpWebSocketReceive(socket.h, buffer.data(), (DWORD)buffer.size(), &read, &type) != NO_ERROR)
			break;
		if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
			USHORT reason = 0;
			DWORD used = 0;
			char text[124];
			WinHttpWebSocketQueryCloseStatus(socket.h, &reason, text, sizeof(text), &used);
			if (reason == 4426)
				after = LtmStatus::Incompatible;
			else if (reason == 4401 || reason == 4409)
				after = LtmStatus::Refused;
			break;
		}
		message.append(buffer.data(), read);
		if (message.size() > MAX_MESSAGE)
			break;
		if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
			handle(message);
			message.clear();
		}
	}

	{
		std::lock_guard lock(out_mutex_);
		out_open_ = false;
	}
	out_wake_.notify_all();
	writer.join();
	setStatus(after);
}

void LtmClient::sender(void *socket)
{
	for (;;) {
		std::string text;
		{
			std::unique_lock lock(out_mutex_);
			out_wake_.wait(lock, [this] { return !out_open_ || !out_.empty(); });
			if (!out_open_)
				return;
			text = std::move(out_.front());
			out_.pop_front();
		}
		if (WinHttpWebSocketSend(socket, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, text.data(),
					 (DWORD)text.size()) != NO_ERROR)
			return; // the receiver notices the broken connection
	}
}

void LtmClient::handle(const std::string &text)
{
	OBSDataAutoRelease data = obs_data_create_from_json(text.c_str());
	if (!data)
		return;
	const std::string type = obs_data_get_string(data, "type");
	if (type == "catalog") {
		const char *locale = obs_get_locale();
		const bool german = locale && strncmp(locale, "de", 2) == 0;
		std::vector<CatalogItem> items;
		OBSDataArrayAutoRelease array = obs_data_get_array(data, "items");
		const size_t count = obs_data_array_count(array);
		for (size_t i = 0; i < count; i++) {
			OBSDataAutoRelease row = obs_data_array_item(array, i);
			CatalogItem item;
			item.id = obs_data_get_string(row, "id");
			item.group = obs_data_get_string(row, "group");
			item.title = obs_data_get_string(row, german ? "title_de" : "title_en");
			item.path = obs_data_get_string(row, "path");
			item.edit_path = obs_data_get_string(row, "edit_path");
			item.width = (int)obs_data_get_int(row, "width");
			item.height = (int)obs_data_get_int(row, "height");
			if (!item.id.empty() && !item.path.empty())
				items.push_back(std::move(item));
		}
		{
			std::lock_guard lock(mutex_);
			catalog_ = std::move(items);
		}
		setStatus(LtmStatus::Connected);
		runOnUi([this] {
			if (onCatalog)
				onCatalog();
		});
	} else if (type == "ticket") {
		runOnUi([this, ticket = std::string(obs_data_get_string(data, "ticket"))] {
			if (onTicket)
				onTicket(ticket);
		});
	} else if (type == "command") {
		runOnUi([this, text] {
			if (onCommand)
				onCommand(text);
		});
	}
}
