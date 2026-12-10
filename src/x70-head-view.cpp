#include "x70-head-view.hpp"
#include "x70-status.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace x70head {

static std::string fmt(const char *f, double v)
{
	char b[64];
	snprintf(b, sizeof(b), f, v);
	return b;
}

static std::string num(long v)
{
	return std::to_string(v);
}

// ---------------- the headline ----------------

headline headline_of(const status &s)
{
	headline h;
	const int mv = s.src;
	h.where = "Pan " + s.pos(0, s.pt) + "  \xc2\xb7  Tilt " + s.pos(1, s.tt);
	if (!s.valid) {
		h.text = s.error.empty() ? "Connecting to the head..." : "No connection to the head";
		h.detail = s.error.empty() ? "" : "Trying again. Check that the head is powered and on the Wi-Fi.";
		h.lvl = s.error.empty() ? lv_neutral : lv_problem;
		h.where.clear();
		return h;
	}
	if (!s.answering) {
		h.text = s.ust > 0 ? "The head is restarting to update" : "The head is not answering";
		h.detail = s.ust > 0 ? "This window reconnects by itself."
				     : "Trying again. Check that the head is powered and on the Wi-Fi.";
		h.lvl = s.ust > 0 ? lv_attention : lv_problem;
		return h;
	}
	if (s.ust > 0) {
		h.text = "Updating...";
		h.lvl = lv_attention;
	} else if (!s.on) {
		h.text = "Motors are off";
		h.lvl = lv_problem;
	} else if (mv == 1) {
		h.text = "You are driving";
		h.lvl = lv_attention;
	} else if (mv == 2) {
		h.text = s.trk && s.obs ? "Following the presenter" : "Moving to a preset";
		h.lvl = s.trk && s.obs ? lv_good : lv_neutral;
	} else if (mv == 3) {
		h.text = "Tracking is blocked";
	} else {
		h.text = "Holding still";
	}
	// the tracker's own words while it talks to the head (the head's own state wins while updating, with the motors
	// off, or while someone drives with the stick)
	const long *t = s.ts;
	const bool fresh = t[0] != 0 && t[10] >= 0 && t[10] <= 3000;
	if (fresh && s.ust == 0 && s.on && mv != 1) {
		x70::status st;
		st.id = (x70::status_id)t[0];
		st.level = (x70::status_level)(t[1] & 3);
		st.dir = t[2] == 1 ? -1 : (t[2] == 2 ? 1 : 0);
		st.countdown = t[3] < 255 ? (int)t[3] : -1;
		st.progress = t[4] < 255 ? (int)t[4] : -1;
		st.cal_flags = (uint8_t)(t[5] & 15);
		st.tilt_moving = (t[5] & 16) != 0;
		st.people = (int)t[6];
		st.width_deg = (float)t[7] / 10.0f;
		st.delay_s = (float)t[8] / 1000.0f;
		st.play_deg = (float)t[9] / 100.0f;
		std::string head, detail, cal;
		x70::status_words(st, head, detail, cal);
		h.text = head;
		h.detail = detail;
		h.calibration = cal;
		h.lvl = (int)(t[1] & 3);
		const int id = (int)t[0];
		h.countdown = (id == 32 || id == 21) ? st.countdown : -1;
		h.progress = id == 5 ? st.progress : -1;
		h.moving = id >= 11 && id <= 14;
		// who is followed: the same three states as the dock's LOCK button
		if (id >= 10 && id < 40) {
			const long f = t[5];
			if (f & 128) {
				h.who = "LOCK found nobody";
				h.who_lvl = lv_problem;
			} else if (f & 32) {
				if (id == 22) {
					h.who = "Following nobody";
					h.who_lvl = lv_attention;
				} else {
					h.who = (f & 64) ? "LOCKED \xe2\x9c\x93" : "LOCKED";
					h.who_lvl = lv_good;
				}
			} else {
				h.who = "Automatic";
			}
			if (h.who == h.text)
				h.who.clear();
		}
	} else if (mv == 3) {
		h.detail =
			"OBS is sending moves, and the head ignores them: tracking is switched off on the joystick box "
			"or here.";
	} else if (s.trk && s.obs && mv == 0) {
		h.detail = "Tracking is standing by.";
	}
	return h;
}

// ---------------- health and alerts ----------------

