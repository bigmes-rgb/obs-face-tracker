// End-to-end test of the plugin's X70 glue (src/x70-v2.cpp) without OBS: a simulated X70 head (protocol 2, its
// S-curve, the gears' play, angle reports 40 a second), the picture's background shift (with the video delay) and a
// presenter on the stage, seen by the detector 7.5 times a second.
//   1. Not calibrated. An operator moves the camera with the joystick before the service: the plugin must calibrate
//      itself from that movement, with no button, and get the picture width, video delay and gear play right.
//   2. The presenter stands, walks, stands: the plugin drives the head and keeps him framed (the audit's pass
//      conditions); the automatic refinement while tracking keeps the values right; telemetry is written (decision
//      lines, the X70-STATS2 line each minute, the session log).
//   3. Another camera goes on air (the tracker sees the switcher's program): tracking must hold.
//   4. The Calibrate button: the scripted moves, and its result replaces the automatic one.
// Exit code = number of failed checks.
//   test-x70-v2 <folder for the session log>
#ifdef X70_VIA_BRAIN
// built with X70_VIA_BRAIN: the same run through the plugin's handles (x70-brain-host.hpp), and with a brain library
// as the third argument, a switch to it while tracking (as "Update tracking now" does)
#include "../src/x70-brain-host.hpp"
#include "../src/presenter-tracker.hpp" // its states, by name
#include "../src/x70-calibration.hpp"   // VIDEO_DELAY_MIN
#else
#include "../src/x70-v2.hpp"
#endif
#include "../src/x70-motion-profile.hpp"
#include "../src/x70-telemetry.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <dirent.h>
#include <random>
#include <string>
#include <unistd.h>
#include <vector>

extern std::vector<std::string> g_log;

static int failures = 0;
static void check(bool ok, const char *what, double v, const char *cond)
{
	printf("  [%s] %-62s %9.4f   (pass: %s)\n", ok ? " ok " : "FAIL", what, v, cond);
	if (!ok)
		failures++;
}

// With the follower off (detector only) the law is deliberately looser (noisier looks, wider tolerance): framing
// numbers are reported there, not checked; the safety checks (holds off air, no back-and-forth, keeps him) still are.
static bool strict = true;
static void framing(bool ok, const char *what, double v, const char *cond)
{
	if (strict)
		check(ok, what, v, cond);
	else
		printf("  [info] %-62s %9.4f   (with the follower: %s)\n", what, v, cond);
}

static bool logged(const char *text, size_t from = 0)
{
	for (size_t i = from; i < g_log.size(); i++)
		if (g_log[i].find(text) != std::string::npos)
			return true;
	return false;
}

static const float RAD = 3.14159265f / 180.0f;
static const float W = 1920.0f, H = 1080.0f;
static const float HFOV = 13.0f, DELAY = 0.12f, BACK_PAN = 0.30f, BACK_TILT = 0.20f;
static const float F_TRUE = 960.0f / std::tan(0.5f * HFOV * RAD);

// The X70 head as the plugin sees it through the camera link.
class sim_head : public ptz_backend {
public:
	x70::profile_limits lim{8.0f, 14.0f, 60.0f};
	x70::profile_state sp, st;
	float motor_p = 0, motor_t = 0; // the angle the head reports (motor side)
	float cam_p = 0, cam_t = 0;     // where the lens points, after the gears' play
	float want_p = 0, want_t = 0;
	double cmd_t = -10, now = 0, next_report = 0;
	bool joystick = false;
	float joy_p = 0, joy_t = 0;
	std::vector<head_report> pending;

	void set_config(struct obs_data *) override {}
	void set_pantilt_speed(int, int) override {}
	void set_zoom_speed(int) override {}
	void recall_preset(int) override {}
	float get_zoom() override { return 1.0f; }
	int proto = 2; // 1: an X70 head without protocol 2 (or its protocol answer was lost)
	int protocol() override { return proto; }
	bool up = true; // false: it does not answer (switched off)
	bool link_up() override { return up; }
	double told_t = 0;
	int head_state(int) override { return now - told_t > 1.0 ? -1 : joystick ? 2 : 0; } // (silent: not known)
	std::vector<std::pair<double, uint8_t>> trk; // what the tracker told the head it is doing: (time, flags)
	void set_tracker_status(const tracker_status &s) override { trk.push_back({now, s.flags}); }
	// A Wi-Fi spell: no reports from quiet_from to quiet_to; with quiet_cmds the commands are lost too (the head keeps
	// the last one it got, until its deadman)
	double quiet_from = -1.0, quiet_to = -1.0;
	bool quiet_cmds = false;
	// quiet_held: what the link does since the head's replies are filed under the time the head measured them: it
	// asks five times a second through the spell, and when the replies come (all at once, at the end) the plugin gets
	// those reports late, each with its true time
	bool quiet_held = false;
	std::vector<head_report> held;
	double next_held = 0;
	bool quiet(double t) const { return t >= quiet_from && t < quiet_to; }
	void set_speed_deg(float p, float t) override
	{
		if (quiet_cmds && quiet(now))
			return;
		want_p = p;
		want_t = t;
		cmd_t = now;
	}
	void set_profile(float a, float d, float j) override { lim = {a, d, j}; }
	void take_reports(std::vector<head_report> &out) override
	{
		out.swap(pending);
		pending.clear();
	}
	static void play(float motor, float &cam, float b)
	{
		if (motor - cam > 0.5f * b)
			cam = motor - 0.5f * b;
		else if (motor - cam < -0.5f * b)
			cam = motor + 0.5f * b;
	}
	void step(double t, double dt)
	{
		now = t;
		float wp = 0, wt = 0;
		x70::profile_limits l = lim;
		if (joystick) {
			wp = joy_p;
			wt = joy_t;
			l = {10.0f, 15.0f, 60.0f};
		} else if (t - cmd_t < 0.6) { // the head's deadman
			wp = want_p;
			wt = want_t;
		}
		x70::profile_step(sp, wp, l, (float)dt);
		x70::profile_step(st, wt, l, (float)dt);
		motor_p += sp.v * (float)dt;
		motor_t += st.v * (float)dt;
		play(motor_p, cam_p, BACK_PAN);
		play(motor_t, cam_t, BACK_TILT);
		if (t >= next_report && quiet(t)) {
			next_report += 0.025;
			if (quiet_held && t >= next_held) {
				next_held = t + 0.2;
				head_report r;
				r.t = t - 0.004;
				r.pan = motor_p;
				r.tilt = motor_t;
				r.vpan = sp.v;
				r.vtilt = st.v;
				r.st_pan = r.st_tilt = joystick ? 2 : 0;
				r.flags = 0;
				held.push_back(r);
			}
		} else if (t >= next_report) {
			next_report += 0.025;
			pending.insert(pending.end(), held.begin(), held.end());
			held.clear();
			head_report r;
			r.t = t -
			      0.004; // measured a little before the plugin has it (the link puts it on the plugin's clock)
			r.pan = motor_p;
			r.tilt = motor_t;
			r.vpan = sp.v;
			r.vtilt = st.v;
			r.st_pan = r.st_tilt = joystick ? 2 : 0;
			r.flags = 15;
			pending.push_back(r);
			told_t = t;
		}
	}
};

// Where the presenter stands on the stage (degrees of pan from the head's zero), by time.
static float presenter_at(double t, float &v)
{
	struct seg
	{
		double t0, t1;
		float v;
	};
	static const seg segs[] = {
		{26.0, 30.0, 1.6f},  // walks right 6.4 degrees
		{45.0, 50.0, -1.2f}, // walks left 6 degrees
		{62.0, 63.5,
		 0.6f}, // a single slow step of 0.9 degrees: he ends clearly outside the comfort box (0.12 of
			// the width off, 0.10 is the edge) wherever the camera stopped after the walk (0.6 degrees
			// ended 0.097-0.108 off over 8 noise seeds: on the edge, so reframing or not was chance)
		{80.0, 86.0, 1.0f}, // walks right while another camera is on air
	};
	// He speeds up and slows down over half a second (a person does not start or stop dead): speed
	// v * r(t) with r a half-cosine ramp at each end; the distance of each walk is v * (t1 - t0).
	float s = 4.0f; // where the operator left the camera with the joystick before handing over
	v = 0.0f;
	const double R = 0.5;
	auto ramp = [R](double u) { return u <= 0 ? 0.0 : u >= R ? 1.0 : 0.5 - 0.5 * std::cos(3.14159265 * u / R); };
	// integral of the ramp from 0 to u
	auto ramp_int = [R](double u) {
		return u <= 0   ? 0.0
		       : u >= R ? u - 0.5 * R
				: 0.5 * u - 0.5 * R / 3.14159265 * std::sin(3.14159265 * u / R);
	};
	for (const auto &g : segs) {
		const double a = g.t0 - 0.5 * R, b = g.t1 - 0.5 * R; // ramps centred on t0 and t1
		auto dist = [&](double x) { return ramp_int(x - a) - ramp_int(x - b); };
		s += g.v * (float)dist(t);
		v += g.v * (float)(ramp(t - a) - ramp(t - b));
	}
	// a slight sway while he stands
	return s + 0.05f * std::sin((float)t * 3.0f);
}

static void joystick_at(double t, bool &on, float &vp, float &vt)
{
	struct seg
	{
		double t0, t1;
		float vp, vt;
	};
	static const seg segs[] = {
		{3.0, 5.5, 1.5f, 0.0f}, {7.0, 9.0, -1.0f, 0.0f}, {10.0, 11.5, 2.0f, 0.3f}, {12.2, 13.0, -0.8f, -0.4f}};
	on = t >= 2.5 && t < 14.0;
	vp = vt = 0.0f;
	for (const auto &g : segs)
		if (t >= g.t0 && t < g.t1) {
			vp = g.vp;
			vt = g.vt;
		}
}

#ifndef X70_VIA_BRAIN
// A head with its tilt direction set the wrong way round (6 Dec 2026): it reports tilting up while the camera tilts
// down. Calibrated (stored), the operator tilts with the joystick: the tracking must see the picture slide the wrong
// way, hold tilt, say so on the dock and in the event log, and keep tilt held while the tracker runs. Then the setting
// is fixed on the head: the next joystick tilts show the right direction, and tilt is free again.
static int tilt_reversed_test(const std::string &dir)
{
	printf("== a head with tilt reversed: found from the picture, tilt held, told; freed once fixed\n");
	sim_head head;
	presenter_tracker pt;
	x70v2_state v2;
	v2.session_dir = dir;
	x70v2_settings set;
	set.f_per_width = F_TRUE / W;
	set.delay = DELAY;
	set.back_pan = BACK_PAN;
	set.back_tilt = BACK_TILT;
	set.cal_source = "button";
	v2.apply(set, (uint32_t)W, (uint32_t)H);
	std::mt19937 rng(9);
	std::normal_distribution<float> nd(0.0f, 1.0f);
	struct pic
	{
		double arrive;
		float dx, dy;
	};
	std::deque<pic> q;
	double next_frame = 0, next_tick = 0;
	float prev_p = 0, prev_phys = 0;
	bool have = false;
	const double fix_at = 20.0;
	float phys_off = 0.0f;
	double found_at = -1, freed_at = -1;
	float vtilt_while_held = 0.0f;
	std::string headline_held;
	x70v2_extra extra;
	for (double t = 0.0; t < 30.0; t += 0.001) {
		// the joystick tilts up and down (pan a little), before and after the fix
		struct seg
		{
			double t0, t1;
			float vp, vt;
		};
		static const seg segs[] = {{3.0, 5.0, 0.0f, 0.4f},
					   {6.0, 8.0, 0.0f, -0.4f},
					   {9.0, 11.0, 0.0f, 0.4f},
					   {22.0, 24.0, 0.0f, 0.4f},
					   {25.0, 27.0, 0.0f, -0.4f}};
		head.joystick = (t >= 2.5 && t < 12.0) || (t >= 21.5 && t < 28.0);
		head.joy_p = head.joy_t = 0.0f;
		for (const auto &g : segs)
			if (t >= g.t0 && t < g.t1) {
				head.joy_p = g.vp;
				head.joy_t = g.vt;
			}
		if (t >= fix_at &&
		    t - 0.001 < fix_at) // the head's setting is fixed: same place, the right direction now
			phys_off = -head.cam_t - head.cam_t;
		head.step(t, 0.001);
		// where the lens really points: the opposite of what the head reports, until the fix
		const float phys = t < fix_at ? -head.cam_t : head.cam_t + phys_off;
		if (t >= next_frame) {
			next_frame += 1.0 / 30.0;
			pic pc{t + DELAY, 0.0f, 0.0f};
			if (have) {
				pc.dx = -F_TRUE * std::tan((head.cam_p - prev_p) * RAD) + 0.3f * nd(rng);
				pc.dy = F_TRUE * std::tan((phys - prev_phys) * RAD) + 0.3f * nd(rng);
			}
			prev_p = head.cam_p;
			prev_phys = phys;
			have = true;
			q.push_back(pc);
		}
		while (!q.empty() && q.front().arrive <= t) {
			v2.frame(q.front().arrive, true, q.front().dx, q.front().dy, 0.9f);
			q.pop_front();
		}
		if (t >= next_tick) {
			next_tick += 1.0 / 30.0;
			bool save = false;
			v2.tick(t, 1.0f / 30.0f, &head, pt, false, false, false, extra, save);
			if (v2.tilt_reversed && found_at < 0.0) {
				found_at = t;
				x70::status st;
				std::string h, d, c;
				v2.get_status(st, h, d, c);
				headline_held = h + " / " + d;
			}
			if (v2.tilt_reversed)
				vtilt_while_held = std::max(vtilt_while_held, std::fabs(v2.out.law.vtilt));
			if (found_at > 0.0 && !v2.tilt_reversed && freed_at < 0.0)
				freed_at = t;
		}
	}
	v2.apply(
		[&] {
			x70v2_settings o = v2.set;
			o.session_log = false;
			return o;
		}(),
		(uint32_t)W, (uint32_t)H);
	check(found_at > 0.0 && found_at < 10.0, "reversed tilt found (s; the joystick tilts from 3 s)", found_at,
	      "< 10");
	check(headline_held.find("tilt held") != std::string::npos, "the dock says tilt is held", 1, "1");
	check(headline_held.find("Flip up / down") != std::string::npos, "...and what to do (Flip up / down)", 1, "1");
	check(logged("tilt moves the picture the opposite way"), "the OBS log says so", 1, "1");
	check(vtilt_while_held == 0.0f, "no tilt asked for while it is reversed (deg/s)", vtilt_while_held, "0");
	check(freed_at > fix_at && freed_at < 26.0, "tilt free again after the fix (s)", freed_at, "20 - 26");
	check(!v2.pan_reversed, "pan is not called reversed", v2.pan_reversed, "0");
	// "Tilt is fine" on the dock (13 Dec 2026: a close shot of a gesturing preacher called a right tilt reversed)
	v2.tilt_reversed = true;
	v2.law.set.pan_only = true;
	v2.direction_fine(1, true);
	check(!v2.tilt_reversed && !v2.law.set.pan_only,
	      "\"Tilt is fine\": the warning goes and tilt is followed again", v2.tilt_reversed, "0");
	check(v2.direction_needs(1) == 4 && v2.direction_needs(0) == 2,
	      "...and calling it reversed again takes four wrong-way stretches", v2.direction_needs(1), "4");
	check(logged("tilt turns the right way, says the operator"), "the OBS log says who said so", 1, "1");
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}

