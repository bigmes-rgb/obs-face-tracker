#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/platform.h>
#include <util/threading.h>
#include <graphics/vec2.h>
#include <graphics/graphics.h>
#include "plugin-macros.generated.h"
#include "texture-object.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <map>
#include <mutex>
#include <string>
#include <graphics/matrix4.h>
#include <media-io/video-scaler.h>
#include "helper.hpp"
#include "face-tracker-ptz.hpp"
#include "help-tip.hpp"
#include "face-tracker-preset.h"
#include "face-tracker-manager.hpp"
#include "ptz-backend.hpp"
#include "obsptz-backend.hpp"
#ifdef WITH_PTZ_TCP
#include "libvisca-thread.hpp"
#endif
#include "dummy-backend.hpp"
#include "frame-worker.hpp"
#include "x70-brain-host.hpp"
#include "x70-telemetry.hpp"
#include "follow-state.hpp"
#include "wide-fallback.hpp"
#include "x70-update.hpp"
#include "x70-shake-test.hpp"
#include "x70-head-link.hpp"
#include "x70-uplink-host.hpp"
#include "x70-smooth-shot.hpp"
#include <ctime>
#ifdef WITH_NCNN
#include "face-detector-person.h"
#endif

#define PTZ_MAX_X 0x18
#define PTZ_MAX_Y 0x14
#define PTZ_MAX_Z 0x07

enum ptz_cmd_state_e {
	ptz_cmd_state_none = 0,
	ptz_cmd_state_pantilt,
	ptz_cmd_state_zoom,
};

class ft_manager_for_ftptz : public face_tracker_manager {
public:
	struct face_tracker_ptz *ctx;
	std::shared_ptr<texture_object> cvtex_cache;
	enum ptz_cmd_state_e ptz_last_cmd;
	class ptz_backend *dev;

public:
	ft_manager_for_ftptz(struct face_tracker_ptz *ctx_)
	{
		ctx = ctx_;
		cvtex_cache = NULL;
		dev = NULL;
	}

	bool can_send_ptz_cmd()
	{
		if (dev) {
			return dev->can_send();
		}
		return false;
	}

	void release_dev()
	{
		if (dev) {
			dev->set_pantilt_speed(0, 0);
			dev->set_pantiltzoom_speed(0.0f, 0.0f, 0.0f);
			dev->set_zoom_speed(0);
			dev->release();
			dev = NULL;
		}
	}

	~ft_manager_for_ftptz() { release_dev(); }

	std::shared_ptr<texture_object> get_cvtex() override { return cvtex_cache; };
};

static void lock_on_person_at_cross(struct face_tracker_ptz *s, const char *how);
static void cb_lock_at(void *data, calldata_t *cd);
static void x70_wide_settings(struct face_tracker_ptz *s, obs_data_t *settings);
static void release_person(struct face_tracker_ptz *s, const char *how);
static void x70_note(struct face_tracker_ptz *s, int who, const char *what, const std::string &detail);
static void x70_settings_note(struct face_tracker_ptz *s, obs_data_t *settings, bool report);

// The everyday settings are named choices. Each stands for a number; "custom" uses the number set under Advanced.
struct choice_s
{
	const char *name;
	double value;
};
static const choice_s ch_headroom[] = {{"tight", 18.0}, {"normal", 25.0}, {"generous", 32.0}, {NULL, 0}};
static const choice_s ch_lead[] = {{"off", 0.0}, {"some", 5.0}, {"more", 9.0}, {NULL, 0}};
static const choice_s ch_sens_w[] = {{"high", 12.0}, {"medium", 20.0}, {"low", 32.0}, {NULL, 0}};
static const choice_s ch_sens_h[] = {{"high", 10.0}, {"medium", 14.0}, {"low", 20.0}, {NULL, 0}};
static const choice_s ch_seats[] = {{"none", 0.0}, {"low", 15.0}, {"medium", 28.0}, {"high", 40.0}, {NULL, 0}};

static bool pairs_apply_names(obs_data_t *settings);
static bool ftptz_record_clicked(obs_properties_t *, obs_property_t *, void *data);
static void x70_request_calibration(struct face_tracker_ptz *s, const char *how);

static double choice_value(obs_data_t *settings, const char *choice_key, const choice_s *table, const char *number_key)
{
	const char *c = obs_data_get_string(settings, choice_key);
	for (int i = 0; table[i].name; i++)
		if (strcmp(c, table[i].name) == 0)
			return table[i].value;
	return obs_data_get_double(settings, number_key);
}

// Settings from an older build: pick the named choice that matches the stored number, or "custom".
static void choice_from_number(obs_data_t *settings, const char *choice_key, const choice_s *table,
			       const char *number_key)
{
	if (obs_data_has_user_value(settings, choice_key) || !obs_data_has_user_value(settings, number_key))
		return;
	const double v = obs_data_get_double(settings, number_key);
	for (int i = 0; table[i].name; i++) {
		if (fabs(v - table[i].value) <= 1.5) {
			obs_data_set_string(settings, choice_key, table[i].name);
			return;
		}
	}
	obs_data_set_string(settings, choice_key, "custom");
}

static const char *ftptz_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("Face Tracker PTZ");
}

struct ptz_backend_type_s
{
	const char *backend_name;
	class ptz_backend *(*make_device)(obs_data_t *data);
	bool (*ptz_type_modified)(obs_properties_t *group_output, obs_data_t *settings);
};

template<class backend_class> static class ptz_backend *make_device_template(obs_data_t *data)
{
	if (!backend_class::check_data(data))
		return nullptr;
	auto dev = new backend_class();
	dev->set_config(data);
	return dev;
}

static const struct ptz_backend_type_s backends[] = {
// clang-format off
#define BACKEND(name, cls)                                   \
	{                                                    \
		.backend_name = name,                        \
		.make_device = make_device_template<cls>,    \
		.ptz_type_modified = cls::ptz_type_modified, \
	}
	// clang-format on
	BACKEND("obsptz", obsptz_backend),
#ifdef WITH_PTZ_TCP
	BACKEND("visca-over-tcp", libvisca_thread),
#endif // WITH_PTZ_TCP
	BACKEND("dummy", dummy_backend),
	{NULL, NULL, NULL}
#undef BACKEND
};

static const struct ptz_backend_type_s *get_backend(const char *ptz_type)
{
	if (!ptz_type)
		return nullptr;

	for (int i = 0; backends[i].backend_name; i++) {
		if (strcmp(ptz_type, backends[i].backend_name) == 0)
			return backends + i;
	}

	return nullptr;
}

static void copy_data_item(obs_data_t *data, const char *dst_name, obs_data_item_t *src_item)
{
	switch (obs_data_item_gettype(src_item)) {
	case OBS_DATA_STRING:
		obs_data_set_string(data, dst_name, obs_data_item_get_string(src_item));
		break;
	case OBS_DATA_NUMBER:
		switch (obs_data_item_numtype(src_item)) {
		case OBS_DATA_NUM_INT:
			obs_data_set_int(data, dst_name, obs_data_item_get_int(src_item));
			break;
		case OBS_DATA_NUM_DOUBLE:
			obs_data_set_double(data, dst_name, obs_data_item_get_double(src_item));
			break;
		case OBS_DATA_NUM_INVALID:
			break;
		}
		break;
	case OBS_DATA_BOOLEAN:
		obs_data_set_bool(data, dst_name, obs_data_item_get_bool(src_item));
		break;
	default:
		blog(LOG_ERROR, "Cannot copy PTZ settings '%s' to '%s'", obs_data_item_get_name(src_item), dst_name);
	}
}

static obs_data_t *get_ptz_settings(obs_data_t *settings)
{
	obs_data_t *data = obs_data_create();

	std::string prefix = "ptz.";
	prefix += obs_data_get_string(settings, "ptz-type");
	prefix += ".";

	for (obs_data_item_t *item = obs_data_first(settings); item; obs_data_item_next(&item)) {
		const char *name = obs_data_item_get_name(item);
		if (strncmp(name, prefix.c_str(), prefix.size()) != 0)
			continue;
		copy_data_item(data, name + prefix.size(), item);
	}

	return data;
}

static void make_device(struct face_tracker_ptz *s, const char *ptz_type, obs_data_t *data)
{
	s->ftm->release_dev();

	bfree(s->ptz_type);
	s->ptz_type = bstrdup(ptz_type);

	auto *b = get_backend(ptz_type);
	if (!b)
		return;

	s->ftm->dev = b->make_device(data);
}

// The analysis picture's size and the search area have one owner: this, called on every tick and after every settings
// change, whichever law drives. Before, the settings read (face_tracker_manager::update) set them from older pixel keys
// and a scale of 2, while tick_filter set them from the picture and "Seats", but only while the older law drove. Each
// flip of the scale restarted the presenter tracker and dropped a LOCK without a word (6 Dec 2026: a link fallback at
// 14:07 cost 3 min 45 s of no tracking; a phone-page change at 14:13 dropped it again), and while protocol 2 drove the
// bottom 300 px were ignored whatever "Seats" said.
static void x70_analysis_geometry(struct face_tracker_ptz *s)
{
	if (s->known_width <= 0 || s->known_height <= 0)
		return;
	// The search area is set as a share of the picture, so it means the same at any resolution.
	s->ftm->detector_crop_l = (int)(s->search_pct[0] * 0.01f * (float)s->known_width);
	s->ftm->detector_crop_r = (int)(s->search_pct[1] * 0.01f * (float)s->known_width);
	s->ftm->detector_crop_t = (int)(s->search_pct[2] * 0.01f * (float)s->known_height);
	s->ftm->detector_crop_b = (int)(s->search_pct[3] * 0.01f * (float)s->known_height);
	// A whole person is large in the picture: analysing at about 960 pixels wide or less is plenty and saves CPU. (Rounded
	// up: a 1280-wide capture is analysed at scale 2, as protocol 2 always ran it, not at 1, four times the pixels.)
	if (s->ftm->detector_engine == face_tracker_manager::engine_person)
		s->ftm->scale = std::max(1.0f, ceilf((float)s->known_width / 960.0f));
}

static void ftptz_update(void *data, obs_data_t *settings)
{
	auto *s = (struct face_tracker_ptz *)data;

	// telemetry: what was changed (in this window or by the phone page) since the last time
	x70_settings_note(s, settings, true);
	x70_wide_settings(s, settings);
	{ // the log uplink keeps a copy of the head's own report when a service begins and ends
		const char *type = obs_data_get_string(settings, "ptz-type");
		const char *addr = obs_data_get_string(settings, "ptz.visca-over-tcp.address");
		if (type && strcmp(type, "visca-over-tcp") == 0 && addr && *addr)
			x70uplink::host_head(addr);
	}
	s->ftm->update(settings);
	s->ftm->scale = roundf(s->ftm->scale);
	s->track_z = obs_data_get_double(settings, "track_z");
	// Settings in plain units. Settings saved by older builds are converted once.
	if (!obs_data_get_bool(settings, "ui_v2")) {
		if (obs_data_has_user_value(settings, "track_y"))
			obs_data_set_double(settings, "head_top_pct",
					    (0.5 - obs_data_get_double(settings, "track_y")) * 100.0);
		if (obs_data_has_user_value(settings, "track_x"))
			obs_data_set_double(settings, "head_left_pct",
					    (0.5 + obs_data_get_double(settings, "track_x")) * 100.0);
		if (obs_data_has_user_value(settings, "zone_x"))
			obs_data_set_double(settings, "zone_w_pct", obs_data_get_double(settings, "zone_x") * 2.0);
		if (obs_data_has_user_value(settings, "zone_y"))
			obs_data_set_double(settings, "zone_h_pct", obs_data_get_double(settings, "zone_y") * 2.0);
		const double w = s->known_width ? (double)s->known_width : 1920.0;
		const double h = s->known_height ? (double)s->known_height : 1080.0;
		static const char *px[4] = {"detector_crop_l", "detector_crop_r", "detector_crop_t", "detector_crop_b"};
		static const char *pct[4] = {"search_l_pct", "search_r_pct", "search_t_pct", "search_b_pct"};
		for (int i = 0; i < 4; i++) {
			if (obs_data_has_user_value(settings, px[i]))
				obs_data_set_double(settings, pct[i],
						    (double)obs_data_get_int(settings, px[i]) * 100.0 /
							    (i < 2 ? w : h));
		}
		obs_data_set_bool(settings, "ui_v2", true);
	}
	if (!obs_data_get_bool(settings, "ui_v3")) {
		choice_from_number(settings, "headroom", ch_headroom, "head_top_pct");
		choice_from_number(settings, "lead", ch_lead, "lead_pct");
		choice_from_number(settings, "sensitivity", ch_sens_w, "zone_w_pct");
		choice_from_number(settings, "seats", ch_seats, "search_b_pct");
		obs_data_set_bool(settings, "ui_v3", true);
	}
	pairs_apply_names(settings); // a name set from anywhere (this window, the phone page) brings its numbers along
	s->track_x = obs_data_get_double(settings, "head_left_pct") * 0.01 - 0.5;
	s->track_y = 0.5 - choice_value(settings, "headroom", ch_headroom, "head_top_pct") * 0.01;
	s->pan_only = strcmp(obs_data_get_string(settings, "scope"), "pan") == 0;
	s->search_pct[0] = (float)obs_data_get_double(settings, "search_l_pct");
	s->search_pct[1] = (float)obs_data_get_double(settings, "search_r_pct");
	s->search_pct[2] = (float)obs_data_get_double(settings, "search_t_pct");
	s->search_pct[3] = (float)choice_value(settings, "seats", ch_seats, "search_b_pct");
	s->pursuit_s = (float)obs_data_get_double(settings, "pursuit_s");
	s->lead_frac = (float)choice_value(settings, "lead", ch_lead, "lead_pct") * 0.01f;

	s->ki.v[0] = (float)obs_data_get_double(settings, "Ki_x");
	s->ki.v[1] = (float)obs_data_get_double(settings, "Ki_y");
	s->ki.v[2] = (float)obs_data_get_double(settings, "Ki_z");
	float inv_x = obs_data_get_bool(settings, "invert_x") ? -1.0f : 1.0f;
	float inv_y = obs_data_get_bool(settings, "invert_y") ? -1.0f : 1.0f;
	float inv_z = obs_data_get_bool(settings, "invert_z") ? -1.0f : 1.0f;
	s->kp_x = (float)from_dB(obs_data_get_double(settings, "Kp_x_db")) * inv_x;
	s->kp_y = (float)from_dB(obs_data_get_double(settings, "Kp_y_db")) * inv_y;
	s->kp_z = (float)from_dB(obs_data_get_double(settings, "Kp_z_db")) * inv_z;
	s->klpf.v[0] = obs_data_get_double(settings, "Td_x");
	s->klpf.v[1] = obs_data_get_double(settings, "Td_y");
	s->klpf.v[2] = obs_data_get_double(settings, "Td_z");
	s->tlpf.v[0] = s->tlpf.v[1] = (float)obs_data_get_double(settings, "Tdlpf");
	s->tlpf.v[2] = (float)obs_data_get_double(settings, "Tdlpf_z");
	s->zone_mode = obs_data_get_bool(settings, "zone_mode");
	s->zone_x = (float)choice_value(settings, "sensitivity", ch_sens_w, "zone_w_pct") * 0.5e-2f;
	s->zone_y = (float)choice_value(settings, "sensitivity", ch_sens_h, "zone_h_pct") * 0.5e-2f;
	s->zone_anticipation = (float)obs_data_get_double(settings, "zone_anticipation");
	s->zone_strength = (float)obs_data_get_double(settings, "zone_strength");
	if (s->zone_strength < 0.2f)
		s->zone_strength = 1.0f;
	// The phone page asks for a lock by changing this number.
	const long long lock_request = obs_data_get_int(settings, "lock_request");
	if (s->lock_request_seen >= 0 && lock_request != s->lock_request_seen)
		lock_on_person_at_cross(s, "the phone page");
	s->lock_request_seen = lock_request;
	// ...and to follow nobody by changing this one
	const long long release_request = obs_data_get_int(settings, "release_request");
	if (s->release_request_seen >= 0 && release_request != s->release_request_seen)
		release_person(s, "the phone page");
	s->release_request_seen = release_request;
	if (s->v2) {
		x70v2_settings v;
		v.feel = obs_data_get_string(settings, "x70_feel");
		v.comfort = (float)choice_value(settings, "sensitivity", ch_sens_w, "zone_w_pct") * 0.5e-2f;
		v.frame_x = (float)obs_data_get_double(settings, "head_left_pct") * 0.01f;
		v.head_y = (float)choice_value(settings, "headroom", ch_headroom, "head_top_pct") * 0.01f;
		v.lead = s->lead_frac;
		// One place for tilt: "The camera may: turn only" of the older law becomes Tilt: Off the first time.
		if (!obs_data_has_user_value(settings, "x70_tilt") && s->pan_only)
			obs_data_set_string(settings, "x70_tilt", "off");
		v.pan_only = strcmp(obs_data_get_string(settings, "x70_tilt"), "off") == 0;
		v.tilt_locked = strcmp(obs_data_get_string(settings, "x70_tilt"), "locked") == 0;
		v.session_log = obs_data_get_bool(settings, "x70_session_log");
		v.cal_source = obs_data_get_string(settings, "x70_cal_source");
		v.pursuit = 2.0f; // keeps turning 2 s after he walks out of the picture (the older setting is hidden)
		v.f_per_width = (float)obs_data_get_double(settings, "x70_cal_f_per_w");
		v.delay = (float)obs_data_get_double(settings, "x70_cal_delay");
		v.back_pan = (float)obs_data_get_double(settings, "x70_cal_back_pan");
		v.back_tilt = (float)obs_data_get_double(settings, "x70_cal_back_tilt");
		s->v2->apply(v, s->known_width, s->known_height);
		// an axis someone said turns the right way ("Tilt is fine" on the dock), until it is flipped on the head
		const long long fine = obs_data_get_int(settings, "x70_dir_fine");
		for (int a = 0; a < 2; a++)
			if (fine & (1LL << a))
				s->v2->direction_fine(a, true);
		// the phone page asks for a calibration by changing this number
		const long long cal_request = obs_data_get_int(settings, "calibrate_request");
		if (s->cal_request_seen >= 0 && cal_request != s->cal_request_seen)
			x70_request_calibration(s, "the phone page");
		s->cal_request_seen = cal_request;
	}
	s->e_deadband.v[0] = (float)obs_data_get_double(settings, "e_deadband_x") * 1e-2;
	s->e_deadband.v[1] = (float)obs_data_get_double(settings, "e_deadband_y") * 1e-2;
	s->e_deadband.v[2] = (float)obs_data_get_double(settings, "e_deadband_z") * 1e-2;
	s->e_nonlinear.v[0] = (float)obs_data_get_double(settings, "e_nonlinear_x") * 1e-2;
	s->e_nonlinear.v[1] = (float)obs_data_get_double(settings, "e_nonlinear_y") * 1e-2;
	s->e_nonlinear.v[2] = (float)obs_data_get_double(settings, "e_nonlinear_z") * 1e-2;
	float Tatt_int = (float)obs_data_get_double(settings, "Tatt_int");
	s->f_att_int = Tatt_int > 0.0f ? 1.0f / Tatt_int : 1e3;

	s->face_lost_preset_timeout_ms = (int)(obs_data_get_double(settings, "face_lost_preset_timeout") * 1e3);
	s->face_lost_ptz_preset = (int)obs_data_get_int(settings, "face_lost_ptz_preset");
	s->face_lost_zoomout_timeout_ms = (int)(obs_data_get_double(settings, "face_lost_zoomout_timeout") * 1e3);

	int track_fps = (int)obs_data_get_int(settings, "track_fps");
	s->track_interval_ns = track_fps > 0 ? 1000000000ULL / (uint64_t)track_fps : 0;

	s->debug_faces = obs_data_get_bool(settings, "debug_faces");
	s->debug_notrack = obs_data_get_bool(settings, "debug_notrack");
	s->debug_always_show = obs_data_get_bool(settings, "debug_always_show");

	debug_data_open(&s->debug_data_tracker, &s->debug_data_tracker_last, settings, "debug_data_tracker");
	debug_data_open(&s->debug_data_error, &s->debug_data_error_last, settings, "debug_data_error");
	debug_data_open(&s->debug_data_control, &s->debug_data_control_last, settings, "debug_data_control");

	static const struct
	{
		const char *old_name;
		const char *new_name;
	} renames[] = {{"ptz-obsptz-device_id", "ptz.obsptz.device_id"},
		       {"ptz-viscaip-address", "ptz.visca-over-tcp.address"},
		       {"ptz-viscaip-port", "ptz.visca-over-tcp.port"},
		       {"ptz_max_x", "ptz.obsptz.max_x"},
		       {"ptz_max_y", "ptz.obsptz.max_y"},
		       {"ptz_max_z", "ptz.obsptz.max_z"},
		       {nullptr, nullptr}};
	for (int i = 0; renames[i].old_name; i++) {
		if (obs_data_has_user_value(settings, renames[i].new_name))
			continue;
		obs_data_item_t *src_item = obs_data_item_byname(settings, renames[i].old_name);
		if (!src_item)
			continue;

		if (obs_data_item_has_user_value(src_item))
			copy_data_item(settings, renames[i].new_name, src_item);

		obs_data_item_remove(&src_item);
		obs_data_item_release(&src_item);
	}

	const char *ptz_type = obs_data_get_string(settings, "ptz-type");
	if (!s->ptz_type || strcmp(ptz_type, s->ptz_type)) {
		obs_data_t *data = get_ptz_settings(settings);

		make_device(s, ptz_type, data);

		obs_data_release(data);
	} else {
		obs_data_t *data = get_ptz_settings(settings);
		if (s->ftm->dev)
			s->ftm->dev->set_config(data);
		obs_data_release(data);
	}
	// last: the settings read above set the scale and the search area from older keys; this is their owner
	x70_analysis_geometry(s);
}

static void cb_render_info(void *data, calldata_t *cd);
static void cb_get_state(void *data, calldata_t *cd);
static void cb_get_follow(void *data, calldata_t *cd);
static void cb_get_x70_status(void *data, calldata_t *cd);
static void cb_set_state(void *data, calldata_t *cd);
static const char *ftptz_signals[] = {"void state_changed()", NULL};
static void emit_state_changed(struct face_tracker_ptz *);

// Where recordings and session logs go: Videos, else Documents, else the user's folder ("X70 tracking recordings").
static std::string x70_recordings_dir()
{
#ifdef _WIN32
	const char *home = getenv("USERPROFILE");
	const std::string h = home ? home : "C:";
	const std::string places[] = {h + "\\Videos", h + "\\Documents", h};
#else
	const char *home = getenv("HOME");
	const std::string places[] = {std::string(home ? home : "/tmp")};
#endif
	for (const auto &place : places)
		if (os_file_exists(place.c_str()))
			return place + "/X70 tracking recordings";
	return places[0] + "/X70 tracking recordings";
}