std::vector<check> health(const status &s)
{
	std::vector<check> h;
	const char *g = s.wifi_words();
	if (s.dp && s.dt)
		h.push_back({lv_good, "Motor drivers answering", "", pg_none});
	else
		h.push_back({lv_problem,
			     std::string(s.dp ? "Tilt" : (s.dt ? "Pan" : "Both")) + " motor driver" +
				     (s.dp || s.dt ? " is" : "s are") + " not answering",
			     "Check that the driver board is seated and powered.", pg_diagnostics});
	if (s.on)
		h.push_back({lv_good, "Motors powered and holding", "", pg_none});
	else
		h.push_back({lv_attention, "Motors are switched off", "Switch them on with \"Motors powered\" below.",
			     pg_motors});
	if (s.mv)
		h.push_back(
			{lv_attention, "The motors were off for a while",
			 "If the camera was moved, presets and limits point elsewhere: set the limits again, or say it "
			 "did not move under Presets.",
			 pg_drive});
	if (s.pl && s.tl)
		h.push_back({lv_good, "Travel limits set", "", pg_none});
	else
		h.push_back({lv_attention, "Travel limits not set",
			     "The head is held to a slow, safe speed until they are. The guided setup sets them.",
			     pg_setup});
	if (s.gears_known())
		h.push_back({lv_good, "Gears known", "", pg_none});
	else
		h.push_back({lv_attention, "Gears not known",
			     "Tracking and presets cannot use real angles. The guided setup measures them.", pg_setup});
	if (s.rssi >= -70)
		h.push_back({lv_good, std::string("Wi-Fi signal ") + g, "", pg_none});
	else
		h.push_back({lv_attention, std::string("Wi-Fi signal ") + g,
			     "Move the access point closer, or use the second saved network.", pg_network});
	if (s.jon)
		h.push_back({lv_good, "Joystick box connected (build " + num(s.jfw) + ")", "", pg_none});
	else
		h.push_back({lv_attention, "Joystick box not seen", "Fine if you are not using it.", pg_none});
	if (s.obs)
		h.push_back({lv_good, "OBS connected", "", pg_none});
	else
		h.push_back({lv_attention, "OBS is not talking to the head",
			     "No Face Tracker filter is connected to this head. Check the filter's camera address.",
			     pg_none});
	if (s.blk >= 30)
		h.push_back({lv_good, "Memory healthy (" + num(s.heap) + " KB free)", "", pg_none});
	else
		h.push_back({lv_attention,
			     "Memory is low (" + num(s.heap) + " KB free, largest piece " + num(s.blk) + " KB)",
			     "Restart the head before a service.", pg_none});
	if (s.update_available())
		h.push_back(
			{lv_attention, "Update available: build " + num(s.lat), "On the Updates page.", pg_software});
	else
		h.push_back({lv_good,
			     s.lat < 0 ? "Running build " + num(s.fw) + " (newest not checked yet)"
				       : "Software up to date (build " + num(s.fw) + ")",
			     "", pg_none});
	return h;
}

std::vector<check> alerts(const status &s)
{
	std::vector<check> a;
	if (!s.valid || !s.answering)
		return a;
	if (s.dpw)
		a.push_back({lv_problem,
			     "The device password is still the default, which is published on the internet.",
			     "Change it", pg_network});
	if (!s.dp || !s.dt)
		a.push_back({lv_problem,
			     std::string(s.dp ? "The tilt" : (s.dt ? "The pan" : "Both")) + " motor driver" +
				     (s.dp || s.dt ? " is" : "s are") + " not answering.",
			     "Details", pg_diagnostics});
	const int n = s.setup_done();
	if (n < 6)
		a.push_back({lv_attention,
			     "Setup: " + num(6 - n) + (n == 5 ? " step" : " steps") +
				     " left. The head stays slow and safe until its limits are set.",
			     n ? "Continue" : "Start", pg_setup});
	if (s.update_available())
		a.push_back({lv_attention, "Build " + num(s.lat) + " is ready to install.", "Update", pg_software});
	return a;
}

// ---------------- guided setup ----------------

