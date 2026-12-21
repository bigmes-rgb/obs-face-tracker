#pragma once

#include <vector>
#include <deque>
#include "helper.hpp"

namespace x70brain {
class v2_handle;
}
struct x70_shake_state; // the shake test asked for from the X70 Head window (face-tracker-ptz.cpp)
struct x70_ui_state;    // what the dock shows for a moment after Calibrate or Record was pressed (face-tracker-ptz.cpp)
struct x70_follow_host; // who is followed, and the answer to LOCK and Release (follow-state.hpp, face-tracker-ptz.cpp)
struct x70_wide_host;   // the wide shot while the person is out of sight (wide-fallback.hpp, face-tracker-ptz.cpp)

struct face_tracker_ptz
{
	obs_source_t *context;
	uint32_t known_width;
	uint32_t known_height;
	bool rendered;
	uint64_t track_interval_ns; // minimum time between frames handed to the detector/trackers; 0 = every frame
	uint64_t last_stage_ns;
	uint64_t last_frame_ns; // the camera's newest picture came in then (filter_video); 0 = none yet
	uint64_t frame_gap_ns;  // the camera's pictures have been missing for this long (0 = they are coming)
	uint64_t head_moved_ns; // the head was last seen turning then, whoever turned it (tracking, joystick, a preset)
	uint32_t diag_width, diag_height;
	float diag_scale;
	bool is_active;

	video_scaler_t *scaler;
	uint8_t *scaler_buffer;
	struct video_scale_info scaler_src_info;
	struct video_scale_info scaler_dst_info;

	f3 detect_err;
	bool face_found, face_found_last;

	class ft_manager_for_ftptz *ftm;
	class frame_worker *fw; // scales the frames off OBS's video thread (created with the first frame)
	x70brain::v2_handle *v2; // X70 head protocol 2: stage estimator, operator law, calibration (in the tracking core)
	struct x70_ui_state *ui;        // the buttons' answers for the dock and the filter's window
	struct x70_shake_state *shake;  // the shake test (x70-shake-test.hpp)
	struct x70_tel_host *tel;       // telemetry: what a person or OBS did, for the tracking's event log
	struct x70_follow_host *follow; // who is followed; LOCK and Release and their answers
	struct x70_wide_host *wide;     // the wide scene while the person is out of sight

	float track_z, track_x, track_y;

	float kp_x, kp_y, kp_z;
	f3 ki;
	f3 klpf;
	f3 tlpf;
	f3 e_deadband, e_nonlinear; // deadband and nonlinear amount for error input
	// Zone framing: the camera rests while the presenter is inside the rest zone around the target point. When
	// they leave it, the camera brings them back to the middle (inside the small settle zone) and rests again.
	bool zone_mode;
	float zone_x, zone_y;    // half size of the rest zone, as a fraction of the picture width / height
	bool zone_moving[2];     // pan, tilt: currently following
	float zone_anticipation; // 0 = follow after the person, 1 = move with the person
	float zone_cmd[2];       // what is being asked of the head, as an equivalent position error in pixels
	float zone_rate[2];      // how fast the camera itself is believed to be sweeping the picture, px/s
	float zone_v[2];         // the person's own speed (camera motion taken out), px/s
	float zone_fast_s[2];    // for how long the person has been walking
	float zone_cmd_lag[2];   // zone_cmd, delayed the way the head eases into a speed
	float zone_gain[2]; // how strongly the head really answers, compared with what the settings assume (learned)
	uint64_t zone_gain_log_ns;
	// The picture does not follow the head (another camera is on the program feed, say): time it has been so,
	// how long tracking still holds, and how long the next hold will be (doubling while it repeats).
	float notlive_t, notlive_left, notlive_next;
	f3 filter_int;
	f3 filter_lpf;
	float f_att_int;
	int u[3];
	float u_linear[3];
	float ptz_query[3];
	uint64_t face_found_last_ns;
	int face_lost_preset_sent;

	int face_lost_preset_timeout_ms;
	int face_lost_ptz_preset;
	int face_lost_zoomout_timeout_ms;

	bool debug_faces;
	bool debug_notrack;
	bool debug_always_show;
	FILE *debug_data_tracker;
	FILE *debug_data_error;
	FILE *debug_data_control;
	char *debug_data_tracker_last;
	char *debug_data_error_last;
	char *debug_data_control_last;

	char *ptz_type;

	bool is_paused;
	bool paused_by_preset; // paused because a preset was recalled in the dock or window: LOCK resumes
	obs_hotkey_pair_id hotkey_pause;
	obs_hotkey_id hotkey_reset;
	obs_hotkey_id hotkey_lock;
	long long lock_request_seen;    // last value of the "lock_request" setting (changed by the phone page)
	long long cal_request_seen;     // last value of the "calibrate_request" setting (changed by the phone page)
	long long release_request_seen; // last value of the "release_request" setting (changed by the phone page)
	float zone_strength;            // how firmly the person is brought back to the middle (1 = normal)
	float search_pct[4];            // search area: share of the picture ignored on the left, right, top, bottom (%)
	float pursuit_s;                // keep turning this long after the person walks out of the picture
	float zone_last_x[2];           // where the person was, relative to the target point, when last seen (px)
	float zone_pursuit_left;        // seconds of pursuit remaining
	float zone_pursuit_cmd;
	bool pan_only;                   // tilt is left where the operator put it
	float lead_frac;                 // lead room when walking, as a fraction of the picture width
	float zone_lead;                 // lead room in use right now, px (eases in and out)
	float zone_xf[2], zone_xd[2];    // the framing error, smoothed, and its rate of change
	float zone_out[2], zone_walk[2]; // time spent outside the tolerance box; time spent at a walking pace
	float zone_u[2], zone_ud[2];     // the picture speed being asked for, eased, and its rate of change

	// What happened in the last minute, written to the OBS log as one "X70-STATS" line for tuning afterwards.
	struct stats_s
	{
		float t = 0;                      // seconds covered
		float t_seen = 0;                 // presenter in view
		float t_moving = 0;               // camera turning
		float t_pose = 0;                 // head taken from the body pose
		float off_sum = 0, off_max = 0;   // how far from the framing point, share of the picture width
		float v_max = 0;                  // fastest the presenter moved, share of the width per second
		float cmd_max = 0;                // strongest turn asked of the head
		int lost = 0, chased = 0;         // times lost; times followed out of the picture
		int lost_edge = 0, lost_fast = 0; // lost near the side of the picture; lost while walking
		float gone = 0, gone_max = 0;     // how long the current / the longest absence lasted
		int people_max = 0;
		float t_held = 0;       // the head did not obey: blocked, joystick in hand, motors off, preset
		float t_seen_held = 0;  // of t_seen, while held (not counted in how far off the framing was)
		int notlive = 0;        // times the picture did not follow the head
		float t_follow = 0;     // the follower moved the presenter between looks
		int follow_starts0 = 0; // the follower's start count when this minute began
	} stats;
};
