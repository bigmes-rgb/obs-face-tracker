#pragma once
// The X70 head's protocol-2 tracking, as the OBS filter runs it: head angle reports -> stage estimator -> operator law
// -> speeds in degrees per second. Around it:
//  - calibration that needs no button: the camera's degrees per pixel, video delay and gear play are measured from
//    any ordinary movement (joystick, presets, tracking) while the X70 is on air; the button only measures at once;
//  - the check that the picture follows the head (another camera on air), and the correction for a zoom;
//  - telemetry: a line each minute in the OBS log ("X70-STATS2"), a line for each decision the camera makes, an
//    always-on session log (up to 30 rows a second) for scoring a whole service afterwards, the event log (who did
//    what and why: a person, the tracker, the head, OBS, the link) and subtitles for each OBS recording
//    (x70-telemetry.hpp);
//  - the check that tilt and pan move the picture the right way (a head set up with an axis reversed).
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
#include "x70-head-lag.hpp"
#include "x70-head-path.hpp"
#include "x70-scale.hpp"
#include "x70-shot-desk.hpp"
#include "x70-stage-estimator.hpp"
#include "x70-status.hpp"
#include "x70-telemetry.hpp"

#include "x70-v2-types.hpp"
#include "x70-fast-line.hpp"

struct x70v2_state
{
	x70v2_settings set;
	x70::head_history hist;
	x70::fast_line fast; // the second line to the head
	bool tel_fast = false, tel_fast_said = false;
	x70::stage_estimator est;
	x70::framing_law law;
	// where the middle of his face belongs in the camera's picture (shares, from the top left), as the law uses it: for
	// the preview; below 0: not known yet
	float belongs_x = -1.0f, belongs_y = -1.0f;
	x70::shot_desk shot; // where the picture that goes out now should look (the smooth shot)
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
	bool filter_on =
		true; // the filter is switched on in OBS (from the plugin, through the core's ext("filter-enabled"))
	// The motor follows the planned picture of the smooth shot and not the person (through the core's
	// ext("shot-leads"); off unless switched on). Only while a live crop is being asked for, he is seen and the
	// head's reports come in: in every other case the framing law turns the head as always.
	bool shot_leads = false;
	// The automatic calibration (its solver runs on a thread of its own, so its answer comes at a moment that depends
	// on the machine): off for runs that must give the same twice (tools/shot-lab/looprec.cpp).
	bool auto_cal = true;
	bool lead_moving = false, leading = false; // ... the head is being turned after the picture
	// ... it aims at where the picture is planned to look lead_ahead s later (0: now; aiming ahead by what the
	// head takes to answer brought the head a little nearer and the picture more pushes),
	// at the picture's own speed plus lead_pull of what it is behind a second, eased over lead_ease s; it sets off
	// for lead_start_w of the width or a picture faster than lead_start_v widths / s and rests again within
	// lead_rest_w and lead_rest_v; from lead_far_w off the camera's middle the law's own speed counts too.
	double lead_ahead = 0.025;
	float lead_pull = 1.4f, lead_ease = 0.15f, lead_start_w = 0.03f, lead_start_v = 0.01f, lead_rest_w = 0.004f,
	      lead_rest_v = 0.01f, lead_far_w = 0.15f;
	float lead_v = 0.0f; // the speed asked of the head for the picture, eased
	std::thread solver;
	std::atomic<bool> solving{false}, solved{false};
	bool solving_auto = false;
	x70::calib_result result;
	// the answer to the last Calibrate press (the button's measurement, not the automatic tries), for the dock
	int button_answers = 0;
	bool button_ok = false;
	std::string button_message;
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
	// someone says this axis (0 pan, 1 tilt) turns the right way: the warning goes, and the check asks for more
	void direction_fine(int axis, bool said_now);
	int direction_needs(int axis) const { return dir_need[axis & 1]; } // wrong-way stretches that call it reversed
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
	// The smooth shot asks for the picture that shows what the own feed shows at t (x70-shot-desk.hpp; t can be a moment
	// ahead of now: the switcher's picture is often sooner here than the own feed's); weight: how much of the answer it uses
	// (0 while another camera is on air), for the session log.
	bool shot_ask(double t, float margin, float weight, float &x, float &y);
	// For the presenter tracker: how far the picture content moved because the camera turned between two arrival times.
	bool camera_shift(double t_from, double t_to, float &dx, float &dy) const;
	bool calibrated() const { return geom.valid(); }
	int protocol_seen() const { return protocol; }
	// Telemetry from the plugin (x70-brain.hpp note()); any thread.
	void note(double t, int who, const char *what, const char *detail);
	// What the presenter tracker said (it picked someone, lost him, ...): into the event log.
	void presenter_event(const std::string &e);
	// Tilt (or pan) moves the picture the wrong way: the head's direction for that axis is reversed.
	bool tilt_reversed = false, pan_reversed = false;
	// Tilt's picture scale against pan's as best known, and whether the picture (or a calibration) confirmed it
	float tilt_scale(bool &sure) const
	{
		sure = tilt_sure;
		return tilt_k;
	}
	// The analysed picture's size, pixels; false until apply() was given one
	bool picture_size(float &w, float &h) const
	{
		w = (float)width;
		h = (float)height;
		return sized;
	}

private:
	uint32_t width = 1920, height = 1080;
	bool sized = false;
	int protocol = 0;
	bool tick_drive(double now, float second, x70::head_dev *dev, presenter_tracker &pt, bool head_cut,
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
	int head_reason = 0; // why the head did not obey the tracker when it last answered (as out_s::held_reason)
	double lost_since = -1.0;
	int lock_answers_seen = 0;      // the presenter tracker's LOCK answers already seen
	double lock_answer_t = -1.0;    // when the latest was answered
	bool lock_answer_found = false; // ...and whether it found somebody
	void update_status(double now, x70::head_dev *dev, presenter_tracker &pt, bool paused,
			   const x70v2_extra &extra);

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
	bool head_known_at(double t) const; // the head's reports say where the lens pointed at t (see there)
	float lens_p = 0.0f, lens_t = 0.0f; // where the lens points (the motor's angle through the gears' play)
	bool lens_init = false;
	float motor_pan = 0.0f, motor_tilt = 0.0f;
	double auto_last_try = 0.0;
	// recent automatic measurements of each value (only those the movement could tell apart), for a median
	std::deque<float> auto_f, auto_d, auto_bp, auto_bt;
	float auto_pending_f = 0.0f; // a different picture width seen once: waits for a second answer to agree
	bool delay_known = false, play_known = false; // measured at least once (button, stored, or automatic)
	bool stored_delay_warned = false;             // said once that a stored delay was impossible
	double auto_block_until = 0.0;                // no automatic window over a button calibration or a time off air
	int auto_tries = 0, auto_rejected = 0, auto_accepted = 0;
	bool too_wide_said = false; // the "wider than an X70 can see" warning was given for this width
	void check_width();         // says once when the calibrated picture is wider than the X70's lens can be
	float notlive_t =
		0.0f; // s left of suspicion that the picture is not the X70's (blocks the automatic calibration)
	float notlive_left = 0.0f; // s left of the hold for "not on air"
	float notlive_next = 0.0f; // the next hold's length (doubles while it repeats)
	double check_t = 0.0;
	void check_picture_follows(double now, float second);
	void start_auto_calibration(double now);
	void finish_solve(bool &save_calibration);

	// The picture's scale, measured one whole move at a time (x70-scale.hpp). Pan: moves that agree on a picture
	// sliding much more or less than expected are taken at once as the picture's width (stored like an automatic
	// calibration). Tilt: its own scale against pan's (tilt_k: the head's gear numbers may not agree), taken when two
	// moves agree, and remembered in the session folder. Until the picture has confirmed tilt's scale, tilt drives at
	// half strength (its degrees counted TILT_UNSURE times smaller): it may fall short, but cannot overshoot.
	x70::scale_meter pan_meter, tilt_meter;
	double meter_t = -1e18; // the newest picture measured
	struct implied_s
	{
		double t;
		float v;
		bool ref = false; // (tilt) judged against what pan's moves measured just before (pan_ref_t)
	};
	static constexpr float SCALE_TWO_ALIKE = 1.10f; // two moves this alike ...
	static constexpr float SCALE_TWO_OFF = 1.25f;   // ... on a picture this far from the one in use: a zoom
	std::deque<implied_s> pan_implied;              // each pan move's picture scale (focal length, px)
	std::deque<implied_s> tilt_implied;             // each tilt move's tilt_k
	float tilt_k = 1.0f;                            // tilt's pixels per degree against pan's, best known
	bool tilt_sure = false; // ... confirmed by the picture (or a calibration that measured tilt)
	// ... and judged against pan's own scale measured at the same zoom (a calibration's, or pan's moves near those
	// tilt moves): a pan scale that was off would have been off for tilt alike, which then is not tilt's own
	bool tilt_ref = false;
	double pan_ref_t = -1e18; // when the picture last told pan's scale (a pan move, a calibration)
	bool learned_loaded = false;
	float saved_tilt_k = 0.0f;
	bool saved_tilt_sure = false;
	static constexpr float TILT_UNSURE = 2.0f;
	static constexpr float TILT_K_MIN = 0.3f, TILT_K_MAX = 3.5f;
	void measure_scale(double now, bool &save_calibration);
	void set_tilt_scale(float k, bool sure, bool ref); // and the geometry the law uses
	void tilt_from_result();                           // a calibration that measured tilt's scale too
	void learned_load();
	void learned_save();
	// How long the head takes to act on a speed, measured from its reports as it runs (x70-head-lag.hpp); the law
	// allows for what it takes beyond the head it was tuned with
	x70::head_lag_meter lag_meter;
	// Where the head is past its newest report (x70-head-path.hpp): the speeds sent, rolled through its motion profile
	// from that report, for at most PATH_MAX_S (a longer spell: where the camera points is not known). The history
	// takes it as the head's path there (head_history::set_ahead), the law the camera's angle and speed now, and the
	// pictures of him taken in a spell are placed with it, and again once reports come (stage_estimator::refresh).
	x70::head_path sent_path;
	static constexpr double PATH_MAX_S = 1.6;
	static constexpr float PATH_STEP_S = 0.01f;
	static constexpr double SPELL_SAY_S = 0.3; // a spell this long goes in the event log, with the path's miss
	void update_ahead(double now);

	// the law: when it last stepped, and when the drive last ran (after a gap without it, the law starts afresh)
	double law_t = -1.0, drive_t = -1.0;
	static constexpr double LAW_GAP_S = 0.3;
	// the head's reports stopped: nothing placed on the stage for BLIND_AFTER_S, the camera eases to a hold (its
	// speeds times blind_k, 1 -> 0 over BLIND_EASE_S) until a picture of him is placed again
	float crown = 0.0f;    // the crown of his head above the middle of his face, pixels, averaged
	double crown_t = -1.0; // when that was last measured
	double meas_t = -1e9;  // when a picture of him was last placed on the stage
	double blind_t = -1.0; // when the hold began (-1: none)
	float blind_k = 1.0f;
	static constexpr double BLIND_AFTER_S = 0.3;
	static constexpr float BLIND_EASE_S = 0.3f;
	// taking up the gears' play after a turn-round (tick_drive): the speed the motor crosses it at, as a share of the
	// picture's width a second (at least so many degrees a second, and fast enough to cross it in PLAY_MAX_S); only
	// a play worth it, until this little is left
	static constexpr float PLAY_CREEP_W = 0.05f, PLAY_CREEP_MIN = 0.3f, PLAY_MAX_S = 0.35f;
	static constexpr float PLAY_MIN = 0.04f, PLAY_LEFT = 0.01f;
	static constexpr float PLAY_SHARE = 0.45f; // ... and at least this share of the speed asked for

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
	void stats(float second, const x70::law_input &in, bool found, x70::head_dev *dev, const x70v2_extra &extra);

	// session log: every tick, up to 30 a second
	FILE *session = nullptr;
	double session_next = 0.0;
	static constexpr double SESSION_IDLE_AFTER = 120.0, SESSION_IDLE_STEP = 10.0; // s (session_write)
	double session_link_t = -1.0,
	       session_idle_next = 0.0; // when the head answered last; the next row while it does not
	bool session_failed = false;
	long session_rows = 0;
	std::string session_stamp; // "session 2026-12-07 10-31-07": the event log is "<stamp>.events.csv"
	void session_open(double now);
	void session_write(double now, const x70v2_extra &extra, int presenter_state);

	// ---- telemetry: the event log and the recording's subtitles (x70-telemetry.hpp)
	x70::event_inbox inbox;
	double t_now = 0.0; // this tick's time (for what is said from inside it)
	double wall0 = 0.0; // the wall clock (s since 1970) at plugin time t_wall0
	double t_wall0 = 0.0;
	FILE *events = nullptr;
	long events_rows = 0;
	std::vector<x70::tel_event> events_wait; // said before the event log could be opened
	x70::subtitle_track srt;
	FILE *srt_f = nullptr;
	std::string srt_path;
	// Say it: in the event log (and the subtitles), and in the OBS log when log_level >= 0 (prefixed "X70: ").
	void say(int who, const char *what, int log_level, const char *fmt, ...)
#ifdef __GNUC__
		__attribute__((format(printf, 5, 6)))
#endif
		;
	void tel(const x70::tel_event &e);
	void tel_notes(double now);
	void srt_open(const std::string &video, double t0, double paused, double now);
	void srt_close(double now);
	void srt_tick(double now);
	std::string state_line() const;
	std::string clock_text(double t) const;
	// what the telemetry watches for changes (each change is an event)
	int tel_link = -1, tel_protocol = -1, tel_hs[2] = {-1, -1}, tel_pt = -1, tel_status = -1;
	unsigned tel_flags = 0;
	double tel_flag_t[32] = {0};
	// values of this tick for the session row (set in tick_drive)
	struct row_s
	{
		bool pt_ok = false;
		float pt_x0 = 0, pt_y0 = 0, pt_x1 = 0, pt_y1 = 0;
		bool precise = false, head_cut = false, paused = false;
		int hs[2] = {-1, -1};
		int head_flags = -1;
		float subj_age = 0, gm_dy = 0;
		double gm_t = 0;
		int status_id = 0;
		bool link_up = false;
		float sent_vpan = 0;      // the pan speed sent to the head (the law's, eased or held)
		float shot_w = 0;         // how much of the smooth shot's answer is used now
		float report_age_ms = -1; // how old the head's newest report is (a spell without reports: it grows)
	} row;

	// ---- does each axis move the picture the right way? (see check_directions)
	int tilt_dir_score = 0, pan_dir_score = 0;
	double dir_check_t = 0.0;
	float dir_last_ratio[2] = {0, 0};  // the last answer of each axis (1 right, -1 reversed, 0 none)
	double dir_ev_t[2] = {-1e9, -1e9}; // when each axis last gave an answer
	// wrong-way stretches that make an axis reversed: 2, or 4 once someone said it turns the right way ("Tilt is
	// fine" on the dock: a close shot can make the picture look as if it slid the wrong way)
	int dir_need[2] = {2, 2};
	void check_directions(double now);
};