std::vector<step> steps(const status &s)
{
	std::vector<step> st;
	const std::string sp = s.lm[0] && s.lm[1]   ? s.pos(0, s.lv[0]) + " to " + s.pos(0, s.lv[1])
			       : s.lm[0] || s.lm[1] ? std::string("one end set")
						    : std::string("not set: pan stays slow");
	const std::string tl = s.lm[2] && s.lm[3]   ? s.pos(1, s.lv[2]) + " to " + s.pos(1, s.lv[3])
			       : s.lm[2] || s.lm[3] ? std::string("one end set")
						    : std::string("not set: tilt stays slow");
	st.push_back({"Directions", "Right is right, up is up", (s.sd & 1) != 0});
	st.push_back({"Centre", "Where straight ahead is", (s.sd & 2) != 0});
	st.push_back({"Gears",
		      s.gears_known() ? fmt("%.2f pan, ", s.gp) + fmt("%.2f tilt motor turns per camera turn", s.gt)
				      : std::string("not known: angles and speeds cannot be shown"),
		      s.gears_known()});
	st.push_back({"Left and right limits", sp, s.pl != 0});
	st.push_back({"Up and down limits", tl, s.tl != 0});
	st.push_back({"Movement feel", (s.sd & 4) ? "chosen" : "using the factory values", (s.sd & 4) != 0});
	return st;
}

// ---------------- the stick ----------------

std::string stick_trace(const status &s, float x, float y, int &lvl)
{
	lvl = lv_neutral;
	const bool push = std::fabs(x) > 0.08f || std::fabs(y) > 0.08f;
	auto axis = [&](int i, float v) {
		const int w = s.why[i];
		const char *nm = i ? (v > 0 ? "up" : "down") : (v > 0 ? "right" : "left");
		std::string r;
		if (w == 5 || w == 6) {
			const bool hi = (w == 5) != (s.inv[i] != 0);
			r = std::string("stopped: the ") + (i ? (hi ? "up" : "down") : (hi ? "right" : "left")) +
			    " limit is here (" + s.pos(i, s.lv[i * 2 + (hi ? 1 : 0)]) + ")";
			lvl = lv_problem;
		} else if (w == 1 || w == 7) {
			const double d = s.dps(i, std::fabs(s.vn[i]) * 60.0);
			r = std::string(w == 7 ? "starting " : "moving ") +
			    (s.vn[i] > 0 ? (i ? "up" : "right") : (i ? "down" : "left")) +
			    (std::isnan(d) ? std::string() : fmt(" %.1f\xc2\xb0/s", d));
			if (lvl == lv_neutral)
				lvl = lv_good;
		} else if (w == 3) {
			r = "refused: the motors are off";
			lvl = lv_problem;
		} else if (w == 0) {
			r = "the head sees no command yet";
		} else if (w == 2) {
			r = "no motor on this axis";
		} else if (w == 4) {
			r = "busy driving to a preset";
		}
		return std::string(i ? "Tilt " : "Pan ") + nm + ": " + r;
	};
	if (push) {
		std::string t;
		if (std::fabs(x) > 0.08f)
			t = axis(0, x);
		if (std::fabs(y) > 0.08f)
			t += (t.empty() ? "" : "  \xc2\xb7  ") + axis(1, y);
		return t;
	}
	if (std::fabs(s.sk[2]) > 0.001 || std::fabs(s.sk[3]) > 0.001)
		return "The joystick box is driving";
	if (s.why[0] == 4 || s.why[1] == 4)
		return "Driving to a preset";
	return "";
}

// ---------------- small words ----------------

std::string uptime_words(long up)
{
	if (up < 0)
		up = 0;
	const long h = up / 3600, m = (up / 60) % 60;
	if (h >= 48)
		return num(h / 24) + " days " + num(h % 24) + " h";
	return num(h) + " h " + num(m) + " min";
}

std::string preset_name(const status &s, int i)
{
	if (i < 0 || i > 5)
		return "";
	return s.pn[i].empty() ? "Preset " + num(i + 1) : s.pn[i];
}

bool preset_here(const status &s, int i)
{
	return i >= 0 && i < 6 && s.ps[i] && std::fabs(s.pp[i][0] - s.pt) < 0.02 && std::fabs(s.pp[i][1] - s.tt) < 0.02;
}

bool everything_current(const status &s)
{
	return s.lat > 0 && s.fw >= s.lat && (!s.jon || s.jfw >= s.lat);
}

// ---------------- the update ----------------

