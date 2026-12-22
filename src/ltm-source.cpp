// The source "NestrisLTM": pick a scene, highscore, bracket or break screen
// from a list. It wraps a private OBS browser source, so rendering, hardware
// acceleration and page handling stay OBS' own.
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "ltm-source.hpp"
#include "ltm-client.hpp"

#include <obs-module.h>
#include <obs.hpp>
#include <plugin-support.h>

#include <QDesktopServices>
#include <QUrl>

#include <atomic>
#include <cstring>
#include <mutex>

namespace {

constexpr const char *S_ITEM = "item";
constexpr const char *S_PATH = "path";
constexpr const char *S_TITLE = "title";
constexpr const char *S_WIDTH = "width";
constexpr const char *S_HEIGHT = "height";

struct LtmSource {
	obs_source_t *self = nullptr;
	std::atomic<uint32_t> width{1920};
	std::atomic<uint32_t> height{1080};

	// The browser; created once NestrisLTM answers, so OBS never shows a
	// browser error page when it starts first.
	OBSSourceAutoRelease child()
	{
		std::lock_guard lock(mutex_);
		return OBSSourceAutoRelease(obs_source_get_ref(browser_));
	}
	void setChild(obs_source_t *source)
	{
		std::lock_guard lock(mutex_);
		browser_ = obs_source_get_ref(source);
	}

private:
	std::mutex mutex_;
	OBSSourceAutoRelease browser_;
};

const char *sourceName(void *)
{
	return obs_module_text("Source.Name");
}

void sourceUpdate(void *data, obs_data_t *settings)
{
	auto *ctx = static_cast<LtmSource *>(data);
	const std::string path = obs_data_get_string(settings, S_PATH);
	const int width = (int)obs_data_get_int(settings, S_WIDTH);
	const int height = (int)obs_data_get_int(settings, S_HEIGHT);
	ctx->width = (uint32_t)width;
	ctx->height = (uint32_t)height;

	LtmClient &client = LtmClient::instance();
	if (path.empty() || path[0] != '/' || !client.reachable())
		return;

	OBSDataAutoRelease page = obs_data_create();
	obs_data_set_string(page, "url", (client.baseUrl() + path).c_str());
	obs_data_set_int(page, "width", width);
	obs_data_set_int(page, "height", height);
	// The pages bring their own background; OBS' default CSS would remove it.
	obs_data_set_string(page, "css", "");

	OBSSourceAutoRelease existing = ctx->child();
	if (existing) {
		obs_source_update(existing, page); // ignores unchanged settings
		return;
	}
	OBSSourceAutoRelease created = obs_source_create_private("browser_source", "NestrisLTM browser", page);
	if (!created)
		return;
	ctx->setChild(created);
	obs_source_add_active_child(ctx->self, created);
}

void *sourceCreate(obs_data_t *settings, obs_source_t *source)
{
	auto *ctx = new LtmSource;
	ctx->self = source;
	// A source added by hand starts with the first entry instead of nothing.
	if (!*obs_data_get_string(settings, S_ITEM)) {
		const auto items = LtmClient::instance().catalog();
		if (!items.empty())
			fillSourceSettings(settings, items.front());
	}
	sourceUpdate(ctx, settings);
	return ctx;
}

void sourceDestroy(void *data)
{
	delete static_cast<LtmSource *>(data);
}

void sourceDefaults(obs_data_t *settings)
{
	obs_data_set_default_int(settings, S_WIDTH, 1920);
	obs_data_set_default_int(settings, S_HEIGHT, 1080);
}

uint32_t sourceWidth(void *data)
{
	return static_cast<LtmSource *>(data)->width;
}

uint32_t sourceHeight(void *data)
{
	return static_cast<LtmSource *>(data)->height;
}

void sourceRender(void *data, gs_effect_t *)
{
	OBSSourceAutoRelease browser = static_cast<LtmSource *>(data)->child();
	if (browser)
		obs_source_video_render(browser);
}

void sourceEnum(void *data, obs_source_enum_proc_t callback, void *param)
{
	auto *ctx = static_cast<LtmSource *>(data);
	OBSSourceAutoRelease browser = ctx->child();
	if (browser)
		callback(ctx->self, browser, param);
}

// ---------------------------------------------------------------- properties

bool itemChanged(void *, obs_properties_t *, obs_property_t *, obs_data_t *settings)
{
	CatalogItem item;
	if (!LtmClient::instance().findItem(obs_data_get_string(settings, S_ITEM), item) ||
	    item.path == obs_data_get_string(settings, S_PATH))
		return false;
	fillSourceSettings(settings, item);
	return true;
}

bool reloadClicked(obs_properties_t *, obs_property_t *, void *data)
{
	OBSSourceAutoRelease browser = static_cast<LtmSource *>(data)->child();
	if (!browser)
		return false;
	obs_properties_t *props = obs_source_properties(browser);
	if (obs_property_t *button = obs_properties_get(props, "refreshnocache"))
		obs_property_button_clicked(button, browser);
	obs_properties_destroy(props);
	return false;
}

bool editClicked(obs_properties_t *, obs_property_t *, void *data)
{
	OBSDataAutoRelease settings = obs_source_get_settings(static_cast<LtmSource *>(data)->self);
	LtmClient &client = LtmClient::instance();
	CatalogItem item;
	if (client.findItem(obs_data_get_string(settings, S_ITEM), item) && !item.edit_path.empty())
		QDesktopServices::openUrl(QUrl(QString::fromStdString(client.baseUrl() + item.edit_path)));
	return false;
}

obs_properties_t *sourceProperties(void *data)
{
	auto *ctx = static_cast<LtmSource *>(data);
	LtmClient &client = LtmClient::instance();
	const bool connected = client.status() == LtmStatus::Connected;
	obs_properties_t *props = obs_properties_create();

	std::string current, title;
	if (ctx) {
		OBSDataAutoRelease settings = obs_source_get_settings(ctx->self);
		current = obs_data_get_string(settings, S_ITEM);
		title = obs_data_get_string(settings, S_TITLE);
	}

	if (!connected) {
		obs_property_t *hint =
			obs_properties_add_text(props, "offline", obs_module_text("Source.Offline"), OBS_TEXT_INFO);
		obs_property_text_set_info_type(hint, OBS_TEXT_INFO_WARNING);
	}

	obs_property_t *list = obs_properties_add_list(props, S_ITEM, obs_module_text("Source.Item"),
						       OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	bool known = current.empty();
	for (const CatalogItem &item : client.catalog()) {
		const std::string key = "Group." + item.group;
		const std::string label = std::string(obs_module_text(key.c_str())) + ": " + item.title;
		obs_property_list_add_string(list, label.c_str(), item.id.c_str());
		known = known || item.id == current;
	}
	if (!known) {
		// Keep the stored choice visible: the scene was deleted, or the list
		// is not here yet.
		std::string label = title.empty() ? current : title;
		if (connected)
			label += std::string(" (") + obs_module_text("Source.Missing") + ")";
		obs_property_list_add_string(list, label.c_str(), current.c_str());
	}
	obs_property_set_modified_callback2(list, itemChanged, nullptr);

	obs_properties_add_int(props, S_WIDTH, obs_module_text("Source.Width"), 16, 8192, 1);
	obs_properties_add_int(props, S_HEIGHT, obs_module_text("Source.Height"), 16, 8192, 1);
	obs_properties_add_button(props, "reload", obs_module_text("Source.Reload"), reloadClicked);
	obs_properties_add_button(props, "edit", obs_module_text("Source.Edit"), editClicked);
	return props;
}

} // namespace

void fillSourceSettings(obs_data_t *settings, const CatalogItem &item)
{
	obs_data_set_string(settings, S_ITEM, item.id.c_str());
	obs_data_set_string(settings, S_PATH, item.path.c_str());
	obs_data_set_string(settings, S_TITLE, item.title.c_str());
	obs_data_set_int(settings, S_WIDTH, item.width);
	obs_data_set_int(settings, S_HEIGHT, item.height);
}

void refreshLtmSources()
{
	obs_enum_sources(
		[](void *, obs_source_t *source) {
			const char *id = obs_source_get_unversioned_id(source);
			if (id && strcmp(id, LTM_SOURCE_ID) == 0)
				obs_source_update(source, nullptr);
			return true;
		},
		nullptr);
}

void registerLtmSource()
{
	static obs_source_info info = {};
	info.id = LTM_SOURCE_ID;
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB | OBS_SOURCE_DO_NOT_DUPLICATE;
	info.icon_type = OBS_ICON_TYPE_GAME_CAPTURE;
	info.get_name = sourceName;
	info.create = sourceCreate;
	info.destroy = sourceDestroy;
	info.update = sourceUpdate;
	info.get_defaults = sourceDefaults;
	info.get_properties = sourceProperties;
	info.get_width = sourceWidth;
	info.get_height = sourceHeight;
	info.video_render = sourceRender;
	info.enum_active_sources = sourceEnum;
	info.enum_all_sources = sourceEnum;
	obs_register_source(&info);
}