// ---- The buttons' answers: what the dock (and the filter's window) shows for a moment after Calibrate or Record was
// pressed, so a press never looks as if nothing happened. Calibrate either starts (the dock then shows "Calibrating:
// n %") or says why it cannot; Record shows a countdown, then where the files went.
struct x70_ui_state
{
	std::mutex m;
	bool sending = false;     // a service whose logs are being sent is on (its pictures are kept too)
	std::string notice;       // the answer shown on the dock's second line, empty: none
	int level = 2;            // its colour: 1 good, 2 attention, 3 problem
	double until = 0.0;       // shown until then (s, os_gettime_ns clock)
	double cal_asked = -1.0;  // when Calibrate was pressed and has not started yet
	int last_id = -1;         // the status shown on the last tick (to see a calibration end)
	double saved_at = -100.0; // when a calibration was last stored (the core's sign that it measured something)

	bool about_who = false; // the notice answers LOCK or Release (the filter's window shows those in group 1)
	// the notice answers Calibrate or Record: the dock shows it under those buttons, where the press was made
	bool about_tools = false;
	int cal_answers = -1; // the core's count of Calibrate answers when this calibration started (-1: not known)

	void say(const std::string &text, int lvl, double now, double seconds, bool who = false, bool tools = false)
	{
		std::lock_guard<std::mutex> lk(m);
		notice = text;
		level = lvl;
		until = now + seconds;
		about_who = who;
		about_tools = tools;
	}
	void clear()
	{
		std::lock_guard<std::mutex> lk(m);
		notice.clear();
	}
	// Calibrate was pressed (any thread) and the core was asked for it
	void asked(double now)
	{
		std::lock_guard<std::mutex> lk(m);
		cal_asked = now;
		notice = "Calibrate: starting. The camera turns a few degrees and comes back (about 10 s).";
		level = 2;
		about_who = false;
		about_tools = true;
		until = now + 4.0;
	}
	// for the tick: when Calibrate was asked for (-1: not waiting)
	double waiting()
	{
		std::lock_guard<std::mutex> lk(m);
		return cal_asked;
	}
	void done_waiting()
	{
		std::lock_guard<std::mutex> lk(m);
		cal_asked = -1.0;
	}
	bool get(double now, std::string &text, int &lvl, bool include_who = true, bool *tools = nullptr)
	{
		std::lock_guard<std::mutex> lk(m);
		if (notice.empty() || now > until || (about_who && !include_who))
			return false;
		text = notice;
		lvl = level;
		if (tools)
			*tools = about_tools;
		return true;
	}
};

static double x70_now()
{
	return (double)os_gettime_ns() * 1e-9;
}

// ---- The shake test (x70-shake-test.hpp). The X70 Head window asks for it (UI thread); it runs on the tick.
struct x70_shake_state
{
	x70::shake_test test;
	std::shared_ptr<x70head::link> link; // the head's own web interface: its stick and its two test switches
	std::atomic<int> want{0};            // 1 start, 2 stop: set by the window, taken at the next tick
	std::atomic<bool> on_air{false};     // OBS is streaming or recording (kept on the UI thread)
	bool was_active = false;
};

// ---- Who is followed, and the answer to LOCK and Release (follow-state.hpp). A press comes on OBS's UI thread (the
// dock, the filter's window), the hotkey thread or the video thread (the phone page's setting); the looks are seen on
// the video thread. The dock and the filter's window read packed (UI thread).
struct x70_follow_host
{
	std::mutex m;
	x70::follow_state fs;
	std::atomic<int> packed{(int)x70::who_auto_none};
	std::atomic<bool> person{false}; // the person detector is in use: LOCK and Release apply
	// a double-click on a person in the dock's preview (UI thread), taken on the next tick (video thread, where the
	// detector's boxes are): the point in picture pixels
	bool point_req = false;
	float point_x = 0.0f, point_y = 0.0f;
};

// ---- The wide shot while the person is out of sight (wide-fallback.hpp). The scene is chosen in the filter's window
// (UI thread), the decision is taken each tick (video thread), and OBS is switched on its UI thread: never from the
// video thread, as obs_frontend_set_current_scene waits for the UI, which may itself be waiting for the video thread
// (the freeze of build 89 was of that kind).
struct x70_wide_host
{
	std::mutex m;
	std::string scene;              // the wide scene's name; empty: hold the shot on this camera
	double wait = 5.0;              // s out of sight before it
	bool retry = false;             // the operator changed these: try again after giving up
	x70::wide_fallback wf;          // video thread only
	std::atomic<int> answer{-1};    // the UI's answer to go_wide: 1 switched, 0 not, -1 none yet
	std::atomic<bool> blind{false}; // gave up: the camera's source stops when not shown (for the filter's window)
	obs_weak_source_t *from = nullptr; // UI thread only: the scene on air before the wide shot
};

// The filter's settings (UI thread): the wide scene and its wait. Changed: try again if it had given up.
static void x70_wide_settings(struct face_tracker_ptz *s, obs_data_t *settings)
{
	if (!s->wide)
		return;
	const std::string scene = obs_data_get_string(settings, "lost_scene");
	const double wait = obs_data_get_double(settings, "lost_scene_wait");
	std::lock_guard<std::mutex> lk(s->wide->m);
	if (scene != s->wide->scene || wait != s->wide->wait)
		s->wide->retry = true;
	s->wide->scene = scene;
	s->wide->wait = wait > 0.0 ? wait : 5.0;
}

static int x70_follow_packed(struct face_tracker_ptz *s)
{
	return s->follow ? s->follow->packed.load() : (int)x70::who_auto_none;
}

// ---- Telemetry on the plugin's side (x70-telemetry.hpp): what a person or OBS did, handed to the tracking for its
// event log and the subtitles of OBS's recording, so that afterwards it is plain what was done on purpose (LOCK,
// pause, a setting, the filter switched off, a scene cut) and what the tracker decided by itself.
struct x70_tel_host
{
	std::mutex m;
	std::map<std::string, std::string> settings; // the filter's settings as last seen
	bool have_settings = false;
	obs_output_t *rec_out = nullptr; // OBS's recording output, while its file splits are watched
};

static void x70_note(struct face_tracker_ptz *s, int who, const char *what, const std::string &detail)
{
	if (s && s->v2)
		s->v2->note(x70_now(), who, what, detail);
}

static std::map<std::string, std::string> x70_settings_map(obs_data_t *settings)
{
	std::map<std::string, std::string> m;
	for (obs_data_item_t *it = obs_data_first(settings); it; obs_data_item_next(&it)) {
		const char *name = obs_data_item_get_name(it);
		char b[64];
		switch (obs_data_item_gettype(it)) {
		case OBS_DATA_STRING: {
			const char *v = obs_data_item_get_string(it);
			m[name] = v ? v : "";
			break;
		}
		case OBS_DATA_NUMBER:
			if (obs_data_item_numtype(it) == OBS_DATA_NUM_INT)
				snprintf(b, sizeof b, "%lld", obs_data_item_get_int(it));
			else
				snprintf(b, sizeof b, "%g", obs_data_item_get_double(it));
			m[name] = b;
			break;
		case OBS_DATA_BOOLEAN:
			m[name] = obs_data_item_get_bool(it) ? "on" : "off";
			break;
		default:
			break;
		}
	}
	return m;
}

// The filter's settings: the first time, all of them into the event log; after that, each change (made in this window
// or by the head's phone page: a person) with its old and new value. report = false: take the settings as they are
// now without saying anything (the plugin itself just wrote them: a calibration, LOCK's Manual).
static void x70_settings_note(struct face_tracker_ptz *s, obs_data_t *settings, bool report)
{
	if (!s || !s->tel || !s->v2)
		return;
	std::map<std::string, std::string> now = x70_settings_map(settings);
	std::string changes;
	bool first;
	{
		std::lock_guard<std::mutex> lk(s->tel->m);
		first = !s->tel->have_settings;
		if (report && !first) {
			// (asks to LOCK or calibrate are said as such; the calibration's text follows its numbers)
			static const char *skip[] = {"lock_request", "release_request", "calibrate_request",
						     "x70_cal_msg",  "x70_head_seen",   nullptr};
			for (const auto &kv : now) {
				bool skipped = false;
				for (int i = 0; skip[i]; i++)
					skipped = skipped || kv.first == skip[i];
				auto it = s->tel->settings.find(kv.first);
				const std::string before = it == s->tel->settings.end() ? "(none)" : it->second;
				if (skipped || before == kv.second)
					continue;
				if (!changes.empty())
					changes += "; ";
				changes += kv.first + ": " + before + " -> " + kv.second;
			}
		}
		s->tel->settings.swap(now);
		s->tel->have_settings = true;
	}
	if (first) {
		const char *json = obs_data_get_json(settings);
		x70_note(s, x70::by_plugin, "settings",
			 std::string("the filter's settings at the start: ") + (json ? json : ""));
	} else if (!changes.empty()) {
		x70_note(s, x70::by_person, "setting", "settings changed (filter window or phone page): " + changes);
	}
}

static void x70_rec_file_changed(void *data, calldata_t *cd)
{
	auto *s = (struct face_tracker_ptz *)data;
	const char *next = calldata_string(cd, "next_file");
	if (s->v2 && next)
		s->v2->recording_note(x70_now(), "recording-file", next);
}

static void x70_rec_unwatch(struct face_tracker_ptz *s)
{
	obs_output_t *o = nullptr;
	{
		std::lock_guard<std::mutex> lk(s->tel->m);
		o = s->tel->rec_out;
		s->tel->rec_out = nullptr;
	}
	if (o) {
		signal_handler_disconnect(obs_output_get_signal_handler(o), "file_changed", x70_rec_file_changed, s);
		obs_output_release(o);
	}
}

// OBS's own events: a recording (its file, for the subtitles), a stream, the scene on air, OBS closing.
static void x70_frontend_event(enum obs_frontend_event ev, void *data)
{
	auto *s = (struct face_tracker_ptz *)data;
	if (!s || !s->v2 || !s->tel)
		return;
	if (s->shake) // going live stops the shake test (it turns the camera by itself)
		s->shake->on_air = obs_frontend_streaming_active() || obs_frontend_recording_active() ||
				   ev == OBS_FRONTEND_EVENT_STREAMING_STARTING ||
				   ev == OBS_FRONTEND_EVENT_RECORDING_STARTING;
	switch (ev) {
	case OBS_FRONTEND_EVENT_RECORDING_STARTED: {
		std::string path;
		if (obs_output_t *o = obs_frontend_get_recording_output()) {
			obs_data_t *st = obs_output_get_settings(o);
			const char *p = obs_data_get_string(st, "path");
			if (!p || !*p)
				p = obs_data_get_string(st, "url");
			path = p ? p : "";
			obs_data_release(st);
			x70_rec_unwatch(s);
			// a split into a new file (OBS's automatic file splitting): the subtitles follow it
			signal_handler_connect(obs_output_get_signal_handler(o), "file_changed", x70_rec_file_changed,
					       s);
			std::lock_guard<std::mutex> lk(s->tel->m);
			s->tel->rec_out = o; // (the reference is kept until it stops)
		}
		s->v2->recording_note(x70_now(), "recording-start", path);
		break;
	}
	case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
		x70_rec_unwatch(s);
		s->v2->recording_note(x70_now(), "recording-stop", "");
		break;
	case OBS_FRONTEND_EVENT_RECORDING_PAUSED:
		s->v2->recording_note(x70_now(), "recording-pause", "");
		break;
	case OBS_FRONTEND_EVENT_RECORDING_UNPAUSED:
		s->v2->recording_note(x70_now(), "recording-resume", "");
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
		x70_note(s, x70::by_obs, "streaming", "OBS streaming started");
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
		x70_note(s, x70::by_obs, "streaming", "OBS streaming stopped");
		break;
	case OBS_FRONTEND_EVENT_SCENE_CHANGED:
		if (obs_source_t *sc = obs_frontend_get_current_scene()) {
			const char *n = obs_source_get_name(sc);
			x70_note(s, x70::by_obs, "scene", std::string("scene on air: ") + (n ? n : ""));
			obs_source_release(sc);
		}
		break;
	case OBS_FRONTEND_EVENT_EXIT:
		x70_note(s, x70::by_obs, "exit", "OBS is closing");
		break;
	default:
		break;
	}
}

// The filter switched off or on (the dock's button, the eye in OBS's filter list): a person.
static void x70_enable_changed(void *data, calldata_t *cd)
{
	auto *s = (struct face_tracker_ptz *)data;
	bool on = true;
	calldata_get_bool(cd, "enabled", &on);
	x70_note(s, x70::by_person, "filter",
		 on ? "the tracking filter was switched on" : "the tracking filter was switched off");
}

// Why the head cannot calibrate right now, in words for the operator; empty: it can.
static std::string x70_cannot_calibrate(struct face_tracker_ptz *s)
{
	ptz_backend *dev = s->ftm ? s->ftm->dev : nullptr;
	if (!s->v2)
		return "Calibrate is only for the X70 head.";
	if (!dev)
		return "Calibrate did not start: no camera connection is set up in this filter.";
	if (!dev->link_up())
		return "Calibrate did not start: OBS cannot reach the head. Check its power and Wi-Fi.";
	if (dev->protocol() < 2)
		return "Calibrate did not start: the head runs older software. On the head's page: System, Update both.";
	if (s->ftm->detector_engine != face_tracker_manager::engine_person)
		return "Calibrate did not start: set the detector to follow people (Person) in this filter.";
	if (s->known_width == 0)
		return "Calibrate did not start: no picture from the X70 capture. Is the capture device active?";
	x70::status st;
	std::string h, d, c;
	s->v2->get_status(st, h, d, c);
	if (st.id == x70::st_head_setup)
		return "Calibrate did not start: the head does not know its gear ratios yet. Run the guided setup on the "
		       "head's page first.";
	if (st.id == x70::st_calibrating)
		return "Already calibrating.";
	for (int a = 0; a < 2; a++) {
		switch (dev->head_state(a)) {
		case 1:
			return "Calibrate did not start: tracking is off at the joystick or head. Switch it on, press again.";
		case 2:
			return "Calibrate did not start: the joystick is in hand. Let go, wait 2 seconds, press again.";
		case 4:
			return "Calibrate did not start: the head's motors are off. Switch them on on the head's page.";
		case 5:
			return "Calibrate did not start: the head is going to a preset. Press again when it has arrived.";
		case -1:
			return "Calibrate did not start: the head has not said yet whether it is free. Wait a few seconds and "
			       "press again.";
		default:
			break;
		}
	}
	return std::string();
}

// Calibrate (the filter's button, the dock's button or the phone page): start it, or say why not.
static void x70_request_calibration(struct face_tracker_ptz *s, const char *how)
{
	const double now = x70_now();
	const std::string why = x70_cannot_calibrate(s);
	x70_note(s, x70::by_person, "calibrate",
		 std::string("Calibrate pressed (") + how + ")" + (why.empty() ? "" : ": " + why));
	if (!why.empty()) {
		if (s->ui)
			s->ui->say(why, why == "Already calibrating." ? 2 : 3, now, 12.0, false, true);
		blog(LOG_WARNING, "X70 calibration: %s", why.c_str());
		return;
	}
	if (s->ui)
		s->ui->asked(now);
	s->v2->want_calibration = true;
	blog(LOG_INFO, "X70 calibration: asked for (button)");
}

// Every tick: did the calibration asked for start, and has one just ended? saved: the core stored a calibration on
// this tick (it does so only when the measurement worked).
static void x70_ui_tick(struct face_tracker_ptz *s, bool saved)
{
	if (!s->v2 || !s->ui)
		return;
	const double now = x70_now();
	if (saved)
		s->ui->saved_at = now;
	x70::status st;
	std::string h, d, c;
	s->v2->get_status(st, h, d, c);
	x70_ui_state &ui = *s->ui;
	const double asked = ui.waiting();
	if (asked > 0.0) {
		if (st.id == x70::st_calibrating) {
			ui.done_waiting();
			ui.clear();
		} else if (now - asked > 3.0) {
			ui.done_waiting();
			const std::string why = x70_cannot_calibrate(s);
			ui.say(why.empty()
				       ? "Calibrate did not start. The OBS log says why (search it for \"X70 calibration\")."
				       : why,
			       3, now, 12.0, false, true);
		}
	}
	int answers = -1;
	bool answer_ok = false;
	std::string answer;
	const bool have_answer = s->v2->calibration_answer(answers, answer_ok, answer);
	if (ui.last_id != x70::st_calibrating && st.id == x70::st_calibrating)
		ui.cal_answers = have_answer ? answers : -1;
	if (ui.last_id == x70::st_calibrating && st.id != x70::st_calibrating) {
		if (st.id == x70::st_driving || st.id == x70::st_blocked || st.id == x70::st_motors_off ||
		    st.id == x70::st_preset)
			ui.say("Calibration stopped: the head was taken over (joystick, blocked, motors off or a preset).",
			       3, now, 12.0, false, true);
		else if (now - ui.saved_at < 1.5)
			ui.say("Calibration done. " + c, 1, now, 15.0, false, true);
		else if (have_answer && ui.cal_answers >= 0 && answers != ui.cal_answers && !answer_ok &&
			 !answer.empty()) {
			// the measurement's own reason (before: only in the OBS log, and the dock said something general)
			if (answer.size() > 1 && isupper((unsigned char)answer[0]) && islower((unsigned char)answer[1]))
				answer[0] = (char)tolower((unsigned char)answer[0]);
			ui.say("Calibration did not work: " + answer + " Tracking keeps the calibration it had.", 3,
			       now, 20.0, false, true);
		} else
			ui.say("Calibration finished without a usable measurement (the picture or the head moved). Keep the "
			       "picture still (nobody walking through it) and press again. The OBS log has the details (search "
			       "\"X70 calibration\").",
			       3, now, 15.0, false, true);
	}
	ui.last_id = (int)st.id;
}

// Record (the filter's button or the dock's): start five minutes, or stop the recording that is running.
// why: it starts by itself (x70-auto-record.hpp); nullptr: the button
static void x70_record_toggle(struct face_tracker_ptz *s, const char *why = nullptr);
static void x70_record_saved(struct face_tracker_ptz *s, const std::string &base);

static void *ftptz_create(obs_data_t *settings, obs_source_t *context)
{
	auto *s = (struct face_tracker_ptz *)bzalloc(sizeof(struct face_tracker_ptz));
	s->zone_gain[0] = s->zone_gain[1] = 1.0f;
	s->ftm = new ft_manager_for_ftptz(s);
	s->ftm->crop_cur.x1 = s->ftm->crop_cur.y1 = -2;
	s->context = context;
	s->ftm->scale = 2.0f;
	s->hotkey_pause = OBS_INVALID_HOTKEY_PAIR_ID;
	s->hotkey_reset = OBS_INVALID_HOTKEY_ID;
	s->hotkey_lock = OBS_INVALID_HOTKEY_ID;
	s->lock_request_seen = -1;
	s->cal_request_seen = -1;
	s->release_request_seen = -1;
	s->follow = new x70_follow_host;
	s->wide = new x70_wide_host;
	s->v2 = new x70brain::v2_handle(s->ftm->presenter);
	s->ui = new x70_ui_state;
	s->shake = new x70_shake_state;
	s->tel = new x70_tel_host;
	s->v2->session_dir = x70_recordings_dir() + "/sessions";
	// the log uplink (off until set up in the X70 Head window) carries these to the owner's server as they grow
	x70uplink::host_watch(x70_recordings_dir(), {".csv", ".mjpg", ".avi"});
	x70uplink::host_watch(s->v2->session_dir, {".csv"});

	obs_source_update(context, settings);

	proc_handler_t *ph = obs_source_get_proc_handler(context);
	proc_handler_add(ph, "void render_info()", cb_render_info, s);
	proc_handler_add(ph, "void get_state()", cb_get_state, s);
	proc_handler_add(ph, "void set_state()", cb_set_state, s);
	proc_handler_add(ph, "void get_follow(out int follow, out bool can_lock)", cb_get_follow, s);
	proc_handler_add(ph, "void lock_at(in float x, in float y, out bool can_lock)", cb_lock_at, s);
	proc_handler_add(
		ph,
		"void get_x70_status(out string headline, out string detail, out string calibration, "
		"out int level, out int id, out int progress, out int countdown, out int dir, out string notice, "
		"out int notice_level, out int recording_left, out string head_address, out int reversed, "
		"out int notice_tools, out string shake, out bool shake_busy, out int shake_progress)",
		cb_get_x70_status, s);

	signal_handler_t *sh = obs_source_get_signal_handler(context);
	signal_handler_add_array(sh, ftptz_signals);
	signal_handler_connect(sh, "enable", x70_enable_changed, s);
	obs_frontend_add_event_callback(x70_frontend_event, s);
	x70shot::tracker(s, [](void *who, double t, float margin, float weight, const x70shot::spot_s *spot, float &x,
			       float &y) {
		auto *f = (struct face_tracker_ptz *)who;
		const double at[3] = {spot ? spot->from : 0.0, spot ? spot->dx : 0.0, spot ? spot->dy : 0.0};
		return f->v2 && f->v2->shot(t, margin, weight, x, y, spot ? at : nullptr);
	});
	x70shot::newer_pictures(s, [](void *who, x70shot::picture_s *p) {
		face_tracker_manager *m = ((struct face_tracker_ptz *)who)->ftm;
		if (!m)
			return false;
		if (p->grey.empty())
			return m->wants_programme(p->t, p->at);
		if (p->at_once)
			p->found = m->find_in_programme(std::move(p->grey), p->at, p->t, p->since, p->spot.from,
							p->spot.dx, p->spot.dy);
		else
			m->see_programme(std::move(p->grey), p->at, p->t, p->since);
		return true;
	});

	return s;
}

