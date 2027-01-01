#include "x70-shake-test.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace x70 {

// Each setting: two moves to warm up (not counted: after a change of drive mode the driver tunes itself on the first
// moves), then four slow and four brisk, right and left in turn so the camera ends where it began.
static const int WARM = 2, SLOW = 4, BRISK = 4, PER_SETTING = WARM + SLOW + BRISK;
static const double SLOW_DPS = 1.5, BRISK_DPS = 4.0;
static const double DRIVE_S = 2.4;
// The rest before each start is longer than the driver's fade to its holding current (0.44 s, then about 3 s), so a
// start under "normal" really begins from the half current.
static const double REST_S = 4.2, SETTLE_S = 3.0, SWITCH_WAIT_S = 8.0, STOP_WAIT_S = 6.0;
static const float STILL_DPS = 0.02f;
static const double DELAY_DEFAULT_S = 0.18; // the church's measured video delay, until this camera's is known
static const double SWING_FROM_S = -0.05, SWING_S = 1.5;
// The normal run comes twice, first and last: if those two differ, something other than the setting changed.
static int block_setting(int b)
{
	static const int s[shake_test::BLOCKS] = {0, 1, 2, 0};
	return s[b < 0 || b >= shake_test::BLOCKS ? 0 : b];
}
static const double START_S = 0.8;
static const float CONF_MIN = 0.6f;

const char *shake_test::setting_name(int k)
{
	static const char *n[SETTINGS] = {"normal", "hold at full current", "strong drive"};
	return n[k < 0 || k >= SETTINGS ? 0 : k];
}

void shake_test::say(const std::string &w, int p)
{
	std::lock_guard<std::mutex> lk(m);
	text = w;
	pr = p;
	on = ph != ph_idle && ph != ph_done;
}

bool shake_test::active() const
{
	std::lock_guard<std::mutex> lk(m);
	return on;
}

int shake_test::progress() const
{
	std::lock_guard<std::mutex> lk(m);
	return pr;
}

std::string shake_test::words() const
{
	std::lock_guard<std::mutex> lk(m);
	return text;
}

// The stick position that asks for this speed: the head's curve (x70_joystick_feel.h, shape) is r * r * (0.3 + 0.7 r)
// of the full speed, r running from the dead band's edge (0.06) to full stick.
float shake_test::stick_for(double dps) const
{
	if (!(first.full_dps > 0.0))
		return dps > 2.0 ? 0.75f : 0.5f;
	const double want = std::min(1.0, dps / first.full_dps);
	double lo = 0.0, hi = 1.0;
	for (int i = 0; i < 30; i++) {
		const double r = 0.5 * (lo + hi);
		(r * r * (0.3 + 0.7 * r) < want ? lo : hi) = r;
	}
	return (float)(0.06 + 0.94 * hi);
}

bool shake_test::start(const input &in, const std::string &csv, std::string &why)
{
	if (active()) {
		why = "The shake test is already running.";
		return false;
	}
	if (in.on_air)
		why = "Not while OBS is streaming or recording: the test turns the camera by itself for about four minutes.";
	else if (!in.head_online)
		why = "The head is not answering.";
	else if (!in.has_switches)
		why = "The head needs build 53 or newer for this test. Update it first (Updates page).";
	else if (!in.motors_on)
		why = "The motors are off. Switch them on first.";
	else if (!in.cam_known)
		why = "The head's angle reports are not coming in (the camera link is down, or the head is on the older "
		      "protocol).";
	else if (in.other_stick)
		why = "Someone is on the joystick. Let go first.";
	else if (!in.picture)
		why = "The tracker is not getting the camera's picture. Switch the Face Tracker filter on first.";
	if (!why.empty()) {
		ph = ph_idle;
		say("The shake test did not start. " + why, 0);
		return false;
	}
	first = in;
	csv_path = csv;
	pics.clear();
	moves.clear();
	heads.clear();
	measured.clear();
	res = summary();
	failed = false;
	fail_why.clear();
	block = setting = 0;
	move_i = 0;
	cmd_sent = false;
	t_start = t_phase = in.now;
	ph = ph_switch;
	say("Starting: the camera turns left and right by itself.", 0);
	return true;
}

