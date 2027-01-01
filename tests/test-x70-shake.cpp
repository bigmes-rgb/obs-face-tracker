// The shake test (src/x70-shake-test.cpp) against a pretend head and a pretend picture.
//
// The pretend head ramps to the stick as the real one does, takes its two test switches only while it stands, and
// shows them in its status half a second late (the plugin asks twice a second). The pretend picture follows the head
// with the video delay, plus a shake that the test can make depend on the switches: a swing at each start, a swing at
// each stop, and a waver at steady speed. The test must name the switch that matters, and only that one; say so when
// none does; refuse to judge when the two normal runs disagree; and always leave the head as it found it.
//
// Build: g++ -O2 -std=c++17 -Wall -Wextra -Werror -Isrc tests/test-x70-shake.cpp src/x70-shake-test.cpp -o test-x70-shake

#include "x70-shake-test.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

static int failures = 0, checks = 0;
#define CHECK(cond, ...)                      \
	do {                                  \
		checks++;                     \
		if (!(cond)) {                \
			failures++;           \
			printf("  FAILED: "); \
			printf(__VA_ARGS__);  \
			printf("\n");         \
		}                             \
	} while (0)

static const double PI = 3.14159265358979;

struct world
{
	// what shakes, per setting (normal, hold at full current, strong drive)
	double start_deg[3] = {0.03, 0.03, 0.03};
	double stop_deg[3] = {0.02, 0.02, 0.02};
	double waver[3] = {0.002, 0.002, 0.002};
	double grow = 0.0;        // the shake grows by this share over five minutes, whatever the setting
	bool takes_switch = true; // false: the head answers "Stop the head first" for ever
	double good_pictures = 1.0;
	double offline_from = 1e9, box_stick_from = 1e9, on_air_from = 1e9, cancel_at = 1e9;
	double full_dps = 18.0, ramp_s = 1.0, delay = 0.18, ppd = 1920.0 / 9.0;
	unsigned seed = 1;

	// the head
	double pos = 0.0, v = 0.0, ramp = 0.0;
	int mth = 0, mts = 0, shown_h = 0, shown_s = 0;
	double shown_at = 0.0;
	std::string note;
	struct event
	{
		double t, amp;
	};
	std::vector<event> swings;
	int cmds = 0;
	double max_abs_pos = 0.0;

	double shake_at(double t) const
	{
		double a = 0.0;
		for (size_t i = swings.size(); i-- > 0;) {
			const double dt = t - swings[i].t;
			if (dt > 2.0)
				break;
			if (dt >= 0.0)
				a += swings[i].amp * std::exp(-dt / 0.25) * std::sin(2.0 * PI * 6.0 * dt);
		}
		return a;
	}
};

static double shape(double u)
{
	const double dead = 0.06, a = std::fabs(u);
	if (a <= dead)
		return 0.0;
	const double r = std::min(1.0, (a - dead) / (1.0 - dead));
	return (u < 0 ? -1.0 : 1.0) * r * r * (0.3 + 0.7 * r);
}

struct run_result
{
	std::string words;
	x70::shake_test::summary res;
	double took = 0.0;
	bool started = false;
	std::string why;
	int mth = 0, mts = 0;
	double end_pos = 0.0, max_pos = 0.0;
	float last_stick = 0.0f;
	double stick_zero_after_trouble = -1.0; // s from the trouble to the stick at rest
	int n_measured = 0;
};