// One LOCKed presenter on the X70's own feed (not on air, so the off-air check never holds), with the head's pan the
// right way or reversed, and the pictures that can stop for a while (a frozen capture). Detections come 4 times a
// second, the follower on the other pictures.
struct one_person_rig
{
	sim_head head;
	presenter_tracker pt;
	x70v2_state v2;
	x70v2_extra extra;
	std::mt19937 rng{3};
	std::normal_distribution<float> nd{0.0f, 1.0f};
	struct pic
	{
		double arrive;
		float dx, dy, px;
		bool person, look;
		float py = 0.0f; // his box moved down by the camera's tilt (with tilt_k_true)
	};
	std::deque<pic> q;
	double next_frame = 0, next_tick = 0;
	float prev_phys = 0;
	bool have = false, locked = false;
	int fn = 0;
	float F = F_TRUE; // focal length in pixels (the picture's width in degrees)
	// > 0: the picture slides up and down too, this many times as far for a degree of tilt as for one of pan (the
	// head's tilt and pan gear numbers do not agree); 0: no vertical slide (as before)
	float tilt_k_true = 0.0f;
	float prev_tilt = 0;

	// hfov: the picture's true width, degrees; stored_hfov: the calibration's (0: the same)
	explicit one_person_rig(const std::string &dir, float hfov = HFOV, float stored_hfov = 0.0f)
	{
		F = 960.0f / std::tan(0.5f * hfov * RAD);
		pt.manual = true;
		v2.session_dir = dir;
		x70v2_settings set;
		set.f_per_width = (stored_hfov > 0.0f ? 960.0f / std::tan(0.5f * stored_hfov * RAD) : F) / W;
		set.delay = DELAY;
		set.back_pan = BACK_PAN;
		set.back_tilt = BACK_TILT;
		set.cal_source = "button";
		v2.apply(set, (uint32_t)W, (uint32_t)H);
		pt.cam_shift = [this](double a, double b, float &dx, float &dy) {
			return v2.camera_shift(a, b, dx, dy);
		};
		extra.people = 1;
	}
	void finish()
	{
		x70v2_settings o = v2.set;
		o.session_log = false;
		v2.apply(o, (uint32_t)W, (uint32_t)H);
	}
	// one millisecond: phys is where the lens really points, subj where he stands (degrees of pan); pictures=false:
	// the capture delivers nothing
	void step(double t, float phys, float subj, bool pictures)
	{
		head.step(t, 0.001);
		if (t >= next_frame) {
			next_frame += 1.0 / 30.0;
			if (pictures) {
				pic pc{t + DELAY, 0.0f, 0.0f, 0.0f, false, false};
				if (have)
					pc.dx = -F * std::tan((phys - prev_phys) * RAD) + 0.3f * nd(rng);
				if (have && tilt_k_true > 0.0f)
					pc.dy = F * tilt_k_true * std::tan((head.cam_t - prev_tilt) * RAD) +
						0.3f * nd(rng);
				pc.px = 0.5f * W + F * std::tan((subj - phys) * RAD);
				if (tilt_k_true >
				    0.0f) // (he stands on the stage: the camera tilting up moves him down)
					pc.py = F * tilt_k_true * std::tan(head.cam_t * RAD);
				pc.person = pc.px > 130.0f && pc.px < W - 130.0f;
				pc.look = fn % 4 == 0;
				fn++;
				q.push_back(pc);
			}
			prev_phys = phys;
			prev_tilt = head.cam_t;
			have = pictures;
		}
		while (!q.empty() && q.front().arrive <= t) {
			const pic pc = q.front();
			q.pop_front();
			v2.frame(pc.arrive, true, pc.dx, pc.dy, 0.9f);
			if (pc.look) {
				std::vector<pt_det> dets;
				if (pc.person) {
					pt_det d;
					memset(&d, 0, sizeof d);
					d.x0 = pc.px - 120.0f;
					d.x1 = pc.px + 120.0f;
					d.y0 = 240.0f + pc.py;
					d.y1 = 840.0f + pc.py;
					d.score = 0.9f;
					dets.push_back(d);
				}
				pt.update(dets, pc.arrive);
				if (!locked && t > 2.0 && pc.person) {
					pt.request_lock(pc.px, 390.0f);
					locked = true;
				}
				float a, b, c, e;
				if (pt.follow_wanted(a, b, c, e))
					pt.follow_started();
			} else if (pc.person) {
				pt.follow_update(pc.arrive, pc.px - 120.0f, 240.0f + pc.py, pc.px + 120.0f,
						 840.0f + pc.py, 0.8f);
			}
		}
		if (t >= next_tick) {
			next_tick += 1.0 / 30.0;
			bool save = false;
			v2.source_on_air = false; // the X70's own feed, hidden in OBS (as at the church)
			v2.tick(t, 1.0f / 30.0f, &head, pt, false, pt.following(), false, extra, save);
		}
	}
	x70::status status(std::string &h)
	{
		x70::status st;
		std::string d, c;
		v2.get_status(st, h, d, c);
		h += " / " + d;
		return st;
	}
};

// A head with its pan reversed (the head's Flip left / right set wrongly, or a motor cable swapped): every correction
// moved him further off and the next one was bigger, about 14 degrees in 2 s on air, because nothing held pan on the
// X70's own feed. Pan must be held, the dock must say so in red, and once the head is fixed the joystick's moves free
// it and the tracker follows him again.
static int pan_reversed_test(const std::string &dir)
{
	printf("== a head with pan reversed: held at once, told in red; freed by the joystick once fixed\n");
	one_person_rig r(dir);
	const double fix_at = 20.0;
	float phys_off = 0.0f, phys10 = 0.0f, travel = 0.0f, vmax = 0.0f, vpan_while_rev = 0.0f;
	double found_at = -1, freed_at = -1;
	bool red = false;
	std::string held_words;
	float subj = 0.5f, phys = 0.0f;
	for (double t = 0.0; t < 45.0; t += 0.001) {
		subj = 0.5f + (t > 10.0 ? 1.5f * (float)std::min(4.0, t - 10.0) : 0.0f); // walks right 6 degrees
		// after the fix the operator pans back toward him with the joystick (he is out of the shot by then), a
		// little past, then hands over
		r.head.joystick = t >= 21.5 && t < 28.0;
		r.head.joy_p = (t >= 22.0 && t < 25.5) ? 1.5f : ((t >= 26.0 && t < 27.0) ? -0.4f : 0.0f);
		r.head.joy_t = 0.0f;
		if (t >= fix_at && t - 0.001 < fix_at)
			phys_off = -r.head.cam_p - r.head.cam_p; // same place, the right direction from now on
		phys = t < fix_at ? -r.head.cam_p : r.head.cam_p + phys_off;
		if (t >= 10.0 && t - 0.001 < 10.0)
			phys10 = phys;
		r.step(t, phys, subj, true);
		if (t > 10.0 && t < fix_at) {
			travel = std::max(travel, std::fabs(phys - phys10));
			vmax = std::max(vmax, std::fabs(r.head.sp.v));
		}
		if (r.v2.pan_reversed) {
			if (found_at < 0.0) {
				found_at = t;
			}
			if (held_words.empty() && t - found_at > 0.5) {
				const x70::status st = r.status(held_words);
				red = st.level == x70::status_level::problem;
			}
			if (!r.head.joystick)
				vpan_while_rev = std::max(vpan_while_rev, std::fabs(r.head.want_p));
		}
		if (found_at > 0.0 && !r.v2.pan_reversed && freed_at < 0.0)
			freed_at = t;
	}
	r.finish();
	check(found_at > 10.0 && found_at < fix_at, "reversed pan found while he walks (s)", found_at, "10 - 20");
	check(travel < 4.0f, "the lens turned the wrong way at most (deg)", travel, "< 4");
	check(vmax < 5.0f, "...never fast (deg/s)", vmax, "< 5");
	check(vpan_while_rev == 0.0f, "no pan asked for while it is reversed (deg/s)", vpan_while_rev, "0");
	check(red, "the dock is red while it is reversed", red, "1");
	check(held_words.find("pan held") != std::string::npos, "...and says pan is held", 1, "1");
	check(held_words.find("Flip left / right") != std::string::npos, "...and what to do (Flip left / right)", 1,
	      "1");
	check(logged("pan moves the picture the opposite way"), "the OBS log says so", 1, "1");
	check(freed_at > fix_at && freed_at < 28.0, "pan free again after the fix (s)", freed_at, "20 - 28");
	check(std::fabs(subj - phys) < 2.0f, "then the tracker follows him again (deg off at the end)",
	      std::fabs(subj - phys), "< 2");
	check(!r.v2.tilt_reversed, "tilt is not called reversed", r.v2.tilt_reversed, "0");
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}

