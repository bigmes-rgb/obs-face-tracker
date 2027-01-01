#pragma once
// The "operator": decides how fast the X70 head should turn, the way a skilled camera operator frames a preacher.
//
// Pan works in four states:
//   REST     the camera is still. Sway, gestures and single steps that keep him comfortably framed are ignored.
//   FOLLOW   he is really travelling and heading out of the comfort box (or is already far out): the camera turns at
//            his speed on the stage, plus a gentle trim toward the framing point with lead room in front of him.
//   HOLD     he has stopped: the camera brakes on the head's own profile and stays where it is. Nothing is
//            re-centred while he stands inside the comfort box.
//   REFRAME  he has stood outside the comfort box for a while: one slow, eased move brings him back.
// Tilt stays still inside a band around the chosen headroom; it moves slowly when he stays outside the band, and at
// once only when his head is about to leave the picture.
//
// Everything is in degrees of the head's own angles (see x70-stage-estimator.hpp) and scaled by the picture's size
// in degrees, so the same settings behave the same at any zoom. No dependency on OBS: tested in tests/.

#include "x70-motion-profile.hpp"

namespace x70 {

// Turning after someone who walked out of the picture is driving blind: it goes at his own pace (never at the speed
// the camera was catching up with), and no further than this share of the picture's width.
static constexpr float PURSUE_W = 0.6f;
// ... and only for someone who was walking that way: this share of the body height a second, at least
static constexpr float PURSUE_PACE = 0.1f;
// A head slower to act than the one the law was tuned with (law_input::head_lag) is allowed for up to this much, s
static constexpr float HEAD_LAG_MAX = 0.25f;
// ... the trim then gentler, as for a reaction time of REACT0 s grown by the head's lag
static constexpr float REACT0 = 0.5f;
// Found again (after a loss, a hold, a start): the camera turns at most REACQUIRE_V of the picture's width a second
// for the first REACQUIRE_S s, while the estimate settles on the first sightings
static constexpr float REACQUIRE_S = 0.5f, REACQUIRE_V = 0.35f;

enum class pan_mode { rest = 0, follow, hold, reframe, pursue };
enum class tilt_mode { rest = 0, reframe, follow, must };

struct law_settings
{
	// framing
	float frame_x = 0.5f;     // where the aim point (body core) sits, share of the width from the left
	float headroom = 0.12f;   // top of the head, share of the height from the top
	float lead = 0.05f;       // lead room while walking, share of the width
	float comfort = 0.10f;    // comfort box half-width, share of the width (Small 0.06, Medium 0.10, Large 0.16)
	float tilt_band = 0.06f;  // tilt rests while the head top is within this share of the height of its place
	bool pan_only = false;    // tilt is left where the operator put it
	bool tilt_locked = false; // tilt moves only to keep the head in the picture
	// feel (shares of the picture width per second; see feel_calm / feel_normal / feel_lively)
	float accel = 0.7f, decel = 1.2f, jerk = 4.0f; // head profile, widths/s^2, widths/s^2, widths/s^3
	float kp = 1.3f;                               // 1/s: trim toward the framing point while following
	// Following at his pace, steadily (6 Dec 2026: at a 9 degree picture the camera surged one or two times a second,
	// with every step he took). The camera turns at his speed over the last second; it slows with him at once only
	// when his speed over the last quarter second falls below pace_stop of that (he is stopping). The trim leaves the
	// first trim_dead of the comfort box alone, and changes of speed while following are eased over cmd_tau.
	float pace_stop = 0.5f;
	float trim_dead = 0.3f;  // share of the comfort box half-width
	float cmd_tau = 0.3f;    // s
	float v_on = 0.22f;      // body heights / s: travelling
	float t_on = 0.12f;      // s of travelling, same direction, before following
	float disp = 0.10f;      // body heights he must have moved from where he stood
	float horizon = 0.3f;    // s: following starts if where he is heading leaves the comfort box
	float start_frac = 0.6f; // ... and he is already this far toward its edge (a single step stops short)
	float confirm = 0.1f;    // s the way out must hold before following starts
	// ... and heading this far beyond it (in comfort box half-widths); otherwise following starts when he reaches
	// the edge of the box
	float heading_far = 1.5f;
	float v_off = 0.10f; // body heights / s: stopped
	float t_off = 0.15f; // s below that before the camera stops
	// A move starts gently, and may be as quick as it needs to be only once he has really travelled: the camera's top
	// speed grows from glide_v to walk_v while he gets from glide_dist to walk_dist body heights from where he stood
	// (or from glide_far to walk_far of the width off the framing point). (27 Dec 2026, a preacher at the podium: 114
	// of 198 moves were a lean or a shift of his weight, each with a quick move there and often another one back.)
	float glide_v = 0.08f, walk_v = 0.40f;       // widths / s (glide_v 0: every move as quick as it likes)
	float glide_dist = 0.33f, walk_dist = 0.70f; // body heights
	float glide_far = 0.13f, walk_far = 0.26f;   // share of the width
	float far_off = 0.30f;                       // share of the width off the framing point: follow at once
	float reframe_after = 2.5f;                  // s outside the comfort box, standing, before a reframe
	float drift_dist = 0.15f;    // body heights he keeps going, slowly, once outside the comfort box: followed
	float walk_grace = 0.6f;     // s after his walk the camera still never swings back (the wobble at its end)
	float reframe_speed = 0.04f; // widths / s, the speed of a reframe
	float v_max = 0.9f;          // widths / s, never faster than this
	float pursuit = 2.0f;        // s to keep turning when he walks out of the picture while followed
	float lookahead = 0.10f;     // s: the head needs about this long to act on a command
	// Predictive feel: once the rules below decide the camera moves, a planner chooses the pan speed and where the
	// move ends (model predictive control). Every frame it tries head speeds,
	// rolls the head's own motion profile forward plan_horizon seconds against where he will be (his speed, fading
	// over plan_tau: walks on a stage are short, so the camera plans to arrive where he stops), and keeps the speed
	// whose path frames him best. His offset costs little inside the comfort box and a lot outside it; starting to
	// move (plan_start) and changing speed (plan_change) cost a little, so a sway is not worth a move. Measured on the
	// 29 Nov sermon (54 min, 314 walks), at the same camera activity it frames him better than the rules below.
	bool predictive = false;
	float plan_tau = 0.4f, plan_horizon = 1.2f, plan_start = 0.006f, plan_centre = 0.3f, plan_change = 0.5f,
	      plan_effort = 0.002f;
	float plan_end = 0.0f; // weight of where a move ends: near the framing point (0.3 of the comfort box); off: it
			       // kept the camera creeping after he stopped
	// The operator's hand (Lively; hand_k 0: off). The rules above decide: wait, then go. That is late on a small move,
	// and quick when it goes. Whether a move is a lean or the start of a walk cannot be told in its first third of a
	// second (27 Dec 2026, eight recordings: his speed, how far he is from his usual place, and hips against shoulders
	// together find a lean 60 to 70 times in 100), and an operator does not guess either: he sets off softly at once,
	// commits as it becomes a real move, and lets it run out when the man comes back by himself.
	// So the pan speed is one smooth motion from two pulls, eased twice: how far off he is (hand_k; next to nothing
	// near the framing point, half of it at the edge of the comfort box), and his own speed, as far as he has really left
	// his place.
	float hand_k = 0.0f;                       // 1/s: the pull of being off
	float hand_ff = 0.4f;                      // share of his speed taken on, once he has left his place ...
	float hand_near = 0.06f, hand_far = 0.62f; // ... none and all of it at this many body heights from there
	float hand_place = 8.0f;                   // s his place is averaged over
	float hand_up = 0.4f, hand_down = 0.15f;   // s his speed is averaged over as he gets faster, and slower
	float hand_wait = 1.0f;                    // s: he is on his way back and there within about this: let him
	float hand_min = 0.02f;                    // widths / s: a pull below this starts nothing
	float hand_rate = 9.0f;                    // 1/s: how quickly the hand follows the pulls (each of two easings)
	float tilt_reframe_speed = 0.025f;         // heights / s
	float tilt_reframe_after = 2.0f;           // s outside the band before a tilt reframe
};

void feel_calm(law_settings &s);
void feel_normal(law_settings &s);
void feel_lively(law_settings &s);
void feel_predictive(law_settings &s); // Normal, with the planner choosing the pan speed

// Where the middle of his face belongs, share of the height from the top: the headroom chosen, but never so high that the
// crown of his head comes closer to the edge than CROWN_ROOM. The closer the shot, the bigger the head: with "Tight"
// (18 %) and a head-and-hips shot the crown stood 3 % from the edge, and every nod touched it (27 Dec 2026).
// crown: how far the crown is above the middle of the face, share of the height (0: not known)
static constexpr float CROWN_ROOM = 0.07f;
inline float head_place(float headroom, float crown)
{
	const float need = crown > 0.0f ? crown + CROWN_ROOM : 0.0f;
	return headroom > need ? headroom : need < 0.45f ? need : 0.45f;
}

struct law_input
{
	double t = 0.0;               // now, s
	bool found = false;           // presenter followed
	float subj_pan = 0.0f;        // his aim point (body core) now, degrees (estimate moved forward to now)
	float subj_vpan = 0.0f;       // his stage speed, degrees / s (smooth)
	float subj_vpan_quick = 0.0f; // his stage speed over the last quarter second (quick to show a stop)
	float subj_vpan_pace = 0.0f;  // his pace: his stage speed over the last second (the camera follows this)
	float subj_age =
		0.0f; // s since the picture of the newest measurement was taken (subj_pan is moved forward by it)
	float subj_head = 0.0f; // his head top now, degrees (tilt axis)
	float subj_vtilt = 0.0f;
	float body_deg = 1.0f; // his body box height, degrees
	bool head_cut = false; // the body box touches the top of the picture: the head is at or past the edge
	float cam_pan = 0.0f, cam_tilt = 0.0f;      // where the head points now, degrees
	float cam_vpan = 0.0f, cam_vtilt = 0.0f;    // how fast it turns now
	float width_deg = 13.0f, height_deg = 7.3f; // the picture, degrees
	float frame_x_deg = 0.0f; // the framing point's angle from the middle of the picture (from frame_x)
	float head_y_deg = 0.0f;  // the head-top place's angle from the middle of the picture (from headroom)
	bool obeyed = true;       // the head does what it is told (not blocked, joystick not in hand, ...)
	bool precise = true;      // positions come from the per-frame follower (false: detector looks only)
	bool cam_unknown = false; // the head's reports have stopped: where the camera points is not known
	// s more than the law was tuned with that the head takes to act on a speed (the link and the head; measured as it
	// runs, x70-head-lag.hpp; 0 = as tuned)
	float head_lag = 0.0f;
};

struct law_output
{
	float vpan = 0.0f, vtilt = 0.0f; // wanted head speeds, degrees / s
	pan_mode pmode = pan_mode::rest;
	tilt_mode tmode = tilt_mode::rest;
	float err_pan = 0.0f, err_tilt = 0.0f; // degrees off the framing point / headroom place (looked ahead)
	profile_limits pan_lim, tilt_lim;      // the head's profile limits for these speeds, degrees
	bool tilt_unsure = false; // this step: tilt stopped, the head point moved with the camera (not his head)