static run_result run(world w, const std::string &csv = "")
{
	run_result rr;
	x70::shake_test st;
	std::mt19937 rng(w.seed);
	std::normal_distribution<double> gauss(0.0, 1.0);
	std::uniform_real_distribution<double> uni(0.0, 1.0);
	const double dt = 1.0 / 60.0;
	double t = 100.0, next_pic = 100.0, prev_cam = 0.0, waver_ph = 0.0;
	struct pending
	{
		double arrive;
		bool ok;
		float dx, conf;
	};
	std::vector<pending> pend;
	float stick = 0.0f;
	bool moving = false;
	const double t0 = t;
	const double trouble =
		std::min(std::min(w.offline_from, w.box_stick_from), std::min(w.on_air_from, w.cancel_at));
	auto input_now = [&]() {
		x70::shake_test::input in;
		in.now = t;
		in.head_online = t - t0 < w.offline_from;
		in.has_switches = true;
		in.hold_full = w.shown_h;
		in.strong = w.shown_s;
		in.head_note = w.note;
		in.motors_on = true;
		in.other_stick = t - t0 >= w.box_stick_from;
		in.full_dps = w.full_dps;
		in.ramp_s = w.ramp_s;
		in.cam_known = true;
		in.cam_vpan = (float)w.v;
		in.on_air = t - t0 >= w.on_air_from;
		in.delay_s = (float)w.delay;
		in.px_per_deg = (float)w.ppd;
		return in;
	};
	rr.started = st.start(input_now(), csv, rr.why);
	if (!rr.started)
		return rr;
	bool cancelled = false;
	while (st.active() && t - t0 < 900.0) {
		t += dt;
		if (!cancelled && t - t0 >= w.cancel_at) {
			st.cancel("Stop was pressed.");
			cancelled = true;
		}
		// the plugin's tick
		x70::shake_test::output out;
		st.tick(input_now(), out);
		stick = out.stick;
		if (t - t0 >= trouble && rr.stick_zero_after_trouble < 0.0 && stick == 0.0f)
			rr.stick_zero_after_trouble = t - t0 - trouble;
		if (!out.cmd.empty() && t - t0 < w.offline_from) {
			w.cmds++;
			int h = 0, s = 0;
			if (sscanf(out.cmd.c_str(), "/set?mth=%d&mts=%d", &h, &s) == 2) {
				if (std::fabs(w.v) > 1e-6 || (!w.takes_switch && (h || s))) {
					w.note = "Stop the head first, then switch.";
				} else {
					w.mth = h;
					w.mts = s;
					w.note.clear();
				}
			}
		}
		// the head's status, as the plugin has it: half a second behind
		if (t - w.shown_at >= 0.5) {
			w.shown_h = w.mth;
			w.shown_s = w.mts;
			w.shown_at = t;
		}
		// the head
		const int k = w.mts ? 2 : w.mth ? 1 : 0;
		const double grown = 1.0 + w.grow * (t - t0) / 300.0;
		const double target = shape(stick) * w.full_dps;
		const double acc = w.full_dps / (1.1 * w.ramp_s + 0.1);
		// (the real head's speed follows a soft S: the ramp, smoothed)
		if (w.ramp < target)
			w.ramp = std::min(target, w.ramp + acc * dt);
		else
			w.ramp = std::max(target, w.ramp - acc * dt);
		const double before = w.v;
		w.v += (w.ramp - w.v) * dt / 0.08;
		if (w.ramp == 0.0 && std::fabs(w.v) < 0.01)
			w.v = 0.0;
		w.pos += w.v * dt;
		w.max_abs_pos = std::max(w.max_abs_pos, std::fabs(w.pos));
		if (!moving && std::fabs(w.v) > 1e-9) {
			moving = true;
			w.swings.push_back({t, w.start_deg[k] * grown * (0.8 + 0.4 * uni(rng))});
		} else if (moving && std::fabs(w.v) < 1e-9 && std::fabs(before) > 0.0) {
			moving = false;
			w.swings.push_back({t, w.stop_deg[k] * grown * (0.8 + 0.4 * uni(rng))});
		}
		waver_ph += 2.0 * PI * 9.0 * dt;
		// the camera takes a picture 30 times a second; it reaches the plugin a video delay later, give or take
		if (t >= next_pic) {
			next_pic += 1.0 / 30.0;
			const double cam = w.pos + w.shake_at(t) + w.waver[k] * grown * w.v * std::sin(waver_ph);
			const bool ok = uni(rng) < w.good_pictures;
			pend.push_back({t + w.delay + 0.004 * gauss(rng), ok,
					(float)(-(cam - prev_cam) * w.ppd + 0.12 * gauss(rng)), ok ? 0.9f : 0.2f});
			prev_cam = cam;
		}
		while (!pend.empty() && pend.front().arrive <= t) {
			st.picture(pend.front().arrive, pend.front().ok, pend.front().dx, pend.front().conf);
			pend.erase(pend.begin());
		}
	}
	rr.words = st.words();
	rr.res = st.result();
	rr.took = t - t0;
	rr.mth = w.mth;
	rr.mts = w.mts;
	rr.end_pos = w.pos;
	rr.max_pos = w.max_abs_pos;
	rr.last_stick = stick;
	for (const auto &m : st.moves_measured())
		rr.n_measured += m.valid;
	return rr;
}