void shake_test::fail(const std::string &why)
{
	if (ph == ph_idle || ph == ph_done || ph == ph_restore)
		return;
	failed = true;
	fail_why = why;
	cmd_sent = false;
	ph = ph_restore;
	t_phase = -1.0; // set at the next tick
	say("Stopping: " + why, progress());
}

void shake_test::cancel(const std::string &why)
{
	fail(why);
}

void shake_test::picture(double t, bool ok, float dx, float conf)
{
	if (ph == ph_idle || ph == ph_done)
		return;
	pics.push_back({t, ok ? dx : 0.0f, ok ? conf : 0.0f, ok});
}

void shake_test::next_move(double now)
{
	move mv;
	mv.block = block;
	mv.setting = setting;
	mv.warm = move_i < WARM;
	mv.brisk = move_i >= WARM + SLOW;
	mv.dir = move_i % 2 == 0 ? 1 : -1;
	mv.t_on = now;
	moves.push_back(mv);
	ph = ph_drive;
	t_phase = now;
	char b[160];
	snprintf(b, sizeof b, "Part %d of %d (%s%s): start and stop %d of %d.", block + 1, BLOCKS,
		 setting_name(setting), block == BLOCKS - 1 ? " again" : "", move_i + 1, PER_SETTING);
	say(b, (int)(100.0 * (block * PER_SETTING + move_i) / (BLOCKS * PER_SETTING)));
}

void shake_test::tick(const input &in, output &out)
{
	out = output();
	if (ph == ph_idle || ph == ph_done)
		return;
	heads.push_back({in.now, in.cam_vpan});
	const bool still = std::fabs(in.cam_vpan) < STILL_DPS;
	if (ph != ph_restore) {
		if (in.on_air)
			fail("OBS went live.");
		else if (in.other_stick)
			fail("Someone took the joystick.");
		else if (!in.head_online)
			fail("The head stopped answering.");
		else if (!in.motors_on)
			fail("The motors were switched off.");
		else if (!in.cam_known)
			fail("The head's angle reports stopped.");
	}
	const int want_h = ph == ph_restore ? 0 : setting == 1, want_s = ph == ph_restore ? 0 : setting == 2;
	switch (ph) {
	case ph_switch:
	case ph_restore: {
		if (t_phase < 0.0)
			t_phase = in.now;
		const bool shows = in.head_online && in.hold_full == want_h && in.strong == want_s;
		const bool gave_up = in.now - t_phase > SWITCH_WAIT_S;
		// The head takes a switch only while it stands, and it may still be finishing its stop when its reported
		// speed first reads nothing: asked again every second and a half until its status shows the switch.
		if ((!cmd_sent || (!shows && in.now - t_cmd > 1.5)) && (still || !in.cam_known) && !gave_up) {
			char b[40];
			snprintf(b, sizeof b, "/set?mth=%d&mts=%d", want_h, want_s);
			out.cmd = b;
			cmd_sent = true;
			t_cmd = in.now;
			break;
		}
		// (putting them back: if the head never stood still to be asked, its status is taken at its word)
		const bool taken = shows && (cmd_sent || (ph == ph_restore && gave_up));
		if (ph == ph_switch && taken) {
			ph = ph_settle;
			t_phase = in.now;
			char b[120];
			snprintf(b, sizeof b, "Part %d of %d (%s%s): letting the motors settle.", block + 1, BLOCKS,
				 setting_name(setting), block == BLOCKS - 1 ? " again" : "");
			say(b, (int)(100.0 * block / BLOCKS));
		} else if (ph == ph_switch && gave_up) {
			fail("The head did not take the switch" +
			     (in.head_note.empty() ? std::string(".") : ": " + in.head_note));
		} else if (ph == ph_restore && (taken || gave_up)) {
			ph = ph_done;
			if (failed) {
				say("Stopped: " + fail_why +
					    (taken ? " The head's test switches are back to normal."
						   : " The head's test switches may still be on: look at its page (System, "
						     "Motor tests), or restart the head."),
				    0);
			} else {
				analyse();
				write_csv();
			}
		}
		break;
	}
	case ph_settle:
		if (in.now - t_phase >= SETTLE_S)
			next_move(in.now);
		break;
	case ph_drive: {
		move &mv = moves.back();
		out.stick = (float)mv.dir * stick_for(mv.brisk ? BRISK_DPS : SLOW_DPS);
		if (in.now - mv.t_on >= DRIVE_S) {
			mv.t_off = in.now;
			out.stick = 0.0f;
			ph = ph_stopping;
			t_phase = in.now;
			float top = 0.0f;
			for (size_t i = heads.size(); i-- > 0 && heads[i].first >= mv.t_on;)
				top = std::max(top, std::fabs(heads[i].second));
			if (top < 0.2f)
				fail("The head did not turn when the stick was pushed. Are its pan limits set where it "
				     "stands, or is it blocked?");
		}
		break;
	}
	case ph_stopping: {
		move &mv = moves.back();
		if (still && in.now - mv.t_off > 0.3) {
			mv.t_still = in.now;
			ph = ph_rest;
		} else if (in.now - mv.t_off > STOP_WAIT_S) {
			fail("The head did not come to a stop.");
		}
		break;
	}
	case ph_rest:
		if (in.now - moves.back().t_still >= REST_S) {
			if (++move_i < PER_SETTING) {
				next_move(in.now);
			} else {
				move_i = 0;
				cmd_sent = false;
				t_phase = in.now;
				ph = ++block < BLOCKS ? ph_switch : ph_restore;
				setting = block_setting(block);
				if (ph == ph_restore)
					say("Done measuring: putting the head's switches back to normal.", 99);
			}
		}
		break;
	default:
		break;
	}
}

