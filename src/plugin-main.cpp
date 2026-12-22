// NestrisLTM for OBS: the source "NestrisLTM", its dock, and the connection
// that lets NestrisLTM set OBS up.
//
// SPDX-License-Identifier: GPL-2.0-or-later
#include "ltm-client.hpp"
#include "ltm-dock.hpp"
#include "ltm-source.hpp"
#include "obs-actions.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <plugin-support.h>
#include <util/config-file.h>

#include <QDockWidget>
#include <QMainWindow>
#include <QPointer>
#include <QTimer>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("obs-nestrisltm", "en-US")

namespace {

QPointer<LtmDock> dock;
QPointer<QTimer> stateTimer;
std::string lastState;
bool collectionReady = false;

// OBS has no event for "a source was added to a scene", so the state is
// compared twice a second and sent when it changed.
void pushState(bool force = false)
{
	if (!collectionReady || LtmClient::instance().status() != LtmStatus::Connected)
		return;
	std::string state = obsStateJson();
	if (!force && state == lastState)
		return;
	lastState = state;
	LtmClient::instance().send(std::move(state));
}

// OBS adds plugin docks hidden. Show ours once, on the right; after that OBS
// remembers where the user put it, or that they closed it.
void showDockOnce()
{
	config_t *config = obs_frontend_get_user_config();
	if (!dock || !config || config_get_bool(config, "NestrisLTM", "DockShown"))
		return;
	auto *window = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	auto *frame = qobject_cast<QDockWidget *>(dock->parentWidget());
	if (!window || !frame)
		return;
	window->addDockWidget(Qt::RightDockWidgetArea, frame);
	frame->setFloating(false);
	frame->show();
	config_set_bool(config, "NestrisLTM", "DockShown", true);
	config_save_safe(config, "tmp", nullptr);
}

void onFrontendEvent(obs_frontend_event event, void *)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		collectionReady = true;
		showDockOnce();
		LtmClient::instance().start();
		if (stateTimer)
			stateTimer->start();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
		collectionReady = false;
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		collectionReady = true;
		pushState();
		break;
	case OBS_FRONTEND_EVENT_SCENE_CHANGED:
	case OBS_FRONTEND_EVENT_PREVIEW_SCENE_CHANGED:
	case OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED:
	case OBS_FRONTEND_EVENT_STUDIO_MODE_ENABLED:
	case OBS_FRONTEND_EVENT_STUDIO_MODE_DISABLED:
		pushState();
		break;
	case OBS_FRONTEND_EVENT_EXIT:
		collectionReady = false;
		if (stateTimer)
			stateTimer->stop();
		LtmClient::instance().stop();
		if (dock)
			dock->shutdown();
		break;
	default:
		break;
	}
}

} // namespace

bool obs_module_load(void)
{
	registerLtmSource();

	LtmClient &client = LtmClient::instance();
	client.onStatus = [] {
		if (dock)
			dock->statusChanged();
		pushState(true);
	};
	client.onCatalog = refreshLtmSources;
	client.onTicket = [](const std::string &ticket) {
		if (dock)
			dock->openTicket(ticket);
	};
	client.onCommand = [](const std::string &json) {
		LtmClient::instance().send(runCommand(json));
		pushState();
	};

	auto *window = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	dock = new LtmDock(window);
	if (!obs_frontend_add_dock_by_id("nestrisltm", obs_module_text("Dock.Title"), dock))
		obs_log(LOG_WARNING, "could not add the dock");
	stateTimer = new QTimer(window);
	stateTimer->setInterval(500);
	QObject::connect(stateTimer, &QTimer::timeout, [] { pushState(); });

	obs_frontend_add_event_callback(onFrontendEvent, nullptr);
	obs_log(LOG_INFO, "plugin loaded (version %s)", PLUGIN_VERSION);
	return true;
}

void obs_module_unload(void)
{
	LtmClient::instance().stop();
	obs_log(LOG_INFO, "plugin unloaded");
}