void update_watch::start(const status &s, double t)
{
	active = true;
	from = s.fw;
	target = s.lat > 0 ? s.lat : 0;
	box = s.jon != 0;
	t0 = t;
	stage = 1;
	pct = 0;
	tries = 0;
	end = 0;
	head_build = 0;
	why.clear();
	box_state = waiting;
	box_words = box ? "Joystick box: next, after the head" : "Joystick box: not switched on";
	go_pending = false;
}

bool update_watch::go_now(const status &s, double t)
{
	if (!go_pending)
		return false;
	if (t > go_by + 30.0) {
		// asked long ago (the window or dock was hidden meanwhile): never start an update later on its own, perhaps
		// in the middle of a service
		go_pending = false;
		end = 2;
		why = "Update not started: the head kept moving. Press Update again.";
		return false;
	}
	const bool still = s.valid && s.answering && s.src == 0 && std::fabs(s.vn[0]) < 1e-3 &&
			   std::fabs(s.vn[1]) < 1e-3;
	if (!still && t < go_by)
		return false;
	go_pending = false;
	return true;
}

void update_watch::feed(const status &s, double t)
{
	if (!active) {
		if (!(s.valid && s.answering && s.ust > 0))
			return;
		start(s, t); // an update started elsewhere (the head's page, or by itself)
		stage = 2;
	}
	if (!s.answering) { // restarting: the download was nearly done, so it is installing now
		if (end == 0 && stage == 3 && pct >= 95)
			stage = 4;
		if (end == 0 && t - t0 > 360.0) { // an update takes 1 to 2 minutes
			end = 2;
			why = "The head has not answered for 6 minutes. Check that it is switched on and on the Wi-Fi.";
		}
		return;
	}
	if (end == 0) {
		if (s.ust == 1) {
			stage = std::max(stage, 2);
			tries = s.utry;
		} else if (s.ust == 2) {
			stage = 3;
			pct = s.upc;
		} else if (s.ust == 3) {
			stage = 4;
		} else if (s.ust == 4) {
			end = 2;
			why = "The download failed 5 times. The head is going back to the build it had.";
		} else if (s.fw > from || (stage >= 2 && target && s.fw >= target)) {
			stage = 5;
			end = 1;
			head_build = s.fw;
		} else if (stage >= 2 || t - t0 > 30.0) {
			end = 2;
			why = s.msg.empty() ? "The head came back on the same build." : s.msg;
		}
	}
	if (end == 2 && s.ust == 0 && !s.msg.empty())
		why = s.msg;
	// the joystick box follows the head by itself
	const int want = target ? target : head_build;
	if (!box && !s.jon) {
		box_state = waiting;
		box_words = "Joystick box: not switched on";
	} else if (s.jon && want && s.jfw >= want) {
		box_state = done;
		box_words = "Joystick box running build " + num(s.jfw);
	} else if (end != 1) {
		box_state = waiting;
		box_words = "Joystick box: next, after the head";
	} else {
		box_state = t - t0 > 360.0 ? failed : now;
		box_words = s.jon ? "Joystick box: on build " + num(s.jfw) + ", updating now"
				  : "Joystick box: restarting";
	}
}

int update_watch::step_state(int i) const
{
	if (i == 6)
		return box_state;
	if (end == 1 || i < stage)
		return done;
	if (i == stage)
		return end == 2 ? failed : now;
	return waiting;
}

std::string update_watch::title() const
{
	if (end == 1)
		return box_state == now ? "Head done, joystick box next" : "Update finished";
	if (end == 2)
		return "Update did not finish";
	return "Updating the head";
}

std::string update_watch::message(const status &s, double t) const
{
	if (end == 1)
		return box_state == now ? "The joystick box updates by itself now. You can close this." : "";
	if (end == 2)
		return why;
	if (!s.answering)
		return "The head is restarting. This window reconnects by itself.";
	if (t - t0 > 180.0)
		return "This is taking longer than normal. Leave everything powered.";
	return (tries > 1 ? "Try " + num(tries) + " of 5. " : std::string()) +
	       "About a minute for the head, then the joystick box. Nothing else is needed.";
}

int update_watch::percent() const
{
	if (end == 1 || stage > 3)
		return 100;
	return stage == 3 ? pct : 0;
}

} // namespace x70head