// lower quartile, median, upper quartile
static void quartiles(std::vector<float> v, float q[3])
{
	q[0] = q[1] = q[2] = 0.0f;
	if (v.empty())
		return;
	std::sort(v.begin(), v.end());
	auto at = [&](double f) {
		const double x = f * (double)(v.size() - 1);
		const size_t i = (size_t)x;
		const double u = x - (double)i;
		return (float)(v[i] + (i + 1 < v.size() ? (v[i + 1] - v[i]) * u : 0.0));
	};
	q[0] = at(0.25);
	q[1] = at(0.5);
	q[2] = at(0.75);
}

// Two sets of moves are clearly different only when a rank test says so (Mann-Whitney, 1 chance in 100 of saying it
// of two alike sets) and their means are 30 % or more apart: with eight moves a set, less is the test's own spread.
// -1: a is clearly smaller than b, +1 clearly larger, 0 neither.
static int differs(const std::vector<float> &a, const std::vector<float> &b)
{
	if (a.size() < 5 || b.size() < 5)
		return 0;
	double below = 0.0;
	for (const float x : a)
		for (const float y : b)
			below += x < y ? 1.0 : x == y ? 0.5 : 0.0;
	const double n = (double)a.size() * (double)b.size();
	const double z = (below - 0.5 * n) / std::sqrt(n * (double)(a.size() + b.size() + 1) / 12.0);
	// (means, not middles: a setting may calm the slow moves much and the brisk ones little)
	double ma = 0.0, mb = 0.0;
	for (const float x : a)
		ma += x / (double)a.size();
	for (const float y : b)
		mb += y / (double)b.size();
	if (z > 2.576 && ma < 0.7 * mb)
		return -1;
	if (z < -2.576 && ma > 1.4 * mb)
		return 1;
	return 0;
}

