#pragma once
// The X70 head's protocol-2 tracking, as the OBS filter runs it: head angle reports -> stage estimator -> operator law
// -> speeds in degrees per second. Around it:
//  - calibration that needs no button: the camera's degrees per pixel, video delay and gear play are measured from
//    any ordinary movement (joystick, presets, tracking) while the X70 is on air; the button only measures at once;
//  - the check that the picture follows the head (another camera on air), and the correction for a zoom;
//  - telemetry: a line each minute in the OBS log ("X70-STATS2"), a line for each decision the camera makes, and an
//    always-on session log of every tick (10 a second) for scoring a whole service afterwards.
// The tested core (estimator, law, calibration, background shift) lives in the x70-*.cpp files; this is the glue.

#include <atomic>
#include <mutex>
#include <cstdio>
#include <deque>
#include <string>
#include <thread>
#include <vector>
#include <obs-module.h>
#include "ptz-backend.hpp"
#include "presenter-tracker.hpp"
#include "x70-calibration.hpp"
#include "x70-framing-law.hpp"
#include "x70-stage-estimator.hpp"
#include "x70-status.hpp"

struct x70v2_settings
{
	std::string feel = "normal"; // calm / normal / lively
	float comfort = 0.10f;       // comfort box half-width, share of the picture width
	float frame_x = 0.5f;        // body core's place, share of the width from the left
	float head_y = 0.25f;        // middle of the face, share of the height from the top
	float lead = 0.05f;          // lead room while walking, share of the width
	bool pan_only = false;
	bool tilt_locked = false;
	float pursuit = 2.0f;
	bool session_log = true; // write the session log
	// camera calibration (kept in the filter's settings)
	float f_per_width = 0.0f; // focal length / picture width; 0 = not calibrated
	float delay = 0.10f;      // s
	float back_pan = 0.0f, back_tilt = 0.0f;
	std::string cal_source; // "button" or "automatic"
};

// What the filter knows each tick that the telemetry reports (all optional).
struct x70v2_extra
{
	float look_age_ms = 0.0f;
	int det_ms = 0, pose_ms = 0;
	int follow_results = 0, follow_ms_sum = 0; // running totals
	float frame_worker_ms = 0.0f;
	int people = 0;
	int follow_starts = 0; // running total
};

struct x70v2_state
{
	x70v2_settings set;
	x70::head_history hist;
	x70::stage_estimator est;
	x70::framing_law law;
	x70::camera_geometry geom;
	x70::camera_calibrator cal;     // the button's scripted calibration
	x70::camera_calibrator autocal; // automatic calibration from ordinary movement
	float zoom_factor = 1.0f;       // focal length now / calibrated (a zoom since, measured while panning)

	// calibration: asked for, running (the head follows the script), solving (on its own thread), done
	bool want_calibration = false;
	// Is the source this filter watches on air in OBS? Set by the filter each tick. On air, it may be the switcher's
	// program, which shows another camera whenever the X70 is off air: then tracking holds while the picture does not
	// follow the head. Not on air (hidden, or in a scene that is not live), it is the X70's own feed: it always
	// follows the head, and tracking never holds for another camera being on air.
	bool source_on_air = true;
	std::thread solver;
	std::atomic<bool> solving{false}, solved{false};
	bool solving_auto = false;
	x70::calib_result result;
	std::string session_dir; // where the session log goes (set by the filter)

	// what happened on the last tick (flight recorder, session log, the filter's status line)
	struct out_s
	{
		bool active = false, found = false, calibrating = false, held = false;
		int held_reason = 0; // 0 ours, 1 blocked, 2 joystick, 4 motors off, 5 preset, 6 not on air, 7 paused
		float subj_pan = 0, subj_vpan = 0, subj_vq = 0, subj_head = 0, body_deg = 0;
		float cam_pan = 0, cam_tilt = 0, cam_vpan = 0, cam_vtilt = 0;
		float gm_dx = 0, gm_conf = 0;
		x70::law_output law;
	} out;
	std::string status_text() const;      // one line for the filter's window
	std::string calibration_text() const; // the calibration in use, for the text under the button
	// What the tracking is doing now, in plain English (any thread: the dock asks from the UI thread).
	void get_status(x70::status &st, std::string &headline, std::string &detail, std::string &calibration) const;