// The calibration in use was made at another zoom (20 Dec 2026: the worship's, 27.2 degrees, kept for a sermon shot
// about 16 degrees wide), and a degree of tilt slides the picture 1.77 times as far as a degree of pan (the head's tilt
// and pan gear numbers do not agree). Every move ran 1.7 times too far and tilt bounced. The picture must tell both
// within a few moves, by itself: pan from his walks (the tracker's moves), tilt from the operator's joystick tilts.
static int picture_scale_test(const std::string &dir)
{
	printf("== a calibration from another zoom and tilt's scale off: both measured from the picture in a few moves\n");
	std::remove((dir + "/x70-learned.txt").c_str());
	const float HF = 16.0f, K = 1.77f;
	one_person_rig r(dir, HF, 27.2f);
	r.tilt_k_true = K;
	const float f_true = r.F / W;
	// his walks (degrees a second, from - to), and the joystick's tilts while the operator has it
	struct seg
	{
		double t0, t1;
		float v;
	};
	static const seg walks[] = {{6.0, 8.5, 1.2f},    {13.0, 15.5, -1.2f}, {20.0, 22.5, 1.2f},
				    {27.0, 29.5, -1.2f}, {56.0, 58.5, 1.2f},  {63.0, 65.5, -1.2f}};
	static const seg tilts[] = {{36.0, 38.0, 0.5f}, {40.0, 42.0, -0.5f}, {44.0, 46.0, 0.5f}, {48.0, 50.0, -0.5f}};
	double pan_at = -1.0, tilt_at = -1.0;
	int saved = 0;
	float subj = 0.0f, off_end = 0.0f;
	for (double t = 0.0; t < 72.0; t += 0.001) {
		for (const seg &g : walks)
			if (t >= g.t0 && t < g.t1)
				subj += g.v * 0.001f;
		r.head.joystick = t >= 34.0 && t < 52.0;
		r.head.joy_p = r.head.joy_t = 0.0f;
		for (const seg &g : tilts)
			if (t >= g.t0 && t < g.t1)
				r.head.joy_t = g.v;
		r.step(t, r.head.cam_p, subj, true);
		off_end = std::fabs(subj - r.head.cam_p) / HF;
		if (pan_at < 0.0 && std::fabs(r.v2.set.f_per_width / f_true - 1.0f) < 0.05f)
			pan_at = t;
		bool sure = false;
		const float k = r.v2.tilt_scale(sure);
		if (tilt_at < 0.0 && sure && std::fabs(k / K - 1.0f) < 0.08f)
			tilt_at = t;
		if (pan_at >= 0.0 && saved == 0 && r.v2.set.cal_source == "automatic")
			saved = 1;
	}
	r.finish();
	bool sure = false;
	const float k = r.v2.tilt_scale(sure);
	printf("  (the picture's width taken at %.1f s: %.1f degrees; tilt's scale %.2f%s at %.1f s)\n", pan_at,
	       2.0f * std::atan(0.5f / r.v2.set.f_per_width) / RAD, k, sure ? " (confirmed)" : "", tilt_at);
	check(pan_at > 6.0 && pan_at < 18.0, "the picture's width taken from his first two walks (s)", pan_at,
	      "6 - 18");
	check(saved == 1, "...stored as an automatic calibration", saved, "1");
	check(tilt_at > 36.0 && tilt_at < 44.0, "tilt's scale taken from the joystick's first two tilts (s)", tilt_at,
	      "36 - 44");
	check(off_end < 0.15f, "he is still followed at the end (off the middle, share of the width)", off_end,
	      "< 0.15");
	// remembered: the next session starts with tilt's scale known
	{
		x70v2_state v2b;
		v2b.session_dir = dir;
		x70v2_settings set = r.v2.set;
		set.session_log = false;
		v2b.apply(set, (uint32_t)W, (uint32_t)H);
		sim_head h2;
		presenter_tracker pt2;
		x70v2_extra ex;
		bool save = false;
		h2.step(0.0, 0.001);
		v2b.tick(0.0, 1.0f / 30.0f, &h2, pt2, false, false, false, ex, save);
		bool sure2 = false;
		const float k2 = v2b.tilt_scale(sure2);
		check(sure2 && std::fabs(k2 / k - 1.0f) < 0.01f, "the next session starts with tilt's scale known", k2,
		      "as learnt");
	}
	// The other order: the operator tilts first, while pan's scale is still the old zoom's. Tilt's scale then comes out
	// against that (1.77 x 1.7); once his walks show pan's scale, tilt must not be left too strong, and two more
	// tilts give its own scale.
	{
		std::remove((dir + "/x70-learned.txt").c_str());
		one_person_rig o(dir + "-tilt-first", HF, 27.2f);
		o.tilt_k_true = K;
		static const seg walks2[] = {{13.0, 15.5, 1.2f}, {20.0, 22.5, -1.2f}, {27.0, 29.5, 1.2f}};
		static const seg tilts2[] = {
			{3.0, 5.0, 0.5f}, {6.0, 8.0, -0.5f}, {34.0, 36.0, 0.5f}, {38.0, 40.0, -0.5f}};
		float s3 = 0.0f, strongest = 0.0f;
		double first_at = -1.0;
		for (double t = 0.0; t < 46.0; t += 0.001) {
			for (const seg &w : walks2)
				if (t >= w.t0 && t < w.t1)
					s3 += w.v * 0.001f;
			o.head.joystick = (t >= 2.5 && t < 9.0) || (t >= 33.0 && t < 41.0);
			o.head.joy_p = o.head.joy_t = 0.0f;
			for (const seg &w : tilts2)
				if (t >= w.t0 && t < w.t1)
					o.head.joy_t = w.v;
			o.step(t, o.head.cam_p, s3, true);
			bool sure4 = false;
			const float k4 = o.v2.tilt_scale(sure4);
			if (first_at < 0.0 && sure4)
				first_at = t;
			if (first_at >=
			    0.0) { // how strong tilt is against the picture: its scale in use, against the true one
				const float in_use = sure4 ? k4 : 2.0f * k4;
				const float truth = K * o.F / (o.v2.set.f_per_width * W);
				strongest = std::max(strongest, truth / in_use);
			}
		}
		o.finish();
		bool sure5 = false;
		const float k5 = o.v2.tilt_scale(sure5);
		check(first_at > 3.0 && first_at < 9.0, "tilts first: a scale for tilt from its first two moves (s)",
		      first_at, "3 - 9");
		check(strongest < 1.05f, "...and from then on tilt is never stronger than the picture's own (x)",
		      strongest, "< 1.05");
		check(sure5 && std::fabs(k5 / K - 1.0f) < 0.08f, "...and its own scale after two more tilts", k5,
		      "1.63 - 1.91");
	}
	// Tilt's scale is known; then the operator zooms in 1.4 times and only tilts (27 Dec 2026: 1.77 became 2.37). It is
	// the head's gears, not the zoom: it stays, whether pan moved a moment ago or long before.
	for (const double wait : {12.0, 130.0}) {
		std::remove((dir + "/x70-learned.txt").c_str());
		one_person_rig z(dir + (wait > 100.0 ? "-zoom-tilt-late" : "-zoom-tilt"), 30.0f);
		z.tilt_k_true = K;
		const float f_wide = z.F;
		float s6 = 0.0f, k_before = 0.0f, worst = 0.0f;
		bool sure6 = false;
		const double z0 = 24.0 + wait;
		for (double t = 0.0; t < z0 + 20.0; t += 0.001) {
			if (t >= 6.0 && t < 8.5)
				s6 += 2.2f * 0.001f;
			z.F = t < z0 ? f_wide : 1.4f * f_wide;
			z.head.joystick = (t >= 12.0 && t < 22.0) || (t >= z0 && t < z0 + 18.0);
			z.head.joy_p = z.head.joy_t = 0.0f;
			for (const double at : {13.0, 17.0, z0 + 1.0, z0 + 5.0, z0 + 9.0, z0 + 13.0}) {
				if (t >= at && t < at + 1.5)
					z.head.joy_t = 0.8f;
				else if (t >= at + 2.0 && t < at + 3.5)
					z.head.joy_t = -0.8f;
			}
			z.step(t, z.head.cam_p, s6, true);
			const float k6 = z.v2.tilt_scale(sure6);
			if (t < z0)
				k_before = k6;
			else
				worst = std::max(worst, std::fabs(k6 / K - 1.0f));
		}
		z.finish();
		check(sure6 && std::fabs(k_before / K - 1.0f) < 0.08f, "before the zoom: tilt's scale is known",
		      k_before, "1.63 - 1.91");
		check(worst < (wait > 100.0 ? 0.08f : 0.20f),
		      wait > 100.0 ? "zoomed in, only tilts, pan moved long ago: it stays (off by)"
				   : "zoomed in, only tilts, pan moved just before: it hardly moves (off by)",
		      worst, wait > 100.0 ? "< 0.08" : "< 0.20");
	}
	// and a calibration that is right is left alone
	{
		std::remove((dir + "/x70-learned.txt").c_str());
		one_person_rig g(dir + "-right", HF);
		g.tilt_k_true = 1.0f;
		const float f0 = g.v2.set.f_per_width;
		float s2 = 0.0f;
		for (double t = 0.0; t < 72.0; t += 0.001) {
			for (const seg &w : walks)
				if (t >= w.t0 && t < w.t1)
					s2 += w.v * 0.001f;
			g.head.joystick = t >= 34.0 && t < 52.0;
			g.head.joy_p = g.head.joy_t = 0.0f;
			for (const seg &w : tilts)
				if (t >= w.t0 && t < w.t1)
					g.head.joy_t = w.v;
			g.step(t, g.head.cam_p, s2, true);
		}
		g.finish();
		bool sure3 = false;
		const float k3 = g.v2.tilt_scale(sure3);
		check(std::fabs(g.v2.set.f_per_width / f0 - 1.0f) < 0.05f,
		      "a right calibration: the width is kept (ratio)", g.v2.set.f_per_width / f0, "0.95 - 1.05");
		check(std::fabs(k3 - 1.0f) < 0.1f, "...and tilt's scale stays about 1", k3, "0.9 - 1.1");
	}
	// the operator zooms in while he is followed (27 Dec 2026: 39 to 21 degrees): the new width after two of his walks;
	// and one walk whose picture slid too far (a zoom in and straight back out, someone filling the picture) changes
	// nothing
	for (const bool stays : {true, false}) {
		std::remove((dir + "/x70-learned.txt").c_str());
		one_person_rig z(dir + (stays ? "-zoom" : "-one-move"), 39.0f);
		const float f_wide = z.F, f_in = 960.0f / std::tan(0.5f * 21.0f * RAD);
		static const seg walks3[] = {{6.0, 9.0, 3.0f},    {13.0, 16.0, -3.0f}, {22.0, 25.0, 3.0f},
					     {29.0, 32.0, -3.0f}, {36.0, 39.0, 3.0f},  {43.0, 46.0, -3.0f}};
		double taken = -1.0;
		float s3 = 0.0f, worst = 0.0f;
		for (double t = 0.0; t < 52.0; t += 0.001) {
			for (const seg &w : walks3)
				if (t >= w.t0 && t < w.t1)
					s3 += w.v * 0.001f;
			z.F = t < 19.0 ? f_wide : stays || t < 27.5 ? f_in : f_wide;
			z.step(t, z.head.cam_p, s3, true);
			if (taken < 0.0 && std::fabs(z.v2.set.f_per_width / (f_in / W) - 1.0f) < 0.06f)
				taken = t;
			if (!stays)
				worst = std::max(worst, std::fabs(z.v2.set.f_per_width / (f_wide / W) - 1.0f));
		}
		z.finish();
		if (stays) {
			check(taken > 22.0 && taken < 34.0,
			      "zoomed in while followed: the new width after two walks (s)", taken, "22 - 34");
			check(std::fabs(s3 - z.head.cam_p) / 21.0f < 0.15f, "...and he is still followed at the end",
			      std::fabs(s3 - z.head.cam_p) / 21.0f, "< 0.15");
		} else {
			check(worst < 0.06f, "one walk measured at another zoom, then back: the width is kept (off by)",
			      worst, "< 0.06");
		}
	}
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}

// The filter is switched off in OBS while he walks (the dock, the eye icon, the phone page). OBS keeps ticking a
// disabled filter but sends it no pictures: the camera must hold at once, and "Tracking is off" must reach the head (for
// the phone pages and the X70 Head window), not only the dock. Switched on again, he is followed again.
static int filter_off_test(const std::string &dir)
{
	printf("== the filter is switched off while he walks: held at once, 'Tracking is off' everywhere; back when on\n");
	one_person_rig r(dir);
	const double off_at = 26.5, on_at = 32.0;
	float v_asked_off = 0.0f;
	bool off_everywhere = true, seen_off = false, red_off = false;
	float subj = 0.5f, phys = 0.0f;
	for (double t = 0.0; t < 45.0; t += 0.001) {
		subj = 0.5f + (t > 25.0 ? 1.2f * (float)std::min(4.0, t - 25.0) : 0.0f); // walks right 4.8 degrees
		phys = r.head.cam_p;
		const bool on = t < off_at || t >= on_at;
		r.v2.filter_on = on;
		r.step(t, phys, subj, on);
		if (!on && t > off_at + 0.1) {
			v_asked_off = std::max(v_asked_off, std::fabs(r.head.want_p));
			std::string h;
			const x70::status st = r.status(h);
			off_everywhere &= st.id == x70::st_off;
			red_off |= st.level == x70::status_level::problem;
			seen_off = true;
		}
	}
	r.finish();
	check(seen_off && off_everywhere, "'Tracking is off' while it is off (the status sent to the head)",
	      off_everywhere, "1");
	check(!red_off, "...never red", red_off, "0");
	check(v_asked_off == 0.0f, "no pan asked for while it is off (deg/s)", v_asked_off, "0");
	check(std::fabs(subj - phys) < 2.0f, "switched on again: he is followed again (deg off at the end)",
	      std::fabs(subj - phys), "< 2");
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}

// The capture freezes (a Cam Link stall): no pictures, so no looks; the presenter's state used to stay "on him" and the
// dock green ("On him, holding steady") while he walked out of the shot. Within 2 s it must be red and say there is no
// picture, the camera must hold, and when the pictures come back he is followed again.
static int picture_freeze_test(const std::string &dir)
{
	printf("== the capture freezes while he is LOCKed: red within 2 s, the camera holds, back when pictures are\n");
	one_person_rig r(dir);
	const double freeze_at = 15.0, back_at = 30.0;
	std::string words_frozen;
	bool red_frozen = false, red_after = true;
	float v_frozen = 0.0f;
	float subj = 0.5f, phys = 0.0f;
	for (double t = 0.0; t < 45.0; t += 0.001) {
		subj = 0.5f + (t > 16.0 ? 1.0f * (float)std::min(3.5, t - 16.0) : 0.0f); // walks 3.5 degrees away
		phys = r.head.cam_p;
		r.step(t, phys, subj, t < freeze_at || t >= back_at);
		if (t >= freeze_at + 2.0 && t - 0.001 < freeze_at + 2.0) {
			const x70::status st = r.status(words_frozen);
			red_frozen = st.level == x70::status_level::problem;
		}
		if (t > freeze_at + 2.5 && t < back_at)
			v_frozen = std::max(v_frozen, std::fabs(r.head.sp.v));
		if (t >= back_at + 6.0 && t - 0.001 < back_at + 6.0) {
			std::string h;
			red_after = r.status(h).level == x70::status_level::problem;
		}
	}
	r.finish();
	check(red_frozen, "red 2 s after the pictures stop", red_frozen, "1");
	check(words_frozen.find("no picture") != std::string::npos, "...and says there is no picture", 1, "1");
	check(words_frozen.find("Cam Link") != std::string::npos, "...and what to check (the capture device)", 1, "1");
	check(v_frozen < 0.3f, "the camera holds while blind (deg/s)", v_frozen, "< 0.3");
	check(!red_after, "not red 6 s after the pictures are back", red_after, "0");
	check(std::fabs(subj - phys) < 2.0f, "he is followed again (deg off at the end)", std::fabs(subj - phys),
	      "< 2");
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}
#endif

#ifndef X70_VIA_BRAIN
// He walks right at v deg/s from t0 to t1 (half-second ramps at each end), from 0.5 degrees: where he stands, by time
static float walk_right(double t, double t0, double t1, float v)
{
	const double R = 0.5, a = t0 - 0.5 * R, b = t1 - 0.5 * R;
	auto ramp_int = [R](double u) {
		return u <= 0   ? 0.0
		       : u >= R ? u - 0.5 * R
				: 0.5 * u - 0.5 * R / 3.14159265 * std::sin(3.14159265 * u / R);
	};
	return 0.5f + v * (float)(ramp_int(t - a) - ramp_int(t - b));
}

// Release pressed while he walks (an 8-degree picture, 1 m/s at 15 m: 3.8 degrees a second). The camera kept
// turning after him for 1.9 s (13 degrees) while the dock said "Following nobody": the law took the Release for a
// presenter walking out of the shot and pursued him. Released, the camera must only brake: nobody is followed.
static int release_walking_test(const std::string &dir)
{
	printf("== Release while he walks: the camera brakes and holds, 'Following nobody'\n");
	one_person_rig r(dir, 8.0f);
	const double rel_at = 11.5; // 1.5 s into his walk, while the camera still catches up with him
	float v_at_rel = 0.0f, phys_rel = 0.0f, v_asked = 0.0f, v_words = 0.0f;
	std::string words;
	x70::status_id id_words = x70::st_none;
	float subj = 0.5f, phys = 0.0f;
	for (double t = 0.0; t < 20.0; t += 0.001) {
		subj = walk_right(t, 10.0, 14.0, 3.8f); // 15 degrees
		phys = r.head.cam_p;
		r.step(t, phys, subj, true);
		if (t >= rel_at && t - 0.001 < rel_at) {
			r.pt.reset(); // the dock's Release (face_tracker_manager: reset_requested)
			r.pt.manual = true;
			v_at_rel = r.head.sp.v;
			phys_rel = phys;
		}
		if (t > rel_at + 0.1)
			v_asked = std::max(v_asked, std::fabs(r.head.want_p));
		if (t >= rel_at + 1.5 && t - 0.001 < rel_at + 1.5) {
			id_words = r.status(words).id;
			v_words = std::fabs(r.head.sp.v);
		}
	}
	r.finish();
	check(v_at_rel > 2.0f, "he was being followed at the Release (deg/s)", v_at_rel, "> 2");
	check(v_asked < 0.3f, "no pan asked for from 0.1 s after the Release (deg/s)", v_asked, "< 0.3");
	check(phys - phys_rel < 4.0f, "the lens turned after the Release (braking only, deg)", phys - phys_rel, "< 4");
	check(id_words == x70::st_nobody, "'Following nobody' 1.5 s after the Release", id_words, "22");
	check(v_words < 0.5f, "...while the camera is still (deg/s)", v_words, "< 0.5");
	printf("    1.5 s after the Release: %s\n", words.c_str());
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}

