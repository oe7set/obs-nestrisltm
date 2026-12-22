// SPDX-License-Identifier: GPL-2.0-or-later
#include "obs-actions.hpp"
#include "ltm-client.hpp"
#include "ltm-source.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <obs.hpp>
#include <plugin-support.h>

#include <cstring>
#include <set>

namespace {

std::string itemOf(obs_source_t *source)
{
	const char *id = obs_source_get_unversioned_id(source);
	if (!id || strcmp(id, LTM_SOURCE_ID) != 0)
		return {};
	OBSDataAutoRelease settings = obs_source_get_settings(source);
	return obs_data_get_string(settings, "item");
}

// Ids of the NestrisLTM contents in a scene, groups included.
std::set<std::string> itemsIn(obs_scene_t *scene)
{
	std::set<std::string> out;
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			auto &found = *static_cast<std::set<std::string> *>(param);
			if (obs_sceneitem_is_group(item)) {
				found.merge(itemsIn(obs_sceneitem_group_get_scene(item)));
			} else {
				const std::string id = itemOf(obs_sceneitem_get_source(item));
				if (!id.empty())
					found.insert(id);
			}
			return true;
		},
		&out);
	return out;
}

template<typename Fn> void eachScene(Fn &&fn)
{
	obs_frontend_source_list list = {};
	obs_frontend_get_scenes(&list);
	for (size_t i = 0; i < list.sources.num; i++)
		fn(list.sources.array[i]);
	obs_frontend_source_list_free(&list);
}

std::string freeName(const std::string &wanted)
{
	std::string name = wanted;
	for (int n = 2;; n++) {
		OBSSourceAutoRelease taken = obs_get_source_by_name(name.c_str());
		if (!taken)
			return name;
		name = wanted + " " + std::to_string(n);
	}
}

// An existing NestrisLTM source with this content (one browser page is
// enough, however many scenes show it), or a new one.
OBSSourceAutoRelease sourceFor(const CatalogItem &item)
{
	struct Search {
		const std::string &id;
		obs_source_t *found;
	} search{item.id, nullptr};
	obs_enum_sources(
		[](void *param, obs_source_t *source) {
			auto *s = static_cast<Search *>(param);
			if (itemOf(source) == s->id)
				s->found = obs_source_get_ref(source);
			return s->found == nullptr;
		},
		&search);
	if (search.found)
		return OBSSourceAutoRelease(search.found);
	OBSDataAutoRelease settings = obs_data_create();
	fillSourceSettings(settings, item);
	const std::string name = freeName("NestrisLTM " + item.title);
	return OBSSourceAutoRelease(obs_source_create(LTM_SOURCE_ID, name.c_str(), settings, nullptr));
}

// Add the source and fit it to the canvas.
bool addTo(obs_scene_t *scene, const CatalogItem &item)
{
	OBSSourceAutoRelease source = sourceFor(item);
	obs_sceneitem_t *added = source ? obs_scene_add(scene, source) : nullptr;
	if (!added)
		return false;
	obs_video_info video = {};
	if (obs_get_video_info(&video)) {
		vec2 pos = {}, bounds = {};
		vec2_set(&bounds, (float)video.base_width, (float)video.base_height);
		obs_sceneitem_set_pos(added, &pos);
		obs_sceneitem_set_bounds_type(added, OBS_BOUNDS_SCALE_INNER);
		obs_sceneitem_set_bounds_alignment(added, OBS_ALIGN_CENTER);
		obs_sceneitem_set_bounds(added, &bounds);
	}
	return true;
}

// ---------------------------------------------------------------- commands
// Each returns an error code for NestrisLTM, or "" when it worked.

std::string switchScene(obs_data_t *args)
{
	OBSSourceAutoRelease scene = obs_get_source_by_uuid(obs_data_get_string(args, "uuid"));
	if (!scene || !obs_scene_from_source(scene))
		return "scene_not_found";
	if (obs_frontend_preview_program_mode_active())
		obs_frontend_set_current_preview_scene(scene);
	else
		obs_frontend_set_current_scene(scene);
	return {};
}