	~x70v2_state();
	// width, height: the full picture.
	void apply(const x70v2_settings &s, uint32_t width, uint32_t height);
	// Background shift of one analysed picture (from the frame worker).
	void frame(double t_arrival, bool ok, float dx, float dy, float conf);
	// One OBS tick. True when this path drives the head (protocol 2, and calibrated or calibrating); false = leave the
	// head to the older law. save_calibration: a new calibration is in set.* to be stored.
	bool tick(double now, float second, ptz_backend *dev, presenter_tracker &pt, bool head_cut, bool following,
		  bool paused, const x70v2_extra &extra, bool &save_calibration);
	// For the presenter tracker: how far the picture content moved because the camera turned between two arrival times.
	bool camera_shift(double t_from, double t_to, float &dx, float &dy) const;
	bool calibrated() const { return geom.valid(); }
	int protocol_seen() const { return protocol; }

private:
	uint32_t width = 1920, height = 1080;
	int protocol = 0;
	bool tick_drive(double now, float second, ptz_backend *dev, presenter_tracker &pt, bool head_cut,
			bool following, bool paused, const x70v2_extra &extra, bool &save_calibration);

	// the status (x70-status.hpp), recomputed every tick, read by the dock under the mutex
	mutable std::mutex status_mutex;
	x70::status status_now;
	std::string status_headline, status_detail, status_cal;
	int last_status_id = -1;
	x70::status shown; // what the dock and the phone pages show (held for STATUS_DWELL_S, see update_status)
	double shown_since = -1.0;
	static constexpr double STATUS_DWELL_S = 1.0;
	int last_flags = 15;
	bool have_flags = false;
	double lost_since = -1.0;
	void update_status(double now, ptz_backend *dev, presenter_tracker &pt, bool paused, const x70v2_extra &extra);

	// the picture against the head: background shift of each analysed picture (last 20 s)
	struct gm_s
	{
		double t;
		float dx, dy, conf;
	};
	std::deque<gm_s> gm_recent;
	struct head_s
	{
		double t;
		float pan, tilt;
	};
	std::deque<head_s> head_recent;     // last 20 s of the motor's angle, for the automatic calibration
	float lens_p = 0.0f, lens_t = 0.0f; // where the lens points (the motor's angle through the gears' play)
	bool lens_init = false;
	float motor_pan = 0.0f, motor_tilt = 0.0f;
	double auto_last_try = 0.0;
	// recent automatic measurements of each value (only those the movement could tell apart), for a median
	std::deque<float> auto_f, auto_d, auto_bp, auto_bt;
	float auto_pending_f = 0.0f; // a different picture width seen once: waits for a second answer to agree
	bool delay_known = false, play_known = false; // measured at least once (button, stored, or automatic)
	double auto_block_until = 0.0;                // no automatic window over a button calibration or a time off air
	int auto_tries = 0, auto_rejected = 0, auto_accepted = 0;
	float notlive_t =
		0.0f; // s left of suspicion that the picture is not the X70's (blocks the automatic calibration)
	float notlive_left = 0.0f; // s left of the hold for "not on air"
	float notlive_next = 0.0f; // the next hold's length (doubles while it repeats)
	double check_t = 0.0;
	void check_picture_follows(double now, float second);
	void start_auto_calibration(double now);
	void finish_solve(bool &save_calibration);

	// decisions, for the log
	int last_pmode = -1, last_tmode = -1, last_held = -1, last_on_air = -1;
	int last_est_restarts = -1;
	int minute_jumps = 0, minute_tilt_unsure = 0; // position jumps the estimate restarted on; tilt stops (unsure)
	void log_decisions(const x70::law_input &in);

	// one minute of samples for the statistics line
	struct sample_s
	{
		float vs, vc, off, vct;
	};
	std::vector<sample_s> minute;
	float minute_t = 0.0f, minute_body = 0.0f, minute_ours_t = 0.0f;
	int minute_reports = 0, minute_meas = 0, minute_notlive = 0, minute_follow_starts = 0;
	float minute_mode_t[5] = {0, 0, 0, 0, 0};
	float minute_held_t[8] = {0, 0, 0, 0, 0, 0, 0, 0};
	float minute_seen_t = 0.0f;
	double minute_look_age = 0.0;
	int minute_look_n = 0, minute_people_max = 0, minute_det_ms_max = 0;
	double minute_fw_ms = 0.0;
	int extra_follow_results0 = -1, extra_follow_ms0 = 0, extra_follow_starts0 = 0;
	uint32_t lagged0 = 0, total0 = 0;
	void *cpu_info = nullptr;
	void stats(float second, const x70::law_input &in, bool found, ptz_backend *dev, const x70v2_extra &extra);

	// session log: every tick, 10 a second
	FILE *session = nullptr;
	double session_next = 0.0;
	bool session_failed = false;
	long session_rows = 0;
	void session_write(double now, const x70v2_extra &extra, int presenter_state);
};