// The head's reports stop for 1.5 s while he walks (a Wi-Fi spell; 8-degree picture, 3.8 degrees a second): the
// pictures of him were placed on the stage with the angle of the last report, so he seemed to slow down and stop, and
// when the reports came back the camera was sent the wrong way and then ran past him; and the picture checks took the
// held angle against a picture that still slid for a reversed pan, and held the head for 3 s while he walked out of the
// shot. Once with the commands getting through, once with them lost too (the head then keeps the last one until its
// deadman). The lens must never turn against his walk, nor run far past him, he must not be lost, and he must be in
// the shot after.
static int head_reports_stop_test(const std::string &dir)
{
	printf("== the head's reports stop for 1.5 s while he walks: never the wrong way, no run past him\n");
	const double walk0 = 10.0, walk1 = 14.0, q0 = 11.5, q1 = 13.0;
	const float hfov = 8.0f;
	for (int cmds_lost = 0; cmds_lost < 3; cmds_lost++) {
		printf("  -- %s\n", cmds_lost == 2 ? "reports held up and handed over late, commands get through"
				    : cmds_lost    ? "reports and commands lost"
						   : "reports lost, commands get through");
		one_person_rig r(dir, hfov);
		r.head.quiet_from = q0;
		r.head.quiet_to = q1;
		r.head.quiet_cmds = cmds_lost == 1;
		r.head.quiet_held = cmds_lost == 2;
		// the picture's edge for the detector (the rig sees him while his centre is 130 px inside it)
		const float edge = std::atan((0.5f * W - 130.0f) / r.F) / RAD;
		float wrong = 0.0f, past = 0.0f, prev = 0.0f;
		double out_s = 0.0;
		float subj = 0.5f, phys = 0.0f;
		for (double t = 0.0; t < 25.0; t += 0.001) {
			subj = walk_right(t, walk0, walk1, 3.8f); // 15 degrees
			phys = r.head.cam_p;
			r.step(t, phys, subj, true);
			if (t > walk0) {
				if (t < walk1 + 1.0) // (not the ease back onto him a few seconds after he stops)
					wrong += std::max(0.0f, prev - phys); // he walks right: the lens turning left
				if (t > walk1)
					past = std::max(past, phys - subj);
				if (std::fabs(subj - phys) > edge)
					out_s += 0.001;
			}
			prev = phys;
		}
		r.finish();
		check(wrong < 0.3f, "the lens turned against his walk (deg)", wrong, "< 0.3");
		check(past < 1.6f, "...ran past him after he stopped (deg; a fifth of the picture)", past, "< 1.6");
		check(out_s < 1.5, "he was out of the picture (s)", out_s, "< 1.5");
		// (when the speeds get through, the head's path worked out from them keeps him in the shot all through the
		// spell: the angle held at the last report left him out of it for 0.6 s)
		if (cmds_lost != 1)
			check(out_s < 0.1, "...the speeds getting through (s)", out_s, "< 0.1");
		// (catching up after the spell, the camera can stop up to a fifth of the picture past him: the law leaves
		// that until he walks again, see docs/HANDOFF.md)
		check(std::fabs(subj - phys) < 1.6f, "in the shot at the end, near the framing point (deg off)",
		      std::fabs(subj - phys), "< 1.6");
	}
	// 27 Dec 2026, 14:56: tracking was blocked on the head when the Wi-Fi went away for 10 s. After a second without a
	// report the log said "the head is free again", and the tracker set off to catch up with somebody.
	printf("== somebody has the head (the joystick in hand) when its reports stop for 5 s: it stays theirs\n");
	{
		one_person_rig r(dir, 9.0f);
		r.head.joystick = true;
		r.head.quiet_from = 8.0;
		r.head.quiet_to = 13.0;
		double freed = 0.0, asked = 0.0, back = -1.0;
		for (double t = 0.0; t < 18.0; t += 0.001) {
			if (t >= 15.0) // then they let go of it
				r.head.joystick = false;
			r.step(t, r.head.cam_p, 2.5f, true);
			if (t > 2.0 && t < 15.0) {
				freed += r.v2.out.held_reason != 2 ? 0.001 : 0.0;
				asked += r.head.want_p != 0.0f ? 0.001 : 0.0;
			} else if (t >= 15.0 && back < 0.0 && r.v2.out.held_reason == 0) {
				back = t - 15.0;
			}
		}
		r.finish();
		check(freed == 0.0, "taken for free while they had it (s)", freed, "0");
		check(asked == 0.0, "...and asked to turn (s)", asked, "0");
		check(back >= 0.0 && back < 0.2, "free as soon as they let go (s)", back, "< 0.2");
	}
	// 13 Dec 2026, 14:28: the reports stopped for 1.0-1.3 s nine times in five minutes. Twice the camera was turning
	// after him at 3 degrees a second: it rolled on 4-5 degrees, past him (he had stopped), and when the reports came
	// back it swung back at 8 degrees a second. Pictures from the spell had been placed with the camera's angle drawn
	// in a straight line across it, wherever it really was.
	printf("== the reports stop for 1.3 s while the camera follows him; he stops during the spell\n");
	for (int k = 0; k < 6; k++) {
		const int cmds_lost = k < 4 ? (k & 1) : 0;
		const bool held = k >= 4;
		// brisk: 3.6 degrees a second, stopping 0.2 s into the spell (the camera is trailing)
		const bool brisk = k == 2 || k == 3 || k == 5;
		const float v = brisk ? -3.6f : -2.6f;
		const double stop = brisk ? 11.4 : 11.6;
		printf("  -- %s, %s\n", brisk ? "a brisk walk" : "an easy walk",
		       held        ? "reports held up and handed over late, commands get through"
		       : cmds_lost ? "reports and commands lost"
				   : "reports lost, commands get through");
		one_person_rig r(dir, 9.0f);
		r.head.quiet_from = 11.2;
		r.head.quiet_to = 12.5;
		r.head.quiet_cmds = cmds_lost != 0;
		r.head.quiet_held = held;
		float past = 0.0f, back = 0.0f, prev = 0.0f, vback = 0.0f;
		float subj = 0.5f, phys = 0.0f;
		for (double t = 0.0; t < 22.0; t += 0.001) {
			subj = walk_right(t, 10.0, stop, v); // 4-5 degrees to the left
			phys = r.head.cam_p;
			r.step(t, phys, subj, true);
			if (t > stop) {
				past = std::max(past, subj - phys);   // turned on to the left of him
				back += std::max(0.0f, phys - prev);  // turning back to the right
				vback = std::max(vback, r.head.sp.v); // how fast
			}
			prev = phys;
		}
		r.finish();
		check(past < 2.25f, "ran past him (deg; a quarter of the picture: he stays in the shot)", past,
		      "< 2.25");
		// (the speeds getting through, the camera sees itself reach him in the head's worked-out path: held at the
		// last report it ran 0.95-1.8 degrees past him)
		if (!cmds_lost)
			check(past < 0.6f, "...the speeds getting through (deg)", past, "< 0.6");
		check(vback < 3.0f, "...and turned back at (deg/s)", vback, "< 3");
		// (inside the comfort box the camera rests, as it should: the same limit as the first test's)
		check(std::fabs(subj - phys) < 1.6f, "in the shot at the end, near the framing point (deg off)",
		      std::fabs(subj - phys), "< 1.6");
		printf("  (turned back %.2f deg in all)\n", back);
	}
	// 20 Dec 2026, 2:53:05 PM, a tight shot 16 degrees wide: the camera was catching up with him at 5.5 degrees a
	// second when the reports stopped for 0.93 s. The speeds got through: the head sped up to 7.9 and turned 6.6
	// degrees in the spell, while the tracker, its angle held at the last report, kept asking for 8; it ended 4.5
	// degrees past him (28 % of the picture) and he was lost for 6.5 s. (Here the same: 3.0 degrees past him, 19 %.)
	// The head's path worked out from the speeds sent (x70-head-path.hpp) shows the camera reaching him, and it stops
	// there.
	printf("== the reports stop for 0.93 s while the camera catches up with him in a tight shot (20 Dec, 2:53 PM)\n");
	for (int k = 0; k < 3; k++) {
		const bool cmds_lost = k == 1, held = k == 2;
		printf("  -- %s\n", held        ? "reports held up and handed over late, commands get through"
				    : cmds_lost ? "reports and commands lost (the head runs on until its deadman)"
						: "reports lost, commands get through");
		const float hfov = 16.0f;
		one_person_rig r(dir, hfov);
		// he steps 6.6 degrees left in 1.2 s; 1 s in, the camera turns at 5.5 degrees a second, 4.2 behind him
		const double t0 = 10.0, stop = 11.2, q0 = 11.0;
		r.head.quiet_from = q0;
		r.head.quiet_to = q0 + 0.93;
		r.head.quiet_cmds = cmds_lost;
		r.head.quiet_held = held;
		const float edge = std::atan((0.5f * W - 130.0f) / r.F) / RAD;
		float past = 0.0f, v_q0 = 0.0f, vmax = 0.0f;
		double out_s = 0.0;
		float subj = 0.5f, phys = 0.0f;
		for (double t = 0.0; t < 24.0; t += 0.001) {
			subj = walk_right(t, t0, stop, -6.0f);
			phys = r.head.cam_p;
			r.step(t, phys, subj, true);
			if (t >= q0 && t - 0.001 < q0)
				v_q0 = r.head.sp.v;
			vmax = std::max(vmax, std::fabs(r.head.sp.v));
			if (t > stop)
				past = std::max(past, subj - phys); // turned on to the left of him
			if (t > t0 && std::fabs(subj - phys) > edge)
				out_s += 0.001;
		}
		r.finish();
		printf("  (turning at %.1f deg/s when the reports stopped, %.1f at most)\n", -v_q0, vmax);
		if (!cmds_lost) {
			check(past < 0.08f * hfov, "ran past him (deg; it was 28 % of the picture)", past,
			      "< 8 % of the width");
			check(out_s < 0.001, "he was out of the picture (s)", out_s, "0");
		} else {
			// (what is asked in the spell does not reach the head: it runs on, and comes back to him after)
			check(out_s < 1.5, "he was out of the picture (s)", out_s, "< 1.5");
		}
		check(std::fabs(subj - phys) < 0.1f * hfov, "in the shot at the end, near the framing point (deg off)",
		      std::fabs(subj - phys), "< 10 % of the width");
	}
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}
#endif

#ifndef X70_VIA_BRAIN
// He walks one way, stands, and walks back: the motor has to take up the gears' play before the lens turns. Taken up
// at the move's own speed, the picture went from still to that speed in one frame (13 Dec 2026, a close shot: still
// for 0.45 s, then 2.2-2.7 degrees a second at once; "it shakes when it first pans"). The play is taken up slowly,
// and the move starts from there.
static int turn_round_test(const std::string &dir)
{
	printf("== he walks right, stands, walks back left: the picture starts to move gently after the turn-round\n");
	for (int k = 0; k < 2; k++) {
		const float hfov = k ? 13.0f : 9.0f;
		printf("  -- a picture %.0f degrees wide\n", hfov);
		one_person_rig r(dir, hfov);
		float subj = 0.5f, prev = 0.0f, v_first[2] = {0.0f, 0.0f}, worst = 0.0f;
		double moved_t[2] = {-1.0, -1.0};
		for (double t = 0.0; t < 26.0; t += 0.001) {
			subj = walk_right(t, 10.0, 12.5, 2.4f) + (walk_right(t, 16.0, 18.5, -2.4f) - 0.5f);
			const float phys = r.head.cam_p;
			r.step(t, phys, subj, true);
			// the lens's speed over the first 30 ms it moves, at the start of each walk (the second after a turn-round)
			for (int w = 0; w < 2; w++) {
				const double t0 = w ? 16.0 : 10.0;
				if (t > t0 && t < t0 + 2.0 && moved_t[w] < 0.0 &&
				    std::fabs(r.head.cam_p - prev) > 1e-6f)
					moved_t[w] = t;
				if (moved_t[w] >= 0.0 && t <= moved_t[w] + 0.03)
					v_first[w] = std::max(v_first[w], std::fabs(r.head.cam_p - prev) / 0.001f);
			}
			if (t > 10.0)
				worst = std::max(worst, std::fabs(subj - phys));
			prev = r.head.cam_p;
		}
		r.finish();
		printf("  (first walk: the lens starts at %.2f deg/s)\n", v_first[0]);
		// (this head's play is 0.30 degrees, three times the X70's; with the X70's the lens starts at 0.95-1.05, from
		// 1.4-1.7. A slower take-up starts gentler still, but keeps a brisk walk waiting: the camera then ran 1.75
		// degrees past him in the head-reports-stop session.)
		check(v_first[1] < 1.5f, "after the turn-round the lens starts at (deg/s; it was 2.1-2.4)", v_first[1],
		      "< 1.5");
		check(moved_t[1] > 16.0 && moved_t[1] < 17.0, "...within a second of his first step (s)",
		      (float)(moved_t[1] - 16.0), "< 1");
		check(worst < 0.3f * hfov, "he stays in the shot (deg off at worst)", worst, "< 30 % of the width");
		check(std::fabs(subj - r.head.cam_p) < 0.12f * hfov, "framed at the end (deg off)",
		      std::fabs(subj - r.head.cam_p), "< 12 % of the width");
	}
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}

