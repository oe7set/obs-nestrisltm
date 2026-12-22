// Connection to NestrisLTM: a WebSocket on 127.0.0.1 (/ws/obs), kept open by a
// background thread. Nothing here blocks OBS' UI or graphics thread.
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Version of the /ws/obs protocol; NestrisLTM refuses another one.
constexpr int LTM_PROTOCOL = 1;

struct CatalogItem {
	std::string id;        // "scene:buehne", "view:highscore", "screen:break"
	std::string group;     // "scene" | "view" | "screen"
	std::string title;     // in OBS' language
	std::string path;      // "/o/buehne"
	std::string edit_path; // page of the admin UI, may be empty
	int width = 1920;
	int height = 1080;
};

enum class LtmStatus {
	Offline,      // NestrisLTM does not answer
	Connected,    // WebSocket open, catalogue known
	Incompatible, // plugin and NestrisLTM speak different protocol versions
	Refused,      // it answers but does not accept us (old version, second OBS)
};

class LtmClient {
public:
	static LtmClient &instance();

	void start();
	void stop();

	LtmStatus status() const { return status_; }
	// True once NestrisLTM answered over HTTP: web pages can be loaded.
	bool reachable() const { return reachable_; }
	std::string baseUrl() const;
	std::vector<CatalogItem> catalog() const;
	bool findItem(const std::string &id, CatalogItem &out) const;

	// Queue one JSON text message (dropped while not connected).
	void send(std::string json);
	// Try again now instead of waiting for the next attempt.
	void retryNow();

	// All callbacks run on OBS' UI thread.
	std::function<void()> onStatus;
	std::function<void()> onCatalog;
	std::function<void(const std::string &ticket)> onTicket;
	std::function<void(const std::string &json)> onCommand;

private:
	struct Active;

	LtmClient() = default;
	void run();
	void runSession();
	void sender(void *socket);
	void handle(const std::string &text);
	void setStatus(LtmStatus status);
	void setReachable(const std::string &base);
	bool activate(void *handle);
	void release(void *handle);

	std::thread thread_;
	std::atomic<bool> stopping_{false};
	std::atomic<bool> reachable_{false};
	std::atomic<LtmStatus> status_{LtmStatus::Offline};

	mutable std::mutex mutex_; // guards everything up to the blank line
	std::condition_variable wake_;
	bool retry_ = false;
	// The HINTERNET the thread may be blocked on. Closing its parent does not
	// end a WebSocket receive, so stop() closes exactly this one.
	void *active_ = nullptr;
	std::string base_ = "http://127.0.0.1:7990";
	std::vector<CatalogItem> catalog_;

	std::mutex out_mutex_; // guards the send queue
	std::condition_variable out_wake_;
	std::deque<std::string> out_;
	bool out_open_ = false;
};

// Run fn on OBS' UI thread (asynchronously).
void runOnUi(std::function<void()> fn);
