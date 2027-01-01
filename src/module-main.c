#include <obs-module.h>
#include <util/config-file.h>
#include <obs-frontend-api.h>
#include "plugin-macros.generated.h"
#ifdef WITH_DOCK
#include "../ui/face-tracker-dock.hpp"
#endif // WITH_DOCK

#define CONFIG_SECTION_NAME "face-tracker"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

void register_face_tracker_filter(bool hide_filter, bool hide_source);
void register_face_tracker_ptz(bool hide_ptz);
void register_face_tracker_monitor(bool hide_monitor);
void register_x70_smooth_shot(void);

const char *obs_module_name(void)
{
	return obs_module_text("Module.Name");
}

int x70_plugin_build(void);
void x70_uplink_start(void);
void x70_uplink_shutdown(void);

bool obs_module_load(void)
{
	blog(LOG_INFO, "registering face_tracker_filter_info (version %s)", PLUGIN_VERSION);
	// the release's build number (x70-<build>): the camera link, the detector, the dock and the windows are this
	// build until the next installer, whatever tracking build "Update tracking now" brings
	blog(LOG_INFO, "[face-tracker] plugin build %d", x70_plugin_build());

#if LIBOBS_API_VER < MAKE_SEMANTIC_VERSION(31, 0, 0)
	config_t *cfg = obs_frontend_get_global_config();
#else
	config_t *cfg = obs_frontend_get_app_config();
#endif

	config_set_default_bool(cfg, CONFIG_SECTION_NAME, "ShowFilter", true);
	config_set_default_bool(cfg, CONFIG_SECTION_NAME, "ShowSource", true);
	config_set_default_bool(cfg, CONFIG_SECTION_NAME, "ShowPTZ", true);
#ifdef ENABLE_MONITOR_USER
	config_set_default_bool(cfg, CONFIG_SECTION_NAME, "ShowMonitor", true);
#else
	config_set_default_bool(cfg, CONFIG_SECTION_NAME, "ShowMonitor", false);
#endif

	bool show_filter = config_get_bool(cfg, CONFIG_SECTION_NAME, "ShowFilter");
	bool show_source = config_get_bool(cfg, CONFIG_SECTION_NAME, "ShowSource");
	bool show_ptz = config_get_bool(cfg, CONFIG_SECTION_NAME, "ShowPTZ");
	bool show_monitor = config_get_bool(cfg, CONFIG_SECTION_NAME, "ShowMonitor");

	register_face_tracker_filter(!show_filter, !show_source);
	register_face_tracker_ptz(!show_ptz);
	register_face_tracker_monitor(!show_monitor);
	register_x70_smooth_shot();

#ifdef WITH_DOCK
	config_set_default_bool(cfg, CONFIG_SECTION_NAME, "LoadDock", true);
	bool load_dock = config_get_bool(cfg, CONFIG_SECTION_NAME, "LoadDock");
	if (load_dock)
		ft_docks_init();
#endif // WITH_DOCK

	x70_uplink_start();

	blog(LOG_INFO, "plugin loaded (plugin version %s, API version %d.%d.%d)", PLUGIN_VERSION, LIBOBS_API_MAJOR_VER,
	     LIBOBS_API_MINOR_VER, LIBOBS_API_PATCH_VER);
	return true;
}

void x70_update_shutdown(void);
void x70_update_run_installer(void);
void x70_brain_clean_exit(void);
#ifdef WITH_DOCK
void x70_head_links_shutdown(void);
#endif

void obs_module_unload()
{
	x70_uplink_shutdown();
	x70_update_shutdown();
#ifdef WITH_DOCK
	ft_docks_release();
	x70_head_links_shutdown();
#endif // WITH_DOCK \
	// last: OBS closed cleanly, so a downloaded tracking build in use is taken again at the next start
	x70_brain_clean_exit();
	// and then the plugin's own update, when one was asked for: its installer waits until OBS is gone
	x70_update_run_installer();
}