// The smooth shot: for each picture going out the core says where in the camera's picture it should look
// (x70-shot-desk.hpp). In the loop with the motor: a lean and back, a small step, a walk, a spell without the head's
// reports, Release. What a viewer sees must be nearer to him, sooner with him and softer than the camera's own picture,
// never outside the room the crop has, and never with a jump.
// late: how long after the X70's own feed the picture goes out. Nothing is held back: the program shows a moment a
// little BEFORE the own feed does (0.055 s in the church). 2.0: an older plugin whose filter still holds the stream
// back, with this tracking core ("Update tracking").
static int smooth_shot_test(const std::string &dir, double late, bool led = false)
{
	const bool live = late < 0.6;
	printf("== the smooth shot%s, the picture going out %+.3f s after the own feed's, against the camera's own\n",
	       led ? " with the motor following the picture" : "", late);
	const float hfov = 13.0f, room = 0.08f, out_w = hfov / (1.0f + 2.0f * room);
	one_person_rig r(dir, hfov);
	r.tilt_k_true = 1.0f;
	{
		x70v2_settings set = r.v2.set;
		set.feel = "lively";
		r.v2.apply(set, (uint32_t)W, (uint32_t)H);
	}
	r.v2.shot_leads = led;
	const auto ease = [](double t, double a, double b) {
		const double x = std::min(1.0, std::max(0.0, (t - a) / (b - a)));
		return (float)(x * x * x * (10 - 15 * x + 6 * x * x));
	};
	const auto him = [&](double t) {
		float s = 0.5f + 0.04f * std::sin(3.0f * (float)t);
		s += 0.9f * (ease(t, 12.0, 12.6) - ease(t, 13.0, 13.7)); // leans out 7 % of the width and comes back
		s += 1.3f * ease(t, 18.0, 18.9);                         // a step: 10 %
		s += 7.0f * ease(t, 24.0, 28.0);                         // a walk of half a picture
		s -= 6.0f * ease(t, 36.0, 40.0); // and back, the head's reports missing for 1.2 s of it
		s += 2.0f * ease(t, 52.0, 53.5); // released before this: nobody follows
		return s;
	};
	r.head.quiet_from = 37.0;
	r.head.quiet_to = 38.2;
	std::vector<float> lens, sub, tl; // by the millisecond
	struct shown_s
	{
		double t;
		float mid, x, y, off, off_cam;
	};
	std::vector<shown_s> shown;
	double next_out = 6.0, reset_at = 50.0;
	float most = 0.0f;
	int unanswered = 0, not_followed = 0;
	for (double t = 0.0; t < 60.0; t += 0.001) {
		const float s = him(t), phys = r.head.cam_p;
		lens.push_back(phys);
		tl.push_back(r.head.cam_t);
		sub.push_back(s);
		r.step(t, phys, s, true);
		if (t > 8.0 && t < 50.0 && r.pt.state() != presenter_tracker::st_locked && // (until Release)
		    r.pt.state() != presenter_tracker::st_coast)
			not_followed++;
		if (t >= reset_at) {
			reset_at = 1e9;
			r.pt.reset(); // Release
			r.pt.manual = true;
		}
		if (t < next_out)
			continue;
		next_out += 1.0 / 60.0;
		float x = 0.0f, y = 0.0f;
		unanswered += !r.v2.shot_ask(t - late, room, 1.0f, x, y);
		const size_t i = (size_t)((t - late - DELAY) * 1000.0 + 0.5); // when the lens saw that picture
		most = std::max(most, std::max(std::fabs(x), std::fabs(y)));
		const float mid = lens[i] + x * out_w;
		shown.push_back({t - late - DELAY, mid, x, y, (sub[i] - mid) / out_w, (sub[i] - lens[i]) / hfov});
	}
	r.finish();
	// between two moments of the stage's time: mean distance off the middle, travel of the picture, hardest push
	struct part_s
	{
		float off, off_cam, far, far_cam, way, way_cam, push, push_cam;
	};
	const auto part = [&](double a, double b) {
		part_s p = {};
		int n = 0;
		for (size_t i = 6; i + 6 < shown.size(); i++) {
			const shown_s &q = shown[i];
			if (q.t < a || q.t >= b)
				continue;
			n++;
			p.off += std::fabs(q.off);
			p.off_cam += std::fabs(q.off_cam);
			p.far = std::max(p.far, std::fabs(q.off));
			p.far_cam = std::max(p.far_cam, std::fabs(q.off_cam));
			const auto cam = [&](size_t k) { return lens[(size_t)(shown[k].t * 1000.0 + 0.5)] / hfov; };
			const auto pic = [&](size_t k) { return shown[k].mid / out_w; };
			p.way += std::fabs(pic(i + 1) - pic(i));
			p.way_cam += std::fabs(cam(i + 1) - cam(i));
			// (over a tenth of a second each side: what is felt)
			p.push = std::max(p.push, std::fabs(pic(i + 6) - 2 * pic(i) + pic(i - 6)) * 100.0f);
			p.push_cam = std::max(p.push_cam, std::fabs(cam(i + 6) - 2 * cam(i) + cam(i - 6)) * 100.0f);
		}
		p.off /= std::max(1, n);
		p.off_cam /= std::max(1, n);
		return p;
	};
	const auto show = [&](const char *what, const part_s &p) {
		printf("    %-24s off the middle %4.1f %% (camera %4.1f), most %4.1f (%4.1f), travel %5.1f (%5.1f), "
		       "hardest push %.2f (%.2f)\n",
		       what, 100 * p.off, 100 * p.off_cam, 100 * p.far, 100 * p.far_cam, 100 * p.way, 100 * p.way_cam,
		       p.push, p.push_cam);
	};
	const part_s lean = part(11.0, 17.0), step = part(17.0, 22.0), walk = part(23.0, 32.0),
		     spell = part(35.0, 44.0), free = part(52.0, 58.0), all = part(8.0, 49.0);
	show("a lean and back:", lean);
	show("a step:", step);
	show("a walk:", walk);
	show("a walk, reports missing:", spell);
	show("all of it:", all);
	// how long after him the picture (and the camera alone) sets off: where its speed goes best with his
	const auto behind = [&](bool cam) {
		double best = -2.0, at = 0.0;
		for (int lag = 0; lag <= 90; lag++) { // (pictures, 60 a second)
			double xy = 0, xx = 0, yy = 0;
			for (size_t i = 6; i + 97 < shown.size(); i++) {
				if (shown[i].t < 11.0 || shown[i].t > 32.0)
					continue;
				const auto h = [&](size_t k) {
					return sub[(size_t)(shown[k].t * 1000.0 + 0.5)] / hfov;
				};
				const auto q = [&](size_t k) {
					return cam ? lens[(size_t)(shown[k].t * 1000.0 + 0.5)] / hfov
						   : shown[k].mid / out_w;
				};
				const double a = h(i + 3) - h(i - 3),
					     b = q(i + 3 + (size_t)lag) - q(i - 3 + (size_t)lag);
				xy += a * b;
				xx += a * a;
				yy += b * b;
			}
			const double c = xy / std::sqrt(std::max(1e-12, xx * yy));
			if (c > best) {
				best = c;
				at = lag / 60.0;
			}
		}
		return (float)at;
	};
	const float lag = behind(false), lag_cam = behind(true);
	printf("    sets off %.2f s after him (the camera alone %.2f)\n", lag, lag_cam);
	check(unanswered == 0, "pictures it had no answer for", (double)unanswered, "0");
	check(most <= room + 1e-5f, "the crop at most off the camera's middle (share)", most, "<= 0.08");
	if (led) {
		// The motor follows the picture. "The camera" above is then the camera as led, so the limits are numbers:
		// in this same movement the law by itself leaves him 2.6 / 4.3 / 6.4 / 4.7 % off (lean, step, walk, all)
		// and sets off 0.60 s after him; the crop over the law's own motor 1.3 / 2.6 / 5.5 / 3.8 % and 0.35 s.
		check(not_followed == 0, "he is followed all the way (milliseconds he was not)", (double)not_followed,
		      "0");
		check(most < 0.06f, "the crop stays clear of the end of its room (share)", most, "< 0.06");
		check(walk.off < 0.040f, "a walk: off the middle on average (share of the width)", walk.off, "< 0.040");
		check(walk.far < 0.155f, "a walk: at the worst", walk.far, "< 0.155");
		check(step.off < 0.030f, "a step: off the middle on average", step.off, "< 0.030");
		check(all.off < 0.031f, "all of it: off the middle on average", all.off, "< 0.031");
		check(lag < 0.36f, "it sets off with him (s after him)", lag, "< 0.36");
		check(std::max(lean.push, std::max(step.push, walk.push)) < 0.35f,
		      "never a jolt: the hardest push (widths/s2)", std::max(lean.push, std::max(step.push, walk.push)),
		      "< 0.35");
		// the head's reports missing for 1.2 s in mid-walk: the law turns the head meanwhile (a place that is
		// only carried forward is not chased), and the picture is no harder for it than over the law's own motor
		check(spell.off < 0.065f, "reports missing in mid-walk: off the middle on average", spell.off,
		      "< 0.065");
		check(spell.far < 0.20f, "... at the worst", spell.far, "< 0.20");
		check(spell.push < 0.60f, "... the hardest push (widths/s2)", spell.push, "< 0.60");
		float last = 1.0f;
		for (const shown_s &q : shown)
			if (q.t > 56.0)
				last = std::max(last == 1.0f ? 0.0f : last, std::fabs(q.x));
		check(last < 0.01f, "7 s after Release the crop is back in the middle (share)", last, "< 0.01");
		const float after = std::fabs(lens[57000] - lens[52000]) / hfov;
		check(after < 0.01f,
		      "... and the head stands (its travel from 2 s after Release on, share of the width)", after,
		      "< 0.01");
		(void)free;
		printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
		return failures ? 1 : 0;
	}
	check(all.off < 0.85f * all.off_cam, "off the middle on average (share of the camera's own)",
	      all.off / all.off_cam, "< 0.85");
	check(walk.far < 0.9f * walk.far_cam, "a walk: nearer to him than the camera at the worst (share of it)",
	      walk.far / walk.far_cam, "< 0.9");
	if (live) {
		// (31 Dec 2026: the first live settings went along at 69 % of his speed; in a walk the picture stayed
		// further behind him, 9.4 % of the width, than the camera did by itself, 6.4 %)
		check(walk.off < 0.85f * walk.off_cam, "a walk: off the middle on average (share of the camera's own)",
		      walk.off / walk.off_cam, "< 0.85");
		check(step.off < 0.9f * step.off_cam, "a step: off the middle on average (share of the camera's own)",
		      step.off / step.off_cam, "< 0.9");
		check(lag < 0.36f && lag < 0.62f * lag_cam, "it sets off with him (s after him)", lag,
		      "< 0.36, and < 0.62 of the camera's");
		// (what comes in the next second is not known: it goes with a lean, but softly)
		check(lean.push < 0.6f * lean.push_cam,
		      "a lean of 7 % and back: the hardest push (share of the camera's)", lean.push / lean.push_cam,
		      "< 0.6");
	} else {
		check(step.off < 0.035f, "a step: off the middle on average (share of the width)", step.off, "< 0.035");
		check(lean.way < 0.5f * lean.way_cam,
		      "a lean of 7 % and back: the picture's travel (share of the camera's)", lean.way / lean.way_cam,
		      "< 0.5");
	}
	check(std::max(lean.push, std::max(step.push, walk.push)) < 0.35f, "never a jolt: the hardest push (widths/s2)",
	      std::max(lean.push, std::max(step.push, walk.push)), "< 0.35");
	check(spell.push < 1.2f * spell.push_cam, "reports missing in mid-walk: hardly harder than the camera itself",
	      spell.push / spell.push_cam, "< 1.2");
	float last = 1.0f;
	for (const shown_s &q : shown)
		if (q.t > 56.0)
			last = std::max(last == 1.0f ? 0.0f : last, std::fabs(q.x));
	check(last < 0.01f, "7 s after Release the crop is back in the middle (share)", last, "< 0.01");
	(void)free;
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}

// The motor follows the picture, and in the middle of a walk nobody asks for the crop any more (the filter is switched
// off, OBS shows another source): within a second the framing law has the head again. He must stay followed and
// in the picture, and be framed by the law as always afterwards.
static int smooth_shot_handover_test(const std::string &dir)
{
	printf("== the motor follows the picture, and in mid-walk the crop is no longer asked for\n");
	const float hfov = 13.0f, room = 0.08f;
	one_person_rig r(dir, hfov);
	{
		x70v2_settings set = r.v2.set;
		set.feel = "lively";
		r.v2.apply(set, (uint32_t)W, (uint32_t)H);
	}
	r.v2.shot_leads = true;
	const auto ease = [](double t, double a, double b) {
		const double x = std::min(1.0, std::max(0.0, (t - a) / (b - a)));
		return (float)(x * x * x * (10 - 15 * x + 6 * x * x));
	};
	const auto him = [&](double t) {
		return 0.5f + 0.04f * std::sin(3.0f * (float)t) + 7.0f * ease(t, 12.0, 16.0);
	};
	double next_out = 6.0;
	int not_followed = 0;
	float far = 0.0f, fastest = 0.0f, prev = 0.0f, led_ms = 0.0f, late_led_ms = 0.0f;
	for (double t = 0.0; t < 26.0; t += 0.001) {
		const float s = him(t), phys = r.head.cam_p;
		r.step(t, phys, s, true);
		if (t > 8.0 && r.pt.state() != presenter_tracker::st_locked &&
		    r.pt.state() != presenter_tracker::st_coast)
			not_followed++;
		if (t > 8.0) {
			far = std::max(far, std::fabs(s - phys) / hfov);
			fastest = std::max(fastest, std::fabs(phys - prev) * 1000.0f / hfov);
		}
		prev = phys;
		led_ms += r.v2.leading && t < 14.0;
		late_led_ms += r.v2.leading && t > 15.5;
		if (t >= next_out && t < 14.0) { // asked until the middle of the walk
			next_out += 1.0 / 60.0;
			float x = 0.0f, y = 0.0f;
			r.v2.shot_ask(t + 0.055, room, 1.0f, x, y);
		}
	}
	const float end = std::fabs(him(25.9) - r.head.cam_p) / hfov;
	r.finish();
	check(led_ms > 5000.0f, "the head was turned after the picture while the crop was asked for (ms)", led_ms,
	      "> 5000");
	check(late_led_ms == 0.0f, "... and not from 1.5 s after the last asking on (ms)", late_led_ms, "0");
	check(not_followed == 0, "he is followed all the way (milliseconds he was not)", (double)not_followed, "0");
	check(far < 0.30f, "he stays well inside the camera's picture (off its middle at the worst, share)", far,
	      "< 0.30");
	check(fastest < 1.0f, "the head never races (its top speed, widths / s)", fastest, "< 1.0");
	check(end < 0.11f, "10 s after the walk the law has him framed (off the camera's middle, share)", end,
	      "< 0.11");
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}