void shake_test::analyse()
{
	const double delay = first.delay_s >= 0.03f ? first.delay_s : DELAY_DEFAULT_S;
	const double ramp = std::min(DRIVE_S - 0.9, 1.1 * first.ramp_s + 0.1);
	std::vector<double> T;
	T.reserve(pics.size());
	for (const auto &p : pics)
		T.push_back(p.t);
	auto range = [&](double a, double b, size_t &i0, size_t &i1) {
		i0 = (size_t)(std::lower_bound(T.begin(), T.end(), a) - T.begin());
		i1 = (size_t)(std::upper_bound(T.begin(), T.end(), b) - T.begin());
	};
	// The camera's own time between two pictures. Pictures reach the plugin a few milliseconds early or late, which
	// would read as a wavering speed, so each picture's time step is taken as a whole number of the usual one.
	double step = 1.0 / 30.0;
	{
		std::vector<float> d;
		for (size_t i = 1; i < T.size(); i++)
			d.push_back((float)(T[i] - T[i - 1]));
		float q[3];
		quartiles(d, q);
		if (q[1] > 0.005f && q[1] < 0.2f)
			step = q[1];
	}
	// the picture's speed at picture i, px/s
	auto speed = [&](size_t i) {
		const double n = i > 0 ? std::floor((T[i] - T[i - 1]) / step + 0.5) : 1.0;
		return pics[i].dx / (float)(step * std::max(1.0, std::min(6.0, n)));
	};
	// how far the summed shift swings in a window; false when the background could not be matched there
	auto swing_in = [&](double a, double b, float &sw) {
		size_t i0, i1;
		range(a, b, i0, i1);
		if (i1 < i0 + 20)
			return false;
		double c = 0.0, lo = 0.0, hi = 0.0;
		int good = 0;
		for (size_t i = i0; i < i1; i++) {
			good += pics[i].ok && pics[i].conf >= CONF_MIN;
			c += pics[i].dx;
			lo = std::min(lo, c);
			hi = std::max(hi, c);
		}
		sw = (float)(hi - lo);
		return good * 5 >= (int)(i1 - i0) * 4;
	};
	// How unevenly the picture's speed runs in a window: each picture's speed against the mean of its two
	// neighbours, root mean square. A steady speeding up reads as nothing, a knock or a swing does. (The largest
	// single jump was tried first: it depends on where the pictures fall in the swing and read 100 to 360 px/s for
	// the same shake.)
	auto jolt_in = [&](double a, double b, float &jolt) {
		size_t i0, i1;
		range(a, b, i0, i1);
		jolt = 0.0f;
		if (i1 < i0 + 15)
			return false;
		int good = 0;
		double sum = 0.0;
		for (size_t i = i0 + 1; i + 1 < i1; i++) {
			good += pics[i].ok && pics[i].conf >= CONF_MIN;
			const double e = speed(i) - 0.5 * (speed(i - 1) + speed(i + 1));
			sum += e * e;
		}
		jolt = (float)std::sqrt(sum / (double)(i1 - i0 - 2));
		return good * 5 >= (int)(i1 - i0 - 2) * 4;
	};
	std::vector<float> still, still_jolt;
	for (const auto &mv : moves) {
		if (mv.warm || mv.t_still <= 0.0)
			continue;
		move_result r;
		r.block = mv.block;
		r.setting = mv.setting;
		r.brisk = mv.brisk;
		size_t i0, i1;
		// the start: the first moments after the push (the motor's first steps, and what they set swinging)
		bool ok = jolt_in(mv.t_on + delay - 0.1, mv.t_on + delay + START_S, r.jolt);
		// the stop: from the moment the head said it stood
		ok = swing_in(mv.t_still + delay + SWING_FROM_S, mv.t_still + delay + SWING_FROM_S + SWING_S,
			      r.swing) &&
		     ok;
		// steady speed
		range(mv.t_on + delay + ramp + 0.3, mv.t_off + delay - 0.05, i0, i1);
		if (i1 >= i0 + 8) {
			std::vector<float> v;
			for (size_t i = i0; i < i1; i++)
				v.push_back(speed(i));
			float q[3];
			quartiles(v, q);
			if (std::fabs(q[1]) > 1.0f)
				r.ripple = (q[2] - q[0]) / 1.349f / std::fabs(q[1]);
		}
		r.valid = ok;
		measured.push_back(r);
		// the head at rest, for comparison: the last part of the rest after this move
		float sw = 0.0f;
		const double a = mv.t_still + delay + SWING_FROM_S + SWING_S + 0.4;
		if (swing_in(a, a + SWING_S, sw))
			still.push_back(sw);
		if (jolt_in(a, a + START_S + 0.1, sw))
			still_jolt.push_back(sw);
	}
	float q[3];
	quartiles(still, q);
	res.still = q[1];
	quartiles(still_jolt, q);
	res.still_jolt = q[1];

	// Slow and brisk moves shake by different amounts, so each move is set against the normal moves of its own
	// kind: 1 is "as normal". The numbers given are those shares of the normal median.
	auto value = [](const move_result &r, int what) { return what == 0 ? r.jolt : what == 1 ? r.swing : r.ripple; };
	float (*const out[3])[3] = {res.jolt, res.swing, res.ripple};
	std::vector<float> share[3][BLOCKS];
	for (int what = 0; what < 3; what++) {
		std::vector<float> normal[2], all;
		for (const auto &r : measured)
			if (r.valid && r.setting == 0) {
				normal[r.brisk].push_back(value(r, what));
				all.push_back(value(r, what));
			}
		float ref[2], scale[3];
		for (int k = 0; k < 2; k++) {
			quartiles(normal[k], q);
			ref[k] = q[1];
		}
		quartiles(all, scale);
		for (const auto &r : measured)
			if (r.valid)
				share[what][r.block].push_back(ref[r.brisk] > 1e-6f ? value(r, what) / ref[r.brisk]
										    : 1.0f);
		for (int k = 0; k < SETTINGS; k++) {
			std::vector<float> v;
			for (int b = 0; b < BLOCKS; b++)
				if (block_setting(b) == k)
					v.insert(v.end(), share[what][b].begin(), share[what][b].end());
			if (what == 0)
				res.n[k] = (int)v.size();
			quartiles(v, q);
			for (int i = 0; i < 3; i++)
				out[what][k][i] = q[i] * scale[1];
		}
	}
	res.measured = res.n[0] >= 10 && res.n[1] >= 5 && res.n[2] >= 5 && share[0][0].size() >= 5 &&
		       share[0][BLOCKS - 1].size() >= 5;
	if (!res.measured) {
		say("The test ran, but the picture could not be measured well enough (a plain wall, or people moving in "
		    "the picture). Point the camera at a still part of the stage with some detail in it and run it again. "
		    "The head's test switches are back to normal.",
		    0);
		return;
	}
	res.repeatable = true;
	for (int what = 0; what < 3; what++) {
		std::vector<float> normal = share[what][0];
		normal.insert(normal.end(), share[what][BLOCKS - 1].begin(), share[what][BLOCKS - 1].end());
		for (int k = 1; k < SETTINGS; k++)
			res.verdict[what][k] = differs(share[what][k], normal);
		if (differs(share[what][BLOCKS - 1], share[what][0]) != 0)
			res.repeatable = false;
	}
	// (a start always reads a little above rest: the head's own speeding up is not perfectly smooth)
	res.sensitive = res.jolt[0][1] > 3.0f * res.still_jolt || res.swing[0][1] > 2.0f * res.still;
	// What it found, for the window: a headline, then a small table (cells parted by tabs: the measure, then the
	// three settings; a cell ends in a down or up arrow when it is clearly smaller or larger than normal), then notes.
	static const char *names[3] = {"the jolt at a start", "the swing after a stop", "the waver at steady speed"};
	static const char *mark[3] = {" \xe2\x96\xbc", "", " \xe2\x96\xb2"};
	const bool deg = first.px_per_deg > 1.0f;
	char b[200];
	std::string w;
	if (!res.repeatable) {
		w = "This run cannot be trusted: the normal run at the start and the one at the end differed, so something "
		    "else changed meanwhile (people in the picture, the mount, the motors warming up). Run it again.";
	} else {
		bool any = false;
		std::string larger;
		for (int k = 1; k < SETTINGS; k++) {
			std::string less, more;
			for (int i = 0; i < 3; i++) {
				std::string &to = res.verdict[i][k] < 0 ? less : more;
				if (res.verdict[i][k])
					to += (to.empty() ? "" : " and ") + std::string(names[i]);
			}
			const std::string who = k == 1 ? "Holding at full current" : "The strong drive";
			if (!less.empty()) {
				any = true;
				w += who + " makes " + less + " clearly smaller" +
				     (more.empty() ? "" : ", but " + more + " clearly larger") + ". ";
			} else if (!more.empty()) {
				larger += " " + who + " makes " + more + " clearly larger.";
			}
		}
		if (!any && !res.sensitive)
			w = "The picture hardly shook more at starts and stops than it reads with the head at rest, so this "
			    "run cannot tell the settings apart. Zoom in as for a sermon and run it again.";
		else if (!any)
			w = "Neither setting makes the shake clearly smaller in the picture: this points away from the "
			    "drivers' holding current and drive mode." +
			    larger;
		else
			w += larger.empty() ? "" : larger.substr(1);
		while (!w.empty() && w.back() == ' ')
			w.pop_back();
	}
	w += "\n\tNormal\tHold at full current\tStrong drive\nJolt at a start";
	for (int k = 0; k < SETTINGS; k++) {
		if (deg)
			snprintf(b, sizeof b, "\t%.2f\xc2\xb0/s%s", res.jolt[k][1] / first.px_per_deg,
				 mark[res.verdict[0][k] + 1]);
		else
			snprintf(b, sizeof b, "\t%.0f px/s%s", res.jolt[k][1], mark[res.verdict[0][k] + 1]);
		w += b;
	}
	w += "\nSwing after a stop";
	for (int k = 0; k < SETTINGS; k++) {
		snprintf(b, sizeof b, "\t%.1f px%s", res.swing[k][1], mark[res.verdict[1][k] + 1]);
		w += b;
	}
	w += "\nWaver at steady speed";
	for (int k = 0; k < SETTINGS; k++) {
		snprintf(b, sizeof b, "\t%.0f %%%s", 100.0f * res.ripple[k][1], mark[res.verdict[2][k] + 1]);
		w += b;
	}
	w += "\n\xe2\x96\xbc clearly smaller than normal, \xe2\x96\xb2 clearly larger; no mark: no clear difference. ";
	if (deg)
		snprintf(b, sizeof b, "With the head at rest the jolt reads %.2f\xc2\xb0/s and the swing %.1f px.",
			 res.still_jolt / first.px_per_deg, res.still);
	else
		snprintf(b, sizeof b, "With the head at rest the jolt reads %.0f px/s and the swing %.1f px.",
			 res.still_jolt, res.still);
	w += b;
	snprintf(b, sizeof b, "\n%d starts and stops measured. The head's test switches are back to normal.",
		 res.n[0] + res.n[1] + res.n[2]);
	w += b;
	if (!csv_path.empty())
		w += " Every measurement is in " + csv_path.substr(csv_path.find_last_of("/\\") + 1) + ".";
	say(w, 100);
}