	// Why (telemetry: the session log and the event log say what decided each step)
	int start_why = 0;   // this step started following: START_* below
	unsigned flags = 0;  // LF_* below
	float pace = 0.0f;   // his pace (his speed over the last second), degrees / s
	float vff = 0.0f;    // following: his speed the camera takes on (his pace, or less while he stops)
	float trim = 0.0f;   // following: the trim toward the framing point (and lead room)
	float v_rule = 0.0f; // the pan speed the rules asked for, before the easing and the planner
};

enum law_start : int {
	START_WALK = 1,  // he walks out of the comfort box (travelling, moved, heading out)
	START_FAR = 2,   // he is far off the framing point
	START_DRIFT = 3, // he drifted slowly out of the comfort box and kept going
	START_SOFT = 4,  // the operator's hand: he moved, and the camera sets off softly with him
};
enum law_flag : unsigned {
	LF_FAST = 1u << 0,          // he travels (faster than v_on, the same way long enough to count)
	LF_HEADING_OUT = 1u << 1,   // ... and is heading out of the comfort box
	LF_MOVED = 1u << 2,         // he moved from where he stood
	LF_DRIFTED = 1u << 3,       // he drifted slowly out of the comfort box and kept going
	LF_STOPPING = 1u << 4,      // following: his speed over the last quarter second says he is stopping
	LF_CATCHING = 1u << 5,      // following because he was far off (the move ends on him)
	LF_NO_SWING_BACK = 1u << 6, // following: a speed back against his walk was refused (stopped instead)
	LF_TURN_BACK = 1u << 7,     // following: turned back to him (it chased a wrong reading, or he turned round)
	LF_AHEAD_BRAKE = 1u << 8,   // following: ahead of him by more than the comfort box: braked at once
	LF_EASED = 1u << 9,         // following: the speed change was eased (cmd_tau)
	LF_TRIM_CAPPED = 1u << 10,  // following: the trim was held to what the head can still brake from
	LF_PLANNED = 1u << 11,      // the planner (Predictive) chose the pan speed
	LF_OUTSIDE = 1u << 12,      // he stands outside the comfort box (the reframe clock runs)
	LF_LOST = 1u << 13,         // not seen this step
	LF_NOT_OURS = 1u << 14,     // the head is not the tracker's (blocked, joystick, preset, ...)
	LF_TILT_HELD = 1u << 15,    // tilt held after a head point that moved with the camera
	LF_HEAD_CUT = 1u << 16,     // tilt: his head is at (or past) the top of the picture
	LF_REACQUIRE = 1u << 17,    // found again just now: the pan speed was held gentle (REACQUIRE_S)
};

class framing_law {
public:
	law_settings set;
	void reset();
	law_output step(const law_input &in, float dt);
	pan_mode mode() const { return pm; }

private:
	float plan_pan(const law_input &in, const profile_limits &lim, float W, float dt);
	float plan_last_u = 0.0f; // the planner's last pan speed
	pan_mode pm = pan_mode::rest;
	tilt_mode tm = tilt_mode::rest;
	float anchor = 0.0f;
	bool anchor_ok = false;
	float on_t = 0.0f, off_t = 0.0f, out_t = 0.0f;
	int dir = 0;
	float rev_t = 0.0f;
	float out_conf = 0.0f;
	float lead_now = 0.0f;
	float pursue_left = 0.0f, pursue_v = 0.0f, pursue_deg = 0.0f;
	float last_vpan = 0.0f;
	float tilt_out_t = 0.0f;
	float tilt_on_t = 0.0f;
	float head_f = 0.0f; // his head height on the stage, averaged, for tilt decisions
	bool tilt_f_ok = false;
	bool was_found = false;
	float last_err = 0.0f;
	float last_pace = 0.0f; // his pace (law_input::subj_vpan_pace) at the last step he was found
	float cmd_prev = 0.0f;  // the pan speed asked for on the last step
	float walk_t = 9.0f;    // s since he last travelled the way the camera follows
	float move_p0 = 0.0f;   // where he stood when the move the camera makes now began, degrees on the stage
	bool gliding = false;   // that move may still be a lean: gently
	// the operator's hand (law_settings::hand_k)
	bool hand_ok = false;  // on; not while catching up with him from far off, and not just after he was found
	bool hand_on = false;  // the camera moves
	float hand_mid = 0.0f; // his place: where he has been lately, degrees on the stage
	float hand_his = 0.0f; // his speed, averaged
	float hand_v = 0.0f, hand_a = 0.0f; // the hand's speed, and how that changes, degrees / s and / s^2
	bool drift_out = false;             // outside the comfort box (not following): watching for a slow drift
	float drift_p0 = 0.0f;              // where he was, on the stage, nearest the box since he left it
	int drift_side = 0;
	bool catching = false; // following because he was far off: brought back near the framing point
	float seen_for = 0.0f; // s he has been found without a break (see REACQUIRE_S)
	float pan_f = 0.0f;    // where he was measured, averaged, for "standing outside the comfort box"
	bool pan_f_ok = false;
	// tilt: the head point must move against the camera while tilt brings a still head back (see step())
	bool tilt_episode = false;
	float tilt_cam0 = 0.0f, tilt_head0 = 0.0f;
	float tilt_hold_t = 0.0f;
	float tilt_together_t = 0.0f;
	int tilt_dir = 0;         // which way tilt moved at the last step
	int must_dir = 0;         // which way tilt last moved at once: +1 up (his head was cut off), -1 down
	bool tilt_pinned = false; // tilt held after the head point stayed pinned at the top while tilt moved up
	float cut_ago = 9.0f;     // s since the body box last touched the top of the picture (head_cut)
};

} // namespace x70