static bool has(const std::string &s, const char *part)
{
	return s.find(part) != std::string::npos;
}

static void left_as_found(const run_result &r)
{
	CHECK(r.mth == 0 && r.mts == 0, "the head's switches were left on (%d, %d)", r.mth, r.mts);
	CHECK(r.last_stick == 0.0f, "the stick was left pushed (%.2f)", r.last_stick);
}

int main(int argc, char **argv)
{
	const std::string csv = argc > 1 ? argv[1] : "";

	printf("The holding current is the cause (the start swing is five times smaller with it at full)\n");
	for (unsigned seed = 1; seed <= 3; seed++) {
		world w;
		w.seed = seed;
		w.start_deg[1] = 0.006;
		run_result r = run(w, seed == 1 ? csv : "");
		CHECK(r.started, "did not start: %s", r.why.c_str());
		CHECK(r.res.measured && r.res.repeatable, "seed %u: measured %d repeatable %d", seed, r.res.measured,
		      r.res.repeatable);
		CHECK(r.res.verdict[0][1] == -1, "seed %u: start with hold at full current: verdict %d", seed,
		      r.res.verdict[0][1]);
		CHECK(r.res.verdict[0][2] == 0 && r.res.verdict[1][1] == 0 && r.res.verdict[1][2] == 0 &&
			      r.res.verdict[2][1] == 0 && r.res.verdict[2][2] == 0,
		      "seed %u: a difference was found where there is none (%d %d %d %d %d)", seed, r.res.verdict[0][2],
		      r.res.verdict[1][1], r.res.verdict[1][2], r.res.verdict[2][1], r.res.verdict[2][2]);
		CHECK(r.words.rfind("Holding at full current makes the jolt at a start clearly smaller.\n", 0) == 0,
		      "seed %u: words: %s", seed, r.words.c_str());
		CHECK(!has(r.words, "The strong drive makes"), "seed %u: words name the strong drive", seed);
		CHECK(r.n_measured == 32, "seed %u: %d of 32 starts and stops measured", seed, r.n_measured);
		CHECK(r.took < 6.0 * 60.0, "seed %u: took %.0f s", seed, r.took);
		CHECK(std::fabs(r.end_pos) < 0.5, "seed %u: the camera ended %.2f degrees from where it began", seed,
		      r.end_pos);
		CHECK(r.max_pos < 12.0, "seed %u: the camera went %.1f degrees from where it began", seed, r.max_pos);
		left_as_found(r);
		if (seed == 1)
			printf("  took %.0f s, the camera stayed within %.1f degrees\n%s\n", r.took, r.max_pos,
			       r.words.c_str());
	}

	printf("Neither switch matters\n");
	for (unsigned seed = 11; seed <= 16; seed++) {
		world w;
		w.seed = seed;
		run_result r = run(w);
		bool any = false;
		for (int i = 0; i < 3; i++)
			for (int k = 1; k < 3; k++)
				any = any || r.res.verdict[i][k] != 0;
		CHECK(r.res.measured && r.res.repeatable && !any, "seed %u: measured %d repeatable %d, a difference %d",
		      seed, r.res.measured, r.res.repeatable, any);
		CHECK(r.words.rfind("Neither setting makes the shake clearly smaller", 0) == 0 &&
			      !has(r.words, " \xe2\x96\xbc\t") && !has(r.words, " \xe2\x96\xbc\n") &&
			      !has(r.words, " \xe2\x96\xb2\t") && !has(r.words, " \xe2\x96\xb2\n"),
		      "seed %u: words: %s", seed, r.words.c_str());
		left_as_found(r);
	}

	printf("The strong drive calms the stop and the steady speed\n");
	{
		world w;
		w.seed = 21;
		w.stop_deg[2] = 0.004;
		w.waver[2] = 0.0004;
		run_result r = run(w);
		CHECK(r.res.measured && r.res.repeatable, "measured %d repeatable %d", r.res.measured,
		      r.res.repeatable);
		CHECK(r.res.verdict[1][2] == -1 && r.res.verdict[2][2] == -1, "stop %d, steady %d", r.res.verdict[1][2],
		      r.res.verdict[2][2]);
		CHECK(r.res.verdict[0][1] == 0 && r.res.verdict[1][1] == 0 && r.res.verdict[2][1] == 0 &&
			      r.res.verdict[0][2] == 0,
		      "a difference was found where there is none");
		CHECK(r.words.rfind(
			      "The strong drive makes the swing after a stop and the waver at steady speed clearly "
			      "smaller.\n",
			      0) == 0 &&
			      !has(r.words, "Holding at full"),
		      "words: %s", r.words.c_str());
		left_as_found(r);
	}

	printf("The strong drive makes the start worse\n");
	{
		world w;
		w.seed = 22;
		w.start_deg[2] = 0.12;
		run_result r = run(w);
		CHECK(r.res.verdict[0][2] == 1, "start with the strong drive: verdict %d", r.res.verdict[0][2]);
		CHECK(r.words.rfind("Neither setting makes the shake clearly smaller", 0) == 0 &&
			      has(r.words, "The strong drive makes the jolt at a start clearly larger.\n") &&
			      has(r.words, "/s \xe2\x96\xb2\n"),
		      "words: %s", r.words.c_str());
		left_as_found(r);
	}

	printf("Something else changes while it runs (the shake grows fourfold, whatever the setting)\n");
	{
		world w;
		w.seed = 31;
		w.grow = 3.0;
		run_result r = run(w);
		CHECK(r.res.measured && !r.res.repeatable, "measured %d repeatable %d", r.res.measured,
		      r.res.repeatable);
		CHECK(r.words.rfind("This run cannot be trusted", 0) == 0 && !has(r.words, "makes") &&
			      !has(r.words, "Neither setting"),
		      "words: %s", r.words.c_str());
		left_as_found(r);
	}

	printf("Nothing shakes at all (a wide shot): it says it cannot tell, not that the settings do nothing\n");
	{
		world w;
		w.seed = 35;
		for (int k = 0; k < 3; k++)
			w.start_deg[k] = w.stop_deg[k] = w.waver[k] = 0.0;
		run_result r = run(w);
		bool any = false;
		for (int i = 0; i < 3; i++)
			for (int k = 1; k < 3; k++)
				any = any || r.res.verdict[i][k] != 0;
		CHECK(r.res.measured && r.res.repeatable && !r.res.sensitive && !any,
		      "measured %d repeatable %d sensitive %d, a difference %d", r.res.measured, r.res.repeatable,
		      r.res.sensitive, any);
		CHECK(r.words.rfind("The picture hardly shook more at starts and stops", 0) == 0, "words: %s",
		      r.words.c_str());
		left_as_found(r);
	}

	printf("The picture cannot be measured (half the pictures do not match)\n");
	{
		world w;
		w.seed = 41;
		w.good_pictures = 0.5;
		run_result r = run(w);
		CHECK(!r.res.measured && has(r.words, "could not be measured well enough"), "words: %s",
		      r.words.c_str());
		left_as_found(r);
	}

	printf("It does not start when it should not\n");
	{
		x70::shake_test st;
		x70::shake_test::input ok;
		ok.head_online = ok.has_switches = ok.motors_on = ok.cam_known = true;
		std::string why;
		x70::shake_test::input in = ok;
		in.on_air = true;
		CHECK(!st.start(in, "", why) && has(why, "streaming or recording"), "on air: %s", why.c_str());
		in = ok, why.clear();
		in.head_online = false;
		CHECK(!st.start(in, "", why) && has(why, "not answering"), "head off: %s", why.c_str());
		in = ok, why.clear();
		in.has_switches = false;
		CHECK(!st.start(in, "", why) && has(why, "build 53"), "old head: %s", why.c_str());
		in = ok, why.clear();
		in.motors_on = false;
		CHECK(!st.start(in, "", why) && has(why, "motors are off"), "motors off: %s", why.c_str());
		in = ok, why.clear();
		in.cam_known = false;
		CHECK(!st.start(in, "", why) && has(why, "angle reports"), "no reports: %s", why.c_str());
		in = ok, why.clear();
		in.other_stick = true;
		CHECK(!st.start(in, "", why) && has(why, "joystick"), "stick in use: %s", why.c_str());
		in = ok, why.clear();
		in.picture = false;
		CHECK(!st.start(in, "", why) && has(why, "filter on"), "no picture: %s", why.c_str());
		CHECK(!st.active() && has(st.words(), "did not start. The tracker is not getting"),
		      "after refusing: active %d, words: %s", (int)st.active(), st.words().c_str());
		why.clear();
		CHECK(st.start(ok, "", why) && st.active(), "did not start when all is well: %s", why.c_str());
		CHECK(!st.start(ok, "", why) && has(why, "already running"), "started twice");
	}

	printf("Someone takes the joystick while hold at full current is on\n");
	{
		world w;
		w.box_stick_from = 106.5;
		run_result r = run(w);
		CHECK(r.stick_zero_after_trouble >= 0.0 && r.stick_zero_after_trouble < 0.05,
		      "the stick was let go %.2f s after", r.stick_zero_after_trouble);
		CHECK(has(r.words, "Stopped: Someone took the joystick.") && has(r.words, "back to normal"),
		      "words: %s", r.words.c_str());
		CHECK(r.took < 106.5 + 12.0, "it took %.0f s to end", r.took - 106.5);
		left_as_found(r);
	}

	printf("OBS goes live while it runs\n");
	{
		world w;
		w.on_air_from = 200.0;
		run_result r = run(w);
		CHECK(r.stick_zero_after_trouble >= 0.0 && r.stick_zero_after_trouble < 0.05,
		      "the stick was let go %.2f s after", r.stick_zero_after_trouble);
		CHECK(has(r.words, "Stopped: OBS went live.") && has(r.words, "back to normal"), "words: %s",
		      r.words.c_str());
		left_as_found(r);
	}

	printf("Stop is pressed while it runs\n");
	{
		world w;
		w.cancel_at = 190.0;
		run_result r = run(w);
		CHECK(r.stick_zero_after_trouble >= 0.0 && r.stick_zero_after_trouble < 0.05,
		      "the stick was let go %.2f s after", r.stick_zero_after_trouble);
		CHECK(has(r.words, "Stopped: Stop was pressed.") && has(r.words, "back to normal"), "words: %s",
		      r.words.c_str());
		left_as_found(r);
	}

	printf("The head does not take the switch\n");
	{
		world w;
		w.takes_switch = false;
		run_result r = run(w);
		CHECK(has(r.words, "The head did not take the switch: Stop the head first, then switch."), "words: %s",
		      r.words.c_str());
		CHECK(r.took > 80.0 && r.took < 110.0, "took %.0f s", r.took);
		left_as_found(r);
	}

	printf("The head goes off while hold at full current is on\n");
	{
		world w;
		w.offline_from = 100.0;
		run_result r = run(w);
		CHECK(has(r.words, "Stopped: The head stopped answering.") && has(r.words, "may still be on"),
		      "words: %s", r.words.c_str());
		CHECK(r.last_stick == 0.0f, "the stick was left pushed");
		CHECK(r.took < 100.0 + 12.0, "it took %.0f s to end", r.took - 100.0);
	}

	if (!csv.empty()) {
		printf("The file of measurements\n");
		std::ifstream f(csv);
		std::string line;
		int n[128] = {};
		while (std::getline(f, line))
			if (line.size() > 1 && line[1] == ',')
				n[(int)line[0] & 127]++;
		CHECK(n['S'] == 3 && n['M'] == 40 && n['R'] == 32 && n['P'] > 8000 && n['H'] > 15000,
		      "rows: S %d, M %d, R %d, P %d, H %d", n['S'], n['M'], n['R'], n['P'], n['H']);
	}

	printf("%d checks, %d failed\n", checks, failures);
	printf(failures ? "FAILED\n" : "PASSED\n");
	return failures ? 1 : 0;
}