void shake_test::write_csv() const
{
	if (csv_path.empty())
		return;
	FILE *f = fopen(csv_path.c_str(), "w");
	if (!f)
		return;
	fprintf(f, "# X70 shake test. Times in s from its start. Settings: 0 normal, 1 hold at full current, 2 strong "
		   "drive.\n");
	fprintf(f, "# stick full speed %.2f deg/s, smoothness %.1f s, video delay %.3f s%s, %.1f px per degree\n",
		first.full_dps, first.ramp_s, first.delay_s >= 0.03f ? first.delay_s : DELAY_DEFAULT_S,
		first.delay_s >= 0.03f ? "" : " (assumed)", first.px_per_deg);
	fprintf(f, "# S,setting,moves,jolt q1,median,q3 (px/s),swing q1,median,q3 (px),ripple q1,median,q3; each move "
		   "compared with the normal moves of its own kind (slow, brisk), on the scale of the normal median\n");
	for (int k = 0; k < SETTINGS; k++)
		fprintf(f, "S,%d,%d,%.1f,%.1f,%.1f,%.2f,%.2f,%.2f,%.4f,%.4f,%.4f\n", k, res.n[k], res.jolt[k][0],
			res.jolt[k][1], res.jolt[k][2], res.swing[k][0], res.swing[k][1], res.swing[k][2],
			res.ripple[k][0], res.ripple[k][1], res.ripple[k][2]);
	fprintf(f,
		"# with the head at rest: swing median %.2f px, jolt median %.1f px/s; the two normal runs agree: %d\n",
		res.still, res.still_jolt, (int)res.repeatable);
	fprintf(f, "# M,part,setting,warm-up,brisk,direction,stick pushed,let go,head still\n");
	for (const auto &mv : moves)
		fprintf(f, "M,%d,%d,%d,%d,%d,%.3f,%.3f,%.3f\n", mv.block, mv.setting, (int)mv.warm, (int)mv.brisk,
			mv.dir, mv.t_on - t_start, mv.t_off - t_start, mv.t_still - t_start);
	fprintf(f, "# R,part,setting,brisk,valid,jolt px/s,swing px,ripple\n");
	for (const auto &r : measured)
		fprintf(f, "R,%d,%d,%d,%d,%.1f,%.2f,%.4f\n", r.block, r.setting, (int)r.brisk, (int)r.valid, r.jolt,
			r.swing, r.ripple);
	fprintf(f, "# H,time,reported pan speed deg/s\n");
	for (const auto &h : heads)
		fprintf(f, "H,%.3f,%.3f\n", h.first - t_start, h.second);
	fprintf(f, "# P,arrival time,background shift px,confidence,matched\n");
	for (const auto &p : pics)
		fprintf(f, "P,%.4f,%.3f,%.2f,%d\n", p.t - t_start, p.dx, p.conf, (int)p.ok);
	fclose(f);
}

} // namespace x70