// The rows of the session logs in a folder, as numbers.
static std::vector<std::vector<double>> session_rows(const std::string &dir)
{
	std::vector<std::vector<double>> out;
	DIR *d = opendir(dir.c_str());
	while (struct dirent *e = d ? readdir(d) : nullptr) {
		const std::string nm = e->d_name;
		if (nm.rfind("session ", 0) != 0 || nm.size() < 12 ||
		    nm.compare(nm.size() - 11, 11, ".events.csv") == 0 || nm.compare(nm.size() - 4, 4, ".csv") != 0)
			continue;
		FILE *f = fopen((dir + "/" + nm).c_str(), "r");
		char line[4096];
		while (f && fgets(line, sizeof line, f)) {
			if (line[0] == '#' || !isdigit((unsigned char)line[0]))
				continue;
			std::vector<double> v;
			for (char *q = line; *q;) {
				v.push_back(strtod(q, nullptr));
				q = strchr(q, ',');
				if (!q)
					break;
				q++;
			}
			out.push_back(v);
		}
		if (f)
			fclose(f);
		printf("    %s/%s\n", dir.c_str(), nm.c_str());
	}
	if (d)
		closedir(d);
	return out;
}

// The head is switched off after the service and OBS stays open (31 Dec 2026: 37 MB an hour of nothing, until the log
// server's disk was full): two minutes of every row, then one in ten seconds, and every row again once it answers.
static int head_off_test(const std::string &dir)
{
	printf("== the head is switched off for five minutes: the session log slows down, and is back at once\n");
	one_person_rig r(dir);
	for (double t = 0.0; t < 340.0; t += 0.001) {
		r.head.up = t < 10.0 || t >= 310.0;
		r.step(t, r.head.cam_p, 0.5f, true);
	}
	r.finish();
	int before = 0, silent = 0, idle = 0, after = 0;
	double prev = -1.0, gap = 0.0, back = 1e9;
	for (const auto &v : session_rows(dir)) {
		const double t = v[0];
		(t < 10.0 ? before : t < 129.0 ? silent : t < 310.0 ? idle : after)++;
		if (prev >= 0.0)
			gap = std::max(gap, t - prev);
		if (t >= 310.0)
			back = std::min(back, t - 310.0);
		prev = t;
	}
	check(before > 285, "rows while it answers (10 s)", before, "> 285");
	check(silent > 3500, "rows in its first two minutes of silence: a lost link is logged in full", silent,
	      "> 3500");
	check(idle >= 17 && idle < 80, "rows in the next three minutes", idle, "one in ten seconds");
	check(gap < 10.2, "but never nothing (longest gap, s)", gap, "< 10.2");
	check(back < 0.1 && after > 860, "it answers again: every row again (30 s)", after, "> 860, within 0.1 s");
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}

// The head answers without protocol 2 for the first 10 s (an older head, or its protocol answer lost on a Wi-Fi
// blip, 6 Dec 2026): the tracking cannot drive in degrees then, but the session log must not go blank (it did for
// 225 s on 6 Dec, exactly when something had gone wrong). Rows go on at 30 a second, saying protocol 1.
static int older_protocol_test(const std::string &dir)
{
	printf("== the head is not on protocol 2 for 10 s: the session log keeps going and says so\n");
	one_person_rig r(dir);
	for (double t = 0.0; t < 20.0; t += 0.001) {
		r.head.proto = t < 10.0 ? 1 : 2;
		r.step(t, r.head.cam_p, 0.5f, true);
	}
	r.finish();
	int rows = 0, rows_p1 = 0, cols = 0;
	double prev = -1.0, gap = 0.0, first = -1.0;
	for (const auto &v : session_rows(dir)) {
		cols = (int)v.size();
		if (cols < 33)
			continue;
		if (first < 0.0)
			first = v[0];
		if (prev >= 0.0)
			gap = std::max(gap, v[0] - prev);
		prev = v[0];
		rows++;
		rows_p1 += v[0] < 10.0 && (int)v[32] == 1;
	}
	check(cols == 70, "columns", cols, "70");
	check(first >= 0.0 && first < 0.5, "the log starts at once (s)", first, "< 0.5");
	check(rows_p1 > 270, "rows while on protocol 1 (30 a second for 10 s)", rows_p1, "> 270");
	check(gap < 0.2, "no hole in the log (longest gap, s)", gap, "< 0.2");
	check(rows > 570, "rows in all (20 s)", rows, "> 570");
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}
#endif