static void ftptz_destroy(void *data)
{
	auto *s = (struct face_tracker_ptz *)data;

	x70shot::gone(s); // (nothing asks it any more)
	if (s->hotkey_pause != OBS_INVALID_HOTKEY_PAIR_ID)
		obs_hotkey_pair_unregister(s->hotkey_pause);
	if (s->hotkey_reset != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(s->hotkey_reset);
	if (s->hotkey_lock != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(s->hotkey_lock);
	obs_frontend_remove_event_callback(x70_frontend_event, s);
	signal_handler_disconnect(obs_source_get_signal_handler(s->context), "enable", x70_enable_changed, s);
	if (s->tel)
		x70_rec_unwatch(s);

	delete s->ftm;
	bfree(s->ptz_type);
	if (s->debug_data_tracker)
		fclose(s->debug_data_tracker);
	if (s->debug_data_error)
		fclose(s->debug_data_error);
	if (s->debug_data_control)
		fclose(s->debug_data_control);
	bfree(s->debug_data_tracker_last);
	bfree(s->debug_data_error_last);
	bfree(s->debug_data_control_last);

	delete s->fw;
	s->fw = nullptr;
	delete s->v2;
	s->v2 = nullptr;
	delete s->ui;
	s->ui = nullptr;
	if (s->shake && s->shake->link && s->shake->test.active()) {
		// the filter goes while the shake test runs: the head is left as it was found
		s->shake->link->stick(0.0f, 0.0f);
		s->shake->link->cmd("/set?mth=0&mts=0");
	}
	delete s->shake;
	s->shake = nullptr;
	delete s->tel;
	s->tel = nullptr;
	delete s->follow;
	s->follow = nullptr;
	if (s->wide)
		obs_weak_source_release(s->wide->from);
	delete s->wide;
	s->wide = nullptr;
	video_scaler_destroy(s->scaler);
	bfree(s->scaler_buffer);

	bfree(s);
}

// Operator: follow the person who is nearest to the point (x, y in picture pixels) right now: the yellow cross, or the
// person double-clicked in the dock's preview. Locking on someone also switches "Choosing the person" to Manual (and
// saves it): the camera then stays with that person and never gives the lock to somebody else. (On the real head LOCK
// was pressed six times in three minutes, several times on the same person.)
static void lock_on_person_at(struct face_tracker_ptz *s, float x, float y, const char *how, bool clicked)
{
	bool to_manual = false;
	if (!s->ftm->follow_manual) {
		s->ftm->follow_manual = true;
		to_manual = true;
		obs_data_t *settings = obs_source_get_settings(s->context);
		if (settings) {
			obs_data_set_string(settings, "follow_mode", "manual");
			x70_settings_note(s, settings, false); // (said here, not as a change of the settings later)
			obs_data_release(settings);
		}
		blog(LOG_INFO, "[face-tracker] LOCK: choosing the person is now Manual (only the person locked on)");
	}
	char at[48];
	snprintf(at, sizeof at, " at %d,%d", (int)x, (int)y);
	x70_note(s, x70::by_person, "lock",
		 std::string(clicked ? "LOCK on the person double-clicked (" : "LOCK on the person at the cross (") +
			 how + ")" + at + (to_manual ? "; choosing the person is now Manual" : ""));
	s->ftm->presenter.request_lock(x, y);
	// paused by a preset recalled in the dock or window: LOCK means follow this person now, so it resumes (a pause the
	// operator pressed stays until Resume)
	if (s->is_paused && s->paused_by_preset) {
		s->is_paused = false;
		s->paused_by_preset = false;
		x70_note(s, x70::by_person, "pause",
			 std::string("tracking resumed: LOCK after a preset (") + how + ")");
		emit_state_changed(s);
	}
	// its answer (LOCKED, or nobody there) comes after the next look: on the dock's status line, the filter's
	// window and the head's pages
	if (s->follow) {
		std::lock_guard<std::mutex> lk(s->follow->m);
		s->follow->fs.lock_pressed(x70_now(), clicked);
		s->follow->packed = s->follow->fs.packed(x70_now());
	}
	if (s->ui)
		s->ui->say(clicked ? "LOCK: taking the person you double-clicked..."
				   : "LOCK: taking the person nearest the yellow cross...",
			   2, x70_now(), 3.0, true);
}

static void lock_on_person_at_cross(struct face_tracker_ptz *s, const char *how)
{
	lock_on_person_at(s, (float)s->known_width * (0.5f + s->track_x), (float)s->known_height * (0.5f - s->track_y),
			  how, false);
}

// The dock's preview was double-clicked at (x, y), in picture pixels (as the overlay draws: the person's corners, the
// grey frames round everyone else). Taken on the next tick, where the detector's boxes are. can_lock: false when the
// person detector is not in use (nobody to lock on), so the dock can say so instead of doing nothing.
static void cb_lock_at(void *data, calldata_t *cd)
{
	auto *s = (struct face_tracker_ptz *)data;
	double x = 0.0, y = 0.0;
	calldata_get_float(cd, "x", &x);
	calldata_get_float(cd, "y", &y);
	const bool can = s->follow && s->follow->person;
	if (can) {
		std::lock_guard<std::mutex> lk(s->follow->m);
		s->follow->point_req = true;
		s->follow->point_x = (float)x;
		s->follow->point_y = (float)y;
	}
	calldata_set_bool(cd, "can_lock", can);
}

// The double-click, on the video thread: the person under the pointer (follow-state.hpp, person_at) among everyone
// the detector sees and the person followed now. LOCK is asked at that person's upper body, the point the tracker
// measures from, so the tracker takes that person and not a neighbour whose head is nearer the pointer. Nobody under
// the pointer: nobody is taken, and the answer says to double-click on a person.
static void lock_at_point(struct face_tracker_ptz *s, float x, float y)
{
	std::vector<x70::person_box> boxes;
	for (const auto &r : s->ftm->detect_rects) {
		if (r.score >= 0.3f) // as the overlay: only the ones drawn
			boxes.push_back({(float)r.x0, (float)r.y0, (float)r.x1, (float)r.y1});
	}
	x70::person_box p;
	if (s->ftm->presenter.predict(x70_now(), p.x0, p.y0, p.x1, p.y1))
		boxes.push_back(p);
	const int i = x70::person_at(boxes, x, y);
	if (i < 0) {
		char b[96];
		snprintf(b, sizeof b, "double-click in the dock's preview at %d,%d: nobody there (%d people seen)",
			 (int)x, (int)y, (int)boxes.size());
		x70_note(s, x70::by_person, "lock", b);
		std::lock_guard<std::mutex> lk(s->follow->m);
		s->follow->fs.lock_missed(x70_now());
		return;
	}
	const x70::person_box &b = boxes[(size_t)i];
	lock_on_person_at(s, 0.5f * (b.x0 + b.x1), b.y0 + 0.25f * (b.y1 - b.y0), "the dock's preview", true);
}

// Operator: follow nobody until LOCK is pressed. With the person detector this also makes "Choosing the person" Manual:
// in Automatic the biggest person would be taken again a second later, and the camera would not stop following at all
// (it did so as "Reset" up to build 87). Pause is different: it keeps the person and only holds the camera.
static void release_person(struct face_tracker_ptz *s, const char *how)
{
	const bool person = s->ftm->detector_engine == face_tracker_manager::engine_person;
	bool to_manual = false;
	if (person && !s->ftm->follow_manual) {
		s->ftm->follow_manual = true;
		to_manual = true;
		obs_data_t *settings = obs_source_get_settings(s->context);
		if (settings) {
			obs_data_set_string(settings, "follow_mode", "manual");
			x70_settings_note(s, settings, false);
			obs_data_release(settings);
		}
		blog(LOG_INFO, "[face-tracker] Release: choosing the person is now Manual (nobody until LOCK)");
	}
	x70_note(s, x70::by_person, "release",
		 std::string(person ? "Release: follow nobody (" : "Reset tracking (") + how + ")" +
			 (to_manual ? "; choosing the person is now Manual" : ""));
	if (person && s->follow) {
		std::lock_guard<std::mutex> lk(s->follow->m);
		s->follow->fs.release_pressed(x70_now());
	}

	s->detect_err = f3(0, 0, 0);
	s->filter_int = f3(0, 0, 0);
	s->filter_lpf = f3(0, 0, 0);
	s->ftm->reset_requested = true;
}

// What the wide shot does, on OBS's UI thread: switch to the wide scene (only away from this camera while it is on
// air), or back to the scene it came from (only while OBS still shows the wide scene: a scene the operator chose
// meanwhile stays). Each says so on the dock's status line and in the event log.
struct x70_wide_task
{
	obs_weak_source_t *filter;
	std::string scene;
	int action;
	double away; // s out of sight so far
};

static void x70_wide_switch(struct face_tracker_ptz *s, obs_source_t *filter, const x70_wide_task &t)
{
	x70_wide_host *w = s->wide;
	const double now = x70_now();
	obs_source_t *wide = obs_get_source_by_name(t.scene.c_str());
	obs_source_t *cur = obs_frontend_get_current_scene();
	char b[512];
	if (t.action == x70::wide_fallback::go_wide) {
		obs_source_t *camera = obs_filter_get_parent(filter); // (no reference)
		const char *why = nullptr;
		if (!wide || !obs_source_is_scene(wide))
			why = "that scene is not in this scene collection";
		else if (cur == wide)
			why = "OBS shows it already";
		else if (!camera || !obs_source_active(camera))
			why = "this camera is not on air";
		if (why) {
			snprintf(b, sizeof b, "out of sight %.0f s; the wide shot \"%s\" was not shown: %s", t.away,
				 t.scene.c_str(), why);
			w->answer = 0;
		} else {
			obs_weak_source_release(w->from);
			w->from = obs_source_get_weak_source(cur);
			obs_frontend_set_current_scene(wide);
			w->answer = 1;
			snprintf(b, sizeof b, "out of sight %.0f s: OBS switched to the wide shot \"%s\"", t.away,
				 t.scene.c_str());
			if (s->ui) {
				char say[400];
				snprintf(say, sizeof say,
					 "Out of sight: showing \"%s\". The camera comes back by itself once it has "
					 "found the person.",
					 t.scene.c_str());
				s->ui->say(say, 2, now, 15.0, true);
			}
		}
	} else {
		obs_source_t *from = w->from ? obs_weak_source_get_source(w->from) : nullptr;
		const bool ours = wide && cur == wide;
		if (ours && from) {
			obs_frontend_set_current_scene(from);
			snprintf(b, sizeof b, "%s: OBS switched back to \"%s\"",
				 t.action == x70::wide_fallback::go_back_blind
					 ? "no picture from this camera while it was not shown"
					 : "the person is back in the picture",
				 obs_source_get_name(from));
		} else {
			snprintf(b, sizeof b,
				 "the person is back; the scene was changed by hand meanwhile, so it stays");
		}
		if (s->ui) {
			if (t.action == x70::wide_fallback::go_back_blind)
				s->ui->say("Back to this camera: it sends no picture while it is not shown, so the "
					   "tracker could not see the person come back. The wide shot is off until its "
					   "source's \"Deactivate when not showing\" is turned off.",
					   3, now, 20.0, true);
			else if (ours && from)
				s->ui->say("Found the person: back to this camera.", 1, now, 5.0, true);
		}
		obs_source_release(from);
		obs_weak_source_release(w->from);
		w->from = nullptr;
	}
	obs_source_release(cur);
	obs_source_release(wide);
	x70_note(s, x70::by_tracker, "wide", b);
	blog(LOG_INFO, "[face-tracker] %s", b);
}

static void x70_wide_ui(void *param)
{
	auto *t = (x70_wide_task *)param;
	obs_source_t *f = obs_weak_source_get_source(t->filter);
	auto *s = f ? (struct face_tracker_ptz *)obs_obj_get_data(f) : nullptr;
	if (s && s->wide)
		x70_wide_switch(s, f, *t);
	obs_source_release(f);
	obs_weak_source_release(t->filter);
	delete t;
}

// Each tick (video thread, the person detector in use): out of sight long enough for the wide shot, or back long
// enough to return; and every loss of 2 s or more in the event log, with the most people seen meanwhile.
static void x70_wide_tick(struct face_tracker_ptz *s, double now)
{
	x70_wide_host *w = s->wide;
	if (!w)
		return;
	std::string scene;
	bool retry = false;
	{
		std::lock_guard<std::mutex> lk(w->m);
		scene = w->scene;
		w->wf.wait = w->wait;
		std::swap(retry, w->retry);
	}
	if (retry)
		w->wf.settings_changed();
	const int a = w->answer.exchange(-1);
	if (a >= 0)
		w->wf.result(a == 1);
	const int pst = s->ftm->presenter.state();
	const int who = x70_follow_packed(s) & 15;
	const bool following = pst > 0 && (who == x70::who_locked || who == x70::who_auto);
	int people = 0;
	for (const auto &r : s->ftm->detect_rects)
		people += r.score >= 0.3f;
	const x70::wide_fallback::action act =
		w->wf.tick(now, !scene.empty(), following, pst == 1, s->is_paused, people, s->ftm->look_last_s);
	double secs = 0.0;
	int seen = 0;
	if (w->wf.take_loss(secs, seen)) {
		char b[160];
		snprintf(b, sizeof b, "the person was out of sight %.1f s; the detector saw up to %d people meanwhile",
			 secs, seen);
		x70_note(s, x70::by_tracker, "out-of-sight", b);
		blog(LOG_INFO, "[face-tracker] %s", b);
	}
	if (w->blind != w->wf.gave_up_blind()) {
		w->blind = w->wf.gave_up_blind();
		obs_source_update_properties(s->context);
	}
	if (act != x70::wide_fallback::none) {
		auto *t = new x70_wide_task{obs_source_get_weak_source(s->context), scene, (int)act, 0.0};
		t->away = act == x70::wide_fallback::go_wide ? w->wf.wait : 0.0;
		obs_queue_task(OBS_TASK_UI, x70_wide_ui, t, false);
	}
}

// Every tick (video thread): who is followed now, and a press's answer once the looks have answered it. The answer
// goes to the dock's status line and the top of the filter's window; the filter's window is drawn again when who is
// followed changed, so its "Now:" line and buttons are never out of date while it is open.
static void x70_follow_tick(struct face_tracker_ptz *s)
{
	if (!s->follow)
		return;
	const bool person = s->ftm->detector_engine == face_tracker_manager::engine_person;
	s->follow->person = person;
	std::string said;
	said.swap(s->ftm->presenter_said);
	bool clicked = false;
	float cx = 0.0f, cy = 0.0f;
	{
		std::lock_guard<std::mutex> lk(s->follow->m);
		std::swap(clicked, s->follow->point_req);
		cx = s->follow->point_x;
		cy = s->follow->point_y;
	}
	if (!person)
		return;
	if (clicked)
		lock_at_point(s, cx, cy);
	const double now = x70_now();
	std::string text;
	int level = 0;
	double secs = 0.0;
	bool answered, refresh;
	{
		std::lock_guard<std::mutex> lk(s->follow->m);
		s->follow->fs.tick(now, s->ftm->follow_manual, s->ftm->presenter.state(), said);
		answered = s->follow->fs.take_answer(text, level, secs);
		refresh = s->follow->fs.refresh_due(now);
		s->follow->packed = s->follow->fs.packed(now);
	}
	x70_wide_tick(s, now);
	if (answered) {
		if (s->ui)
			s->ui->say(text, level, now, secs, true);
		if (text.compare(0, 4, "LOCK") == 0) // (Release was answered and noted when it was pressed)
			x70_note(s, x70::by_tracker, "lock-answer", text);
		blog(level == 3 ? LOG_WARNING : LOG_INFO, "[face-tracker] %s", text.c_str());
	}
	if (refresh)
		obs_source_update_properties(s->context);
}

static bool ftptz_lock_person(obs_properties_t *, obs_property_t *, void *data)
{
	lock_on_person_at_cross((struct face_tracker_ptz *)data, "the filter's window");
	return true; // drawn again: "Now: LOCK pressed", then (when it took) "Now: LOCKED"
}

static bool ftptz_reset_tracking(obs_properties_t *, obs_property_t *, void *data)
{
	release_person((struct face_tracker_ptz *)data, "the filter's window");
	return true;
}

static bool ptz_type_modified(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	const char *ptz_type = obs_data_get_string(settings, "ptz-type");
	std::string prefix = "ptz.";
	prefix += ptz_type;
	prefix += ".";

	obs_properties_t *group = obs_property_group_content(obs_properties_get(props, "output"));

	for (obs_property_t *prop = obs_properties_first(group); prop; obs_property_next(&prop)) {
		const char *name = obs_property_name(prop);
		if (!name || strncmp(name, "ptz.", 4) != 0)
			continue;
		bool sel = strncmp(name, prefix.c_str(), prefix.size()) == 0;
		obs_property_set_visible(prop, sel);
	}

	auto *b = get_backend(ptz_type);
	if (b && b->ptz_type_modified) {
		obs_properties_t *group = obs_property_group_content(obs_properties_get(props, "output"));

		b->ptz_type_modified(group, settings);
	}

	return true;
}

// Everyday settings are always shown; everything else appears only with "Show advanced settings".
// Settings that come as a named choice plus a number of your own. One rule everywhere: the name decides, unless it
// says "custom", and the number always shows what is in force - whichever window or page made the change.
struct pair_s
{
	const char *choice;
	const choice_s *table;
	const char *number;
};
static const pair_s setting_pairs[] = {
	{"headroom", ch_headroom, "head_top_pct"}, {"lead", ch_lead, "lead_pct"},
	{"sensitivity", ch_sens_w, "zone_w_pct"},  {"sensitivity", ch_sens_h, "zone_h_pct"},
	{"seats", ch_seats, "search_b_pct"},       {NULL, NULL, NULL}};

// name -> numbers. True if something changed.
static bool pairs_apply_names(obs_data_t *settings)
{
	bool changed = false;
	for (int k = 0; setting_pairs[k].choice; k++) {
		const pair_s &pr = setting_pairs[k];
		const char *c = obs_data_get_string(settings, pr.choice);
		for (int i = 0; pr.table[i].name; i++) {
			if (strcmp(c, pr.table[i].name) == 0 &&
			    obs_data_get_double(settings, pr.number) != pr.table[i].value) {
				obs_data_set_double(settings, pr.number, pr.table[i].value);
				changed = true;
			}
		}
	}
	return changed;
}

// numbers -> name: the name whose numbers these are, else "custom". True if something changed.
static bool pairs_apply_numbers(obs_data_t *settings)
{
	bool changed = false;
	for (int k = 0; setting_pairs[k].choice; k++) {
		const pair_s &pr = setting_pairs[k];
		if (k > 0 && strcmp(setting_pairs[k - 1].choice, pr.choice) == 0)
			continue; // second number of the same choice: handled with the first
		const bool two = setting_pairs[k + 1].choice && strcmp(setting_pairs[k + 1].choice, pr.choice) == 0;
		const char *want = "custom";
		for (int i = 0; pr.table[i].name; i++) {
			if (obs_data_get_double(settings, pr.number) == pr.table[i].value &&
			    (!two || obs_data_get_double(settings, setting_pairs[k + 1].number) ==
					     setting_pairs[k + 1].table[i].value))
				want = pr.table[i].name;
		}
		if (strcmp(obs_data_get_string(settings, pr.choice), want) != 0) {
			obs_data_set_string(settings, pr.choice, want);
			changed = true;
		}
	}
	return changed;
}

static bool pair_choice_modified(obs_properties_t *, obs_property_t *, obs_data_t *settings)
{
	return pairs_apply_names(settings);
}

static bool pair_number_modified(obs_properties_t *, obs_property_t *, obs_data_t *settings)
{
	return pairs_apply_numbers(settings);
}

static bool show_advanced_modified(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	static const char *advanced[] = {
		"preset_grp",
		"facelost",
		"g_numbers", // the numbers behind the named choices
		"ftm",       // detector internals
		"track",     // framing in the old units
		"ctrl",      // control-loop internals
		"invert_z",
		"upsize_l",
		"upsize_r",
		"upsize_t",
		"upsize_b",
		"detector_dlib_hog_model",
		"person_interval",
		"e_deadband_x",
		"e_deadband_y",
		"Kp_x_db",
		"Kp_y_db",
		"detector_dlib_cnn_model",
		"detector_upsample",
		"detect_interval",
		"landmark_detection",
		"landmark_detection_data",
		"tracking_th_en",
		"tracking_th_dB",
		"track_z",
		"track_fps",
		"e_nonlinear_x",
		"e_nonlinear_y",
		"Ki_x",
		"Ki_y",
		"Td_x",
		"Td_y",
		"Tdlpf",
		"Kp_z_db",
		"Ki_z",
		"Td_z",
		"Tdlpf_z",
		"e_deadband_z",
		"e_nonlinear_z",
		"Tatt_int",
		"invert_z",
		NULL,
	};
	bool show = obs_data_get_bool(settings, "show_advanced");
	for (int i = 0; advanced[i]; i++) {
		obs_property_t *p = obs_properties_get(props, advanced[i]);
		if (p)
			obs_property_set_visible(p, show);
	}
	// With an X70 head on protocol 2 these are worked out by the head and the tracker (or replaced by the choices in
	// group 0), so they are not shown at all: one place per setting, nothing to tune by hand.
	auto *s = (struct face_tracker_ptz *)obs_properties_get_param(props);
	const bool x70v2 = s && s->ftm && s->ftm->dev && s->ftm->dev->protocol() >= 2;
	static const char *x70_hides[] = {"zone_strength", "zone_anticipation", "pursuit_s", "scope", "invert_x",
					  "invert_y",      "invert_z",          "ctrl",      "track", NULL};
	if (x70v2) {
		for (int i = 0; x70_hides[i]; i++) {
			obs_property_t *p = obs_properties_get(props, x70_hides[i]);
			if (p)
				obs_property_set_visible(p, false);
		}
	}
	// and the other way round: the X70 choices do nothing without it (the status line says why)
	static const char *x70_only[] = {"x70_calibrate", "x70_cal_msg", "x70_feel", "x70_tilt", NULL};
	for (int i = 0; x70_only[i]; i++) {
		obs_property_t *p = obs_properties_get(props, x70_only[i]);
		if (p)
			obs_property_set_visible(p, x70v2);
	}
	if (show) {
		obs_property_t *p = obs_properties_get(props, "tracking_th_dB");
		if (p)
			obs_property_set_visible(p, obs_data_get_bool(settings, "tracking_th_en"));
	}
	return true;
}

// "Automatic: if the person is lost" only matters in Automatic: hidden in Manual, where the camera waits for the person
// locked on.
static bool follow_mode_modified(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	obs_property_t *p = obs_properties_get(props, "lock_hold");
	if (p)
		obs_property_set_visible(p, strcmp(obs_data_get_string(settings, "follow_mode"), "manual") != 0);
	return true;
}

// "...after" only matters with a wide scene chosen.
static bool lost_scene_modified(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	obs_property_t *p = obs_properties_get(props, "lost_scene_wait");
	if (p)
		obs_property_set_visible(p, *obs_data_get_string(settings, "lost_scene") != 0);
	return true;
}

// Button: calibrate the camera with the X70 head (protocol 2). The head makes the scripted moves on the next ticks.
static bool ftptz_calibrate_clicked(obs_properties_t *, obs_property_t *, void *data)
{
	auto *s = (struct face_tracker_ptz *)data;
	x70_request_calibration(s, "the filter's window");
	return true; // the window is drawn again with the answer in its status line
}

static obs_properties_t *ftptz_properties(void *data)
{
	auto *s = (struct face_tracker_ptz *)data;
	obs_properties_t *props;
	props = obs_properties_create();
	obs_properties_set_param(props, s, NULL);

	// ---- 0. X70 head with protocol 2: what it is doing, calibration, and the few choices that are a matter of taste.
	// Everything technical (speeds, gains, delays, the camera's degrees per pixel) is measured or worked out.
	{
		obs_properties_t *pp = obs_properties_create();
		obs_property_t *p;
		std::string status;
		if (s->v2) {
			x70::status st;
			std::string h, d, c;
			s->v2->get_status(st, h, d, c);
			status = h.empty() ? s->v2->status_text()
					   : h + ". " + d + (c.empty() ? std::string() : " " + c) +
						     " (as the window opened; the Face Tracker dock shows it live)";
			std::string said;
			int lvl = 0;
			if (s->ui && s->ui->get(x70_now(), said, lvl, false)) // (LOCK's answers: in group 1)
				status = said + "\n\n" + status;
		}
		p = obs_properties_add_text(pp, "x70_status", status.c_str(), OBS_TEXT_INFO);
		obs_properties_add_button(pp, "x70_calibrate",
					  obs_module_text("Calibrate now (moves a few degrees and back, about 10 s)"),
					  ftptz_calibrate_clicked);
		p = obs_properties_add_text(pp, "x70_cal_msg", obs_module_text("Last calibration"), OBS_TEXT_INFO);
		p = obs_properties_add_list(pp, "x70_feel", obs_module_text("Feel"), OBS_COMBO_TYPE_LIST,
					    OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(p, obs_module_text("Calm: waits longer, moves gently"), "calm");
		obs_property_list_add_string(p, obs_module_text("Normal"), "normal");
		obs_property_list_add_string(p, obs_module_text("Lively: goes with them at once, softly"), "lively");
		p = obs_properties_add_list(pp, "x70_tilt", obs_module_text("Tilt"), OBS_COMBO_TYPE_LIST,
					    OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(p, obs_module_text("Calm: keeps the head room, ignores nods and bows"),
					     "calm");
		obs_property_list_add_string(p, obs_module_text("Locked: moves only to keep the head in the picture"),
					     "locked");
		obs_property_list_add_string(p, obs_module_text("Off: stays where the joystick left it"), "off");
		obs_properties_add_group(props, "g_x70", obs_module_text("0. X70 head"), OBS_GROUP_NORMAL, pp);
	}

	// ---- 1. Who to follow: how the person is chosen, then who it is right now and the one action that fits it. OBS lays
	// out a button in a row of its own, as wide as its words, and cannot put two side by side or style them: two of
	// them stacked looked stuck on (build 89). So the window shows one at a time: LOCK while nobody is locked on,
	// Release while somebody is. The dock has both side by side, with their state in colour, for the service.
	{
		obs_properties_t *pp = obs_properties_create();
		obs_property_t *p;
		const bool person = s->ftm->detector_engine == face_tracker_manager::engine_person;
		const int f = x70_follow_packed(s);
		p = obs_properties_add_list(pp, "follow_mode", obs_module_text("Choosing the person"),
					    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(p, obs_module_text("Automatic: the biggest person on stage"), "auto");
		obs_property_list_add_string(p, obs_module_text("Manual: only the person I lock on"), "manual");
		set_help(p, obs_module_text(
				    "Manual: aim the camera so the person is on the yellow cross and press LOCK "
				    "(below, the dock, the hotkey, or the head's phone page). The camera stays with "
				    "that person. If they leave the picture it waits for them and never picks "
				    "somebody else by itself. LOCK and Release always switch this to Manual."));
		obs_property_set_modified_callback(p, follow_mode_modified);
		p = obs_properties_add_list(pp, "lock_hold", obs_module_text("Automatic: if the person is lost"),
					    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_FLOAT);
		obs_property_list_add_float(p, obs_module_text("Wait 5 seconds, then follow somebody else"), 5.0);
		obs_property_list_add_float(p, obs_module_text("Wait 10 seconds, then follow somebody else"), 10.0);
		obs_property_list_add_float(p, obs_module_text("Wait 30 seconds, then follow somebody else"), 30.0);

		// the wide shot while the person is out of sight: any scene of this collection
		p = obs_properties_add_list(pp, "lost_scene", obs_module_text("While the person is out of sight, show"),
					    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(p, obs_module_text("This camera, holding its shot"), "");
		{
			obs_data_t *settings = obs_source_get_settings(s->context);
			const std::string chosen = settings ? obs_data_get_string(settings, "lost_scene") : "";
			obs_data_release(settings);
			bool found = chosen.empty();
			struct obs_frontend_source_list scenes = {};
			obs_frontend_get_scenes(&scenes);
			for (size_t i = 0; i < scenes.sources.num; i++) {
				const char *n = obs_source_get_name(scenes.sources.array[i]);
				if (!n || !*n)
					continue;
				obs_property_list_add_string(p, (std::string(obs_module_text("Scene: ")) + n).c_str(),
							     n);
				found = found || chosen == n;
			}
			obs_frontend_source_list_free(&scenes);
			if (!found) // renamed or deleted: kept, and said
				obs_property_list_add_string(
					p, (chosen + obs_module_text(" (not in this scene collection)")).c_str(),
					chosen.c_str());
		}
		set_help(p,
			 obs_module_text(
				 "A wide shot instead of an empty corner of the stage: when the person followed has "
				 "been out of the picture for the time below, OBS switches to this scene (another "
				 "camera, the whole room, a slide). The X70 keeps watching, and once it has found the "
				 "person and caught up with them, OBS comes back to the scene it was showing. Only "
				 "while this camera is on air, and never over a scene you chose yourself meanwhile. "
				 "Each switch is said on the dock's status line."));
		obs_property_set_modified_callback(p, lost_scene_modified);
		obs_property_set_visible(p, person); // (it watches the person followed: the person detector only)
		p = obs_properties_add_list(pp, "lost_scene_wait",
					    obs_module_text("...after the person is out of sight for"),
					    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_FLOAT);
		obs_property_list_add_float(p, obs_module_text("3 seconds"), 3.0);
		obs_property_list_add_float(p, obs_module_text("5 seconds"), 5.0);
		obs_property_list_add_float(p, obs_module_text("10 seconds"), 10.0);
		p = obs_properties_add_text(
			pp, "lost_scene_blind",
			obs_module_text(
				"The wide shot is off: this camera's source sends no picture while it is not "
				"shown, so the tracker could not see the person come back. In the camera "
				"source's properties, turn off \"Deactivate when not showing\", then choose the "
				"scene again."),
			OBS_TEXT_INFO);
		obs_property_text_set_info_type(p, OBS_TEXT_INFO_WARNING);
		obs_property_set_visible(p, person && s->wide && s->wide->blind);

		// who it is now: a problem answer to a press (LOCK found nobody) shows here, in red, while it lasts
		int lvl = 0;
		std::string now_line;
		if (s->follow) {
			std::lock_guard<std::mutex> lk(s->follow->m);
			now_line = s->follow->fs.warning(x70_now());
		}
		if (now_line.empty())
			now_line = x70::follow_state::now_words(f, lvl);
		else
			lvl = 3;
		p = obs_properties_add_text(pp, "follow_now", now_line.c_str(), OBS_TEXT_INFO);
		obs_property_text_set_info_type(p, lvl >= 3   ? OBS_TEXT_INFO_ERROR
						   : lvl >= 2 ? OBS_TEXT_INFO_WARNING
							      : OBS_TEXT_INFO_NORMAL);
		obs_property_set_visible(p, person);

		// the one action: Release while somebody is locked on and in the picture, LOCK otherwise (to choose, or to
		// choose again when the person locked on has left)
		const int who = f & 15;
		const bool pending = (f & 32) != 0, lost = (f & 16) != 0;
		const bool show_release = !person || (who == x70::who_locked && !lost && !pending);
		p = obs_properties_add_button(
			pp, "ftptz_lock_person",
			pending ? obs_module_text("LOCK: taking the person at the yellow cross...")
				: obs_module_text("LOCK on the person at the yellow cross"),
			ftptz_lock_person);
		set_help(p,
			 obs_module_text("Aim the camera so the person is on the yellow cross, then press. The camera "
					 "follows that person and only that person (Choosing the person becomes "
					 "Manual); if they leave the picture it waits for them. The line above says "
					 "LOCKED once it took, the green corners in the preview flash, and the dock's "
					 "LOCK button lights green. The same as the dock's LOCK, the hotkey and the "
					 "head's phone page."));
		obs_property_set_visible(p, person && !show_release);
		obs_property_set_enabled(p, !pending);
		p = obs_properties_add_button(pp, "ftptz_reset_tracking",
					      person ? obs_module_text("Release: follow nobody")
						     : obs_module_text("Reset tracking"),
					      ftptz_reset_tracking);
		set_help(p, person ? obs_module_text(
					     "Stops following the person locked on: the camera holds where it is "
					     "until LOCK is pressed again. To hold the camera for a moment but keep "
					     "the person, use Pause in the dock instead.")
				   : obs_module_text("Forgets the face being followed and looks for one again."));
		obs_property_set_visible(p, show_release);
		obs_properties_add_group(
			props, "g_who",
			person ? obs_module_text("1. Who to follow    (green = followed, grey = everyone else)")
			       : obs_module_text("1. Who to follow    (blue = faces found, green = the one followed)"),
			OBS_GROUP_NORMAL, pp);
	}

	// ---- 2. Framing
	{
		obs_properties_t *pp = obs_properties_create();
		obs_property_t *p;
		p = obs_properties_add_list(pp, "headroom", obs_module_text("Head room (space above the head)"),
					    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(p, obs_module_text("Tight (closer shots)"), "tight");
		obs_property_list_add_string(p, obs_module_text("Normal"), "normal");
		obs_property_list_add_string(p, obs_module_text("Generous (wide shots)"), "generous");
		obs_property_list_add_string(p, obs_module_text("My own number (under Advanced)"), "custom");
		obs_property_set_modified_callback(p, pair_choice_modified);
		p = obs_properties_add_list(pp, "lead", obs_module_text("Space in front of a walking person"),
					    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(p, obs_module_text("None: always centred"), "off");
		obs_property_list_add_string(p, obs_module_text("A little"), "some");
		obs_property_list_add_string(p, obs_module_text("More"), "more");
		obs_property_list_add_string(p, obs_module_text("My own number (under Advanced)"), "custom");
		obs_property_set_modified_callback(p, pair_choice_modified);
		obs_properties_add_group(props, "g_frame",
					 obs_module_text("2. Framing    (yellow cross = where the head goes)"),
					 OBS_GROUP_NORMAL, pp);
	}

	// ---- 3. Movement
	{
		obs_properties_t *pp = obs_properties_create();
		obs_property_t *p;
		p = obs_properties_add_list(pp, "sensitivity", obs_module_text("Tolerance box (yellow)"),
					    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(p, obs_module_text("Large: calm camera, ignores small movements"), "low");
		obs_property_list_add_string(p, obs_module_text("Medium"), "medium");
		obs_property_list_add_string(p, obs_module_text("Small: follows small movements too"), "high");
		obs_property_list_add_string(p, obs_module_text("My own size (the two sliders below)"), "custom");
		set_help(p, obs_module_text("While the head stays inside the big yellow box the camera holds still. "
					    "Leaving it starts a smooth move that brings the head back to the yellow "
					    "cross; the small yellow box is where the camera comes to rest again. Also "
					    "called dead zone or sensitivity on tracking cameras."));
		obs_property_set_modified_callback(p, pair_choice_modified);
		p = obs_properties_add_float_slider(pp, "zone_w_pct", obs_module_text("Box width"), 4.0, 80.0, 1.0);
		obs_property_float_set_suffix(p, " % of the picture width");
		obs_property_set_modified_callback(p, pair_number_modified);
		p = obs_properties_add_float_slider(pp, "zone_h_pct", obs_module_text("Box height"), 4.0, 80.0, 1.0);
		obs_property_float_set_suffix(p, " % of the picture height");
		obs_property_set_modified_callback(p, pair_number_modified);
		p = obs_properties_add_list(pp, "zone_strength", obs_module_text("Speed"), OBS_COMBO_TYPE_LIST,
					    OBS_COMBO_FORMAT_FLOAT);
		obs_property_list_add_float(p, obs_module_text("Gentle: slow, smooth catching up"), 0.6);
		obs_property_list_add_float(p, obs_module_text("Normal"), 1.0);
		obs_property_list_add_float(p, obs_module_text("Firm: for people who move fast"), 1.6);
		set_help(p, obs_module_text("How quickly the camera brings the person back. If a fast mover gets away, "
					    "choose Firm and a higher Sensitivity."));
		p = obs_properties_add_list(pp, "zone_anticipation", obs_module_text("When the person walks"),
					    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_FLOAT);
		obs_property_list_add_float(p, obs_module_text("Travel with them (like a camera operator)"), 1.0);
		obs_property_list_add_float(p, obs_module_text("Travel with them, a little behind"), 0.6);
		obs_property_list_add_float(p, obs_module_text("Only move once they are off-centre"), 0.0);
		p = obs_properties_add_list(pp, "scope", obs_module_text("The camera may"), OBS_COMBO_TYPE_LIST,
					    OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(p, obs_module_text("Turn and tilt"), "pt");
		obs_property_list_add_string(p, obs_module_text("Turn only (tilt stays where the joystick left it)"),
					     "pan");
		p = obs_properties_add_list(pp, "pursuit_s", obs_module_text("If the person walks out of the picture"),
					    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_FLOAT);
		obs_property_list_add_float(p, obs_module_text("Stop and wait"), 0.0);
		obs_property_list_add_float(p, obs_module_text("Keep turning that way for 2 seconds"), 2.0);
		obs_property_list_add_float(p, obs_module_text("Keep turning that way for 4 seconds"), 4.0);
		obs_properties_add_group(props, "g_move",
					 obs_module_text("3. Movement    (big yellow box = where the camera rests)"),
					 OBS_GROUP_NORMAL, pp);
	}

	// ---- 4. Search area
	{
		obs_properties_t *pp = obs_properties_create();
		obs_property_t *p;
		p = obs_properties_add_list(pp, "seats", obs_module_text("Seats in the bottom of the picture"),
					    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(p, obs_module_text("None in view"), "none");
		obs_property_list_add_string(p, obs_module_text("A few heads (ignore the bottom 15 %)"), "low");
		obs_property_list_add_string(p, obs_module_text("Front rows (ignore the bottom 28 %)"), "medium");
		obs_property_list_add_string(p, obs_module_text("Many rows (ignore the bottom 40 %)"), "high");
		obs_property_list_add_string(p, obs_module_text("Custom (numbers under Advanced)"), "custom");
		obs_property_set_modified_callback(p, pair_choice_modified);
		set_help(p, obs_module_text("People below the orange line are never followed. Set it so the orange box "
					    "covers the stage and leaves out the congregation."));
		obs_properties_add_group(
			props, "g_search",
			obs_module_text("4. Search area    (orange box = where people are looked for)"),
			OBS_GROUP_NORMAL, pp);
	}

	// ---- Advanced: the numbers behind the choices above
	{
		obs_properties_t *pp = obs_properties_create();
		obs_property_t *p;
		p = obs_properties_add_float_slider(pp, "head_top_pct",
						    obs_module_text("Head room = Custom: head this far from the top"),
						    5.0, 60.0, 1.0);
		obs_property_set_modified_callback(p, pair_number_modified);
		obs_property_float_set_suffix(p, " % of the height");
		p = obs_properties_add_float_slider(pp, "head_left_pct", obs_module_text("Head this far from the left"),
						    20.0, 80.0, 1.0);
		obs_property_float_set_suffix(p, " % of the width");
		p = obs_properties_add_float_slider(pp, "lead_pct", obs_module_text("Space in front = Custom"), 0.0,
						    15.0, 1.0);
		obs_property_set_modified_callback(p, pair_number_modified);
		obs_property_float_set_suffix(p, " % of the width");
		p = obs_properties_add_float_slider(
			pp, "search_b_pct", obs_module_text("Seats = Custom: ignore the bottom"), 0.0, 80.0, 1.0);
		obs_property_set_modified_callback(p, pair_number_modified);
		obs_property_float_set_suffix(p, " % of the height");
		p = obs_properties_add_float_slider(pp, "search_t_pct", obs_module_text("Ignore the top"), 0.0, 80.0,
						    1.0);
		obs_property_float_set_suffix(p, " % of the height");
		p = obs_properties_add_float_slider(pp, "search_l_pct", obs_module_text("Ignore the left side"), 0.0,
						    80.0, 1.0);
		obs_property_float_set_suffix(p, " % of the width");
		p = obs_properties_add_float_slider(pp, "search_r_pct", obs_module_text("Ignore the right side"), 0.0,
						    80.0, 1.0);
		obs_property_float_set_suffix(p, " % of the width");
		obs_properties_add_group(props, "g_numbers", obs_module_text("Advanced: exact numbers"),
					 OBS_GROUP_NORMAL, pp);
	}

	{
		obs_properties_t *pp = obs_properties_create();
		obs_property_t *p = obs_properties_add_list(pp, "preset_name", obs_module_text("Preset"),
							    OBS_COMBO_TYPE_EDITABLE, OBS_COMBO_FORMAT_STRING);
		obs_data_t *settings = obs_source_get_settings(s->context);
		if (settings) {
			ftf_preset_item_to_list(p, settings);
			obs_data_release(settings);
		}
		obs_properties_add_button(pp, "preset_load", obs_module_text("Load preset"), ftf_preset_load);
		obs_properties_add_button(pp, "preset_save", obs_module_text("Save preset"), ftf_preset_save);
		obs_properties_add_button(pp, "preset_delete", obs_module_text("Delete preset"), ftf_preset_delete);
		obs_properties_add_bool(pp, "preset_mask_track", obs_module_text("Save and load tracking parameters"));
		obs_properties_add_bool(pp, "preset_mask_control", obs_module_text("Save and load control parameters"));
		obs_properties_add_group(props, "preset_grp", obs_module_text("Preset"), OBS_GROUP_NORMAL, pp);
	}

	{
		obs_properties_t *pp = obs_properties_create();
		face_tracker_manager::get_properties(pp);
		obs_properties_remove_by_name(pp, "follow_mode");
		obs_properties_remove_by_name(pp, "lock_hold");
		obs_properties_remove_by_name(pp, "person_model");
		// the search area is set in percent in group 4; these pixel versions are overwritten from it
		obs_properties_remove_by_name(pp, "detector_crop_l");
		obs_properties_remove_by_name(pp, "detector_crop_r");
		obs_properties_remove_by_name(pp, "detector_crop_t");
		obs_properties_remove_by_name(pp, "detector_crop_b");
		obs_properties_add_group(props, "ftm", obs_module_text("Advanced: detector"), OBS_GROUP_NORMAL, pp);
	}

	{
		obs_properties_t *pp = obs_properties_create();
		obs_property_t *p;
		p = obs_properties_add_float_slider(pp, "track_y", obs_module_text("Head room: face higher or lower"),
						    -0.5, +0.5, 0.01);
		set_help(p,
			 obs_module_text("Where the face sits in the picture. 0 = middle. Higher numbers put the face "
					 "higher, leaving less space above the head. Typical: 0.15 to 0.35. "
					 "The yellow cross on the preview shows the spot."));
		obs_properties_add_float(pp, "track_z", obs_module_text("Zoom"), 0.1, 2.0, 0.05);
		obs_property_t *p_fps =
			obs_properties_add_int(pp, "track_fps", obs_module_text("Tracking rate limit"), 0, 60, 1);
		obs_property_int_set_suffix(p_fps, " fps");
		set_help(
			p_fps,
			obs_module_text(
				"How many frames per second are analyzed. Lower uses less CPU. 0 analyzes every frame."));
		obs_properties_add_group(props, "track", obs_module_text("Advanced: old framing settings (not used)"),
					 OBS_GROUP_NORMAL, pp);
	}

	{
		obs_properties_t *pp = obs_properties_create();
		obs_property_t *p;
		p = obs_properties_add_float_slider(pp, "Kp_x_db", obs_module_text("Pan speed"), 20.0, 80.0, 1.0);
		obs_property_float_set_suffix(p, " dB");
		set_help(p,
			 obs_module_text("How hard the camera chases left and right. Too high: it swings past the "
					 "person and comes back. Too low: it lags behind. Change 2 or 3 at a time."));
		p = obs_properties_add_float_slider(pp, "Kp_y_db", obs_module_text("Tilt speed"), 20.0, 80.0, 1.0);
		obs_property_float_set_suffix(p, " dB");
		set_help(p, obs_module_text("Same for up and down. Usually 3 lower than pan speed."));
		p = obs_properties_add_bool(
			pp, "zone_mode", obs_module_text("Zone framing (off = the original continuous control below)"));
		p = obs_properties_add_float_slider(pp, "e_deadband_x", obs_module_text("Still zone, left and right"),
						    0.0, 20.0, 0.5);
		obs_property_float_set_suffix(p, " %");
		set_help(p,
			 obs_module_text("The camera stays still while the face is inside the yellow box. Bigger = "
					 "calmer camera, but the person can sit further off-centre. Typical: 1 to 4."));
		p = obs_properties_add_float_slider(pp, "e_deadband_y", obs_module_text("Still zone, up and down"), 0.0,
						    20.0, 0.5);
		obs_property_float_set_suffix(p, " %");
		set_help(p, obs_module_text("Bigger stops the camera bobbing when the person nods. Typical: 3 to 8."));
		p = obs_properties_add_float(pp, "e_nonlinear_x",
					     obs_module_text("Soft edge of still zone, left and right"), 0.0, 50, 0.1);
		p = obs_properties_add_float(pp, "e_nonlinear_y",
					     obs_module_text("Soft edge of still zone, up and down"), 0.0, 50, 0.1);
		obs_properties_add_float(pp, "Ki_x", obs_module_text("Pan follow-through (Ki)"), 0.0, 5.0, 0.01);
		obs_properties_add_float(pp, "Ki_y", obs_module_text("Tilt follow-through (Ki)"), 0.0, 5.0, 0.01);
		obs_properties_add_float(pp, "Td_x", obs_module_text("Pan quick start (Td)"), 0.0, 5.0, 0.01);
		obs_properties_add_float(pp, "Td_y", obs_module_text("Tilt quick start (Td)"), 0.0, 5.0, 0.01);
		obs_properties_add_float(pp, "Tdlpf", obs_module_text("Smoothing"), 0.0, 10.0, 0.1);
		p = obs_properties_add_float(pp, "Kp_z_db", "Track Kp (Z)", -40.0, +60.0, 1.0);
		obs_property_float_set_suffix(p, " dB");
		obs_properties_add_float(pp, "Ki_z", "Track Ki (Z)", 0.0, 5.0, 0.01);
		obs_properties_add_float(pp, "Td_z", "Track Td (Z)", 0.0, 5.0, 0.01);
		obs_properties_add_float(pp, "Tdlpf_z", "Track LPF for Td (Z)", 0.0, 10.0, 0.1);
		obs_properties_add_float(pp, "e_deadband_z", "Dead band (Z)", 0.0, 50, 0.1);
		obs_properties_add_float(pp, "e_nonlinear_z", "Nonlinear band (Z)", 0.0, 50, 0.1);
		obs_properties_add_float(pp, "Tatt_int", "Attenuation time for lost face", 0.0, 4.0, 0.5);
		obs_properties_add_group(props, "ctrl", obs_module_text("Advanced: control loop"), OBS_GROUP_NORMAL,
					 pp);
	}

	{
		obs_properties_t *pp = obs_properties_create();
		obs_property_t *p;
		p = obs_properties_add_float(pp, "face_lost_preset_timeout", "Timeout until recalling memory", 0.1,
					     60.0, 0.1);
		obs_property_float_set_suffix(p, " s");
		obs_properties_add_int(pp, "face_lost_ptz_preset", "Recall memory (-1 for disable)", -1, 15, 1);
		obs_properties_add_group(props, "facelost", obs_module_text("Face lost behavior"), OBS_GROUP_NORMAL,
					 pp);
		p = obs_properties_add_float(pp, "face_lost_zoomout_timeout", "Timeout until zoom-out", 0.0, 60.0, 0.1);
		obs_property_float_set_suffix(p, " s");
	}

	{
		obs_properties_t *pp = obs_properties_create();
		obs_property_t *p = obs_properties_add_list(pp, "ptz-type", obs_module_text("Connection type"),
							    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(p, obs_module_text("None"), "dummy");
		obs_property_list_add_string(p, obs_module_text("through PTZ Controls"), "obsptz");
#ifdef WITH_PTZ_TCP
		obs_property_list_add_string(p, obs_module_text("VISCA over TCP"), "visca-over-tcp");
#endif // WITH_PTZ_TCP
		obs_property_set_modified_callback(p, ptz_type_modified);

		obs_properties_add_bool(pp, "invert_x",
					obs_module_text("Camera turns the wrong way left / right: reverse"));
		obs_properties_add_bool(pp, "invert_y",
					obs_module_text("Camera turns the wrong way up / down: reverse"));
		obs_properties_add_bool(pp, "invert_z", obs_module_text("Invert control (Zoom)"));
		obs_properties_add_group(
			props, "output",
			obs_module_text("5. Connection to the head    (address x70head.local, port 5678)"),
			OBS_GROUP_NORMAL, pp);
	}

	{
		obs_properties_t *pp = obs_properties_create();
		obs_property_t *pm = obs_properties_add_list(pp, "person_model", obs_module_text("Detection quality"),
							     OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		obs_property_list_add_string(pm, obs_module_text("Accurate (default)"), "tiny");
		obs_property_list_add_string(pm, obs_module_text("Fast (use if OBS reports overload)"), "nano");
		obs_property_t *po =
			obs_properties_add_bool(pp, "pose", obs_module_text("Find the head from the body pose"));
		set_help(po,
			 obs_module_text("Finds the head, shoulders, arms and legs of the person being followed. The "
					 "camera then frames the real head, so a raised arm or a lean does not move "
					 "the shot, and leaves a little room on the side the person is facing. Costs "
					 "about 10 ms per look. Turn off only if OBS reports overload."));
		obs_property_t *pf = obs_properties_add_bool(
			pp, "follow_frames", obs_module_text("Follow the presenter on every frame (faster response)"));
		set_help(pf, obs_module_text("A very small tracker (NanoTrack) follows the presenter on every frame "
					     "between the detector's looks, so the camera knows where they are now "
					     "instead of a quarter to half a second ago. The detector still checks, a "
					     "few times a second, that it is on the right person. Costs a few ms a "
					     "frame. Turn off only if OBS reports overload."));
		obs_properties_add_bool(pp, "debug_faces", "Show the coloured boxes in this window");
		const bool recording = s && s->ftm && s->ftm->rec.on();
		obs_property_t *pr = obs_properties_add_button(
			pp, "ftptz_record",
			recording ? obs_module_text("RECORDING NOW: press to stop and save")
				  : obs_module_text("Record 5 minutes for analysis (press again to stop)"),
			ftptz_record_clicked);
		set_help(pr,
			 obs_module_text("Saves what the tracker saw and did into your Videos folder, in \"X70 "
					 "tracking recordings\": a small video of the pictures it analysed, and two "
					 "tables with every number behind each move. A red frame around this preview "
					 "shows that it is recording. Send the three files to have the tracking "
					 "studied on your own footage."));
		obs_property_t *psl = obs_properties_add_bool(
			pp, "x70_session_log",
			obs_module_text("Keep a session log (every tick, for scoring a whole service)"));
		set_help(psl, obs_module_text("Thirty rows a second (about 30 MB an hour) while OBS runs with the X70 "
					      "head, in \"X70 tracking recordings\\sessions\". The newest 40 are kept. "
					      "tools/score_recording.py gives the tracking numbers for a whole service "
					      "from it."));
		obs_property_t *pda = obs_properties_add_bool(
			pp, "debug_always_show", obs_module_text("Also draw them on air (viewers WILL see them)"));
		set_help(pda,
			 obs_module_text("The boxes are drawn into this camera's picture. While it is on air that "
					 "picture is what goes out, so leave this off for services. The Face Tracker "
					 "dock shows them at any time without that."));
#ifdef ENABLE_DEBUG_DATA
		obs_properties_add_path(pp, "debug_data_tracker", "Save correlation tracker data to file",
					OBS_PATH_FILE_SAVE, DEBUG_DATA_PATH_FILTER, NULL);
		obs_properties_add_path(pp, "debug_data_error", "Save calculated error data to file",
					OBS_PATH_FILE_SAVE, DEBUG_DATA_PATH_FILTER, NULL);
		obs_properties_add_path(pp, "debug_data_control", "Save control data to file", OBS_PATH_FILE_SAVE,
					DEBUG_DATA_PATH_FILTER, NULL);
#endif
		obs_properties_add_group(props, "debug", obs_module_text("6. Performance and preview"),
					 OBS_GROUP_NORMAL, pp);
	}

	obs_property_t *p_adv =
		obs_properties_add_bool(props, "show_advanced", obs_module_text("Show advanced settings"));
	obs_property_set_modified_callback(p_adv, show_advanced_modified);

	obs_data_t *cur = obs_source_get_settings(s->context);
	if (cur) {
		show_advanced_modified(props, NULL, cur);
		obs_data_release(cur);
	}

	return props;
}

static void ftptz_get_defaults(obs_data_t *settings)
{
	obs_data_set_default_bool(settings, "preset_mask_track", true);
	obs_data_set_default_bool(settings, "preset_mask_control", true);
	face_tracker_manager::get_defaults(settings);
	obs_data_set_default_double(settings, "tracking_th_dB",
				    -40.0); // overwrite the default from face_tracker_manager
	// Defaults of this fork: the X70 pan/tilt head (x70head.local), a 1080p camera about 20 m from the stage,
	// full-body framing, OBS at 30 fps and the head's tracking speed scale at 0.2.
	obs_data_set_default_int(settings, "track_fps", 12);
	obs_data_set_default_double(settings, "scale", 1.0);
	obs_data_set_default_double(settings, "lock_hold", 10.0);
	obs_data_set_default_string(settings, "lost_scene", "");
	obs_data_set_default_double(settings, "lost_scene_wait", 5.0);
	obs_data_set_default_int(settings, "detector_crop_b", 300);
	obs_data_set_default_double(settings, "track_z", 0.25);
	obs_data_set_default_double(settings, "track_y", 0.25);

	obs_data_set_default_double(settings, "Kp_x_db", 62.0);
	obs_data_set_default_double(settings, "Kp_y_db", 59.0);
	obs_data_set_default_double(settings, "Kp_z_db", -40.0);
	obs_data_set_default_double(settings, "Ki_x", 0.2);
	obs_data_set_default_double(settings, "Ki_y", 0.2);
	obs_data_set_default_double(settings, "Ki_z", 0.0);
	obs_data_set_default_double(settings, "Td_x", 0.25);
	obs_data_set_default_double(settings, "Td_y", 0.25);
	obs_data_set_default_double(settings, "Td_z", 0.0);
	obs_data_set_default_double(settings, "Tdlpf", 2.0);
	obs_data_set_default_double(settings, "Tdlpf_z", 6.0);
	obs_data_set_default_double(settings, "Tatt_int", 2.0);
	obs_data_set_default_bool(settings, "zone_mode", true);
	obs_data_set_default_double(settings, "head_top_pct", 25.0);
	obs_data_set_default_double(settings, "head_left_pct", 50.0);
	obs_data_set_default_double(settings, "zone_w_pct", 20.0);
	obs_data_set_default_double(settings, "zone_h_pct", 14.0);
	obs_data_set_default_double(settings, "search_l_pct", 0.0);
	obs_data_set_default_double(settings, "search_r_pct", 0.0);
	obs_data_set_default_double(settings, "search_t_pct", 0.0);
	obs_data_set_default_double(settings, "search_b_pct", 28.0);
	obs_data_set_default_double(settings, "pursuit_s", 2.0);
	obs_data_set_default_double(settings, "lead_pct", 5.0);
	obs_data_set_default_string(settings, "headroom", "normal");
	// none: on the 29 Nov sermon (54 min, 314 short walks) lead room made more moves end past him in every setting
	obs_data_set_default_string(settings, "lead", "off");
	obs_data_set_default_string(settings, "sensitivity", "medium");
	obs_data_set_default_string(settings, "seats", "medium");
	obs_data_set_default_string(settings, "scope", "pt");
	obs_data_set_default_double(settings, "zone_x", 10.0);
	obs_data_set_default_double(settings, "zone_y", 10.0);
	obs_data_set_default_double(settings, "zone_anticipation", 1.0);
	obs_data_set_default_double(settings, "zone_strength", 1.0);
	obs_data_set_default_int(settings, "lock_request", 0);
	obs_data_set_default_int(settings, "release_request", 0);
	obs_data_set_default_string(settings, "x70_feel", "normal");
	obs_data_set_default_string(settings, "x70_tilt", "calm");
	obs_data_set_default_bool(settings, "x70_session_log", true);
	obs_data_set_default_int(settings, "calibrate_request", 0);
	obs_data_set_default_string(
		settings, "x70_cal_msg",
		"Not calibrated yet: it calibrates itself when the camera moves with the X70 on air (or press Calibrate now).");
	if (face_tracker_manager::person_engine_available()) {
		obs_data_set_default_int(settings, "detector_engine", (int)face_tracker_manager::engine_person);
		obs_data_set_default_double(settings, "scale", 2.0); // a whole person is big: half size is plenty
	}
	obs_data_set_default_double(settings, "e_deadband_x", 2.0);
	obs_data_set_default_double(settings, "e_nonlinear_x", 4.0);
	obs_data_set_default_double(settings, "e_deadband_y", 4.0);
	obs_data_set_default_double(settings, "e_nonlinear_y", 6.0);
	obs_data_set_default_double(settings, "e_deadband_z", 50.0);

	obs_data_set_default_double(settings, "face_lost_preset_timeout", 5.0);
	obs_data_set_default_int(settings, "face_lost_ptz_preset", -1);
	obs_data_set_default_double(settings, "face_lost_zoomout_timeout", 4.0);

	obs_data_t *presets = obs_data_create();
	obs_data_set_default_obj(settings, "presets", presets);
	obs_data_release(presets);

	obs_data_set_default_string(settings, "ptz-type", "visca-over-tcp");
	obs_data_set_default_string(settings, "ptz.visca-over-tcp.address", "x70head.local");
	obs_data_set_default_int(settings, "ptz.visca-over-tcp.port", 5678);
	obs_data_set_default_int(settings, "ptz.obsptz.max_x", PTZ_MAX_X);
	obs_data_set_default_int(settings, "ptz.obsptz.max_y", PTZ_MAX_Y);
	obs_data_set_default_int(settings, "ptz.obsptz.max_z", PTZ_MAX_Z);
}

static inline int pan_flt2raw(float x)
{
	// TODO: configurable
	// TODO: send zero with plus or minus sign, which makes small move.
	if (x < 0.0f)
		return -pan_flt2raw(-x);
	if (x < 0.50f)
		return 0;
	if (x < 1.25f)
		return 1;
	if (x < 1.85f)
		return 2;
	if (x < 2.30f)
		return 3;
	if (x < 2.50f)
		return 4;
	if (x < 2.70f)
		return 5;
	if (x < 2.90f)
		return 6;
	if (x < 3.10f)
		return 7;
	if (x < 3.30f)
		return 8;
	if (x < 3.60f)
		return 9;
	if (x < 4.15f)
		return 10;
	if (x < 5.25f)
		return 11;
	if (x < 7.50f)
		return 12;
	if (x < 12.0f)
		return 13;
	if (x < 17.0f)
		return 14;
	if (x < 22.0f)
		return 15;
	if (x < 28.5f)
		return 16;
	if (x < 35.0f)
		return 17;
	if (x < 41.5f)
		return 18;
	if (x < 51.5f)
		return 19;
	if (x < 66.5f)
		return 20;
	if (x < 81.5f)
		return 21;
	if (x < 96.5f)
		return 22;
	if (x < 112.5f)
		return 23;
	else
		return 24;
}

static inline int tilt_flt2raw(float x)
{
	// TODO: configurable
	// TODO: send zero with plus or minus sign, which makes small move.
	if (x < 0.0f)
		return -tilt_flt2raw(-x);
	if (x < 0.50f)
		return 0;
	if (x < 1.25f)
		return 1;
	if (x < 1.85f)
		return 2;
	if (x < 2.30f)
		return 3;
	if (x < 4.15f)
		return 4;
	if (x < 5.35f)
		return 5;
	if (x < 7.00f)
		return 6;
	if (x < 9.00f)
		return 7;
	if (x < 11.0f)
		return 8;
	if (x < 13.5f)
		return 9;
	if (x < 16.5f)
		return 10;
	if (x < 20.5f)
		return 11;
	if (x < 26.5f)
		return 12;
	if (x < 34.5f)
		return 13;
	if (x < 43.5f)
		return 14;
	if (x < 53.5f)
		return 15;
	if (x < 64.0f)
		return 16;
	if (x < 74.5f)
		return 17;
	else
		return 18;
}

static inline int zoom_flt2raw(float x, int u)
{
	if (std::abs(x - (float)u) < 0.75f)
		return u;
	return (int)roundf(x);
}

static bool hotkey_cb_pause(void *data, obs_hotkey_pair_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);
	auto *s = (struct face_tracker_ptz *)data;
	if (!pressed)
		return false;
	if (s->is_paused)
		return false;
	s->is_paused = true;
	s->paused_by_preset = false;
	x70_note(s, x70::by_person, "pause", "tracking paused (hotkey)");
	emit_state_changed(s);
	return true;
}

static bool hotkey_cb_pause_resume(void *data, obs_hotkey_pair_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);
	auto *s = (struct face_tracker_ptz *)data;
	if (!pressed)
		return false;
	if (!s->is_paused)
		return false;
	s->is_paused = false;
	s->paused_by_preset = false;
	x70_note(s, x70::by_person, "pause", "tracking resumed (hotkey)");
	emit_state_changed(s);
	return true;
}

static void hotkey_cb_reset(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);
	if (pressed)
		release_person((struct face_tracker_ptz *)data, "hotkey");
}

static void hotkey_cb_lock(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);
	if (pressed)
		lock_on_person_at_cross((struct face_tracker_ptz *)data, "hotkey");
}

static void register_hotkeys(struct face_tracker_ptz *s, obs_source_t *target)
{
	if (!target)
		return;

	if (s->hotkey_lock == OBS_INVALID_HOTKEY_ID) {
		s->hotkey_lock = obs_hotkey_register_source(
			target, "face-tracker.lock",
			obs_module_text("Face Tracker PTZ: lock on the person at the cross"), hotkey_cb_lock, s);
	}

	if (s->hotkey_pause == OBS_INVALID_HOTKEY_PAIR_ID) {
		s->hotkey_pause = obs_hotkey_pair_register_source(target, "face-tracker.pause",
								  obs_module_text("Pause Face Tracker PTZ"),
								  "face-tracker.pause_resume",
								  obs_module_text("Resume Face Tracker PTZ"),
								  hotkey_cb_pause, hotkey_cb_pause_resume, s, s);
	}

	if (s->hotkey_reset == OBS_INVALID_HOTKEY_ID) {
		s->hotkey_reset = obs_hotkey_register_source(
			target, "face-tracker.reset",
			obs_module_text("Face Tracker PTZ: Release (follow nobody until LOCK)"), hotkey_cb_reset, s);
	}
}

static void tick_filter(struct face_tracker_ptz *s, float second)
{
	const float srwh = sqrtf((float)s->known_width * s->known_height);

	f3 e = s->detect_err;
	f3 e_int = e;

	// One line a minute in the OBS log, for tuning after a service (see tools/x70_report.py).
	if (s->zone_mode && s->known_width > 0) {
		auto &st = s->stats;
		const float w = (float)s->known_width;
		st.t += second;
		const int hs0 = s->ftm->dev ? s->ftm->dev->head_state(0) : -1;
		const bool held_now = hs0 == 1 || hs0 == 2 || hs0 == 4 || hs0 == 5 || s->notlive_left > 0.0f;
		if (held_now)
			st.t_held += second;
		if (s->ftm->presenter.following())
			st.t_follow += second;
		if (s->face_found && held_now) {
			st.t_seen += second; // seen, but the head was not ours to move: not counted as framing
			st.t_seen_held += second;
			st.gone = 0.0f;
		} else if (s->face_found) {
			st.t_seen += second;
			const float off = std::abs(e.v[0]) / w;
			st.off_sum += off * second;
			st.off_max = std::max(st.off_max, off);
			st.v_max = std::max(st.v_max, std::abs(s->zone_v[0]) / w);
			st.gone = 0.0f;
			if (s->ftm->pose_known)
				st.t_pose += second;
		} else {
			if (s->face_found_last) {
				st.lost++;
				if (std::abs(s->zone_last_x[0]) > 0.3f * w)
					st.lost_edge++;
				if (std::abs(s->zone_v[0]) > 0.06f * w)
					st.lost_fast++;
			}
			st.gone += second;
			st.gone_max = std::max(st.gone_max, st.gone);
		}
		if (s->zone_moving[0] || s->zone_moving[1])
			st.t_moving += second;
		st.cmd_max = std::max(st.cmd_max, std::abs(s->zone_cmd[0]) / w);
		if (s->zone_pursuit_left > 0.0f && s->zone_pursuit_left >= s->pursuit_s - second * 1.5f)
			st.chased++;
#ifdef WITH_NCNN
		st.people_max = std::max(st.people_max, s->ftm->presenter.people());
#endif
		if (st.t >= 60.0f) {
			if (st.t_seen > 0.0f || st.lost > 0)
				blog(LOG_INFO,
				     "X70-STATS secs=%.0f seen=%.0f%% lost=%d lost_edge=%d lost_fast=%d gone_max=%.1f "
				     "chased=%d off_avg=%.1f%% off_max=%.0f%% v_max=%.0f%%/s moving=%.0f%% cmd_max=%.0f%% "
				     "people_max=%d pose=%.0f%% gain_pan=%.2f gain_tilt=%.2f cam_measured=%d look_age_ms=%.0f zone=%.0f%% "
				     "strength=%.1f antic=%.1f pursuit=%.0f lead=%.0f%% held=%.0f%% notlive=%d follow=%.0f%% "
				     "fol_n=%d fol_ms=%.1f fol_starts=%d fol_rejects=%d det_age_ms=%.0f",
				     st.t, 100.0f * st.t_seen / st.t, st.lost, st.lost_edge, st.lost_fast, st.gone_max,
				     st.chased,
				     st.t_seen - st.t_seen_held > 0 ? 100.0f * st.off_sum / (st.t_seen - st.t_seen_held)
								    : 0.0f,
				     100.0f * st.off_max, 100.0f * st.v_max, 100.0f * st.t_moving / st.t,
				     100.0f * st.cmd_max, st.people_max,
				     st.t_seen > 0 ? 100.0f * st.t_pose / st.t_seen : 0.0f, s->zone_gain[0],
				     s->zone_gain[1], (int)s->ftm->camera_speed_known, 1000.0f * s->ftm->look_latency,
				     200.0f * s->zone_x, s->zone_strength, s->zone_anticipation, s->pursuit_s,
				     100.0f * s->lead_frac, 100.0f * st.t_held / st.t, st.notlive,
				     100.0f * st.t_follow / st.t, s->ftm->follow_results,
				     s->ftm->follow_results ? (float)s->ftm->follow_ms_sum / s->ftm->follow_results
							    : 0.0f,
				     s->ftm->presenter.follow_starts() - st.follow_starts0, s->ftm->follow_rejects,
				     1000.0f * s->ftm->det_latency);
			s->ftm->follow_results = s->ftm->follow_ms_sum = s->ftm->follow_rejects = 0;
			const float gone = st.gone;
			st = face_tracker_ptz::stats_s();
			st.gone = gone;
			st.follow_starts0 = s->ftm->presenter.follow_starts();
		}
	}
	for (int i = 0; i < 3; i++) {
		float x = e.v[i];
		if (s->zone_mode && i < 2) {
			// Zone framing, the way a camera operator works:
			//  - small movements near the middle are ignored (rest zone);
			//  - when the person walks, the camera starts moving WITH them, at their speed, without waiting
			//    for them to reach the edge of the zone;
			//  - when they stop, the camera eases them back to the middle and rests.
			const float size = i == 0 ? (float)s->known_width : (float)s->known_height;
			// What the X70 head says it does with our commands (-1: not known, another camera or an older
			// head). Blocked on the joystick box, joystick in hand, motors off or going to a preset: the
			// camera is not ours to move, so nothing is learned and the follower starts afresh afterwards.
			const int hs = s->ftm->dev ? s->ftm->dev->head_state(i) : -1;
			if (i == 0 && s->notlive_left > 0.0f)
				s->notlive_left = std::max(0.0f, s->notlive_left - second);
			const bool held = hs == 1 || hs == 2 || hs == 4 || hs == 5 || s->notlive_left > 0.0f;
			float outer = (i == 0 ? s->zone_x : s->zone_y) * size;
			// Up and down, the box may not be so tall that the head could rest against the top of the picture:
			// it reaches no higher than the room there is above the head's proper place.
			if (i == 1) {
				float half_head = 0.08f * size;
				if (s->face_found && !s->ftm->tracker_rects.empty())
					half_head = 0.5f * (float)(s->ftm->tracker_rects[0].rect.y1 -
								   s->ftm->tracker_rects[0].rect.y0);
				const float room = (0.5f - s->track_y) * size - half_head - 0.03f * size;
				outer = std::min(outer, std::max(0.03f * size, room));
			}
			const float K = 1.0f; // 1/s: how a calibrated head answers with the speed settings as designed
			// The person's own speed is what the detector sees plus what the camera's movement takes away.
			// The camera's movement is measured from the background sliding across the picture. If that
			// cannot be measured (a plain wall), it is estimated from what was asked of the head.
			const float v_seen = i == 0 ? s->ftm->presenter_vx : s->ftm->presenter_vy;
			const bool measured = s->ftm->camera_speed_known;
			s->zone_rate[i] += (K * s->zone_gain[i] * s->zone_cmd[i] - s->zone_rate[i]) *
					   std::min(1.0f, second / 0.2f);
			const float v_camera = measured ? (i == 0 ? s->ftm->camera_vx : s->ftm->camera_vy)
							: s->zone_rate[i];
			// The person's own speed is their speed in the picture plus the camera's. While the follower gives the
			// picture speed on every frame, the background measurement (from the looks, a quarter of a second
			// apart and that old) would not match it in time; the camera's speed is then taken from what was
			// asked of the head, which is current.
			const bool fresh = s->ftm->presenter.following();
			s->zone_v[i] += (v_seen + (fresh ? s->zone_rate[i] : v_camera) - s->zone_v[i]) *
					std::min(1.0f, second / (fresh ? 0.12f : 0.25f));
			if (s->ftm->detector_engine != face_tracker_manager::engine_person)
				s->zone_v[i] = 0.0f; // the face detectors give no speed: plain zone framing

			// Learn how strongly the head really answers. The speed settings assume a calibrated head; if
			// it turns out faster or slower, the commands are scaled so the camera still behaves the same.
			s->zone_cmd_lag[i] += (s->zone_cmd[i] - s->zone_cmd_lag[i]) * std::min(1.0f, second / 0.45f);
			// Only for turning. Up and down the moves are short and small, the measurement was rough (0.5 to
			// 0.7 in the logs, which doubled every tilt command), so tilt keeps the designed strength.
			if (i == 1)
				s->zone_gain[1] = 1.0f;
			// Does the picture follow the head at all? With the program feed of a switcher, the picture is
			// another camera's whenever the X70 is not on air: the head turns and nothing slides. Only judged
			// when the head confirms it obeys and the background can be measured. Then tracking holds - 10 s,
			// doubling up to a minute while it repeats - instead of steering the X70 by someone else's
			// picture, and nothing is learned from it.
			if (i == 0 && hs == 0 && !held && measured && std::abs(s->zone_cmd_lag[0]) > 0.05f * size) {
				const float r = v_camera / (K * s->zone_gain[0] * s->zone_cmd_lag[0]);
				if (r < 0.25f)
					s->notlive_t += second;
				else {
					s->notlive_t = 0.0f;
					s->notlive_next = 0.0f; // it followed: the next hold starts short again
				}
				if (s->notlive_t > 1.5f && s->is_active) { // the X70's own (hidden) feed never holds
					s->notlive_t = 0.0f;
					s->notlive_left = s->notlive_next > 0.0f ? s->notlive_next : 10.0f;
					s->notlive_next = std::min(60.0f, 2.0f * s->notlive_left);
					s->stats.notlive++;
					blog(LOG_INFO,
					     "the picture does not follow the head (is the X70 on air in this picture?): "
					     "tracking holds for %.0f s",
					     s->notlive_left);
				}
			} else if (i == 0 && std::abs(s->zone_cmd_lag[0]) < 0.02f * size) {
				s->notlive_t = std::max(0.0f, s->notlive_t - second);
			}
			if (i == 0 && !held && hs <= 0 && measured && std::abs(s->zone_cmd_lag[i]) > 0.03f * size &&
			    std::abs(v_camera) > 0.02f * size) {
				float g = v_camera / (K * s->zone_cmd_lag[i]);
				// far below what any head does: the picture is not following (see above), not a weak head
				if (g < 0.35f)
					g = s->zone_gain[i];
				// learned within bounds and slowly: on a PC with slow looks the comparison is rough, and an
				// estimate that ran away (0.2 was seen) multiplied every command by five
				g = std::max(0.5f, std::min(2.0f, g));
				s->zone_gain[i] += (g - s->zone_gain[i]) * std::min(1.0f, second / 3.0f);
			}

			const float v_walk = 0.06f * size, v_still = 0.02f * size;

			// Lead room: a walking person is framed a little behind the middle, so there is space in front
			// of them, the way an operator frames a walk. It eases in as they walk and out when they stop.
			if (i == 0) {
				float want = 0.0f;
				if (s->face_found) {
					want = s->lead_frac * size *
					       std::max(-1.0f, std::min(1.0f, s->zone_v[0] / (0.15f * size)));
					// Looking room: standing but turned to one side, a little space is left on the
					// side the person faces (known from the body pose).
					const float f = s->ftm->presenter_facing;
					if (std::abs(s->zone_v[0]) < v_still && std::abs(f) > 0.4f)
						want = 0.6f * s->lead_frac * size * (f > 0 ? 1.0f : -1.0f) *
						       (std::abs(f) - 0.4f) / 0.6f;
				}
				s->zone_lead += (want - s->zone_lead) * std::min(1.0f, second / 0.8f);
				x += s->zone_lead;
			}
			// ---- The operator model. Measured against the earlier law in a closed-loop simulation
			// (tools/framing_sim.py): the camera no longer answers swaying at all, and its speed changes
			// two to five times more gently, for a little more trailing behind a fast walker.
			//
			// 1. The error is smoothed twice over, so the flicker of the detector never reaches the motors.
			// 2. Outside the tolerance box the camera waits before it follows, less the further out the
			//    person is: a lean comes back by itself. Steady walking (a held pace, not a sway) starts it
			//    at once, and so does being far out.
			// 3. The speed asked of the head eases in and out by itself (a critically damped follower), so
			//    starts, stops and reversals are curves, never steps.
			// Up and down is the calm axis: a speaker's height in the picture changes little, and a camera that
			// nods is far more disturbing than one that turns. Tilt eases at 60 % of the turning rate.
			const float w_cmd = (s->zone_strength < 0.8f   ? 7.0f
					     : s->zone_strength > 1.3f ? 14.0f
								       : 10.0f) *
					    (i == 1 ? 0.6f : 1.0f);
			// how long to wait outside the box before following: a calm camera rides out a lean, a firm one
			// goes almost at once
			const float dwell = s->zone_strength < 0.8f ? 1.0f : s->zone_strength > 1.3f ? 0.3f : 0.6f;
			const float t_walk = 0.5f;
			// The tolerance box is for comfort; it never excuses a cut-off head. If the head is at the edge
			// of the picture, the camera moves now.
			bool must = false;
			if (s->face_found && !s->ftm->tracker_rects.empty()) {
				const auto &hr = s->ftm->tracker_rects[0].rect;
				if (i == 1)
					must = (float)hr.y0 < 0.04f * size || (float)hr.y1 > 0.97f * size;
				else
					must = (float)hr.x0 < 0.03f * size || (float)hr.x1 > 0.97f * size;
			}
			const float v_pace = 0.10f * size; // a walk; the peak of a sway stays under this
			const int n_sub = std::max(1, std::min(8, (int)ceilf(second / 0.012f)));
			const float h = second / (float)n_sub;
			if (!s->face_found) {
				// Just lost. If the person was walking out of the side of the picture, keep turning that
				// way for a moment: they are most likely just beyond the edge.
				if (i == 0 && s->face_found_last && s->zone_moving[0] && s->pursuit_s > 0.0f &&
				    std::abs(s->zone_last_x[0]) > 0.25f * size && std::abs(s->zone_v[0]) > v_walk &&
				    s->zone_last_x[0] * s->zone_v[0] > 0.0f &&
				    s->zone_last_x[0] * s->zone_cmd[0] > 0.0f) {
					s->zone_pursuit_left = s->pursuit_s;
					s->zone_pursuit_cmd = s->zone_u[0];
					blog(LOG_INFO,
					     "presenter walked out of the picture: turning after them for %.1f s",
					     s->pursuit_s);
				}
				s->zone_moving[i] = false;
				s->zone_v[i] = 0.0f;
				s->zone_xf[i] = s->zone_xd[i] = 0.0f;
				s->zone_out[i] = s->zone_walk[i] = 0.0f;
			} else {
				if (!s->face_found_last) { // seen again: start from where they are, not from an old error
					s->zone_xf[i] = x;
					s->zone_xd[i] = 0.0f;
				}
				const float wf = 2.0f / 0.06f;
				for (int k = 0; k < n_sub; k++) {
					const float a = wf * wf * (x - s->zone_xf[i]) - 2.0f * wf * s->zone_xd[i];
					s->zone_xd[i] += a * h;
					s->zone_xf[i] += s->zone_xd[i] * h;
				}
				s->zone_last_x[i] = s->zone_xf[i];
				if (i == 0)
					s->zone_pursuit_left = 0.0f;
			}
			if (held) {
				// not ours to move: send nothing, and forget the follower's motion so that it starts from
				// rest when the head is ours again (no jump, no wound-up error)
				s->zone_u[i] = s->zone_ud[i] = 0.0f;
				s->zone_moving[i] = false;
				s->zone_out[i] = s->zone_walk[i] = 0.0f;
				s->zone_cmd[i] = s->zone_cmd_lag[i] = s->zone_rate[i] = 0.0f;
				if (i == 0) {
					s->zone_pursuit_left = 0.0f;
					s->zone_lead = 0.0f;
				}
				s->filter_int.v[i] = 0.0f;
				e_int.v[i] = 0.0f;
				e.v[i] = 0.0f;
				continue;
			}
			const float xf = s->zone_xf[i], ax = std::abs(xf);
			if (s->face_found) {
				if (ax > outer)
					s->zone_out[i] += second * (1.0f + 3.0f * (ax - outer) / std::max(1.0f, outer));
				else
					s->zone_out[i] = std::max(0.0f, s->zone_out[i] - 2.0f * second);
				if (std::abs(s->zone_v[i]) > v_pace)
					s->zone_walk[i] += second;
				else
					s->zone_walk[i] = std::max(0.0f, s->zone_walk[i] - second);
				if (!s->zone_moving[i] &&
				    (must || s->zone_out[i] > dwell || ax > 0.3f * size || s->zone_walk[i] > t_walk)) {
					s->zone_moving[i] = true;
				} else if (s->zone_moving[i] && !must && ax < 0.25f * outer &&
					   std::abs(s->zone_v[i]) < 0.03f * size &&
					   std::abs(s->zone_u[i]) < 0.03f * size) {
					s->zone_moving[i] = false;
					s->zone_out[i] = 0.0f;
				}
			}

			// what the picture should do, in pixels a second
			float tgt = 0.0f;
			if (!s->face_found && i == 0 && s->zone_pursuit_left > 0.0f) {
				s->zone_pursuit_left -= second;
				tgt = s->zone_pursuit_cmd;
			} else if (s->zone_moving[i]) {
				// position: bring the person to the middle. speed: travel with them. Without a measured
				// camera speed the second part is only an estimate, so it is used at half strength.
				const float ff = s->zone_anticipation * (measured ? 1.0f : 0.5f);
				// How firmly to pull the person back: the chosen strength, and firmer still when they are
				// far from the middle and about to leave the picture.
				float pull = s->zone_strength;
				if (ax > 0.3f * size)
					pull *= 1.6f;
				// The camera may not act faster than it can see. With looks that are old (a busy PC: a
				// quarter of a second per look was measured) a firm pull overshoots and the camera swings
				// back and forth across the stage. So the pull is capped by the age of the knowledge, and
				// travelling with the person is faded out as that age grows. With fast looks the cap is
				// about 0.8, a little under Normal; with a quarter-second look it is about 0.5.
				float ff_keep = 1.0f;
				{
					const float lat = s->ftm->look_latency > 0.0f ? s->ftm->look_latency : 0.15f;
					pull = std::min(pull, 0.35f / (lat + 0.30f));
					ff_keep = std::max(0.0f, std::min(1.0f, (0.45f - lat) / 0.25f));
				}
				// their speed, less the flicker a standing person shows
				const float v = s->zone_v[i];
				const float vv = std::abs(v) > 0.02f * size ? v - (v > 0 ? 0.02f : -0.02f) * size
									    : 0.0f;
				tgt = pull * xf + ff * ff_keep * vv;
				if (i == 1) {
					// tilt: half the pull, no travelling with the person; and with Whole person it acts
					// only on the head found by the body pose - the top of the body box jumps when an arm
					// goes up or the box is cut by the picture edge, and the camera used to follow that
					tgt = 0.5f * pull * xf;
					if (s->ftm->detector_engine == face_tracker_manager::engine_person &&
					    s->ftm->pose_on && !s->ftm->pose_known && !s->ftm->head_off_top)
						tgt = 0.0f;
				}
				const float cmd_max = 0.6f * size;
				tgt = std::max(-cmd_max, std::min(cmd_max, tgt));
			}
			if (i == 1 && s->pan_only)
				tgt = 0.0f; // tilt stays where the operator left it
			for (int k = 0; k < n_sub; k++) {
				const float a = w_cmd * w_cmd * (tgt - s->zone_u[i]) - 2.0f * w_cmd * s->zone_ud[i];
				s->zone_ud[i] += a * h;
				s->zone_u[i] += s->zone_ud[i] * h;
			}
			if (tgt == 0.0f && std::abs(s->zone_u[i]) < 0.002f * size)
				s->zone_u[i] = s->zone_ud[i] = 0.0f; // at rest means at rest
			float cmd = s->zone_u[i] / (K * s->zone_gain[i]);
			if (i == 1 && s->pan_only)
				cmd = 0.0f; // tilt stays where the operator left it
			s->zone_cmd[i] = cmd;
			s->filter_int.v[i] = 0.0f;
			e_int.v[i] = 0.0f;
			e.v[i] = 0.0f;
			continue;
		}
		float d = srwh * s->e_deadband.v[i];
		float n = srwh * s->e_nonlinear.v[i];
		if (std::abs(x) <= d)
			x = 0.0f;
		else if (std::abs(x) < (d + n)) {
			if (x > 0)
				x = +sqf(x - d) / (2.0f * n);
			else
				x = -sqf(x - d) / (2.0f * n);
		} else if (x > 0)
			x -= d + n * 0.5f;
		else
			x += d + n * 0.5f;
		if (second * s->ki.v[i] > 1.0e-10) {
			if (s->filter_int.v[i] < 0.0f && e.v[i] > 0.0f)
				e_int.v[i] = std::min(e.v[i], -s->filter_int.v[i] / (second * s->ki.v[i]));
			else if (s->filter_int.v[i] > 0.0f && e.v[i] < 0.0f)
				e_int.v[i] = std::max(e.v[i], -s->filter_int.v[i] / (second * s->ki.v[i]));
			else
				e_int.v[i] = x;
		}
		e.v[i] = x;
	}

	f3 filter_lpf_prev = s->filter_lpf;
	for (int i = 0; i < 3; i++)
		s->filter_int.v[i] += e_int.v[i] * s->ki.v[i] * second;
	if (!s->face_found) {
		float x = second * s->f_att_int;
		if (x < 1.0f)
			s->filter_int += s->filter_int * -x;
		else
			s->filter_int = f3(0.0f, 0.0f, 0.0f);
	}
	for (int i = 0; i < 3; i++)
		s->filter_lpf.v[i] = (s->filter_lpf.v[i] * s->tlpf.v[i] + e.v[i] * second) / (s->tlpf.v[i] + second);
	f3 uf(0.0f, 0.0f, 0.0f);
	if (s->face_found && s->face_found_last) {
		for (int i = 0; i < 3; i++)
			uf.v[i] = (e.v[i] + s->filter_int.v[i]) * second +
				  (s->filter_lpf.v[i] - filter_lpf_prev.v[i]) * s->klpf.v[i];
	}
	if (s->zone_mode) {
		for (int i = 0; i < 2; i++)
			uf.v[i] = s->zone_cmd[i] * second; // zero when nobody is followed, except while pursuing
		const uint64_t now_ns = os_gettime_ns();
		if (now_ns - s->zone_gain_log_ns > 60000000000ULL &&
		    (std::abs(s->zone_gain[0] - 1.0f) > 0.25f || std::abs(s->zone_gain[1] - 1.0f) > 0.25f)) {
			s->zone_gain_log_ns = now_ns;
			blog(LOG_INFO,
			     "camera response measured: pan %.2f, tilt %.2f of what the speed settings assume "
			     "(1.00 = calibrated; commands are adjusted to match)",
			     s->zone_gain[0], s->zone_gain[1]);
		}
	}
	s->face_found_last = s->face_found;
	const float kp_zoom = std::max(s->ptz_query[2], 1.0f);
	const float kp[3] = {s->kp_x / srwh / kp_zoom, s->kp_y / srwh / kp_zoom, s->kp_z / srwh};
	for (int i = 0; i < 3; i++) {
		float x = uf.v[i] * kp[i];
		// An X70 head has its directions set on its own page, once, for joystick, presets and tracking alike.
		// The "invert" boxes here are for other cameras and are not applied on top of that.
		if (i < 2 && s->ftm->dev && s->ftm->dev->directions_fixed())
			x = uf.v[i] * std::abs(kp[i]);
		s->u_linear[i] = x;
		int n = s->u[i];
		switch (i) {
		case 0:
			n = pan_flt2raw(x);
			break;
		case 1:
			n = tilt_flt2raw(x);
			break;
		default:
			n = zoom_flt2raw(x, n);
			break;
		}
		s->u[i] = n;
	}

	if (s->debug_data_control) {
		fprintf(s->debug_data_control, "%f\t%f\t%f\t%f\t%d\t%d\t%d\n", os_gettime_ns() * 1e-9, uf.v[0], uf.v[1],
			uf.v[2], s->u[0], s->u[1], s->u[2]);
	}

	if (s->face_found) {
		s->face_found_last_ns = obs_get_video_frame_time();
		s->face_lost_preset_sent = 0;
	}
}

static void ftf_activate(void *data)
{
	auto *s = (struct face_tracker_ptz *)data;
	s->is_active = true;
}

static void ftf_deactivate(void *data)
{
	auto *s = (struct face_tracker_ptz *)data;
	s->is_active = false;
}

template<typename T> static inline bool diff3(T a, T b, T c)
{
	return a != b || b != c || c != a;
}

static bool send_ptz_cmd_recall_if_timeout(struct face_tracker_ptz *s)
{
	if (!s->ftm->dev || !s->ftm->can_send_ptz_cmd())
		return false;

	if (!s->face_found_last_ns)
		return false;

	if (s->face_lost_ptz_preset < 0)
		return false;

	if (s->face_lost_preset_sent >= 2)
		return false;

	if (s->face_found_last_ns + s->face_lost_preset_timeout_ms * 1000000ULL > obs_get_video_frame_time())
		return false;

	s->face_lost_preset_sent++;
	s->ftm->dev->recall_preset(s->face_lost_ptz_preset); // [0, 15] for VISCA

	return true;
}

// ---- Flight recorder -------------------------------------------------------------------------------------------
// One line per video frame with everything the tracker knew and did (see flight_recorder::tick_columns()).
static void record_tick(struct face_tracker_ptz *s, float second)
{
	flight_recorder &rec = s->ftm->rec;
	const double now = (double)os_gettime_ns() * 1e-9;
	const bool send = x70uplink::host_service();
	if (send != s->ui->sending) { // a service whose logs are being sent began or ended: its pictures with it
		s->ui->sending = send;
		s->ftm->live.go(send, send ? x70_recordings_dir() : std::string());
	}
	if (rec.on()) {
		rec.poll(now);
		if (!rec.on())
			x70_record_saved(s, rec.path());
	}
	if (!rec.on())
		return;
	const float w = (float)s->known_width, h = (float)s->known_height;
	float bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
	int state = -1, people = 0;
#ifdef WITH_NCNN
	if (s->ftm->detector_engine == face_tracker_manager::engine_person) {
		s->ftm->presenter.predict(now, bx0, by0, bx1, by1);
		state = (int)s->ftm->presenter.state();
		people = s->ftm->presenter.people();
	}
#endif
	rect_s hr = {0, 0, 0, 0, 0.0f};
	if (!s->ftm->tracker_rects.empty())
		hr = s->ftm->tracker_rects[0].rect;
	const bool fine = s->ftm->dev && s->ftm->dev->directions_fixed();
	char l[1400];
	snprintf(l, sizeof(l),
		 "%.4f,%.4f,%d,%d,%d,%.3f,%.3f,%d,%d,%d,%d,"   // t .. manual
		 "%.1f,%.1f,%.1f,%.1f,%d,%d,%d,%d,%d,%d,%.2f," // box, head, pose_known, head_off_top, facing
		 "%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%d,%d,%.2f,%.2f,%.2f," // cross .. walk_x
		 "%.1f,%.1f,%.1f,%.1f,%d,%.1f,%.1f,%.1f,%.1f,%.3f,%.3f,"         // speeds, want, cmd, gain
		 "%.3f,%.3f,%d,%.2f,%d,%d,%.1f,%d,%.3f",
		 now, second, s->known_width, s->known_height, s->ftm->look_count, (float)(now - s->ftm->look_last_s),
		 s->ftm->look_latency, (int)s->face_found, state, people, (int)s->ftm->follow_manual, bx0, by0, bx1,
		 by1, hr.x0, hr.y0, hr.x1, hr.y1, (int)s->ftm->pose_known, (int)s->ftm->head_off_top,
		 s->ftm->presenter_facing, w * (0.5f + (float)s->track_x), h * (0.5f - (float)s->track_y),
		 s->detect_err.v[0], s->detect_err.v[1], s->zone_xf[0], s->zone_xf[1], s->zone_x * w, s->zone_y * h,
		 (int)s->zone_moving[0], (int)s->zone_moving[1], s->zone_out[0], s->zone_out[1], s->zone_walk[0],
		 s->zone_v[0], s->zone_v[1], s->ftm->camera_vx, s->ftm->camera_vy, (int)s->ftm->camera_speed_known,
		 s->zone_u[0], s->zone_u[1], s->zone_cmd[0], s->zone_cmd[1], s->zone_gain[0], s->zone_gain[1],
		 s->u_linear[0], s->u_linear[1], (int)fine, s->zone_pursuit_left,
		 s->ftm->dev ? s->ftm->dev->head_state(0) : -1, s->ftm->dev ? s->ftm->dev->head_state(1) : -1,
		 s->notlive_left, (int)s->ftm->presenter.following(),
		 s->ftm->follow_last_t > 0.0 ? (float)(now - s->ftm->follow_last_t) : -1.0f);
	if (s->v2) {
		const auto &o = s->v2->out;
		const size_t n = strlen(l);
		snprintf(l + n, sizeof(l) - n,
			 ",%d,%d,%d,%.4f,%.4f,%.3f,%.3f,%.4f,%.3f,%.4f,%.3f,%.3f,%d,%d,%.3f,%.3f,%.1f,%.3f,%.3f",
			 (int)o.active, (int)o.found, (int)o.calibrating, o.cam_pan, o.cam_tilt, o.cam_vpan,
			 o.cam_vtilt, o.subj_pan, o.subj_vpan, o.subj_head, o.law.vpan, o.law.vtilt, (int)o.law.pmode,
			 (int)o.law.tmode, o.law.err_pan, o.law.err_tilt, s->v2->geom.f_px, s->v2->geom.video_delay,
			 o.body_deg);
	}
	rec.tick_line(l);
}

// Button: start a five-minute recording, or stop the one that is running.
static bool ftptz_record_clicked(obs_properties_t *, obs_property_t *, void *data)
{
	x70_record_toggle((struct face_tracker_ptz *)data);
	return true; // the window is drawn again: the button says whether it is recording
}

static void x70_record_saved(struct face_tracker_ptz *s, const std::string &base)
{
	blog(LOG_INFO, "flight recorder: saved. Files: %s.avi / .csv / .det.csv", base.c_str());
	if (!s->ui)
		return;
	// "x70-rec-20261206-101500 (.avi, .csv) in Videos\X70 tracking recordings": the name and its last two folders
	std::string p = base;
	for (auto &ch : p)
		if (ch == '\\')
			ch = '/';
	const size_t f = p.find_last_of('/');
	const std::string name = f == std::string::npos ? p : p.substr(f + 1);
	std::string where = f == std::string::npos ? std::string() : p.substr(0, f);
	const size_t g = where.find_last_of('/');
	const size_t g2 = g == std::string::npos || g == 0 ? std::string::npos : where.find_last_of('/', g - 1);
	if (g2 != std::string::npos)
		where = where.substr(g2 + 1);
#ifdef _WIN32
	for (auto &ch : where)
		if (ch == '/')
			ch = '\\';
#endif
	s->ui->say("Recording saved: " + name + " (.avi, .csv) in " + where, 1, x70_now(), 30.0, false, true);
}

static void x70_record_toggle(struct face_tracker_ptz *s, const char *why)
{
	flight_recorder &rec = s->ftm->rec;
	if (why && rec.on())
		return;
	if (rec.on()) {
		rec.stop();
		x70_note(s, x70::by_person, "record", "Record stopped");
		x70_record_saved(s, rec.path());
		return;
	}
	if (why)
		x70_note(s, x70::by_plugin, "record", std::string("Recording 5 minutes by itself: ") + why);
	else
		x70_note(s, x70::by_person, "record", "Record pressed: recording 5 minutes for analysis");
	obs_data_t *settings = obs_source_get_settings(s->context);
	std::string header = std::string("plugin ") + PLUGIN_VERSION + " settings " + obs_data_get_json(settings);
	obs_data_release(settings);
	for (auto &c : header)
		if (c == '\n' || c == '\r')
			c = ' ';
#ifdef _WIN32
	const char *home = getenv("USERPROFILE");
	const std::string h = home ? home : "C:";
	const std::string places[] = {h + "\\Videos", h + "\\Documents", h};
#else
	const char *home = getenv("HOME");
	const std::string places[] = {std::string(home ? home : "/tmp")};
#endif
	const double now = (double)os_gettime_ns() * 1e-9;
	// Videos first; failing that (folder moved to a cloud drive, say) Documents, then the user's own folder.
	for (const auto &place : places) {
		if (rec.start(place + "/X70 tracking recordings", header, now, 300.0)) {
			blog(LOG_INFO, "flight recorder: recording 5 minutes to %s (.avi, .csv, .det.csv)",
			     rec.path().c_str());
			if (s->ui)
				s->ui->clear();
			return;
		}
	}
	blog(LOG_ERROR,
	     "flight recorder: could not create the recording files in Videos, Documents or the user folder");
	if (s->ui)
		s->ui->say("Could not start the recording: no folder to write to in Videos, Documents or your user "
			   "folder.",
			   3, x70_now(), 15.0, false, true);
}

static inline void send_ptz_cmd_immediate(struct face_tracker_ptz *s)
{
	if (s->is_paused)
		s->face_found_last_ns = 0;

	if (send_ptz_cmd_recall_if_timeout(s))
		return;

	if (s->face_lost_zoomout_timeout_ms > 0 && s->face_found_last_ns &&
	    s->face_found_last_ns + s->face_lost_zoomout_timeout_ms * 1000000ULL < obs_get_video_frame_time()) {
		s->u[2] = 1;
		s->u_linear[2] = 1.0f;
	}

	if (!s->ftm->dev)
		return;

	s->ftm->dev->set_pantiltzoom_speed(s->u_linear[0], s->u_linear[1], s->u_linear[2]);

	for (int i = 0; i < 2 && s->ftm->can_send_ptz_cmd(); i++) {
		if (s->ftm->ptz_last_cmd != ptz_cmd_state_pantilt) {
			s->ftm->dev->set_pantilt_speed(s->u[0], s->u[1]);
			s->ftm->ptz_last_cmd = ptz_cmd_state_pantilt;
		} else {
			s->ftm->dev->set_zoom_speed(s->u[2]);
			s->ftm->ptz_last_cmd = ptz_cmd_state_zoom;
		}
	}
}

static inline void calculate_error(struct face_tracker_ptz *s);

// A new calibration: into the filter's settings (kept with the scene collection) and the text shown under the button.
static void x70v2_store_calibration(struct face_tracker_ptz *s)
{
	obs_data_t *settings = obs_source_get_settings(s->context);
	const x70v2_settings &v = s->v2->set;
	obs_data_set_double(settings, "x70_cal_f_per_w", v.f_per_width);
	obs_data_set_double(settings, "x70_cal_delay", v.delay);
	obs_data_set_double(settings, "x70_cal_back_pan", v.back_pan);
	obs_data_set_double(settings, "x70_cal_back_tilt", v.back_tilt);
	obs_data_set_string(settings, "x70_cal_source", v.cal_source.c_str());
	obs_data_set_string(settings, "x70_cal_msg", s->v2->calibration_text().c_str());
	x70_settings_note(s, settings, false); // (the tracking said it; not a person's change)
	obs_data_release(settings);
}

// The background measurement leaves out the presenter (and anyone near) and the seats at the bottom.
static void x70v2_set_ignore(struct face_tracker_ptz *s)
{
	if (!s->fw || s->known_width == 0)
		return;
	std::vector<x70::gm_rect> ig;
	float x0, y0, x1, y1;
	if (s->ftm->presenter.predict((double)os_gettime_ns() * 1e-9, x0, y0, x1, y1)) {
		const float mx = 0.25f * (x1 - x0), my = 0.05f * (y1 - y0);
		ig.push_back({(int)(x0 - mx), (int)(y0 - my), (int)(x1 + mx), (int)(y1 + my)});
	}
	if (s->ftm->detector_crop_b > 0)
		ig.push_back(
			{0, (int)s->known_height - s->ftm->detector_crop_b, (int)s->known_width, (int)s->known_height});
	s->fw->set_ignore(ig);
}

static void x70v2_frame(struct face_tracker_ptz *s, const frame_worker::result &fr)
{
	if (s->v2)
		s->v2->frame(fr.t, fr.gm_ok, fr.dx, fr.dy, fr.conf);
	// the shake test watches the same background shift, in pixels of a 1920 wide picture
	if (s->shake && s->shake->test.active())
		s->shake->test.picture(fr.t, fr.gm_ok, fr.dx * 1920.0f / (float)std::max<uint32_t>(1, s->known_width),
				       fr.conf);
}

// The shake test's part of the tick: what it needs to know from the head and the camera, and what it asks for (the
// head's on-screen stick, and one of the head's two test switches). Tracking holds while it runs.
static void x70_shake_tick(struct face_tracker_ptz *s, double now, bool picture)
{
	x70_shake_state *k = s->shake;
	if (!k)
		return;
	const int want = k->want.exchange(0);
	if (want == 1 && !k->test.active()) {
		std::string addr;
		obs_data_t *set = obs_source_get_settings(s->context);
		const char *type = obs_data_get_string(set, "ptz-type");
		if (type && strcmp(type, "visca-over-tcp") == 0)
			addr = obs_data_get_string(set, "ptz.visca-over-tcp.address");
		obs_data_release(set);
		k->link = x70head::get(addr);
	}
	if (!k->test.active() && want != 1)
		return;
	x70::shake_test::input in;
	in.now = now;
	in.picture = picture;
	if (k->link) {
		k->link->watch(1);
		const x70head::status hs = k->link->get();
		in.head_online = hs.valid && hs.online;
		in.has_switches = hs.mt[0] >= 0;
		in.hold_full = hs.mt[0] > 0;
		in.strong = hs.mt[1] > 0;
		in.head_note = hs.mtm;
		in.motors_on = hs.on != 0;
		// the joystick box's stick, the page's stick up or down, or (before it starts) any stick at all
		in.other_stick = std::fabs(hs.sk[1]) > 0.05 || std::fabs(hs.sk[2]) > 0.05 ||
				 std::fabs(hs.sk[3]) > 0.05 || (!k->test.active() && std::fabs(hs.sk[0]) > 0.05);
		const double top = hs.dps(0, hs.max);
		if (!std::isnan(top) && hs.jw > 0 && hs.jsc > 0)
			in.full_dps = std::min(top, hs.jsc * 2.0 * hs.jw);
		in.ramp_s = hs.ramp;
	}
	ptz_backend *dev = s->ftm->dev;
	in.cam_known = dev && dev->link_up() && dev->protocol() >= 2;
	in.cam_vpan = s->v2->out.cam_vpan;
	in.on_air = k->on_air.load();
	if (s->v2->calibrated() && s->v2->geom.width > 0.0f) {
		in.delay_s = s->v2->geom.video_delay;
		in.px_per_deg = 1920.0f / s->v2->geom.width / s->v2->geom.deg_per_px();
	}
	if (want == 1 && !k->test.active()) {
		const std::string dir = x70_recordings_dir();
		os_mkdirs(dir.c_str());
		char name[48] = "shake.csv";
		const time_t t = time(nullptr);
		if (const struct tm *tm = localtime(&t))
			strftime(name, sizeof name, "shake-%Y%m%d-%H%M%S.csv", tm);
		std::string why;
		const bool ok = k->test.start(in, dir + "/" + name, why);
		x70_note(s, x70::by_person, "shake-test",
			 ok ? "Shake test started (X70 Head window)" : "Shake test did not start: " + why);
		blog(LOG_INFO, "X70 shake test: %s", ok ? "started" : why.c_str());
	} else if (want == 2) {
		k->test.cancel("Stop was pressed.");
	}
	if (k->test.active() && k->link) {
		x70::shake_test::output out;
		k->test.tick(in, out);
		k->link->stick(out.stick, 0.0f);
		if (!out.cmd.empty())
			k->link->cmd(out.cmd);
		s->head_moved_ns = os_gettime_ns(); // the picture's movement is measured on every frame
	}
	if (k->was_active && !k->test.active()) {
		if (k->link)
			k->link->stick(0.0f, 0.0f);
		std::string w; // on one line for the logs (the window shows its table)
		for (const char ch : k->test.words())
			w += ch == '\n' ? std::string(" / ") : ch == '\t' ? std::string(" | ") : std::string(1, ch);
		x70_note(s, x70::by_plugin, "shake-test", w);
		blog(LOG_INFO, "X70 shake test: %s", w.c_str());
		x70uplink::host_event("shake-test", w);
		x70uplink::host_head_report("shake test finished");
	}
	k->was_active = k->test.active();
}

static void ftptz_tick(void *data, float second)
{
	auto *s = (struct face_tracker_ptz *)data;
	const bool was_rendered = s->rendered;
	// the newest analysis picture from the frame worker: to the detector and the follower
	if (s->fw) {
		frame_worker::result fr;
		if (s->fw->take(fr) && fr.tex) {
			fr.tex->tick = s->ftm->tick_cnt;
			s->ftm->cvtex_cache = fr.tex;
			s->ftm->crop_cur.x0 = 0;
			s->ftm->crop_cur.y0 = 0;
			s->ftm->crop_cur.x1 = (float)fr.width;
			s->ftm->crop_cur.y1 = (float)fr.height;
			s->ftm->post_render();
			x70v2_frame(s, fr);
		}
	}
	s->ftm->tick(second);
	x70_follow_tick(s);

	obs_source_t *target = obs_filter_get_target(s->context);
	if (!target)
		return;

	s->rendered = false;

	if (s->hotkey_pause == OBS_INVALID_HOTKEY_PAIR_ID || s->hotkey_reset == OBS_INVALID_HOTKEY_ID)
		register_hotkeys(s, obs_filter_get_parent(s->context));

	s->known_width = obs_source_get_base_width(target);
	s->known_height = obs_source_get_base_height(target);

	if (s->known_width <= 0 || s->known_height <= 0)
		return;
	x70_analysis_geometry(s);

	// X70 head protocol 2 (head firmware of Dec 2026 on, once calibrated): the stage estimator and the operator law drive the head
	// on every tick. Otherwise (other cameras, older heads, before the calibration) the older law below.
	bool v2_drove = false;
	if (s->v2 && s->ftm->detector_engine == face_tracker_manager::engine_person) {
		bool save = false;
		if (s->known_width &&
		    (s->v2->geom.width != (float)s->known_width || s->v2->geom.height != (float)s->known_height))
			s->v2->apply(s->v2->set, s->known_width, s->known_height);
		x70v2_extra extra;
		extra.look_age_ms = 1000.0f * s->ftm->look_latency;
#ifdef WITH_NCNN
		if (auto *d = dynamic_cast<face_detector_person *>(s->ftm->detect)) {
			extra.det_ms = d->last_ms();
			extra.pose_ms = d->last_pose_ms();
		}
		extra.people = s->ftm->presenter.people();
		extra.follow_starts = s->ftm->presenter.follow_starts();
#endif
		extra.follow_results = s->ftm->follow_results;
		extra.follow_ms_sum = s->ftm->follow_ms_sum;
		extra.frame_worker_ms = s->fw ? s->fw->last_ms() : 0.0f;
		s->v2->source_on_air = s->is_active; // hidden in OBS = the X70's own feed: track whatever is on air
		// Switched off in OBS (the dock, the eye icon, the phone page): OBS still ticks a disabled filter but sends it
		// no pictures, and the law kept driving on his last estimate for a moment. Held from this tick on.
		const bool filter_on = obs_source_enabled(s->context);
		s->v2->set_filter_on(filter_on);
		// the shake test turns the camera by itself: tracking holds meanwhile
		const bool shaking = s->shake && s->shake->test.active();
		v2_drove = s->v2->tick((double)os_gettime_ns() * 1e-9, second, s->ftm->dev, s->ftm->presenter,
				       s->ftm->head_off_top, s->ftm->presenter.following(),
				       s->is_paused || !filter_on || shaking, extra, save);
		if (save)
			x70v2_store_calibration(s);
		x70_ui_tick(s, save);
		x70_shake_tick(s, (double)os_gettime_ns() * 1e-9, filter_on && s->fw && s->known_width != 0);
		if (v2_drove && s->v2->calibrated()) {
			x70brain::v2_handle *v = s->v2;
			s->ftm->presenter.set_cam_shift([v](double a, double b, float &dx, float &dy) {
				return v->camera_shift(a, b, dx, dy);
			});
		} else {
			s->ftm->presenter.set_cam_shift(nullptr);
		}
		x70v2_set_ignore(s);
		if (std::fabs(s->v2->out.cam_vpan) > 0.02f || std::fabs(s->v2->out.cam_vtilt) > 0.02f)
			s->head_moved_ns = os_gettime_ns();
	}
	// The camera's own pictures. When none came for half a second or more, everything that shows the camera stood
	// still for that long (OBS's preview, the dock's, the stream) and the tracking saw nothing: it goes in OBS's log
	// and in the session's events once the pictures are back. A gap of 30 s or more is the source or the filter
	// switched off, not a fault; and a filter that is switched off gets no pictures at all.
	if (!obs_source_enabled(s->context)) {
		s->last_frame_ns = 0;
		s->frame_gap_ns = 0;
	} else if (const uint64_t last = s->last_frame_ns) {
		const uint64_t now_ns = os_gettime_ns();
		const uint64_t gap = now_ns > last ? now_ns - last : 0;
		if (gap > 500000000ULL) {
			s->frame_gap_ns = gap;
		} else if (s->frame_gap_ns) {
			if (s->frame_gap_ns < 30000000000ULL) {
				char b[120];
				snprintf(b, sizeof b, "the camera sent no picture for %.1f s",
					 (double)s->frame_gap_ns * 1e-9);
				blog(LOG_WARNING, "%s (every view of it stood still for that long)", b);
				x70_note(s, x70::by_obs, "camera", b);
			}
			s->frame_gap_ns = 0;
		}
	}
	if (was_rendered) {
		if (!s->is_paused)
			calculate_error(s);
		else {
			s->face_found = false;
			s->detect_err = f3(0, 0, 0);
		}

		if (!v2_drove) {
			tick_filter(s, second);
			send_ptz_cmd_immediate(s);
		} else if (s->face_found) {
			s->face_found_last_ns = obs_get_video_frame_time();
			s->face_lost_preset_sent = 0;
		} else {
			send_ptz_cmd_recall_if_timeout(s);
		}
		record_tick(s, second);
	}

	if (s->ftm && s->ftm->dev) {
		s->ftm->dev->tick();
		s->ptz_query[2] = s->ftm->dev->get_zoom();
	}
}

static inline void calculate_error(struct face_tracker_ptz *s)
{
	f3 e_tot(0.0f, 0.0f, 0.0f);
	float sc_tot = 0.0f;
	bool found = false;
	auto &tracker_rects = s->ftm->tracker_rects;
	for (size_t i = 0; i < tracker_rects.size(); i++) {
		f3 r(tracker_rects[i].rect);
		float score = tracker_rects[i].rect.score;

		if (s->ftm->landmark_detection_data) {
			pointf_s center = landmark_center(tracker_rects[i].landmark);
			float area = landmark_area(tracker_rects[i].landmark);
			if (area <= 0.0f)
				continue;

			r.v[0] = center.x;
			r.v[1] = center.y;
			r.v[2] = sqrtf(area * (float)(4.0f / M_PI));
		}

		if (s->debug_data_tracker) {
			fprintf(s->debug_data_tracker, "%f\t%f\t%f\t%f\t%f\n", os_gettime_ns() * 1e-9, r.v[0], r.v[1],
				r.v[2], score);
		}

		r.v[0] -= get_width(tracker_rects[i].crop_rect) * s->track_x;
		r.v[1] += get_height(tracker_rects[i].crop_rect) * s->track_y;
		r.v[2] /= s->track_z;
		f3 w(tracker_rects[i].crop_rect);

		f3 e = (r - w) * score;
		if (score > 0.0f && !isnan(e)) {
			e_tot += e;
			sc_tot += score;
			found = true;
		}
	}

	if (found)
		s->detect_err = e_tot * (1.0f / sc_tot);
	else
		s->detect_err = f3(0, 0, 0);
	s->face_found = found;

	if (s->debug_data_error) {
		fprintf(s->debug_data_error, "%f\t%f\t%f\t%f\n", os_gettime_ns() * 1e-9, s->detect_err.v[0],
			s->detect_err.v[1], s->detect_err.v[2]);
	}
}

static struct obs_source_frame *ftptz_filter_video(void *data, struct obs_source_frame *frame)
{
	if (!frame)
		return NULL;

	auto *s = (struct face_tracker_ptz *)data;

	s->known_width = frame->width;
	s->known_height = frame->height;
	s->rendered = true;
	s->last_frame_ns = os_gettime_ns();
	x70shot::own_frame(s, frame); // (every frame: the smooth shot compares it with what is on air)

	// Analyzing every video frame is the main CPU cost of this filter and a pan/tilt head cannot use
	// position updates that fast. Skip all per-frame work (scaling, copying, tracking) until the next
	// analysis is due. The control loop keeps running every tick on the latest tracking result.
	uint64_t interval = s->track_interval_ns;
	// the follower works on every frame it can get, up to 30 a second
	if (s->ftm->follow && s->ftm->follow_on && s->ftm->presenter.following() &&
	    (!interval || interval > 33333333ULL))
		interval = 33333333ULL;
	// a camera calibration measures the picture on every frame it can (up to 30 a second)
	if (s->v2 && s->v2->out.calibrating && (!interval || interval > 33333333ULL))
		interval = 33333333ULL;
	// While the head turns and for 2 s after, whoever turns it (tracking, the joystick, a preset): the picture's own
	// movement is measured on every frame, so the session log (gm_dx, gm_dy, gm_t) shows how each start and each
	// stop looked in the picture: a shake, a step back, or nothing.
	if (s->head_moved_ns && (int64_t)(s->last_frame_ns - s->head_moved_ns) < 2000000000LL &&
	    (!interval || interval > 33333333ULL))
		interval = 33333333ULL;
	if (interval) {
		uint64_t now = os_gettime_ns();
		if (now - s->last_stage_ns < interval - interval / 8)
			return frame;
		s->last_stage_ns = now;
	}

	const float diag_scale = s->ftm->scale * (s->ftm->detector_upsample ? 0.5f : 1.0f);
	if (frame->width != s->diag_width || frame->height != s->diag_height || diag_scale != s->diag_scale) {
		s->diag_width = frame->width;
		s->diag_height = frame->height;
		s->diag_scale = diag_scale;
		// trackers started on the old picture size cannot continue on the new one
		s->ftm->reset_requested = true;
		blog(LOG_INFO, "analysing %ux%u video (format %d) at scale %.1f: faces must be at least %d px tall",
		     frame->width, frame->height, (int)frame->format, s->ftm->scale, (int)(80 * diag_scale));
	}

	// Only a copy is made here, in OBS's video thread; the scaling, conversion and background measurement run on the
	// frame worker's own thread, and the result is picked up on the next tick (ftptz_tick).
	if (!s->fw)
		s->fw = new frame_worker();
	s->fw->submit(frame, (double)os_gettime_ns() * 1e-9, s->ftm->scale);
	s->rendered = true;
	return frame;
}

static void draw_box(float x0, float y0, float x1, float y1)
{
	gs_render_start(false);
	gs_vertex2f(x0, y0);
	gs_vertex2f(x1, y0);
	gs_vertex2f(x1, y1);
	gs_vertex2f(x0, y1);
	gs_vertex2f(x0, y0);
	gs_render_stop(GS_LINESTRIP);
}

// ---- the overlay while the X70's new tracking drives: what it is doing, at a glance
// Colours as everywhere else (the dock's banner, the head's pages): green following, amber waiting, red needs fixing.
// The tolerance box stays yellow, as the settings call it; the camera's movement is a blue arrow.
static const uint32_t OV_GOOD = 0xFF4CD08A, OV_ATTN = 0xFFFFB347, OV_BAD = 0xFFFF5D52, OV_LOST = 0xFF8E98A7;
static const uint32_t OV_BOX = 0xB0FFD24A, OV_MOVE = 0xFF5CC8FF, OV_OTHER = 0x90B8C0CC, OV_SHADE = 0x70000000;

static void ov_quad(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3)
{
	gs_render_start(false);
	gs_vertex2f(x0, y0);
	gs_vertex2f(x1, y1);
	gs_vertex2f(x3, y3);
	gs_vertex2f(x2, y2);
	gs_render_stop(GS_TRISTRIP);
}

static void ov_line(float x0, float y0, float x1, float y1, float t)
{
	const float dx = x1 - x0, dy = y1 - y0, l = std::max(1e-3f, sqrtf(dx * dx + dy * dy));
	const float nx = -dy / l * 0.5f * t, ny = dx / l * 0.5f * t;
	ov_quad(x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny);
}

static void ov_tri(float x0, float y0, float x1, float y1, float x2, float y2)
{
	gs_render_start(false);
	gs_vertex2f(x0, y0);
	gs_vertex2f(x1, y1);
	gs_vertex2f(x2, y2);
	gs_render_stop(GS_TRIS);
}

static void ov_rect(float x0, float y0, float x1, float y1) // filled
{
	ov_quad(x0, y0, x1, y0, x1, y1, x0, y1);
}

static void ov_frame(float x0, float y0, float x1, float y1, float t) // outline, t thick, inside the edges
{
	ov_rect(x0, y0, x1, y0 + t);
	ov_rect(x0, y1 - t, x1, y1);
	ov_rect(x0, y0 + t, x0 + t, y1 - t);
	ov_rect(x1 - t, y0 + t, x1, y1 - t);
}

static void ov_brackets(float x0, float y0, float x1, float y1, float t) // corners only, like a camera's AF frame
{
	const float c = 0.22f * std::min(x1 - x0, y1 - y0);
	ov_rect(x0, y0, x0 + c, y0 + t);
	ov_rect(x0, y0, x0 + t, y0 + c);
	ov_rect(x1 - c, y0, x1, y0 + t);
	ov_rect(x1 - t, y0, x1, y0 + c);
	ov_rect(x0, y1 - t, x0 + c, y1);
	ov_rect(x0, y1 - c, x0 + t, y1);
	ov_rect(x1 - c, y1 - t, x1, y1);
	ov_rect(x1 - t, y1 - c, x1, y1);
}

static void ov_color(gs_effect_t *effect, uint32_t argb)
{
	gs_effect_set_color(gs_effect_get_param_by_name(effect, "color"), argb);
}

static void draw_x70_overlay(struct face_tracker_ptz *s, gs_effect_t *effect)
{
	const float W = (float)s->known_width, H = (float)s->known_height;
	const float t = std::max(2.0f, W / 240.0f); // 8 px at 1080p: still a clear line in a small dock
	x70::status st;
	std::string h, d, c;
	s->v2->get_status(st, h, d, c);
	const auto &o = s->v2->out;
	const x70v2_settings &set = s->v2->set;

	// parts of the picture the tracker ignores (seats, sides): shaded
	ov_color(effect, OV_SHADE);
	const float cl = (float)s->ftm->detector_crop_l, cr = (float)s->ftm->detector_crop_r;
	const float ct = (float)s->ftm->detector_crop_t, cb = (float)s->ftm->detector_crop_b;
	if (ct > 0.0f)
		ov_rect(0.0f, 0.0f, W, ct);
	if (cb > 0.0f)
		ov_rect(0.0f, H - cb, W, H);
	if (cl > 0.0f)
		ov_rect(0.0f, ct, cl, H - cb);
	if (cr > 0.0f)
		ov_rect(W - cr, ct, W, H - cb);

	// the tolerance box: where his face may be without the camera moving
	// (as the tracking has it: raised for the room above the crown, and nearer the middle with the smooth shot on)
	float bx = set.frame_x, by = set.head_y;
	if (!s->v2->belongs(bx, by)) {
		bx = set.frame_x;
		by = set.head_y;
	}
	const float fx = bx * W, cw = set.comfort * W;
	const float hy = by * H, ch = std::max(0.06f * H, 0.04f * H);
	ov_color(effect, OV_BOX);
	ov_frame(fx - cw, hy - ch, fx + cw, hy + ch, 0.5f * t);
	ov_rect(fx - 2.0f * t, hy - 0.25f * t, fx + 2.0f * t, hy + 0.25f * t); // framing point: a small cross
	ov_rect(fx - 0.25f * t, hy - 2.0f * t, fx + 0.25f * t, hy + 2.0f * t);

	// everyone else the detector sees: thin grey
	ov_color(effect, OV_OTHER);
	float px0 = 0, py0 = 0, px1 = 0, py1 = 0;
	const bool have = s->ftm->presenter.predict((double)os_gettime_ns() * 1e-9, px0, py0, px1, py1);
	for (const auto &r : s->ftm->detect_rects) {
		if (r.score < 0.3f)
			continue;
		const float rx0 = (float)r.x0, ry0 = (float)r.y0, rx1 = (float)r.x1, ry1 = (float)r.y1;
		if (have && std::fabs(0.5f * (rx0 + rx1) - 0.5f * (px0 + px1)) < 0.25f * (px1 - px0))
			continue; // that one is him
		ov_frame(rx0, ry0, rx1, ry1, 0.35f * t);
	}

	// him: corner brackets in the state's colour. Locked on by the operator (LOCK, Manual): a thin full outline as well,
	// so the person you chose looks different from Automatic's pick; for 1.5 s after a LOCK took, both drawn bold.
	if (have) {
		uint32_t col = OV_GOOD;
		if (st.id == x70::st_coasting || st.level == x70::status_level::attention)
			col = OV_ATTN;
		if (st.id == x70::st_lost)
			col = OV_LOST;
		if (st.level == x70::status_level::problem)
			col = OV_BAD;
		ov_color(effect, col);
		const int f = x70_follow_packed(s);
		const bool just_locked = (f & 64) != 0;
		ov_brackets(px0, py0, px1, py1, just_locked ? 2.0f * t : t);
		if ((f & 15) == x70::who_locked)
			ov_frame(px0, py0, px1, py1, just_locked ? 0.7f * t : 0.25f * t);
	}

	// the camera's movement: a blue arrow from the framing point, longer the faster it turns
	const float wdeg = std::max(0.5f, s->v2->geom.width_deg());
	const float v = o.cam_vpan; // degrees / s, + = right
	if (o.active && std::fabs(v) > 0.02f * wdeg) {
		const float len = std::min(0.3f * W, std::fabs(v) / wdeg * 0.6f * W);
		const float sg = v > 0.0f ? 1.0f : -1.0f, y = hy + ch + 4.0f * t;
		const float x1 = fx + sg * len;
		ov_color(effect, OV_MOVE);
		ov_line(fx, y, x1 - sg * 2.0f * t, y, 1.4f * t);
		ov_tri(x1 + sg * 1.5f * t, y, x1 - sg * 3.0f * t, y - 3.0f * t, x1 - sg * 3.0f * t, y + 3.0f * t);
	}

	// not following right now: the whole picture edged in amber (waiting) or red (needs fixing), as broadcast
	// auto-trackers highlight every state that is not "tracking"
	if (st.level == x70::status_level::attention || st.level == x70::status_level::problem) {
		ov_color(effect, st.level == x70::status_level::problem ? OV_BAD : OV_ATTN);
		ov_frame(0.0f, 0.0f, W, H, 1.5f * t);
		if (st.progress >= 0) { // calibrating: a bar along the bottom
			ov_rect(1.5f * t, H - 4.5f * t, 1.5f * t + (W - 3.0f * t) * (float)st.progress / 100.0f,
				H - 1.5f * t);
		}
	}
}

static void draw_frame_info(struct face_tracker_ptz *s, bool landmark_only = false)
{
	// With the person detector: the clear overlay (green corners on the person followed, grey frames on everyone else,
	// the yellow box where the head goes), whether the head is answering or not. Up to build 89 it was drawn only
	// while the head was driving; without the head (at home, or before it answered) the preview showed the older
	// debugging picture instead: blue boxes round whole bodies, a stick figure and a small green box on the head.
	const bool person = s->ftm->detector_engine == face_tracker_manager::engine_person;
	if (!landmark_only && s->v2 && (s->v2->out.active || person)) {
		// its own clear overlay (and the recording frame)
		gs_effect_t *effect = obs_get_base_effect(OBS_EFFECT_SOLID);
		while (gs_effect_loop(effect, "Solid")) {
			draw_x70_overlay(s, effect);
			if (s->ftm->rec.on()) {
				gs_effect_set_color(gs_effect_get_param_by_name(effect, "color"), 0xFFFF0000);
				const float W = (float)s->known_width, H = (float)s->known_height;
				for (int k = 2; k < 14; k += 4)
					draw_box((float)k, (float)k, W - (float)k, H - (float)k);
			}
		}
		return;
	}
	bool draw_det = !landmark_only;
	bool draw_trk = !landmark_only;
	bool draw_lmk = true;
	bool draw_ref = !landmark_only;
	gs_effect_t *effect = obs_get_base_effect(OBS_EFFECT_SOLID);
	while (gs_effect_loop(effect, "Solid")) {
		if (draw_det) {
			gs_effect_set_color(gs_effect_get_param_by_name(effect, "color"), 0xFF0000FF);
			const bool person = s->ftm->detector_engine == face_tracker_manager::engine_person;
			for (size_t i = 0; i < s->ftm->detect_rects.size(); i++) {
				if (person && s->ftm->detect_rects[i].score < 0.3f)
					continue;
				if (person)
					draw_rect_upsize(s->ftm->detect_rects[i]);
				else
					draw_rect_upsize(s->ftm->detect_rects[i], s->ftm->upsize_l, s->ftm->upsize_r,
							 s->ftm->upsize_t, s->ftm->upsize_b);
			}
		}

		gs_effect_set_color(gs_effect_get_param_by_name(effect, "color"), 0xFF00FF00);
		for (size_t i = 0; i < s->ftm->tracker_rects.size(); i++) {
			const auto &tr = s->ftm->tracker_rects[i];
			if (draw_trk)
				draw_rect_upsize(tr.rect);
			if (draw_lmk && tr.landmark.size())
				draw_landmark(tr.landmark);
		}

#ifdef WITH_NCNN
		// Body pose of the person being followed: a yellow stick figure.
		float kp[PT_KP][3];
		if (draw_trk && s->ftm->detector_engine == face_tracker_manager::engine_person && s->ftm->pose_on &&
		    s->ftm->presenter.pose((double)os_gettime_ns() * 1e-9, kp)) {
			static const int bone[][2] = {{5, 6},  {5, 7},   {7, 9},   {6, 8},   {8, 10},  {5, 11},
						      {6, 12}, {11, 12}, {11, 13}, {13, 15}, {12, 14}, {14, 16},
						      {0, 1},  {0, 2},   {1, 3},   {2, 4}};
			gs_effect_set_color(gs_effect_get_param_by_name(effect, "color"), 0xFF00FFFF);
			for (size_t b = 0; b < sizeof(bone) / sizeof(bone[0]); b++) {
				const float *a = kp[bone[b][0]], *c = kp[bone[b][1]];
				if (a[2] < 0.35f || c[2] < 0.35f)
					continue;
				gs_render_start(false);
				gs_vertex2f(a[0], a[1]);
				gs_vertex2f(c[0], c[1]);
				gs_render_stop(GS_LINES);
			}
		}
#endif
		if (s->ftm->rec.on()) { // recording: a red frame, three lines thick (colours are 0xAARRGGBB)
			gs_effect_set_color(gs_effect_get_param_by_name(effect, "color"), 0xFFFF0000);
			const float W = (float)s->known_width, H = (float)s->known_height;
			for (int k = 2; k < 14; k += 4)
				draw_box((float)k, (float)k, W - (float)k, H - (float)k);
		}
		if (draw_ref) {
			gs_effect_set_color(gs_effect_get_param_by_name(effect, "color"), 0xFFFFFF00); // amber
			gs_render_start(false);
			const float srwhr2 = sqrtf((float)s->known_width * s->known_height) * 0.5f;
			const float rcx = (float)s->known_width * (0.5f + s->track_x);
			const float rcy = (float)s->known_height * (0.5f - s->track_y);
			gs_vertex2f(rcx - srwhr2 * s->track_z, rcy);
			gs_vertex2f(rcx + srwhr2 * s->track_z, rcy);
			gs_vertex2f(rcx, rcy - srwhr2 * s->track_z);
			gs_vertex2f(rcx, rcy + srwhr2 * s->track_z);
			gs_render_stop(GS_LINES);

			// Still zone (yellow box): the camera does not move while the middle of the face is inside it.
			float still_x = srwhr2 * 2.0f * s->e_deadband.v[0];
			float still_y = srwhr2 * 2.0f * s->e_deadband.v[1];
			if (s->zone_mode) {
				// Rest zone (big yellow box) and settle zone (small one): the camera starts moving when the
				// head leaves the big box and stops once it is back inside the small one.
				still_x = s->zone_x * (float)s->known_width;
				still_y = s->zone_y * (float)s->known_height;
				{ // the box is drawn as it acts: no taller than the room above the head (see tick_filter)
					const float hh = (float)s->known_height;
					float half_head = 0.08f * hh;
					if (!s->ftm->tracker_rects.empty())
						half_head = 0.5f * (float)(s->ftm->tracker_rects[0].rect.y1 -
									   s->ftm->tracker_rects[0].rect.y0);
					still_y = std::min(still_y,
							   std::max(0.03f * hh,
								    (0.5f - s->track_y) * hh - half_head - 0.03f * hh));
				}
				draw_box(rcx - still_x * 0.25f, rcy - still_y * 0.25f, rcx + still_x * 0.25f,
					 rcy + still_y * 0.25f);
			}
			if (still_x > 0.0f && still_y > 0.0f)
				draw_box(rcx - still_x, rcy - still_y, rcx + still_x, rcy + still_y);

			// Search area (orange box, drawn double): faces are only looked for inside it.
			gs_effect_set_color(gs_effect_get_param_by_name(effect, "color"), 0xFFFF8800);
			const float sx0 = (float)s->ftm->detector_crop_l;
			const float sy0 = (float)s->ftm->detector_crop_t;
			const float sx1 = (float)s->known_width - (float)s->ftm->detector_crop_r;
			const float sy1 = (float)s->known_height - (float)s->ftm->detector_crop_b;
			if (sx1 - sx0 > 8.0f && sy1 - sy0 > 8.0f) {
				draw_box(sx0 + 1.0f, sy0 + 1.0f, sx1 - 1.0f, sy1 - 1.0f);
				draw_box(sx0 + 4.0f, sy0 + 4.0f, sx1 - 4.0f, sy1 - 4.0f);
			}
			gs_effect_set_color(gs_effect_get_param_by_name(effect, "color"), 0xFFFFFF00);

			if (s->ftm->landmark_detection_data) {
				gs_render_start(false);
				float r = srwhr2 * s->track_z;
				for (int i = 0; i <= 32; i++)
					gs_vertex2f(rcx + r * sinf(M_PI * i / 8), rcy + r * cosf(M_PI * i / 8));
				gs_render_stop(GS_LINESTRIP);
			}
		}
	}
}

static void ftptz_video_render(void *data, gs_effect_t *)
{
	auto *s = (struct face_tracker_ptz *)data;
	obs_source_skip_video_filter(s->context);

	if (s->debug_faces && (!s->is_active || s->debug_always_show))
		draw_frame_info(s);
}

static void cb_render_info(void *data, calldata_t *cd)
{
	auto *s = (struct face_tracker_ptz *)data;
	bool landmark_only = false;
	calldata_get_bool(cd, "landmark_only", &landmark_only);

	draw_frame_info(s, landmark_only);
}

static void cb_get_state(void *data, calldata_t *cd)
{
	auto *s = (struct face_tracker_ptz *)data;
	calldata_set_bool(cd, "paused", s->is_paused);
}

// For the dock's LOCK, Release and Pause buttons (UI thread): who is followed (follow-state.hpp, packed), and whether
// LOCK applies (the person detector is in use).
static void cb_get_follow(void *data, calldata_t *cd)
{
	auto *s = (struct face_tracker_ptz *)data;
	calldata_set_int(cd, "follow", x70_follow_packed(s));
	calldata_set_bool(cd, "can_lock", s->follow && s->follow->person.load());
}

// For the Face Tracker dock (UI thread): what the tracking is doing, in plain English (x70-status.hpp).
static void cb_get_x70_status(void *data, calldata_t *cd)
{
	auto *s = (struct face_tracker_ptz *)data;
	if (!s->v2)
		return;
	x70::status st;
	std::string h, d, c;
	s->v2->get_status(st, h, d, c);
	if (!obs_source_enabled(s->context)) {
		const std::string keep = c;
		st = x70::status();
		st.id = x70::st_off;
		x70::status_words(st, h, d, c);
		c = keep;
	}
	calldata_set_string(cd, "headline", h.c_str());
	calldata_set_string(cd, "detail", d.c_str());
	calldata_set_string(cd, "calibration", c.c_str());
	calldata_set_int(cd, "level", (long long)st.level);
	calldata_set_int(cd, "id", (long long)st.id);
	calldata_set_int(cd, "progress", st.progress);
	calldata_set_int(cd, "countdown", st.countdown);
	calldata_set_int(cd, "dir", st.dir);
	// the buttons' answers, and the recording's time left (-1: not recording)
	std::string said;
	int lvl = 0;
	const double now = x70_now();
	bool tools = false;
	if (s->ui && s->ui->get(now, said, lvl, true, &tools)) {
		calldata_set_string(cd, "notice", said.c_str());
		calldata_set_int(cd, "notice_level", lvl);
	} else {
		calldata_set_string(cd, "notice", "");
		calldata_set_int(cd, "notice_level", 0);
	}
	// 1: the notice answers Calibrate or Record (the dock shows it under those buttons, not on its status card)
	calldata_set_int(cd, "notice_tools", tools ? 1 : 0);
	// the shake test (X70 Head window, System): what it is doing or what it found
	calldata_set_string(cd, "shake", s->shake ? s->shake->test.words().c_str() : "");
	calldata_set_bool(cd, "shake_busy", s->shake && s->shake->test.active());
	calldata_set_int(cd, "shake_progress", s->shake ? s->shake->test.progress() : 0);
	const flight_recorder &rec = s->ftm->rec;
	calldata_set_int(cd, "recording_left", rec.on() ? (long long)std::max(0.0, 300.0 - rec.elapsed(now)) : -1);
	// For the head's line in the dock and the X70 Head window: where the head's own web interface is (the camera
	// address; port 80), and a direction the tracker saw turned the wrong way round (bit 0 pan, bit 1 tilt). Read
	// from the words, so the tracking core's interface stays as it is.
	std::string head_address;
	{
		obs_data_t *set = obs_source_get_settings(s->context);
		const char *type = obs_data_get_string(set, "ptz-type");
		if (type && strcmp(type, "visca-over-tcp") == 0)
			head_address = obs_data_get_string(set, "ptz.visca-over-tcp.address");
		obs_data_release(set);
	}
	calldata_set_string(cd, "head_address", head_address.c_str());
	int reversed = 0;
	if (h.find("(tilt held: reversed)") != std::string::npos)
		reversed |= 2;
	if (h.find("(pan reversed)") != std::string::npos || d.rfind("Tilt and pan turns", 0) == 0)
		reversed |= 1;
	calldata_set_int(cd, "reversed", reversed);
}

static void cb_set_state(void *data, calldata_t *cd)
{
	auto *s = (struct face_tracker_ptz *)data;
	bool is_paused = s->is_paused;
	calldata_get_bool(cd, "paused", &is_paused);
	if (is_paused != s->is_paused) {
		s->is_paused = is_paused;
		s->paused_by_preset = false;
		x70_note(s, x70::by_person, "pause", is_paused ? "tracking paused (dock)" : "tracking resumed (dock)");
		emit_state_changed(s);
	}

	// A preset recalled in the dock or the X70 Head window while tracking runs: once the camera got there, the tracker
	// pulled it back to the person (or cut to the wide shot). Pause instead, so the camera stays at the preset, and
	// say how to follow again. Released (nobody followed): the camera stays there anyway.
	long long preset = -1;
	if (calldata_get_int(cd, "preset", &preset) && preset >= 0 && !s->is_paused && obs_source_enabled(s->context) &&
	    (x70_follow_packed(s) & 15) != (int)x70::who_released) {
		const std::string n = std::to_string(preset + 1);
		s->is_paused = true;
		s->paused_by_preset = true;
		x70_note(s, x70::by_person, "pause", "tracking paused: preset " + n + " recalled");
		emit_state_changed(s);
		if (s->ui)
			s->ui->say(
				"Preset " + n +
					": tracking paused, so the camera stays there. Press Resume (or LOCK someone) to "
					"follow again.",
				2, x70_now(), 15.0);
	}

	bool reset = false;
	calldata_get_bool(cd, "reset", &reset);
	if (reset)
		release_person(s, "dock");
	bool lock = false;
	calldata_get_bool(cd, "lock", &lock);
	if (lock)
		lock_on_person_at_cross(s, "dock");

	// the dock's Calibrate and Record buttons
	bool calibrate = false;
	calldata_get_bool(cd, "calibrate", &calibrate);
	if (calibrate)
		x70_request_calibration(s, "dock");
	bool record = false;
	calldata_get_bool(cd, "record", &record);
	if (record)
		x70_record_toggle(s);
	const char *record_auto = nullptr; // the dock's own rule (x70-auto-record.hpp): why
	if (calldata_get_string(cd, "record_auto", &record_auto) && record_auto && *record_auto)
		x70_record_toggle(s, record_auto);

	// the X70 Head window's shake test: Run and Stop (taken at the next tick)
	bool shake = false, shake_stop = false;
	calldata_get_bool(cd, "shake_test", &shake);
	calldata_get_bool(cd, "shake_stop", &shake_stop);
	if (s->shake && (shake || shake_stop)) {
		s->shake->on_air = obs_frontend_streaming_active() || obs_frontend_recording_active();
		s->shake->want = shake_stop ? 2 : 1;
	}

	// the dock's reversed-direction row: "Tilt is fine" (the warning was wrong), or the axis was flipped on the head
	static const char *fine_keys[2] = {"pan_fine", "tilt_fine"}, *flip_keys[2] = {"pan_flipped", "tilt_flipped"};
	for (int a = 0; a < 2; a++) {
		bool fine = false, flipped = false;
		calldata_get_bool(cd, fine_keys[a], &fine);
		calldata_get_bool(cd, flip_keys[a], &flipped);
		if (!fine && !flipped)
			continue;
		obs_data_t *set = obs_source_get_settings(s->context);
		long long bits = obs_data_get_int(set, "x70_dir_fine");
		bits = fine ? (bits | (1LL << a)) : (bits & ~(1LL << a));
		obs_data_set_int(set, "x70_dir_fine", bits);
		obs_data_release(set);
		if (fine) {
			s->v2->direction_fine(a, false);
			x70_note(s, x70::by_person, a ? "tilt-fine" : "pan-fine",
				 std::string(a ? "Tilt" : "Pan") + " is fine (dock): the reversed warning was wrong");
		}
	}
}

static void emit_state_changed(struct face_tracker_ptz *s)
{
	struct calldata cd;
	uint8_t stack[128];

	calldata_init_fixed(&cd, stack, sizeof(stack));
	calldata_set_ptr(&cd, "source", s->context);
	cb_get_state(s, &cd);

	signal_handler_t *sh = obs_source_get_signal_handler(s->context);
	signal_handler_signal(sh, "state_changed", &cd);
}

extern "C" void register_face_tracker_ptz(bool hide_ptz)
{
	struct obs_source_info info = {};
	info.id = "face_tracker_ptz";
	info.type = OBS_SOURCE_TYPE_FILTER;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_ASYNC;
	if (hide_ptz)
		info.output_flags = OBS_SOURCE_CAP_DISABLED;
	info.get_name = ftptz_get_name;
	info.create = ftptz_create;
	info.destroy = ftptz_destroy;
	info.update = ftptz_update;
	info.get_properties = ftptz_properties;
	info.get_defaults = ftptz_get_defaults;
	info.activate = ftf_activate, info.deactivate = ftf_deactivate, info.video_tick = ftptz_tick;
	info.filter_video = ftptz_filter_video;
	info.video_render = ftptz_video_render;
	obs_register_source(&info);
}