std::string addSource(obs_data_t *args)
{
	CatalogItem item;
	if (!LtmClient::instance().findItem(obs_data_get_string(args, "item"), item))
		return "item_not_found";
	OBSSourceAutoRelease current = obs_frontend_preview_program_mode_active()
					       ? obs_frontend_get_current_preview_scene()
					       : obs_frontend_get_current_scene();
	obs_scene_t *scene = obs_scene_from_source(current);
	if (!scene)
		return "scene_not_found";
	return addTo(scene, item) ? "" : "failed";
}

// Only ever adds. An item that is in some scene already is skipped, so
// running the setup again changes nothing.
std::string createScenes(obs_data_t *args, obs_data_t *result)
{
	std::set<std::string> present;
	eachScene([&](obs_source_t *source) { present.merge(itemsIn(obs_scene_from_source(source))); });

	OBSDataArrayAutoRelease created = obs_data_array_create();
	OBSDataArrayAutoRelease wanted = obs_data_get_array(args, "scenes");
	std::string error;
	// OBS puts a new scene right below the current one: go backwards, so they
	// end up in the order asked for.
	for (size_t i = obs_data_array_count(wanted); i-- > 0;) {
		OBSDataAutoRelease row = obs_data_array_item(wanted, i);
		CatalogItem item;
		if (!LtmClient::instance().findItem(obs_data_get_string(row, "item"), item)) {
			error = "item_not_found";
			continue;
		}
		if (!present.insert(item.id).second)
			continue;
		const std::string name = freeName(obs_data_get_string(row, "name"));
		OBSSceneAutoRelease scene = obs_scene_create(name.c_str());
		if (!scene || !addTo(scene, item)) {
			error = "failed";
			continue;
		}
		OBSDataAutoRelease entry = obs_data_create();
		obs_data_set_string(entry, "name", name.c_str());
		obs_data_array_insert(created, 0, entry);
	}
	obs_data_set_array(result, "created", created);
	if (obs_data_array_count(created))
		obs_frontend_save();
	return error;
}

} // namespace

std::string obsStateJson()
{
	OBSDataAutoRelease state = obs_data_create();
	OBSDataArrayAutoRelease scenes = obs_data_array_create();
	eachScene([&](obs_source_t *source) {
		OBSDataAutoRelease row = obs_data_create();
		obs_data_set_string(row, "uuid", obs_source_get_uuid(source));
		obs_data_set_string(row, "name", obs_source_get_name(source));
		OBSDataArrayAutoRelease items = obs_data_array_create();
		for (const std::string &id : itemsIn(obs_scene_from_source(source))) {
			OBSDataAutoRelease item = obs_data_create();
			obs_data_set_string(item, "id", id.c_str());
			obs_data_array_push_back(items, item);
		}
		obs_data_set_array(row, "items", items);
		obs_data_array_push_back(scenes, row);
	});
	const bool studio = obs_frontend_preview_program_mode_active();
	OBSSourceAutoRelease program = obs_frontend_get_current_scene();
	OBSSourceAutoRelease preview = studio ? obs_frontend_get_current_preview_scene() : nullptr;
	obs_data_set_string(state, "type", "state");
	obs_data_set_array(state, "scenes", scenes);
	obs_data_set_bool(state, "studio_mode", studio);
	obs_data_set_string(state, "program", program ? obs_source_get_uuid(program) : "");
	obs_data_set_string(state, "preview", preview ? obs_source_get_uuid(preview) : "");
	obs_data_set_string(state, "obs_version", obs_get_version_string());
	obs_data_set_string(state, "plugin_version", PLUGIN_VERSION);
	return obs_data_get_json(state);
}

std::string runCommand(const std::string &json)
{
	OBSDataAutoRelease message = obs_data_create_from_json(json.c_str());
	OBSDataAutoRelease args = obs_data_get_obj(message, "args");
	if (!args)
		args = obs_data_create();
	const std::string name = obs_data_get_string(message, "name");
	OBSDataAutoRelease result = obs_data_create();
	std::string error;
	if (name == "switch_scene")
		error = switchScene(args);
	else if (name == "add_source")
		error = addSource(args);
	else if (name == "create_scenes")
		error = createScenes(args, result);
	else
		error = "unknown_command";
	obs_data_set_string(result, "type", "result");
	obs_data_set_string(result, "id", obs_data_get_string(message, "id"));
	obs_data_set_string(result, "error", error.c_str());
	return obs_data_get_json(result);
}
