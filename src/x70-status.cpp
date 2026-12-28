#include "x70-status.hpp"
#include <cmath>
#include <cstdio>

namespace x70 {

// pan_mode / tilt_mode as in x70-framing-law.hpp (kept as numbers here so this file stands alone)
enum { pm_rest = 0, pm_follow = 1, pm_hold = 2, pm_reframe = 3, pm_pursue = 4 };
enum { tm_rest = 0 };

status make_status(const status_in &in)
{
	status st;
	st.cal_flags = (uint8_t)((in.calibrated ? 1 : 0) | (in.delay_known ? 2 : 0) | (in.play_known ? 4 : 0) |
				 (in.automatic ? 8 : 0));
	st.width_deg = in.width_deg;
	st.delay_s = in.delay_s;
	st.play_deg = in.play_deg;
	st.people = in.people;
	auto set = [&st](status_id id, status_level l) {
		st.id = id;
		st.level = l;
	};
	if (!in.enabled) {
		set(st_off, status_level::off);
		return st;
	}
	if (!in.device || !in.link_up) {
		set(st_no_head, status_level::problem);
		return st;
	}
	if (in.protocol == 0) {
		set(st_other_cam, status_level::good);
		return st;
	}
	if (in.protocol == 1) {
		set(st_head_old, status_level::attention);
		return st;
	}
	if (!in.gears) {
		set(st_head_setup, status_level::problem);
		return st;
	}
	if (!in.motors || in.held_reason == 4) {
		set(st_motors_off, status_level::problem);
		return st;
	}
	if (!in.tracking || in.held_reason == 1) {
		// (amber: somebody switched it off on purpose, nothing is broken)
		set(st_blocked, status_level::attention);
		return st;
	}
	if (in.calibrating) {
		set(st_calibrating, status_level::attention);
		st.progress = (int)std::lround(100.0f * std::fmax(0.0f, std::fmin(1.0f, in.cal_progress)));
		return st;
	}
	if (in.held_reason == 2) {
		set(st_driving, status_level::attention);
		return st;
	}
	if (in.held_reason == 5) {
		set(st_preset, status_level::attention);
		return st;
	}
	if (in.offair_left > 0.0f || in.held_reason == 6) {
		set(st_offair, status_level::attention);
		st.countdown = (int)std::ceil(std::fmax(0.0f, in.offair_left));
		return st;
	}
	if (in.paused || in.held_reason == 7) {
		set(st_paused, status_level::attention);
		return st;
	}
	if (!in.calibrated) {
		set(st_learning, status_level::attention);
		return st;
	}
	// Turning after him (he walked out of the picture while followed): said while the camera turns, whatever the
	// presenter tracker calls him meanwhile ("Lost him: holding the shot" showed while it turned 6 degrees a second)
	if (in.pan_mode == pm_pursue) {
		set(st_pursuing, status_level::good);
		st.dir = in.cam_vpan >= 0.0f ? 1 : -1;
		return st;
	}
	if (in.presenter == 0) {
		set(st_nobody, status_level::attention);
		return st;
	}
	if (in.presenter == 3) {
		set(st_lost, status_level::attention);
		if (!in.manual)
			st.countdown = (int)std::ceil(std::fmax(0.0f, in.lock_hold - in.lost_for));
		return st;
	}
	if (in.presenter == 2) {
		set(st_coasting, status_level::attention);
		return st;
	}
	st.tilt_moving = in.tilt_mode != tm_rest;
	switch (in.pan_mode) {
	case pm_follow:
		set(st_following, status_level::good);
		st.dir = in.subj_vpan > 0.0f ? 1 : (in.subj_vpan < 0.0f ? -1 : (in.cam_vpan >= 0.0f ? 1 : -1));
		break;
	case pm_hold:
		set(st_settling, status_level::good);
		break;
	case pm_reframe:
		set(st_reframing, status_level::good);
		break;
	default:
		set(st_framed, status_level::good);
		break;
	}
	return st;
}

const char *level_name(status_level l)
{
	switch (l) {
	case status_level::good:
		return "good";
	case status_level::attention:
		return "attention";
	case status_level::problem:
		return "problem";
	default:
		return "off";
	}
}

void status_words(const status &st, std::string &headline, std::string &detail, std::string &calibration)
{
	char h[160] = "", d[320] = "";
	const char *side = st.dir < 0 ? "left" : "right";
	switch (st.id) {
	case st_off:
		snprintf(h, sizeof h, "Tracking is off");
		snprintf(d, sizeof d, "The Face Tracker filter is switched off. The camera stays where it is.");
		break;
	case st_no_head:
		snprintf(h, sizeof h, "No camera connection");
		snprintf(d, sizeof d,
			 "OBS cannot reach the camera. Check that the X70 head has power and is on the Wi-Fi, and the "
			 "address under \"5. Connection to the head\" in the filter's properties.");
		break;
	case st_other_cam:
		snprintf(h, sizeof h, "Following with the standard camera control");
		snprintf(d, sizeof d, "This camera is not an X70 head, so the earlier tracking drives it.");
		break;
	case st_head_old:
		snprintf(h, sizeof h, "Update the head for the new tracking");
		snprintf(d, sizeof d,
			 "The head runs older software, so the earlier tracking is in use. On the head's page: System, "
			 "Update both.");
		break;
	case st_head_setup:
		snprintf(h, sizeof h, "The head is not set up yet");
		snprintf(
			d, sizeof d,
			"It does not know its gear ratios, so it cannot turn by exact degrees. Run the guided setup on "
			"the head's page.");
		break;
	case st_learning:
		snprintf(h, sizeof h, "Getting to know the camera");
		snprintf(d, sizeof d,
			 "With the X70 on air, move it slowly a few degrees with the joystick and back, or press "
			 "Calibrate now. The earlier tracking follows him until then.");
		break;
	case st_calibrating:
		snprintf(h, sizeof h, "Calibrating: %d%%", st.progress < 0 ? 0 : st.progress);
		snprintf(d, sizeof d,
			 "The camera turns a few degrees and comes back (about 10 seconds). Keep people from walking "
			 "through the picture.");
		break;
	case st_framed:
		snprintf(h, sizeof h, "On him, holding steady");
		snprintf(d, sizeof d,
			 "He is inside the comfort box, so the camera keeps still while he stands, sways or gestures.");
		break;
	case st_following:
		snprintf(h, sizeof h, "Following him %s", st.dir < 0 ? "\xe2\x86\x90" : "\xe2\x86\x92");
		snprintf(d, sizeof d,
			 "He is walking to the %s. The camera moves with him and keeps a little room in front of him.",
			 side);
		break;
	case st_settling:
		snprintf(h, sizeof h, "Coming to rest");
		snprintf(d, sizeof d, "He stopped, so the camera eases to a stop.");
		break;
	case st_reframing:
		snprintf(h, sizeof h, "Easing back to frame him");
		snprintf(d, sizeof d,
			 "He has stood off-centre for a few seconds, so the camera makes one slow, gentle correction.");
		break;
	case st_pursuing:
		snprintf(h, sizeof h, "Turning after him %s", st.dir < 0 ? "\xe2\x86\x90" : "\xe2\x86\x92");
		snprintf(
			d, sizeof d,
			"He walked out of the picture to the %s. The camera turns that way for up to 2 seconds to find "
			"him.",
			side);
		break;
	case st_coasting:
		snprintf(h, sizeof h, "Lost sight of him for a moment");
		snprintf(d, sizeof d,
			 "The camera keeps the shot where he was and picks him up again as soon as he is seen.");
		break;
	case st_lost:
		snprintf(h, sizeof h, "Lost him: holding the shot");
		if (st.countdown >= 0)
			snprintf(d, sizeof d,
				 "If he is not seen again within %d s, the camera follows the biggest person on stage. "
				 "To choose, put the yellow cross on him and press LOCK.",
				 st.countdown);
		else
			snprintf(
				d, sizeof d,
				"Waiting for him to come back. To follow him again now, put the yellow cross on him and "
				"press LOCK.");
		break;
	case st_nobody:
		snprintf(h, sizeof h, "Following nobody");
		snprintf(d, sizeof d,
			 "Put the yellow cross on him and press LOCK, or set \"Choosing the person\" to Automatic.");
		break;
	case st_driving:
		snprintf(h, sizeof h, "You are driving");
		snprintf(d, sizeof d,
			 "The joystick has the camera. Tracking takes over again 3 seconds after you let go.");
		break;
	case st_preset:
		snprintf(h, sizeof h, "Going to a preset");
		snprintf(d, sizeof d, "Tracking takes over again when the camera gets there.");
		break;
	case st_offair:
		snprintf(h, sizeof h, "Waiting: another camera is on air");
		snprintf(
			d, sizeof d,
			"The tracker sees the switcher's program, which is not the X70 right now, so it holds still. It "
			"looks again when the countdown ends.");
		break;
	case st_paused:
		snprintf(h, sizeof h, "Paused");
		snprintf(d, sizeof d, "Tracking is paused. Press Resume in the Face Tracker dock to carry on.");
		break;
	case st_blocked:
		snprintf(h, sizeof h, "Tracking off (joystick or head)");
		snprintf(d, sizeof d,
			 "Switch it back on where it was switched off: the button on the joystick box, or \"Follow the "
			 "presenter\" in the X70 Head window. The joystick still drives the camera.");
		break;
	case st_motors_off:
		snprintf(h, sizeof h, "The motors are off");
		snprintf(d, sizeof d, "Switch the motors on, on the head's page.");
		break;
	default:
		snprintf(h, sizeof h, "Starting");
		snprintf(d, sizeof d, "Waiting for the first pictures and the camera's answer.");
		break;
	}
	headline = h;
	detail = d;
	calibration.clear();
	if (st.cal_flags & 1) {
		char c[200];
		snprintf(
			c, sizeof c,
			"Picture %.1f\xc2\xb0 wide \xc2\xb7 video delay %.0f ms \xc2\xb7 gear play %.2f\xc2\xb0 (%s)%s",
			st.width_deg, 1000.0f * st.delay_s, st.play_deg,
			(st.cal_flags & 8) ? "measured from its own movement" : "measured by the button",
			(st.cal_flags & 6) == 6 ? ""
						: ". Still learning: turn it one way and back once with the joystick.");
		calibration = c;
	}
}

} // namespace x70