int main(int argc, char **argv)
{
	const std::string dir = argc > 1 ? argv[1] : "x70-v2-test-sessions";
#ifndef X70_VIA_BRAIN
	if (argc > 2 && strcmp(argv[2], "tilt-reversed") == 0)
		return tilt_reversed_test(dir);
	if (argc > 2 && strcmp(argv[2], "pan-reversed") == 0)
		return pan_reversed_test(dir);
	if (argc > 2 && strcmp(argv[2], "picture-scale") == 0)
		return picture_scale_test(dir);
	if (argc > 2 && strcmp(argv[2], "picture-freeze") == 0)
		return picture_freeze_test(dir);
	if (argc > 2 && strcmp(argv[2], "filter-off") == 0)
		return filter_off_test(dir);
	if (argc > 2 && strcmp(argv[2], "older-protocol") == 0)
		return older_protocol_test(dir);
	if (argc > 2 && strcmp(argv[2], "head-off") == 0)
		return head_off_test(dir);
	if (argc > 2 && strcmp(argv[2], "release-walking") == 0)
		return release_walking_test(dir);
	if (argc > 2 && strcmp(argv[2], "head-reports-stop") == 0)
		return head_reports_stop_test(dir);
	if (argc > 2 && strcmp(argv[2], "turn-round") == 0)
		return turn_round_test(dir);
	if (argc > 2 && strcmp(argv[2], "smooth-shot") == 0)
		return smooth_shot_test(dir, argc > 3 ? atof(argv[3]) : -0.055);
	if (argc > 2 && strcmp(argv[2], "smooth-shot-led") == 0)
		return smooth_shot_test(dir, -0.055, true);
	if (argc > 2 && strcmp(argv[2], "smooth-shot-handover") == 0)
		return smooth_shot_handover_test(dir);
#endif
	const bool follower = !(argc > 2 && strcmp(argv[2], "detector-only") == 0);
	// own-feed: the filter watches the X70's own (hidden) feed, as at the church; otherwise the switcher's program
	const bool own_feed = argc > 2 && strcmp(argv[2], "own-feed") == 0;
	// slow-looks: as on the church PC while it streams: a detector look every half second, each taking 0.45 s
	// (the follower runs on every picture meanwhile)
	const bool slow_looks = argc > 2 && strcmp(argv[2], "slow-looks") == 0;
	// stored-delay: the filter's stored calibration holds the 16 ms the church PC measured while its camera link was out
	// of step (29 Nov); it must not be used, and the real delay is measured from the camera's movement
	const bool stored_delay = argc > 2 && strcmp(argv[2], "stored-delay") == 0;
	// predictive: the Predictive feel (the planner chooses the pan speed)
	const bool predictive = argc > 2 && strcmp(argv[2], "predictive") == 0;
	// lively: the Lively feel (the operator's hand)
	const bool lively = argc > 2 && strcmp(argv[2], "lively") == 0;
	const double LOOK_TAKES = slow_looks ? 0.45 : 0.0;
	strict = follower;
	std::mt19937 rng(5);
	std::normal_distribution<float> nd(0.0f, 1.0f);

	sim_head head;
#ifdef X70_VIA_BRAIN
	x70brain::handle pt;
	x70brain::v2_handle v2(pt);
	const char *swap_lib = argc > 3 ? argv[3] : nullptr;
	const double SWAP_AT = 75.0; // after the minute's moves, before the other camera goes on air
	bool swapped = false;
	int build_before = 0, build_after = 0;
	float f_before = 0.0f, f_after = 0.0f;
	double relocked_at = -1.0;
	int shot_asked = 0, shot_told = 0;
	float shot_most = 0.0f;
#else
	presenter_tracker pt;
	x70v2_state v2;
#endif
	v2.session_dir = dir;
	x70v2_settings set;
	if (stored_delay) {
		set.f_per_width = F_TRUE / W;
		set.delay = 0.016f;
		set.back_pan = BACK_PAN;
		set.back_tilt = BACK_TILT;
		set.cal_source = "button";
	}
	if (predictive)
		set.feel = "predictive";
	if (lively)
		set.feel = "lively";
	v2.apply(set, (uint32_t)W, (uint32_t)H);
#ifdef X70_VIA_BRAIN
	pt.set_cam_shift([&v2](double a, double b, float &dx, float &dy) { return v2.camera_shift(a, b, dx, dy); });
#else
	pt.cam_shift = [&v2](double a, double b, float &dx, float &dy) { return v2.camera_shift(a, b, dx, dy); };
#endif

	struct picture
	{
		double arrive;
		float dx, dy;
		bool person;
		float px;
		float y0; // the top of his box in this picture
		bool look;
	};
	std::deque<picture> queue;
	const double dt = 0.001, frame_dt = 1.0 / 30.0;
	double next_frame = 0.0, next_tick = 0.0;
	int frame_no = 0, saves = 0;
	float prev_cam_p = 0, prev_cam_t = 0, other_x = 0;
	bool have_prev = false;
	x70v2_extra extra;
	extra.people = 1;
	extra.look_age_ms = 120.0f;

	// measures while the plugin frames him (phase 2)
	std::vector<double> m_t;
	std::vector<float> m_vs, m_vc, m_off;
	bool step_out = true; // his single step at 62 s ended outside the comfort box (set from the measures)
	int m_locked = 0, m_n = 0;
	int m_unsure = 0;                             // shown as "lost sight of him" or "lost him" while he is in view
	int m_status_changes = 0, m_status_last = -1; // what the dock shows, changes in the minute
	double cal_at = -1.0;
	float min_delay_used = 1.0f; // the smallest video delay the tracking used
	float f_auto = 0, d_auto = 0, bp_auto = 0, f_before_offair = 0, off_88 = 1.0f;
	std::string src_auto;
	bool held_offair = false;
	float travel_offair = 0.0f, last_motor_offair = 0.0f;
	size_t log_offair = 0;

	struct watch_s
	{
		double t;
		int want;
		const char *what;
		int id = -1, level = 0, countdown = -1, progress = -1, dir = 0;
		std::string headline, detail, cal;
		watch_s(double t_, int want_, const char *what_) : t(t_), want(want_), what(what_) {}
	};
	if (own_feed)
		printf("   (the tracker watches the X70's own feed, hidden in OBS, as at the church)\n");
	std::vector<watch_s> watch = {
		{1.0, x70::st_learning, "before any movement: getting to know the camera"},
		{4.0, x70::st_driving, "joystick in hand: you are driving"},
		{24.0, x70::st_framed, "he stands inside the box: on him, holding steady"},
		{28.5, x70::st_following, "he walks right: following him"},
		{40.0, x70::st_framed, "he stands again: holding steady"},
		{67.0, x70::st_reframing, "after his step out of the box: easing back"},
		own_feed
			? watch_s(84.0, x70::st_following, "another camera on air, X70's own feed: still following him")
			: watch_s(1e9, x70::st_offair,
				  "another camera on air: waiting, with a countdown"), // 1 s into the hold
		{103.0, x70::st_calibrating, "the Calibrate button: calibrating, with progress"},
	};
	std::deque<picture> looking; // pictures the detector is working on (slow-looks)
	auto look_now = [&](const picture &pc) {
		if (pc.look) {
			std::vector<pt_det> dets;
			if (pc.person) {
				pt_det d;
				memset(&d, 0, sizeof d);
				const float sx = 2.0f * nd(rng), sy = 2.0f * nd(rng);
				d.x0 = pc.px - 120.0f + sx;
				d.x1 = pc.px + 120.0f + sx;
				d.y0 = pc.y0 + sy;
				d.y1 = d.y0 + 600.0f;
				d.score = 0.9f;
				dets.push_back(d);
			}
			pt.update(dets, pc.arrive);
			// as the plugin does (face-tracker-manager.cpp): the follower starts (again) on the presenter
			// found in this look's picture; without this, follow_update() ignores every follower result
			float fx0, fy0, fx1, fy1;
			if (follower && pt.follow_wanted(fx0, fy0, fx1, fy1))
				pt.follow_started();
		} else if (follower && pc.person) { // the per-frame follower (NanoTrack in the plugin)
			const float sx = 1.5f * nd(rng);
			pt.follow_update(pc.arrive, pc.px - 120.0f + sx, pc.y0, pc.px + 120.0f + sx, pc.y0 + 600.0f,
					 0.8f);
		}
	};
	printf("== X70 glue, end to end: self-calibration, following, off air, the Calibrate button (%s)\n",
	       follower ? "detector and per-frame follower" : "detector only");
	for (double t = 0.0; t < 118.0; t += dt) {
		bool joy;
		joystick_at(t, joy, head.joy_p, head.joy_t);
		head.joystick = joy;
		head.step(t, dt);
		float vsubj;
		const float subj = presenter_at(t, vsubj);
		// another camera on air at the switcher from 80 to 92 s: the program shows it, the X70's own feed does not
		const bool live = own_feed || !(t >= 80.0 && t < 92.0);

		if (t >= next_frame) { // a picture is taken
			next_frame += frame_dt;
			picture pc;
			pc.arrive = t + DELAY;
			pc.dx = pc.dy = 0.0f;
			if (live && have_prev) {
				pc.dx = -F_TRUE * std::tan((head.cam_p - prev_cam_p) * RAD) + 0.3f * nd(rng);
				pc.dy = F_TRUE * std::tan((head.cam_t - prev_cam_t) * RAD) + 0.3f * nd(rng);
			}
			prev_cam_p = head.cam_p;
			prev_cam_t = head.cam_t;
			have_prev = true;
			if (live) {
				pc.px = 0.5f * W + F_TRUE * std::tan((subj - head.cam_p) * RAD);
				other_x = pc.px;
			} else {
				// another camera, wider and still: he walks across its picture
				other_x += vsubj * F_TRUE * RAD / 3.0f * (float)frame_dt;
				pc.px = other_x;
			}
			pc.person = pc.px > 130.0f && pc.px < W - 130.0f;
			pc.y0 = 240.0f + F_TRUE * std::tan(head.cam_t * RAD);
			pc.look = frame_no % (slow_looks ? 15 : 4) == 0;
			frame_no++;
			queue.push_back(pc);
		}
		while (!queue.empty() && queue.front().arrive <= t) { // it reaches the plugin
			const picture pc = queue.front();
			queue.pop_front();
			v2.frame(pc.arrive, true, pc.dx, pc.dy, 0.9f);
			if (pc.look && LOOK_TAKES > 0.0) { // the detector works on it for a while; the follower goes on
				looking.push_back(pc);
				if (follower && pc.person)
					pt.follow_update(pc.arrive, pc.px - 120.0f + 1.5f * nd(rng), pc.y0,
							 pc.px + 120.0f + 1.5f * nd(rng), pc.y0 + 600.0f, 0.8f);
				continue;
			}
			look_now(pc);
		}
		while (!looking.empty() && looking.front().arrive + LOOK_TAKES <= t) { // a slow look comes back
			look_now(looking.front());
			looking.pop_front();
		}
		if (t >= next_tick) { // an OBS tick
			next_tick += frame_dt;
#ifdef X70_VIA_BRAIN
			if (swap_lib && !swapped && t >= SWAP_AT) { // "Update tracking now"
				swapped = true;
				build_before = pt.brain()->build;
				f_before = v2.set.f_per_width;
				std::string msg;
				const bool ok = x70brain::load_library(swap_lib, msg);
				printf("    %.1f s: %s\n", t, msg.c_str());
				(void)ok;
			}
			if (pt.maybe_swap(t)) // as the manager's tick does
				build_after = pt.brain()->build;
			if (swapped && relocked_at < 0.0 && build_after > 0 && pt.state() == 1)
				relocked_at = t;
			if (swapped && f_after == 0.0f && build_after > 0 && t >= SWAP_AT + 2.0)
				f_after = v2.set.f_per_width;
			if (swap_lib && t >= 70.0 && t < 80.0) { // the smooth shot asks on, through the switch
				float x = 9.0f, y = 9.0f;
				shot_asked++;
				shot_told += v2.shot(t - 1.0, 0.06f, 1.0f, x, y);
				shot_most = std::max(shot_most, std::max(std::fabs(x), std::fabs(y)));
			}
#endif
			if (t >= 100.0 && t < 100.0 + 0.5 * frame_dt)
				v2.want_calibration = true; // the Calibrate button
			// what the plugin tells the tracking (telemetry): an OBS recording from 20 s to 78 s, paused from 50 to
			// 55 s (with a switch of the tracking at 75 s, the newer one carries its subtitles on), and the
			// operator's LOCK at 22 s
			{
				static const struct
				{
					double t;
					const char *what;
				} notes[] = {{20.0, "recording-start"},
					     {22.0, "lock"},
					     {50.0, "recording-pause"},
					     {55.0, "recording-resume"},
					     {78.0, "recording-stop"}};
				for (const auto &n : notes)
					if (t >= n.t && t < n.t + 0.5 * frame_dt) {
						const std::string video = dir + "/service.mkv";
						const bool lock = strcmp(n.what, "lock") == 0;
						// a real LOCK on him, where he is: the head's pages get its answer (flag 64)
						float lx0, ly0, lx1, ly1;
						if (lock && pt.predict(t, lx0, ly0, lx1, ly1))
							pt.request_lock(0.5f * (lx0 + lx1), ly0 + 0.25f * (ly1 - ly0));
#ifdef X70_VIA_BRAIN
						if (lock)
							v2.note(t, x70::by_person, "lock",
								"LOCK on the person at the cross (dock)");
						else
							v2.recording_note(t, n.what, video);
#else
						v2.note(t, lock ? x70::by_person : x70::by_obs, n.what,
							lock ? "LOCK on the person at the cross (dock)"
							     : video.c_str());
#endif
					}
			}
			bool save = false;
			v2.source_on_air = !own_feed; // the program is on air in OBS; the X70's own feed is hidden
			const bool drove = v2.tick(t, (float)frame_dt, &head, pt, false, follower, false, extra, save);
			(void)drove;
			if (save)
				saves++;
#ifdef X70_VIA_BRAIN
			while (v2.solving())
#else
			while (v2.solving && !v2.solved)
#endif
				usleep(1000); // the solver's thread (in OBS it runs while the ticks go on)
			if (cal_at < 0.0 && v2.calibrated())
				cal_at = t;
			if (v2.calibrated())
				min_delay_used = std::min(min_delay_used, v2.geom.video_delay);
			// what the dock and the phone pages show, at moments of the script
			for (auto &w : watch)
				if (t >= w.t && w.id < 0) {
					x70::status st;
					std::string h, d, c;
					v2.get_status(st, h, d, c);
					w.id = (int)st.id;
					w.level = (int)st.level;
					w.countdown = st.countdown;
					w.progress = st.progress;
					w.dir = st.dir;
					w.headline = h;
					w.detail = d;
					w.cal = c;
				}
			if (t >= 19.9 && t < 19.9 + frame_dt) {
				f_auto = v2.set.f_per_width * W;
				d_auto = v2.set.delay;
				bp_auto = v2.set.back_pan;
				src_auto = v2.set.cal_source;
			}
			if (t >= 20.0 && t < 80.0) {
				m_n++;
				const presenter_tracker::state_e ps = (presenter_tracker::state_e)pt.state();
				m_locked += ps == presenter_tracker::st_locked || ps == presenter_tracker::st_coast;
				m_unsure += ps == presenter_tracker::st_coast || ps == presenter_tracker::st_lost;
				x70::status sst;
				std::string sh, sd, sc;
				v2.get_status(sst, sh, sd, sc);
				if (m_status_last >= 0 && (int)sst.id != m_status_last)
					m_status_changes++;
				m_status_last = (int)sst.id;
				m_t.push_back(t);
				m_vs.push_back(vsubj);
				m_vc.push_back(head.sp.v);
				m_off.push_back(std::fabs(subj - head.cam_p) / HFOV);
			}
			if (t >= 80.0 && t < 92.0) {
				if (log_offair == 0)
					log_offair = g_log.size();
				if (!own_feed && !held_offair && v2.out.held && v2.out.held_reason == 6)
					watch[6].t = t + 1.0; // one second into the hold
				if (t >= 88.0 && t < 88.0 + frame_dt)
					off_88 = std::fabs(subj - head.cam_p) / HFOV;
				held_offair = held_offair || (v2.out.held && v2.out.held_reason == 6);
				travel_offair += std::fabs(head.motor_p - last_motor_offair);
			}
			last_motor_offair = head.motor_p;
			if (t >= 79.9 && t < 79.9 + frame_dt)
				f_before_offair = v2.set.f_per_width * W;
			if (t >= 91.9 && t < 91.9 + frame_dt) {
				if (own_feed) // its own picture is valid all along: it may refine, but must stay right
					check(std::fabs(v2.set.f_per_width * W / F_TRUE - 1.0f) < 0.03f,
					      "while another camera was on air: focal length / true",
					      v2.set.f_per_width * W / F_TRUE, "1 +/- 0.03");
				else // the program showed another camera: nothing learned from it
					check(std::fabs(v2.set.f_per_width * W / f_before_offair - 1.0f) < 0.001f,
					      "off air: the calibration is left alone",
					      v2.set.f_per_width * W / f_before_offair, "unchanged");
			}
		}
	}

	printf(" 1. self-calibration from the joystick\n");
	if (stored_delay) {
		check(logged("stored video delay (16 ms) cannot be right"), "the stored 16 ms delay is not used (log)",
		      1, "1");
		check(min_delay_used >= x70::VIDEO_DELAY_MIN, "the delay in use is never below 50 ms (s)",
		      min_delay_used, ">= 0.05");
	} else {
		check(cal_at > 0.0 && cal_at < 20.0, "calibrated itself before the service (s from the start)", cal_at,
		      "< 20");
	}
	check(src_auto == "automatic", "source: automatic", src_auto == "automatic", "1");
	check(std::fabs(f_auto / F_TRUE - 1.0f) < 0.03f, "focal length / true", f_auto / F_TRUE, "1 +/- 0.03");
	check(std::fabs(d_auto - DELAY) < 0.02f, "video delay (s), true 0.120", d_auto, "+/- 0.02");
	check(std::fabs(bp_auto - BACK_PAN) < 0.10f, "pan gear play (deg), true 0.30", bp_auto, "+/- 0.10");
	if (!stored_delay)
		check(logged("calibrated itself from the camera's movement"), "the OBS log says so", 1, "1");

	printf(" 2. following him (60 s: stands, walks, stands, walks back, a single step)\n");
	{
		const float bh = 600.0f / F_TRUE / RAD; // body height in degrees
		double tw = 0, tt = 0;
		int still = 0, still_mv = 0, rev = 0, last_sign = 0, last_i = -1000;
		for (size_t i = 0; i < m_vs.size(); i++) {
			const float a = std::fabs(m_vs[i]), c = std::fabs(m_vc[i]);
			tt += c;
			if (a > 0.15f * bh)
				tw += c;
			if (a < 0.08f * bh) {
				still++;
				still_mv += c > 0.02f * bh;
				if (getenv("X70_V2_DEBUG") && c > 0.02f * bh)
					printf("    moving while he stands at %.2f s: camera %.2f deg/s\n",
					       20.0 + i * frame_dt, m_vc[i]);
			}
			const int sg = m_vc[i] > 0.02f * bh ? 1 : (m_vc[i] < -0.02f * bh ? -1 : 0);
			if (sg) {
				if (last_sign && sg != last_sign && (int)i - last_i < 60)
					rev++;
				last_sign = sg;
				last_i = (int)i;
			}
		}
		std::vector<float> offs = m_off;
		std::sort(offs.begin(), offs.end());
		const float p99 = offs[(size_t)(0.99 * (offs.size() - 1))];
		check((float)m_locked / m_n > 0.97f, "presenter kept (locked or coasting)", (float)m_locked / m_n,
		      "> 0.97");
		// he is in view the whole minute: "lost sight of him" should hardly ever show (at the church, with
		// looks of 0.4-0.9 s, it flickered on twice a second)
		check((float)m_unsure / m_n < 0.03f, "\"lost sight of him\" while he is in view (share of the minute)",
		      (float)m_unsure / m_n, "< 0.03");
		// stands, walks, stands, walks back, a step: about 3 changes for each of the 4 moves
		check(m_status_changes <= 14, "changes of what the dock shows in the minute", (float)m_status_changes,
		      "<= 14");
		framing(tt > 0 && tw / tt >= 0.50, "share of the camera's travel while he moves", tt > 0 ? tw / tt : 0,
			">= 0.50");
		// what an operator does in each part of this minute
		auto moving_in = [&](double a, double b) {
			int n = 0, mv = 0;
			for (size_t i = 0; i < m_t.size(); i++)
				if (m_t[i] >= a && m_t[i] < b) {
					n++;
					mv += std::fabs(m_vc[i]) > 0.02f * bh;
				}
			return n ? (float)mv / n : 1.0f;
		};
		auto at = [&](double t0, std::vector<float> &v) {
			for (size_t i = 0; i < m_t.size(); i++)
				if (m_t[i] >= t0)
					return v[i];
			return 99.0f;
		};
		framing(moving_in(33.0, 44.5) + moving_in(52.0, 61.5) == 0.0f,
			"still while he stands and sways inside the box (2 x 10 s)",
			moving_in(33.0, 44.5) + moving_in(52.0, 61.5), "0");
		framing(std::fabs(at(31.25, m_vc)) < 0.02f * bh && std::fabs(at(51.25, m_vc)) < 0.02f * bh,
			"at rest 1 s after each walk ends (deg/s)",
			std::max(std::fabs(at(31.25, m_vc)), std::fabs(at(51.25, m_vc))), "< 0.08");
		framing(moving_in(62.0, 64.5) == 0.0f, "a single step out of the box: not chased",
			moving_in(62.0, 64.5), "0");
		// The rule, whichever way his step falls: ended outside the comfort box, he is eased back; ended inside it,
		// the camera stays still. (Where the step ends depends on where the camera stopped after the walk before
		// it: with the rules his step leaves the box; the Predictive feel ends that walk better centred, and the
		// same step stays inside.)
		step_out = at(64.5, m_off) > 0.10f;
		if (step_out)
			framing(at(70.0, m_off) < 0.05f,
				"...then eased back within 7 s (off-centre, share of the width)", at(70.0, m_off),
				"< 0.05");
		else
			framing(moving_in(64.5, 70.0) == 0.0f && at(70.0, m_off) < 0.10f,
				"...it ended inside the box: the camera stays still, him inside the box",
				at(70.0, m_off), "< 0.10, no move");
		printf("    (camera moving while he stands, all of this minute, slow reframe included: %.1f %%; the audit's "
		       "6 %% is an average over a service)\n",
		       100.0f * still_mv / still);
		check(rev <= 2, "reversals in the minute", rev, "<= 2");
		framing(p99 <= 0.20f, "worst off-centre (99th percentile, share of the width)", p99, "<= 0.20");
		check(std::fabs(v2.set.f_per_width * W / F_TRUE - 1.0f) < 0.03f,
		      "after a minute of tracking: focal length / true", v2.set.f_per_width * W / F_TRUE, "1 +/- 0.03");
		check(logged("X70: camera follows"), "decision lines in the log (camera follows)", 1, "1");
		check(logged("X70: camera stops"), "decision lines in the log (camera stops)", 1, "1");
		check(logged("X70-STATS2 "), "X70-STATS2 line in the log", 1, "1");
		check(logged("calibration=automatic"), "X70-STATS2 names the calibration", 1, "1");
	}

	printf(" 3. another camera on air while he walks\n");
	if (own_feed) {
		check(!held_offair, "the X70's own feed: tracking never holds for another camera", held_offair, "0");
		check(!logged("the picture does not follow the head"), "...and the log never says it does not follow",
		      0, "0");
		check(logged("the X70's own feed"), "the log says it watches the X70's own feed", 1, "1");
		framing(off_88 < 0.12f, "he is framed when the director cuts back (88 s, off-centre)", off_88,
			"< 0.12");
	} else {
		check(held_offair, "tracking holds: the X70 is not on air", held_offair, "1");
		check(logged("the picture does not follow the head", log_offair), "the OBS log says why", 1, "1");
		check(travel_offair < 4.0f, "head travel while off air (deg)", travel_offair, "< 4");
	}

	printf(" 4. the Calibrate button\n");
	check(v2.set.cal_source == "button", "source: button", v2.set.cal_source == "button", "1");
	check(std::fabs(v2.set.f_per_width * W / F_TRUE - 1.0f) < 0.02f, "focal length / true",
	      v2.set.f_per_width * W / F_TRUE, "1 +/- 0.02");
	check(std::fabs(v2.set.delay - DELAY) < 0.012f, "video delay (s), true 0.120", v2.set.delay, "+/- 0.012");
	check(std::fabs(v2.set.back_pan - BACK_PAN) < 0.06f, "pan gear play (deg), true 0.30", v2.set.back_pan,
	      "+/- 0.06");
	check(saves >= 2, "calibrations handed to the filter to store", saves, ">= 2");

	printf(" what the dock and the phone pages say\n");
	for (const auto &w : watch) {
		printf("    %6.1f s  %-9s %s | %s\n", w.t, x70::level_name((x70::status_level)w.level),
		       w.headline.c_str(), w.detail.c_str());
		if (&w == &watch[0] && stored_delay) // calibrated from the start: not "getting to know the camera"
			continue;
		if (&w == &watch[5]) { // a framing decision: looser by design without the follower
			if (step_out)
				framing(w.id == w.want, w.what, w.id, "the right state");
			else // his step stayed inside the box (see above): on him, holding steady
				framing(w.id == x70::st_framed, "after his step (inside the box): holding steady", w.id,
					"the right state");
		} else
			check(w.id == w.want, w.what, w.id, "the right state");
	}
	{
		const auto &f = watch[3], &o = watch[6], &c = watch[7], &h = watch[2];
		check(f.dir == 1 && f.level == (int)x70::status_level::good, "following: to the right, green", f.dir,
		      "1");
		if (!own_feed)
			check(o.countdown > 0 && o.countdown <= 10 && o.level == (int)x70::status_level::attention,
			      "off air: amber, counting down", o.countdown, "1 - 10 s");
		check(c.progress >= 20 && c.progress <= 50, "calibrating: progress shown", c.progress, "20 - 50 %");
		float wdeg = 0.0f;
		const bool parsed = sscanf(h.cal.c_str(), "Picture %f", &wdeg) == 1;
		check(parsed && std::fabs(wdeg - HFOV) < 0.3f,
		      "the calibration in words: picture width (deg), true 13.0", wdeg, "13.0 +/- 0.3");
		printf("    calibration line: %s\n", h.cal.c_str());
	}
	// the states that the script does not reach, from the status table itself
	{
		x70::status_in in;
		in.link_up = true;
		in.protocol = 2;
		in.calibrated = in.delay_known = in.play_known = true;
		in.presenter = 1;
		auto id_of = [](x70::status_in i) { return (int)x70::make_status(i).id; };
		x70::status_in a = in;
		a.link_up = false;
		check(id_of(a) == x70::st_no_head, "no answer from the camera: no camera connection", id_of(a), "1");
		a = in;
		a.tracking = false;
		check(id_of(a) == x70::st_blocked, "CW/CCW button out: tracking is off", id_of(a), "40");
		a = in;
		a.motors = false;
		check(id_of(a) == x70::st_motors_off, "motors off", id_of(a), "41");
		a = in;
		a.gears = false;
		check(id_of(a) == x70::st_head_setup, "gear ratios not set: head not set up", id_of(a), "3");
		a = in;
		a.protocol = 1;
		check(id_of(a) == x70::st_head_old, "older head software: update the head", id_of(a), "2");
		a = in;
		a.presenter = 3;
		a.lost_for = 4.0f;
		const x70::status ls = x70::make_status(a);
		check(ls.id == x70::st_lost && ls.countdown == 6, "lost him (automatic): countdown to the next person",
		      ls.countdown, "6 s");
		a.manual = true;
		check(x70::make_status(a).countdown == -1, "lost him (manual lock): no countdown, waits for LOCK",
		      x70::make_status(a).countdown, "-1");
		a = in;
		a.presenter = 0;
		check(id_of(a) == x70::st_nobody, "nobody chosen", id_of(a), "22");
		a = in;
		a.enabled = false;
		check(id_of(a) == x70::st_off, "filter switched off: grey", id_of(a), "50");
	}

#ifdef X70_VIA_BRAIN
	if (swap_lib) {
		printf(" switching the tracking to another build while it runs (\"Update tracking now\")\n");
		check(build_after > build_before, "the newer build is in use", build_after, "> the plugin's own");
		check(relocked_at > 0.0 && relocked_at - SWAP_AT < 1.0, "locked on him again (s after the switch)",
		      relocked_at > 0.0 ? relocked_at - SWAP_AT : 99.0, "< 1");
		check(f_after > 0.0f && std::fabs(f_after / f_before - 1.0f) < 0.001f, "the calibration was kept",
		      f_before > 0.0f ? f_after / f_before : 0.0f, "1");
		check(shot_told > shot_asked * 0.95, "the smooth shot got its answers on through it (share)",
		      (float)shot_told / std::max(1, shot_asked), "> 0.95");
		float bx = 0.0f, by = 0.0f;
		const bool told = v2.belongs(bx, by);
		check(told && std::fabs(bx - v2.set.frame_x) < 0.03f && by > 0.1f && by < 0.5f,
		      "the preview is told where his face belongs (share down the picture)", by, "0.1-0.5");
		check(shot_most <= 0.0601f, "...within the crop's room (share)", shot_most, "<= 0.06");
		std::string msg;
		check(!x70brain::load_library(swap_lib, msg), "the same build again is refused", 0, "0");
		check(!x70brain::load_library("/does/not/exist.so", msg), "a missing file is refused", 0, "0");
	}
#endif
	printf(" session log, event log, the recording's subtitles\n");
	{
		int rows = 0, cols = 0, bad_rows = 0;
		std::string name;
		std::vector<std::string> names, evnames; // one per tracking build in use (a switch starts a new one)
		auto ends = [](const std::string &a, const char *b) {
			const size_t n = strlen(b);
			return a.size() >= n && a.compare(a.size() - n, n, b) == 0;
		};
		if (DIR *d = opendir(dir.c_str())) {
			while (struct dirent *e = readdir(d)) {
				const std::string nm = e->d_name;
				if (nm.rfind("session ", 0) != 0)
					continue;
				(ends(nm, ".events.csv") ? evnames : names).push_back(nm);
			}
			closedir(d);
		}
		std::sort(names.begin(), names.end());
		std::sort(evnames.begin(), evnames.end());
		if (!names.empty())
			name = names.back();
		x70v2_settings off = v2.set;
		off.session_log = false;
		v2.apply(off, (uint32_t)W, (uint32_t)H); // closes it
		for (const auto &nm : names) {
			int file_cols = 0;
			FILE *f = fopen((dir + "/" + nm).c_str(), "r");
			char line[4096];
			while (f && fgets(line, sizeof line, f)) {
				if (line[0] == '#')
					continue;
				int c = 1;
				for (char *q = line; *q; q++)
					c += *q == ',';
				if (file_cols == 0) {
					file_cols = c;
					cols = file_cols;
					continue;
				}
				bad_rows += c != file_cols;
				rows++;
			}
			if (f)
				fclose(f);
			printf("    %s/%s\n", dir.c_str(), nm.c_str());
		}
		check(!name.empty(), "session log written", !name.empty(), "1");
		check(cols == 70, "columns", cols, "70");
		check(bad_rows == 0, "every row has every column", bad_rows, "0");
		check(rows > 3400 && rows < 3600, "rows (30 a second for 118 s)", rows, "3400 - 3600");
		// the event log: who did what
		std::string ev;
		for (const auto &nm : evnames) {
			FILE *f = fopen((dir + "/" + nm).c_str(), "r");
			char line[4096];
			while (f && fgets(line, sizeof line, f))
				ev += line;
			if (f)
				fclose(f);
			printf("    %s/%s\n", dir.c_str(), nm.c_str());
		}
		auto has = [&ev](const char *a) { return ev.find(a) != std::string::npos; };
		check(!evnames.empty() && has("t,clock,who,what,detail"), "event log written", !evnames.empty(), "1");
		check(has(",person,lock,LOCK on the person at the cross (dock)"), "the operator's LOCK (who: person)",
		      has(",person,lock,"), "1");
		// the head's phone pages are told the LOCK took (flag 64) for a few seconds, and never "found nobody" (128)
		// "Update tracking now" locks the new core on him again at its first look, and the head is told that too
#ifdef X70_VIA_BRAIN
		const double relock_from = swapped ? SWAP_AT : -1.0;
#else
		const double relock_from = -1.0;
#endif
		double took_from = -1.0, took_to = -1.0;
		int nobody = 0, starts = 0, stray = 0;
		bool was = false;
		for (const auto &k : head.trk) {
			const bool on = (k.second & 64) != 0;
			if (on && !was && ++starts == 1)
				took_from = k.first;
			else if (on && !was &&
				 !(relock_from >= 0.0 && k.first >= relock_from && k.first < relock_from + 1.5))
				stray++;
			if (on && starts == 1)
				took_to = k.first;
			was = on;
			nobody += (k.second & 128) != 0;
		}
		check(took_from >= 22.0 && took_from < 23.0, "the head is told the LOCK took (flag 64)", took_from,
		      "22 - 23 s");
		check(took_to - took_from > 3.0 && took_to - took_from < 4.5, "...for about 4 s", took_to - took_from,
		      "3 - 4.5 s");
		check(stray == 0, "...and at no other time (but the re-lock after a switch)", stray, "0");
		check(nobody == 0, "never \"LOCK found nobody\" (flag 128)", nobody, "0");
		check(has(",person,hold,holding: joystick in hand"), "the joystick taken (who: person)",
		      has(",person,hold,"), "1");
		check(has(",tracker,follow,\"camera follows (he moves right"), "camera follows, and why (who: tracker)",
		      has(",tracker,follow,"), "1");
		check(has(lively ? "softly, from the start" : "heading out of the comfort box"),
		      "...the reason: he heads out of the comfort box (Lively: softly, from the start)", 1, "1");
		check(has(",tracker,stop,\"camera stops (he stopped"), "camera stops, and why (who: tracker)",
		      has(",tracker,stop,"), "1");
		check(has(",obs,recording-start,OBS recording started: service.mkv"), "the OBS recording (who: obs)",
		      has(",obs,recording-start,"), "1");
		check(has(",plugin,minute,"), "the minute's numbers", has(",plugin,minute,"), "1");
		if (!own_feed)
			check(has(",tracker,offair-hold,\"the picture does not follow the head"),
			      "off air: why tracking holds (who: tracker)", has(",tracker,offair-hold,"), "1");
		// the subtitles next to the recording
		std::string srt;
		{
			FILE *f = fopen((dir + "/service.srt").c_str(), "r");
			char line[4096];
			while (f && fgets(line, sizeof line, f))
				srt += line;
			if (f)
				fclose(f);
		}
		int cues = 0;
		for (size_t k = srt.find(" --> "); k != std::string::npos; k = srt.find(" --> ", k + 1))
			cues++;
		check(!srt.empty(), "subtitles written next to the recording (service.srt)", !srt.empty(), "1");
		check(srt.rfind("1\n00:00:00,000 --> 00:00:01,000\n", 0) == 0,
		      "the first cue is the recording's first second", srt.rfind("1\n00:00:00,000", 0) == 0, "1");
		check(cues >= 52 && cues <= 54, "a cue a second, the pause left out (58 s - 5 s)", cues, "52 - 54");
		// numbered by the second, one after the other (also across a switch of the tracking)
		int last_no = 0, out_of_order = 0;
		{
			size_t k = 0;
			while ((k = srt.find(" --> ", k)) != std::string::npos) {
				const size_t ls = srt.rfind('\n', k);
				const size_t ps = ls == std::string::npos ? std::string::npos : srt.rfind('\n', ls - 1);
				const int no = atoi(srt.c_str() + (ps == std::string::npos ? 0 : ps + 1));
				out_of_order += no != last_no + 1;
				last_no = no;
				k += 5;
			}
		}
		check(out_of_order == 0, "cues numbered 1, 2, 3, ... (none twice, none missing)", out_of_order, "0");
		auto cue_with = [&srt](const char *text, double &at) {
			const size_t k = srt.find(text);
			if (k == std::string::npos)
				return false;
			const size_t c = srt.rfind(" --> ", k);
			if (c == std::string::npos || c < 12)
				return false;
			int hh, mm, ss, ms;
			if (sscanf(srt.c_str() + c - 12, "%d:%d:%d,%d", &hh, &mm, &ss, &ms) != 4)
				return false;
			at = hh * 3600.0 + mm * 60.0 + ss + ms * 1e-3;
			return true;
		};
		double at_lock = -1, at_follow = -1, at_pause = -1, at_follow2 = -1;
		cue_with("OPERATOR: LOCK on the person at the cross (dock)", at_lock);
		cue_with("TRACKER: camera follows (he moves right", at_follow);
		cue_with("OBS: OBS recording paused", at_pause);
		cue_with("TRACKER: camera follows (he moves left", at_follow2);
		check(at_lock >= 2.0 && at_lock < 3.0, "the LOCK shows at its time (s into the video)", at_lock,
		      "2 - 3");
		framing(at_follow >= 6.0 && at_follow < 7.5,
			"\"camera follows\" shows when he walks (s into the video)", at_follow,
			"6 - 7.5 (he starts at 6)");
		check(at_pause >= 29.0 && at_pause < 31.0, "the pause shows at its time (s into the video)", at_pause,
		      "29 - 31");
		framing(at_follow2 >= 25.0 && at_follow2 < 26.5,
			"his walk back shows at its time (s into the video, before the pause)", at_follow2,
			"25 - 26.5");
		check(srt.find("FOLLOWING right") != std::string::npos && srt.find("him: ") != std::string::npos,
		      "each second says what the camera does and where he is", 1, "1");
	}
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}
