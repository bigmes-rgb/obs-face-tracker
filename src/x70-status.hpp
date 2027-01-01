#pragma once
// What the X70 tracking is doing, in plain English, for everyone watching: the Face Tracker dock in OBS, the filter's
// window, and the head's phone pages (the plugin sends the status code to the head; the pages carry the same words).
//
// One headline (what the camera is doing), one detail line (why, and what to do about it), a colour, and where it
// helps a direction, a countdown or a progress bar. The colours follow the convention of broadcast auto-trackers
// (Sony's PTZ Auto Framing highlights its state whenever it is not tracking; OBSBOT and others use green for "locked
// on", yellow for "lost"):
//   green  = following him, all well;   amber = not following right now (waiting, held, learning) - nothing wrong;
//   red    = something needs fixing;    grey  = tracking switched off.
// No dependency on OBS: tests/test-x70-v2.cpp checks the states through a whole simulated service.
//
// The phone pages (x70-head pages.h, function trkWords) carry a copy of the words of this table, keyed by the same
// numbers: keep the two in step.

#include <cstdint>
#include <string>

namespace x70 {

enum class status_level : uint8_t { off = 0, good = 1, attention = 2, problem = 3 };

enum status_id : uint8_t {
	st_none = 0,
	st_no_head = 1,     // red: no answer from the camera
	st_head_old = 2,    // amber: an X70 head without protocol 2 (older tracking in use)
	st_head_setup = 3,  // red: the head does not know its gear ratios
	st_learning = 4,    // amber: not calibrated yet (older tracking in use meanwhile)
	st_calibrating = 5, // amber: the Calibrate button's moves (progress)
	st_other_cam = 6,   // green: another make of camera (the older tracking)
	st_framed = 10,     // green: on him, holding steady
	st_following = 11,  // green: following him (direction)
	st_settling = 12,   // green: coming to rest
	st_reframing = 13,  // green: easing back to frame him
	st_pursuing = 14,   // green: turning after him (direction)
	st_coasting = 20,   // amber: lost sight of him for a moment
	st_lost = 21,       // amber: lost him (countdown in automatic mode)
	st_nobody = 22,     // amber: nobody chosen
	st_driving = 30,    // amber: the joystick has the camera
	st_preset = 31,     // amber: going to a preset
	st_offair = 32,     // amber: another camera is on air (countdown)
	st_paused = 33,     // amber: paused in OBS
	st_blocked = 40,    // amber: tracking switched off on the joystick box or head page
	st_motors_off = 41, // red: the head's motors are off
	st_off = 50,        // grey: the filter is switched off
};

// What the tracker knows this tick.
struct status_in
{
	bool device = true;   // a camera is configured
	bool link_up = false; // the camera answers
	int protocol = 0;     // 0 not an X70 head, 1 older X70 head, 2 protocol 2
	bool gears = true;    // the head knows its gear ratios
	bool motors = true;   // the head's motors are on
	bool tracking = true; // tracking allowed on the head / joystick box
	int held_reason = 0;  // as x70v2_state::out_s::held_reason
	bool calibrated = false, delay_known = false, play_known = false, automatic = false;
	bool calibrating = false;  // the button's moves, or working out their result
	float cal_progress = 0.0f; // 0..1
	float offair_left = 0.0f;  // s left of the "not on air" hold
	bool paused = false;
	int presenter = 0;     // presenter_tracker::state_e: 0 search, 1 locked, 2 coast, 3 lost
	bool manual = false;   // the operator chooses the person (LOCK)
	float lost_for = 0.0f; // s since he was lost
	float lock_hold = 10.0f;
	int pan_mode = 0;                        // x70::pan_mode
	int tilt_mode = 0;                       // x70::tilt_mode
	float subj_vpan = 0.0f, cam_vpan = 0.0f; // degrees / s, + = right
	float width_deg = 0.0f, delay_s = 0.0f, play_deg = 0.0f;
	int people = 0;
	bool enabled = true; // the filter is switched on
};

struct status
{
	status_id id = st_none;
	status_level level = status_level::off;
	int dir = 0;        // -1 left, +1 right (as seen in the picture), 0 none
	int countdown = -1; // s, -1 none
	int progress = -1;  // %, -1 none
	bool tilt_moving = false;
	uint8_t cal_flags = 0; // 1 calibrated, 2 delay known, 4 gear play known, 8 automatic
	float width_deg = 0.0f, delay_s = 0.0f, play_deg = 0.0f;
	int people = 0;
};

status make_status(const status_in &in);
// The words: headline, detail, and a short line about the calibration (empty when there is nothing to say).
void status_words(const status &st, std::string &headline, std::string &detail, std::string &calibration);
const char *level_name(status_level l); // "off", "good", "attention", "problem"

} // namespace x70
