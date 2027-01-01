// Tests of the X70 operator law in closed loop (the plugin's real estimator, law and motion profile; see x70-sim.hpp).
// Pass conditions are those of docs/AUDIT.md Section 8, Stage 3. Exit code = number of failed checks.
//
// Build and run (from the repository root):
//   g++ -O2 -std=c++17 tests/test-x70-law.cpp src/x70-framing-law.cpp src/x70-stage-estimator.cpp -o test-x70-law
//   ./test-x70-law tests/data/footage-2026-11-28.csv
#include "x70-sim.hpp"
#include "../src/x70-head-path.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <random>
#include <sstream>
#include <string>

using namespace x70sim;

static int failures = 0;
static void check(bool ok, const char *what, double value, const char *cond)
{
	printf("  [%s] %-62s %8.3f   (pass: %s)\n", ok ? " ok " : "FAIL", what, value, cond);
	if (!ok)
		failures++;
}

static const float HFOV = 13.0f;
static const float BODY = 5.0f; // body box height, degrees (about 0.7 of the picture height)

// the head top's place for the default headroom (12 % from the top), degrees from the middle of the picture
static float head_place()
{
	const float f = 960.0f / std::tan(0.5f * HFOV * 3.14159265f / 180.0f);
	return std::atan((540.0f - 0.12f * 1080.0f) / f) * 180.0f / 3.14159265f;
}

static float smoothstep(float u)
{
	u = u < 0 ? 0 : (u > 1 ? 1 : u);
	return u * u * (3 - 2 * u);
}

// A move of 'dist' (share of the width) between t0 and t1, standing before and after. 'human' gives the speed a
// human shape (eased start and stop); otherwise a constant pace.
static stage_path move(float dist, float t0, float t1, float T, bool human = true)
{
	stage_path p;
	const float W = HFOV;
	for (double t = 0; t <= T; t += 1.0 / 240) {
		const float u = (float)((t - t0) / (t1 - t0));
		const float s = human ? smoothstep(u) : (u < 0 ? 0 : (u > 1 ? 1 : u));
		p.t.push_back(t);
		p.pan.push_back(dist * W * s);
		p.head.push_back(head_place());
		p.body.push_back(BODY);
	}
	return p;
}

static stage_path walk(float dist, float t0, float t1, float T, float ramp = 0.6f)
{
	stage_path p;
	const float W = HFOV, dur = t1 - t0, vpk = dist * W / (dur - ramp);
	float x = 0;
	for (double t = 0; t <= T; t += 1.0 / 240) {
		const float u = (float)(t - t0);
		float v = 0;
		if (u > 0 && u < dur)
			v = vpk * std::min(1.0f, std::min(u / ramp, (dur - u) / ramp));
		x += v / 240.0f;
		p.t.push_back(t);
		p.pan.push_back(x);
		p.head.push_back(head_place());
		p.body.push_back(BODY);
	}
	return p;
}

struct scen_result
{
	float start = -1;       // s after he starts, first camera motion
	float rest_s = 0;       // s after he stops until the camera first stands still (for at least half a second)
	float reframe_gap = 99; // s between that rest and the next camera move (a reframe), 99 = none
	float after_s = 0;      // s the camera moves after he stops
	float after_share = 0;  // camera travel after he stops, share of his move
	int reversals_after = 0;
	float total_travel = 0; // share of the width
	float final_off = 0;    // share of the width
	float worst_off = 0;
};

static scen_result scen_measure(const stage_path &p, const trace &tr, float t0, float t1)
{
	scen_result r;
	(void)t0;
	const float W = tr.width_deg, eps = 0.005f * W;
	// start: when the camera reaches half his peak speed, less when he did
	{
		float vpk = 0;
		for (size_t i = 0; i < tr.t.size(); i++)
			vpk = std::max(vpk, std::fabs(tr.vsubj[i]));
		double ts = -1, tc = -1;
		for (size_t i = 0; i < tr.t.size(); i++) {
			if (ts < 0 && std::fabs(tr.vsubj[i]) > 0.5f * vpk)
				ts = tr.t[i];
			if (ts >= 0 && tc < 0 && std::fabs(tr.vcam[i]) > 0.5f * vpk)
				tc = tr.t[i];
		}
		r.start = (ts >= 0 && tc >= 0) ? (float)(tc - ts) : 99.0f;
	}
	double after_travel = 0, total = 0;
	int last = 0;
	double last_t = -10;
	bool any = false;
	for (size_t i = 0; i < tr.t.size(); i++) {
		const double t = tr.t[i];
		const float v = tr.vcam[i];
		total += std::fabs(v) * tr.dt;
		if (std::fabs(v) > eps) {
			if (t > t1) {
				r.after_s = (float)(t - t1);
				const int s = v > 0 ? 1 : -1;
				if (any && s != last && t - last_t < 2.0)
					r.reversals_after++;
				last = s;
				any = true;
				last_t = t;
			}
		}
		if (t > t1)
			after_travel += std::fabs(v) * tr.dt;
		r.worst_off = std::max(r.worst_off, std::fabs(tr.err[i]) / W);
	}
	// first rest after his stop, and how long until the camera moved again
	{
		double still_since = -1, rest_at = -1;
		for (size_t i = 0; i < tr.t.size(); i++) {
			const double t = tr.t[i];
			if (t < t1)
				continue;
			const bool mv = std::fabs(tr.vcam[i]) > eps;
			if (rest_at < 0) {
				if (!mv) {
					if (still_since < 0)
						still_since = t;
					if (t - still_since >= 0.5)
						rest_at = still_since;
				} else {
					still_since = -1;
				}
			} else if (mv) {
				r.reframe_gap = (float)(t - rest_at);
				break;
			}
		}
		r.rest_s = rest_at < 0 ? 99.0f : (float)(rest_at - t1);
	}
	const float moved = std::fabs(p.pan.back() - p.pan.front());
	r.after_share = moved > 0 ? (float)(after_travel / moved) : 0;
	r.total_travel = (float)(total / W);
	r.final_off = std::fabs(tr.err.back()) / W;
	return r;
}

// X70_TRACE=name writes that scenario's time series to name.csv (first configuration only)
static void dump(const char *name, const trace &tr)
{
	static int seen = 0;
	const char *want = getenv("X70_TRACE");
	if (!want || strcmp(want, name) != 0)
		return;
	// X70_TRACE_N picks which run of that scenario (0 = the first configuration)
	const int pick = getenv("X70_TRACE_N") ? atoi(getenv("X70_TRACE_N")) : 0;
	if (seen++ != pick)
		return;
	std::string fn = std::string(name) + ".csv";
	FILE *f = fopen(fn.c_str(), "w");
	if (!f)
		return;
	fprintf(f,
		"t,subj,cam,vsubj,vcam,cmd,err,mode,subj_tilt,cam_tilt,vcam_tilt,tmode,est_p,est_v,est_vq,err_tilt\n");
	for (size_t i = 0; i < tr.t.size(); i += 6)
		fprintf(f, "%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%d,%.4f,%.4f,%.4f,%d,%.4f,%.4f,%.4f,%.4f\n", tr.t[i],
			tr.subj[i], tr.cam[i], tr.vsubj[i], tr.vcam[i], tr.cmd[i], tr.err[i], tr.mode[i],
			tr.subj_tilt[i], tr.cam_tilt[i], tr.vcam_tilt[i], tr.tmode[i], tr.est_p[i], tr.est_v[i],
			tr.est_vq[i], tr.err_tilt[i]);
	fclose(f);
}

static bool g_predictive = getenv("X70_PREDICTIVE") != nullptr; // the Predictive feel instead of Normal
static bool g_lively = getenv("X70_LIVELY") != nullptr;         // the Lively feel instead of Normal
static x70::law_settings normal_settings()
{
	x70::law_settings s;
	x70::feel_normal(s);
	if (g_predictive)
		x70::feel_predictive(s);
	if (g_lively)
		x70::feel_lively(s);
	if (const char *v = getenv("X70_PLAN")) { // tuning aid: "plan_centre=0.6,plan_change=0.2"
		std::stringstream ss(v);
		std::string kv;
		while (std::getline(ss, kv, ',')) {
			const size_t q = kv.find('=');
			if (q == std::string::npos)
				continue;
			const std::string k = kv.substr(0, q);
			const float x = (float)atof(kv.c_str() + q + 1);
			if (k == "plan_centre")
				s.plan_centre = x;
			else if (k == "plan_change")
				s.plan_change = x;
			else if (k == "plan_tau")
				s.plan_tau = x;
			else if (k == "plan_start")
				s.plan_start = x;
			else if (k == "plan_horizon")
				s.plan_horizon = x;
			else if (k == "plan_end")
				s.plan_end = x;
		}
	}
	// tuning aids: X70_START_FRAC, X70_HORIZON, X70_KP override the defaults
	if (const char *v = getenv("X70_START_FRAC"))
		s.start_frac = (float)atof(v);
	if (const char *v = getenv("X70_HORIZON"))
		s.horizon = (float)atof(v);
	if (const char *v = getenv("X70_HEADING_FAR"))
		s.heading_far = (float)atof(v);
	if (const char *v = getenv("X70_CONFIRM"))
		s.confirm = (float)atof(v);
	if (const char *v = getenv("X70_KP"))
		s.kp = (float)atof(v);
	return s;
}

static void scenarios(const config &c, const char *label, bool strict, bool lively = false)
{
	printf("\n== Scenarios: %s\n", label);
	x70::law_settings set = normal_settings();
	if (lively)
		x70::feel_lively(set);
	{
		// a real walk across the stage: 1.2 picture widths in 5 s with a human start and stop
		stage_path p = walk(1.2f, 2.0f, 7.0f, 14.0f);
		trace tr = run(p, c, set);
		dump("walk", tr);
		scen_result r = scen_measure(p, tr, 2.0f, 7.0f);
		printf(" walk across 1.2 widths in 5 s: start %.2f s, at rest %.2f s after his stop, travel after %.0f%% of his walk, "
		       "reversals after %d, final %.1f%%, worst %.1f%%\n",
		       r.start, r.rest_s, 100 * r.after_share, r.reversals_after, 100 * r.final_off, 100 * r.worst_off);
		check(r.rest_s <= (strict ? 0.8f : 1.2f), "walk: camera at rest after he stops (s)", r.rest_s,
		      strict ? "<= 0.8" : "<= 1.2");
		check(r.start >= 0 && r.start <= (strict ? 0.8f : 1.0f), "walk: camera starts within (s)", r.start,
		      strict ? "<= 0.8" : "<= 1.0");
		check(r.after_share <= (strict ? 0.10f : 0.20f), "walk: travel after he stops, share of his walk",
		      r.after_share, strict ? "<= 0.10" : "<= 0.20");
		check(r.reversals_after == 0, "walk: back-and-forth after the stop", r.reversals_after, "0");
		check(r.worst_off <= 0.30f, "walk: worst off-centre (share of width)", r.worst_off, "<= 0.30");
	}
	{
		// a brisk step: 35 % of the width in 1.2 s
		stage_path p = move(0.35f, 2.0f, 3.2f, 12.0f);
		trace tr = run(p, c, set);
		dump("brisk", tr);
		scen_result r = scen_measure(p, tr, 2.0f, 3.2f);
		printf(" brisk step 35%% in 1.2 s: start %.2f s, at rest %.2f s after his stop, travel after %.0f%%, reversals after %d, "
		       "final %.1f%%, next move after %.1f s\n",
		       r.start, r.rest_s, 100 * r.after_share, r.reversals_after, 100 * r.final_off, r.reframe_gap);
		check(r.reversals_after == 0, "brisk step: back-and-forth after the stop", r.reversals_after, "0");
		check(r.final_off <= set.comfort + 0.01f, "brisk step: ends inside the comfort box", r.final_off,
		      "<= comfort");
		check(r.rest_s <= (strict ? 1.0f : 1.5f), "brisk step: camera at rest after he stops (s)", r.rest_s,
		      strict ? "<= 1.0" : "<= 1.5");
		check(r.reframe_gap >= 2.0f, "brisk step: any reframe waits (s after the rest)", r.reframe_gap,
		      ">= 2.0");
	}
	{
		// one step that keeps him inside the comfort box (to 70 % of its edge): the camera should not move. The
		// measurement noise decides near the edge, so this is run with 10 different noise draws.
		stage_path p = move(0.07f, 2.0f, 2.8f, 10.0f);
		int moved = 0;
		float worst = 0;
		for (unsigned sd = 1; sd <= 10; sd++) {
			config cs = c;
			cs.seed = sd;
			trace tr = run(p, cs, set);
			if (sd == 1)
				dump("small", tr);
			scen_result r = scen_measure(p, tr, 2.0f, 2.8f);
			moved += r.total_travel > 0.002f;
			worst = std::max(worst, r.total_travel);
		}
		// in the stress cases (badly calibrated, or no follower) a step to 70 % of the box edge may move the camera
		// a little; it must still never become a large move
		check(moved <= (strict ? 1 : 10), "small step inside the box: camera moved in (of 10 noise draws)",
		      moved, strict ? "<= 1" : "any");
		check(worst <= (strict ? 0.05f : 0.10f),
		      "small step inside the box: worst camera travel (share of width)", worst,
		      strict ? "<= 0.05" : "<= 0.10");
	}
	if (strict) {
		// a lean or a shift of his weight that does leave the comfort box: the camera goes along gently (27 Dec 2026:
		// 114 of 198 moves of a sermon were such shifts, each with a move as quick as for a walk)
		stage_path p = move(0.11f, 2.0f, 2.7f, 10.0f);
		float peak = 0.0f, off = 0.0f;
		for (unsigned sd = 1; sd <= 10; sd++) {
			config cs = c;
			cs.seed = sd;
			trace tr = run(p, cs, set);
			for (size_t i = 0; i < tr.t.size(); i++)
				if (tr.t[i] > 2.0 && tr.t[i] < 4.5)
					peak = std::max(peak, std::fabs((float)tr.vcam[i]) / tr.width_deg);
			off = std::max(off, scen_measure(p, tr, 2.0f, 2.7f).final_off);
		}
		check(peak <= 0.13f, "a lean out of the box: camera's top speed (widths / s)", peak, "<= 0.13");
		check(off <= 0.10f, "...and he is inside the comfort box afterwards (share of width off)", off,
		      "<= 0.10");
	}
	{
		// sway: +/- 2.5 % of the width at 0.5 Hz, and gesturing noise
		stage_path p;
		std::mt19937 g(3);
		std::normal_distribution<float> nd(0, 1);
		float n = 0;
		for (double t = 0; t <= 20; t += 1.0 / 240) {
			n = 0.995f * n + 0.1f * nd(g);
			p.t.push_back(t);
			p.pan.push_back(0.025f * HFOV * std::sin(2 * 3.14159f * 0.5f * (float)t) + 0.004f * HFOV * n);
			p.head.push_back(head_place() + 0.02f * HFOV * std::sin(2 * 3.14159f * 0.3f * (float)t));
			p.body.push_back(BODY);
		}
		trace tr = run(p, c, set);
		dump("sway", tr);
		scen_result r = scen_measure(p, tr, 2.0f, 2.0f);
		check(r.total_travel <= (strict ? 0.002f : 0.01f), "sway and gestures: camera travel (share of width)",
		      r.total_travel, strict ? "<= 0.002" : "<= 0.01");
		float tilt_travel = 0;
		for (size_t i = 0; i < tr.t.size(); i++)
			tilt_travel += std::fabs(tr.vcam_tilt[i]) * (float)tr.dt;
		check(tilt_travel / tr.height_deg <= (strict ? 0.002f : 0.01f),
		      "nodding: tilt travel (share of height)", tilt_travel / tr.height_deg,
		      strict ? "<= 0.002" : "<= 0.01");
	}
	{
		// he stands 15 % off-centre (outside a Medium box): one slow reframe, no overshoot
		stage_path p = move(0.15f, 1.0f, 1.6f, 14.0f);
		trace tr = run(p, c, set);
		scen_result r = scen_measure(p, tr, 1.0f, 1.6f);
		check(r.reversals_after == 0, "standing off-centre: reframe without back-and-forth", r.reversals_after,
		      "0");
		check(r.final_off <= 0.06f, "standing off-centre: brought back near the framing point", r.final_off,
		      "<= 0.06");
	}
	{
		// head about to leave the picture at the top (he steps up onto a platform): tilt must act
		stage_path p = move(0.0f, 1.0f, 1.5f, 8.0f);
		for (size_t i = 0; i < p.t.size(); i++)
			p.head[i] = head_place() + 2.6f * smoothstep((float)((p.t[i] - 2.0) / 0.8));
		trace tr = run(p, c, set);
		dump("stepup", tr);
		float worst = 0;
		for (size_t i = 0; i < tr.t.size(); i++) {
			const float top_from_edge = 0.5f * tr.true_height_deg - (tr.subj_tilt[i] - tr.cam_tilt[i]);
			if (tr.t[i] > 4.0)
				worst = std::max(worst, -top_from_edge);
		}
		check(worst <= 0.0f, "step up: head inside the picture 2 s later (degrees past the top)", worst,
		      "<= 0");
	}
}

// The faults of the first test on the real head (29 Nov 2026), reproduced: each must not come back.
static void real_test_scenarios(const config &c0)
{
	printf("\n== Faults seen on the real head (29 Nov 2026 test)\n");
	const x70::law_settings set = normal_settings();
	const float W = HFOV;
	auto off_at = [](const trace &tr, double t) {
		for (size_t i = 0; i < tr.t.size(); i++)
			if (tr.t[i] >= t)
				return std::fabs(tr.err[i]) / tr.true_width_deg;
		return 1.0f;
	};
	{
		// the per-frame follower slides onto someone else 4 degrees away for 1.2 s while he stands (the detector's
		// looks still see him): the camera must not chase the wrong box, nor get stuck afterwards
		config c = c0;
		c.looks_too = true;
		c.look = 0.3f;
		c.look_proc = 0.3f;
		c.slide_t0 = 3.0f;
		c.slide_len = 1.2f;
		c.slide_deg = 4.0f;
		stage_path p = move(0.0f, 1.0f, 1.5f, 10.0f);
		trace tr = run(p, c, set);
		dump("slide", tr);
		float travel = 0;
		for (size_t i = 0; i < tr.t.size(); i++)
			if (tr.t[i] >= 3.0 && tr.t[i] < 6.0)
				travel += std::fabs(tr.vcam[i]) * (float)tr.dt;
		check(travel / W <= 0.08f, "follower slides onto someone else: camera travel (share of width)",
		      travel / W, "<= 0.08");
		check(off_at(tr, 9.5) <= 0.10f, "...and he is framed afterwards (share of width off)", off_at(tr, 9.5),
		      "<= 0.10");
	}
	{
		// what happened at 12:11:51 on the real head: the follower's box moved onto a detector box that took in two
		// people, 2 degrees to the left in one step, then the measurements stopped for a second. The estimate read
		// the step as a walk at 6.6 degrees a second and the camera ran after it. Here: a step of 2.1 degrees for
		// 1.2 s, no detector looks. The camera must not chase it at walking speed.
		config c = c0;
		c.slide_t0 = 3.0f;
		c.slide_len = 1.2f;
		c.slide_deg = -2.1f;
		stage_path p = move(0.0f, 1.0f, 1.5f, 12.0f);
		trace tr = run(p, c, set);
		dump("jump", tr);
		float travel = 0;
		for (size_t i = 0; i < tr.t.size(); i++)
			if (tr.t[i] >= 3.0 && tr.t[i] < 5.0)
				travel += std::fabs(tr.vcam[i]) * (float)tr.dt;
		check(travel / W <= 0.10f, "a box that jumps 2 degrees: camera travel (share of width)", travel / W,
		      "<= 0.10");
		check(off_at(tr, 11.5) <= 0.10f, "...and he is framed afterwards (share of width off)",
		      off_at(tr, 11.5), "<= 0.10");
	}
	{
		// then the camera, following left, ended 44 % off on the other side when the box came back to him, and
		// froze there for 4 s ("never swing back while following"). Here: the box slides left at 6.6 degrees a
		// second to 5.5 degrees away (the camera follows it, as it must: that looks like a walk), stays 0.5 s, then
		// snaps back to him. The camera must come back to him.
		config c = c0;
		c.slide_t0 = 3.0f;
		c.slide_len = 1.33f;
		c.slide_deg = -5.5f;
		c.slide_v = 6.6f;
		stage_path p = move(0.0f, 1.0f, 1.5f, 14.0f);
		trace tr = run(p, c, set);
		dump("chase", tr);
		const double back = 3.0 + 1.33;
		check(off_at(tr, back + 4.0) <= 0.15f,
		      "box snaps back after the camera chased it: off 4 s later (share)", off_at(tr, back + 4.0),
		      "<= 0.15");
		check(off_at(tr, 13.5) <= 0.10f, "...and framed in the end (share of width off)", off_at(tr, 13.5),
		      "<= 0.10");
	}
	{
		// a slow, steady drift (0.13 body heights a second for 8 s): the camera must go with him, not wait until he
		// is 30 % off (it let him get 35 % off on the real head)
		stage_path p = walk(0.40f, 2.0f, 10.0f, 16.0f, 1.0f);
		trace tr = run(p, c0, set);
		dump("drift", tr);
		scen_result r = scen_measure(p, tr, 2.0f, 10.0f);
		check(r.worst_off <= 0.22f, "slow steady drift: worst off-centre (share of width)", r.worst_off,
		      "<= 0.22");
		check(r.final_off <= 0.10f, "...framed after he stops (share of width off)", r.final_off, "<= 0.10");
	}
	{
		// from 3 s the head measurement stays at the top edge of the picture while he stands (the follower's box
		// stuck there): the tilt must not run away (it climbed 6 degrees in 4 s on the real head)
		config c = c0;
		c.stuck_t0 = 3.0f;
		stage_path p = move(0.0f, 1.0f, 1.5f, 10.0f);
		trace tr = run(p, c, set);
		dump("stuck", tr);
		float tilt = 0;
		for (size_t i = 0; i < tr.t.size(); i++)
			if (tr.t[i] >= 3.0)
				tilt += std::fabs(tr.vcam_tilt[i]) * (float)tr.dt;
		check(tilt / tr.true_height_deg <= 0.30f,
		      "head measurement stuck at the top edge: tilt travel (share of height)",
		      tilt / tr.true_height_deg, "<= 0.30");
	}
}

static bool load_footage(const char *fn, std::vector<stage_path> &shots)
{
	std::ifstream f(fn);
	if (!f)
		return false;
	std::string line;
	const float px_per_deg = 640.0f / HFOV;
	int cur = -1;
	struct row
	{
		double t;
		float x, top, h;
	};
	std::vector<row> rows;
	auto flush = [&]() {
		if (rows.size() < 600) {
			rows.clear();
			return;
		}
		// fill gaps, then a light 5-frame smoothing (detector flicker is not his movement)
		const size_t n = rows.size();
		auto fill = [&](float row::*m) {
			float last = NAN;
			for (size_t i = 0; i < n; i++) {
				if (std::isnan(rows[i].*m))
					rows[i].*m = last;
				else
					last = rows[i].*m;
			}
			last = NAN;
			for (size_t i = n; i-- > 0;) {
				if (std::isnan(rows[i].*m))
					rows[i].*m = last;
				else
					last = rows[i].*m;
			}
		};
		fill(&row::x);
		fill(&row::top);
		fill(&row::h);
		stage_path p;
		const double t0 = rows[0].t;
		for (size_t i = 0; i < n; i++) {
			float sx = 0, st = 0, sh = 0;
			int c = 0;
			for (size_t j = (i >= 2 ? i - 2 : 0); j <= std::min(n - 1, i + 2); j++, c++) {
				sx += rows[j].x;
				st += rows[j].top;
				sh += rows[j].h;
			}
			p.t.push_back(rows[i].t - t0);
			p.pan.push_back((sx / c - 320.0f) / px_per_deg);
			p.head.push_back(-(st / c - 180.0f) / px_per_deg);
			p.body.push_back((sh / c) / px_per_deg);
		}
		shots.push_back(p);
		rows.clear();
	};
	while (std::getline(f, line)) {
		if (line.empty() || line[0] == '#' || line[0] == 't')
			continue;
		std::stringstream ss(line);
		std::string a, b, c2, d, e;
		std::getline(ss, a, ',');
		std::getline(ss, b, ',');
		std::getline(ss, c2, ',');
		std::getline(ss, d, ',');
		std::getline(ss, e, ',');
		const int shot = atoi(b.c_str());
		if (shot != cur) {
			flush();
			cur = shot;
		}
		auto num = [](const std::string &s) { return s == "nan" ? NAN : (float)atof(s.c_str()); };
		rows.push_back({atof(a.c_str()), num(c2), num(d), num(e)});
	}
	flush();
	return !shots.empty();
}

static measures footage_measures(const std::vector<stage_path> &shots, const config &c, const x70::law_settings &set,
				 double &minutes)
{
	measures sum;
	double wsum = 0;
	for (const auto &p : shots) {
		trace tr = run(p, c, set);
		float body = 0;
		for (float b : p.body)
			body += b;
		body /= (float)p.body.size();
		measures m = measure(tr, body);
		const double w = p.t.back();
		sum.travel_while_moving += (float)(m.travel_while_moving * w);
		sum.calm += (float)(m.calm * w);
		sum.lag += (float)(m.lag * w);
		sum.reversals_per_min += (float)(m.reversals_per_min * w);
		sum.off_p99 = std::max(sum.off_p99, m.off_p99);
		sum.tilt_moves_per_min += (float)(m.tilt_moves_per_min * w);
		wsum += w;
	}
	minutes = wsum / 60;
	sum.travel_while_moving /= (float)wsum;
	sum.calm /= (float)wsum;
	sum.lag /= (float)wsum;
	sum.reversals_per_min /= (float)wsum;
	sum.tilt_moves_per_min /= (float)wsum;
	return sum;
}

static void footage(const std::vector<stage_path> &shots, const config &c, const char *label, bool strict,
		    const x70::law_settings &set)
{
	double minutes = 0;
	measures m = footage_measures(shots, c, set, minutes);
	printf("\n== Footage 28 Nov (%.1f min of his real movement): %s\n", minutes, label);
	printf("   travel while he moves %.0f%%, camera moving while he stands %.1f%%, lag %.2f s, reversals %.1f/min, "
	       "worst off-centre %.1f%%, tilt moves %.1f/min\n",
	       100 * m.travel_while_moving, 100 * m.calm, m.lag, m.reversals_per_min, 100 * m.off_p99,
	       m.tilt_moves_per_min);
	if (strict) {
		check(m.travel_while_moving >= 0.50f, "travel while he moves (share)", m.travel_while_moving,
		      ">= 0.50");
		check(m.calm <= 0.06f, "camera moving while he stands (share)", m.calm, "<= 0.06");
		check(m.lag <= 0.85f, "lag his movement -> camera (s)", m.lag, "<= 0.85");
		check(m.reversals_per_min <= 2.0f, "reversals per minute", m.reversals_per_min, "<= 2");
		check(m.off_p99 <= 0.20f, "worst off-centre, 99th percentile (share of width)", m.off_p99, "<= 0.20");
		check(m.tilt_moves_per_min <= 1.0f, "tilt moves per minute", m.tilt_moves_per_min, "<= 1");
	} else {
		check(m.calm <= 0.10f, "camera moving while he stands (share)", m.calm, "<= 0.10");
		check(m.reversals_per_min <= 3.0f, "reversals per minute", m.reversals_per_min, "<= 3");
		check(m.off_p99 <= 0.30f, "worst off-centre, 99th percentile (share of width)", m.off_p99, "<= 0.30");
		check(m.tilt_moves_per_min <= 2.0f, "tilt moves per minute", m.tilt_moves_per_min, "<= 2");
	}
}

// Lively, the operator's hand (27 Dec 2026, after a service: "it would move after the fact, in steps"; "I don't want him
// leaning and the camera shooting"; "I should not feel the camera move"): what a viewer notices, against Normal.
struct seen_s
{
	float top = 0.0f;    // the camera's top speed, widths / s
	float push = 0.0f;   // its hardest push, widths / s^2
	float start = 0.0f;  // s after he set off (the median of the draws)
	float travel = 0.0f; // widths it turned in all
	float off = 0.0f;    // where he stands at the end, share of the width off (the worst draw)
	float past = 0.0f;   // widths it ran beyond his farthest point (the worst draw)
};

static seen_s seen(const stage_path &p, const config &c, const x70::law_settings &set, double t0)
{
	seen_s s;
	std::vector<float> starts;
	const int draws = 10;
	for (unsigned sd = 1; sd <= draws; sd++) {
		config cs = c;
		cs.seed = sd;
		const trace tr = run(p, cs, set);
		const float W = tr.width_deg;
		const size_t n = tr.t.size(), q = (size_t)std::lround(0.1 / tr.dt);
		float top = 0.0f, push = 0.0f, travel = 0.0f, far_cam = 0.0f, far_him = 0.0f, off = 0.0f;
		double start = 9.0;
		for (size_t i = q; i < n; i++) {
			if (tr.t[i] < t0)
				continue;
			const float v = std::fabs(tr.vcam[i]) / W;
			top = std::max(top, v);
			push = std::max(push, std::fabs(tr.vcam[i] - tr.vcam[i - q]) / W / 0.1f);
			travel += v * (float)tr.dt;
			if (v > 0.012f)
				start = std::min(start, tr.t[i] - t0);
			far_cam = std::max(far_cam, tr.cam[i] / W);
			far_him = std::max(far_him, tr.subj[i] / W);
			off = std::fabs(tr.err[i]) / W;
		}
		s.top += top / draws;
		s.push += push / draws;
		s.travel += travel / draws;
		s.off = std::max(s.off, off);
		s.past = std::max(s.past, far_cam - far_him);
		starts.push_back((float)start);
	}
	std::sort(starts.begin(), starts.end());
	s.start = starts[starts.size() / 2];
	return s;
}

static void lively_hand_test(const config &c0)
{
	printf("\n== Lively: with him at once, softly\n");
	// the church's own numbers: 27 Dec 2026, 18.7 degrees across, he fills 0.51 of the width, 17 pictures a second
	config c = c0;
	c.hfov = 18.67f;
	c.video_delay = 0.18f;
	c.delay_error = -0.02f;
	c.frame_rate = 17.0f;
	c.wifi = 0.03f;
	x70::law_settings normal, lively;
	x70::feel_normal(normal);
	x70::feel_lively(lively);
	normal.lead = lively.lead = 0.0f;
	const float bh = 9.6f; // degrees
	const auto path = [&](float out, float t_out, float hold, float t_back) {
		stage_path p;
		for (double t = 0; t <= 14.0; t += 1.0 / 240) {
			float x = smoothstep((float)((t - 2.0) / t_out));
			if (t_back > 0.0f)
				x -= smoothstep((float)((t - 2.0 - t_out - hold) / t_back));
			p.t.push_back(t);
			p.pan.push_back(out * bh * x);
			p.head.push_back(head_place());
			p.body.push_back(bh);
		}
		return p;
	};
	const auto line = [](const char *what, const seen_s &s) {
		printf("   %-34s starts %.2f s, top %.0f%% of the width/s, push %.0f%%/s2, turns %.1f%%, ends %.1f%% off, "
		       "past him %.1f%%\n",
		       what, s.start, 100 * s.top, 100 * s.push, 100 * s.travel, 100 * s.off, 100 * s.past);
	};
	{
		// he leans, his feet where they were: the shoulders go 25 to 30 cm out, the middle of his body half of that.
		// The operator lets him.
		const stage_path p = path(0.08f, 0.7f, 0.6f, 0.7f);
		const seen_s l = seen(p, c, lively, 2.0);
		line("a lean, feet planted, Lively", l);
		check(l.travel <= 0.01f, "a lean, feet planted: the camera stays (widths turned)", l.travel, "<= 0.01");
	}
	{
		// his whole weight goes over, a quarter of a body height, and back again
		const stage_path p = path(0.25f, 0.8f, 0.8f, 0.8f);
		const seen_s n = seen(p, c, normal, 2.0), l = seen(p, c, lively, 2.0);
		line("weight over and back, Normal", n);
		line("weight over and back, Lively", l);
		check(l.top <= 0.9f * n.top, "over and back: the camera's top speed, against Normal", l.top / n.top,
		      "<= 0.9");
		check(l.push <= 0.7f * n.push, "over and back: its hardest push, against Normal", l.push / n.push,
		      "<= 0.7");
		check(l.off <= 0.07f, "over and back: he stands near the middle afterwards", l.off, "<= 0.07");
	}
	{
		// a third of a body height, and he stays
		const stage_path p = path(0.35f, 0.9f, 0.0f, 0.0f);
		const seen_s n = seen(p, c, normal, 2.0), l = seen(p, c, lively, 2.0);
		line("a step, Normal", n);
		line("a step, Lively", l);
		check(l.start <= n.start - 0.05f, "a step: the camera sets off sooner than Normal by (s)",
		      n.start - l.start, ">= 0.05");
		check(l.push <= 0.8f * n.push, "a step: its hardest push, against Normal", l.push / n.push, "<= 0.8");
		check(l.off <= 0.08f, "a step: he does not end up off to the side", l.off, "<= 0.08");
		check(l.past <= 0.0f, "a step: the camera never runs past him", l.past, "<= 0");
	}
	{
		// a walk of two body heights
		const stage_path p = path(2.0f, 3.6f, 0.0f, 0.0f);
		const seen_s n = seen(p, c, normal, 2.0), l = seen(p, c, lively, 2.0);
		line("a walk, Normal", n);
		line("a walk, Lively", l);
		check(l.push <= n.push, "a walk: its hardest push, against Normal", l.push / n.push, "<= 1");
		check(l.past <= 0.03f, "a walk: the camera does not run past him (share of width)", l.past, "<= 0.03");
		check(l.off <= 0.08f, "a walk: he stands near the middle afterwards", l.off, "<= 0.08");
	}
	{
		// he sways, a twelfth of a body height each way: nothing to see
		stage_path p = path(0.0f, 1.0f, 0.0f, 0.0f);
		for (size_t i = 0; i < p.t.size(); i++)
			p.pan[i] = 0.08f * bh * std::sin(2.0f * 3.14159f * (float)p.t[i] / 2.5f);
		const seen_s l = seen(p, c, lively, 2.0);
		line("swaying, Lively", l);
		check(l.top <= 0.025f, "swaying: the camera's top speed (widths / s)", l.top, "<= 0.025");
	}
}

static void profile_tests()
{
	printf("\n== Motion profile\n");
	x70::profile_limits lim{2.0f, 4.0f, 20.0f};
	x70::profile_state s;
	float peak_a = 0, peak_j = 0, prev_a = 0;
	bool overshoot = false;
	for (int i = 0; i < 2000; i++) {
		x70::profile_step(s, 3.0f, lim, 0.005f);
		peak_a = std::max(peak_a, std::fabs(s.a));
		peak_j = std::max(peak_j, std::fabs(s.a - prev_a) / 0.005f);
		prev_a = s.a;
		overshoot |= s.v > 3.0001f;
	}
	check(std::fabs(s.v - 3.0f) < 1e-4f, "reaches the wanted speed", s.v, "3.0");
	check(!overshoot, "no overshoot of the wanted speed", overshoot, "0");
	check(peak_a <= 2.0001f, "acceleration within its limit", peak_a, "<= 2");
	check(peak_j <= 20.01f, "jerk within its limit (except the final snap)", peak_j, "<= 20");
	// braking: from 3 to 0 uses the braking limit
	float peak_d = 0;
	for (int i = 0; i < 2000; i++) {
		x70::profile_step(s, 0.0f, lim, 0.005f);
		peak_d = std::max(peak_d, std::fabs(s.a));
	}
	check(s.v == 0.0f && peak_d > 2.5f && peak_d <= 4.0001f, "brakes harder than it speeds up, then stands still",
	      peak_d, "2.5 .. 4, v = 0");
	// reversal: +3 to -3 passes through zero without a step
	s = x70::profile_state();
	for (int i = 0; i < 2000; i++)
		x70::profile_step(s, 3.0f, lim, 0.005f);
	float max_dv = 0, prev = s.v;
	for (int i = 0; i < 2000; i++) {
		x70::profile_step(s, -3.0f, lim, 0.005f);
		max_dv = std::max(max_dv, std::fabs(s.v - prev));
		prev = s.v;
	}
	check(std::fabs(s.v + 3.0f) < 1e-4f && max_dv <= 4.0f * 0.005f + 1e-4f, "reversal: smooth through zero", max_dv,
	      "<= decel * dt");
}

// The body box's top edge flickers on and off the top of the picture (19 Dec 2026: someone close to the camera, arms
// up; head_cut toggled 24 times a minute). Tilt flipped between "at once" (must) and "slowly" (reframe) with every
// flicker, its speed jumping between 6-10 % and 2.5 % of the height a second. It must stay "at once" through the flicker, and
// still leave it within about half a second once the head stays in the picture.
static void tilt_flicker_test()
{
	printf("\n== tilt: the body box flickering at the top edge\n");
	x70::framing_law law;
	law.set = normal_settings();
	const float W = HFOV, H = HFOV * 9.0f / 16.0f, dt = 1.0f / 30.0f;
	x70::law_input in;
	in.found = true;
	in.width_deg = W;
	in.height_deg = H;
	in.head_y_deg = 0.5f * H - law.set.headroom * H;
	in.body_deg = 0.9f * H;
	int changes = 0, must_frames = 0;
	x70::tilt_mode last = x70::tilt_mode::rest;
	float t_left = -1.0f;
	for (int i = 0; i < 90; i++) { // 3 s: the box touches the top on two looks out of three
		in.t = i * dt;
		in.head_cut = i % 3 != 0;
		in.subj_head = in.head_cut ? 0.55f * H
					   : in.head_y_deg + 0.04f * H; // above the picture, or the pose's head
		const x70::law_output o = law.step(in, dt);
		if (i > 0 && o.tmode != last)
			changes++;
		must_frames += o.tmode == x70::tilt_mode::must;
		last = o.tmode;
	}
	check(changes <= 1, "tilt mode changes while the box flickers at the top (3 s)", changes, "<= 1");
	check(must_frames >= 88, "tilt moves at once all through the flicker (frames of 90)", must_frames, ">= 88");
	for (int i = 0; i < 60; i++) { // then the box stays clear of the top: the pose's head, 4 % above its place
		in.t = 3.0f + i * dt;
		in.head_cut = false;
		in.subj_head = in.head_y_deg + 0.04f * H;
		const x70::law_output o = law.step(in, dt);
		if (t_left < 0.0f && o.tmode != x70::tilt_mode::must)
			t_left = (i + 1) * dt;
	}
	check(t_left > 0.0f && t_left <= 0.6f, "leaves \"at once\" after the head stays in the picture (s)", t_left,
	      "0 .. 0.6");
}

static std::string g_data_dir = "tests/data";

// A tight shot with the headroom on Tight (27 Dec 2026, a test after the service): "his head is cut off, up at once" and
// "his head is low, slowly down" took turns 20 times in 2 minutes, and the picture nodded. The person's own head movement
// from that test, the camera as a head with an acceleration limit.
static void tilt_nod_test()
{
	printf("\n== tilt: a tight shot, the person nods and looks about\n");
	FILE *f = fopen((g_data_dir + "/head-2026-12-27-close.csv").c_str(), "r");
	check(f != nullptr, "the recorded head movement is there", f ? 1 : 0, "1");
	if (!f)
		return;
	x70::framing_law law;
	x70::feel_normal(law.set);
	const float H = 4.0f, place = 0.18f; // Tight
	float cam = 0.0f, vc = 0.0f, crown_f = -1.0f, t = 0.0f, face = 0.0f, crown = 0.0f, last_t = 0.0f, cut_s = 0.0f;
	float travel = 0.0f, last_move = -99.0f;
	int turns = 0, at_once = 0, last_dir = 0;
	bool cut = false;
	x70::tilt_mode last = x70::tilt_mode::rest;
	char line[128];
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, "%f,%f,%f", &t, &face, &crown) != 3)
			continue;
		if (crown_f < 0.0f) {
			crown_f = crown;
			cam = face - (0.5f - place); // the camera's middle, picture heights
			last_t = t;
			continue;
		}
		for (float u = last_t + 0.02f; u <= t; u += 0.02f) { // steps of 20 ms, the head where it was last seen
			const float dt = 0.02f, top = 0.5f - (face + crown - cam);
			cut = top <= (cut ? 24.0f : 12.0f) / 720.0f;
			if (!cut)
				crown_f += (crown - crown_f) * dt / 1.5f;
			x70::law_input in;
			in.t = u;
			in.found = true;
			in.width_deg = H * 16.0f / 9.0f;
			in.height_deg = H;
			in.body_deg = 0.9f * H;
			in.subj_head = face * H;
			in.head_y_deg = (0.5f - x70::head_place(place, crown_f)) * H;
			in.head_cut = cut;
			in.cam_tilt = cam * H;
			in.cam_vtilt = vc * H;
			const x70::law_output o = law.step(in, dt);
			const float a = 0.6f * dt;
			vc += std::max(-a, std::min(a, o.vtilt / H - vc));
			cam += vc * dt;
			travel += std::fabs(vc) * dt;
			cut_s += cut ? dt : 0.0f;
			at_once += o.tmode == x70::tilt_mode::must && last != x70::tilt_mode::must;
			last = o.tmode;
			const int dir = o.vtilt > 0.005f * H ? 1 : o.vtilt < -0.005f * H ? -1 : 0;
			if (dir) {
				turns += last_dir && dir != last_dir && u - last_move < 6.0f;
				last_dir = dir;
				last_move = u;
			}
			last_t = u;
		}
	}
	fclose(f);
	const float min = t / 60.0f;
	printf("  (%.1f min; tilt travelled %.0f%% of the height a minute; the head cut off %.1f%% of the time)\n", min,
	       100.0f * travel / min, 100.0f * cut_s / t);
	check(turns <= 1, "tilt turned round within 6 s (times)", turns, "<= 1");
	check(at_once / min <= 2.5f, "moves at once because the head was cut off (a minute)", at_once / min, "<= 2.5");
	check(cut_s / t < 0.01f, "the head cut off (share of the time)", cut_s / t, "< 0.01");
	check(x70::head_place(0.18f, 0.10f) == 0.18f, "a wider shot: the headroom chosen is kept",
	      x70::head_place(0.18f, 0.10f), "0.18");
}

// A catch-up that ran past him, from the day (20 Dec 2026, 3:03:17 PM, the session log's inputs, played to the law as
// they came). The camera stood 2-4 degrees (12-24 % of the picture) past him for 8 s, still following: a move back
// against the direction of the catch-up was refused (the camera never swings back while following), and the move did
// not end because it ends only when the camera is on him while he stands, and his speed, noisy, said he was not
// standing at the moment the camera swept over him. The move must end where it ran past him, and the camera bring
// him back.
static void stuck_past_him_test()
{
	printf("\n== a catch-up that ran past him while he stood (20 Dec 2026, 3:03 PM, the day's inputs)\n");
	std::ifstream f(g_data_dir + "/law-past-him-2026-12-20.csv");
	if (!f) {
		printf("  data file %s/law-past-him-2026-12-20.csv not found\n", g_data_dir.c_str());
		failures++;
		return;
	}
	x70::framing_law law;
	law.set = normal_settings();
	law.set.comfort = 0.10f;
	law.set.lead = 0.0f;
	law.set.pan_only = true; // (tilt was off)
	std::string line;
	double prev_t = -1.0, past_at = -1.0, ended_at = -1.0, back_at = -1.0;
	int day_follow = 0, rows = 0;
	while (std::getline(f, line)) {
		if (line.empty() || line[0] == '#' || line[0] == 't')
			continue;
		std::stringstream ss(line);
		std::vector<double> v;
		std::string c;
		while (std::getline(ss, c, ','))
			v.push_back(atof(c.c_str()));
		if (v.size() < 11)
			continue;
		x70::law_input in;
		in.t = v[0];
		in.found = true;
		in.subj_pan = (float)v[1];
		in.subj_vpan = (float)v[2];
		in.subj_vpan_quick = (float)v[3];
		in.subj_vpan_pace = (float)v[4];
		in.subj_age = (float)v[5];
		in.cam_pan = (float)v[6];
		in.cam_vpan = (float)v[7];
		in.body_deg = (float)v[8];
		in.width_deg = (float)v[9];
		in.height_deg = in.width_deg * 9.0f / 16.0f;
		const float dt = prev_t < 0.0 ? 1.0f / 30.0f : (float)(v[0] - prev_t);
		prev_t = v[0];
		const x70::law_output o = law.step(in, dt);
		rows++;
		const float e = in.subj_pan - in.cam_pan; // + = he is right of the middle (the catch-up went right)
		if (past_at < 0.0 && e < -0.3f * law.set.comfort * in.width_deg)
			past_at = v[0];
		if (past_at >= 0.0) {
			day_follow += (int)v[10] == 1;
			if (ended_at < 0.0 && o.pmode != x70::pan_mode::follow)
				ended_at = v[0];
			if (back_at < 0.0 && o.vpan < -0.05f)
				back_at = v[0];
		}
	}
	printf("  (%d rows; the camera passed him at %.2f s; on the day it went on following for the rest, %.1f s)\n",
	       rows, past_at, day_follow / 30.0);
	check(past_at > 1.0 && past_at < 2.5, "the day's camera ran past him (s into the record)", past_at, "1 - 2.5");
	check(ended_at >= 0.0 && ended_at - past_at < 0.5, "the move ends there (s after it passed him)",
	      ended_at < 0.0 ? 99.0 : ended_at - past_at, "< 0.5");
	check(back_at >= 0.0 && back_at - past_at < 3.0, "and the camera is asked back toward him (s after)",
	      back_at < 0.0 ? 99.0 : back_at - past_at, "< 3");
}

// Found again after a loss: one sighting far off (20 Dec 2026, 2:39 PM: the only box was one the picture's corner cut,
// 16 degrees off him) launched a catch-up at full speed, 24 degrees a second, and the camera swung 20 degrees to the
// wall. The first half second after he is found again the camera turns gently; then, if he is still there, it goes.
static void found_again_test()
{
	printf("\n== found again far off after a loss: the first half second gentle, then after him\n");
	const float W = 16.0f;
	auto run = [&](bool real, float &v_first, float &cam_end) {
		x70::framing_law law;
		law.set = normal_settings();
		x70::law_input in;
		in.width_deg = W;
		in.height_deg = W * 9.0f / 16.0f;
		in.body_deg = 7.0f;
		float cam = 0.0f, v = 0.0f;
		const float dt = 1.0f / 60.0f;
		v_first = 0.0f;
		for (int i = 0; i < 60 * 6; i++) {
			const double t = i * dt;
			// seen in the middle for 1 s, lost for 2 s, then found 16 degrees off (a real place, or one sighting)
			const bool found = t < 1.0 || (t >= 3.0 && (real || t < 3.1));
			in.t = t;
			in.found = found;
			in.subj_pan = t < 1.0 ? 0.0f : 16.0f;
			in.subj_vpan = in.subj_vpan_quick = in.subj_vpan_pace = 0.0f;
			in.subj_age = 0.1f;
			in.cam_pan = cam;
			in.cam_vpan = v;
			const x70::law_output o = law.step(in, dt);
			if (t >= 3.0 && t < 3.5)
				v_first = std::max(v_first, std::fabs(o.vpan));
			v += std::max(-20.0f * dt, std::min(20.0f * dt, o.vpan - v)); // the head, simply
			cam += v * dt;
		}
		cam_end = cam;
	};
	float v1 = 0.0f, c1 = 0.0f, v2 = 0.0f, c2 = 0.0f;
	run(false, v1, c1);
	run(true, v2, c2);
	check(v1 <= x70::REACQUIRE_V * W * 1.001f, "one sighting far off: the camera asks at most (deg/s)", v1,
	      "<= 0.35 of the width a second");
	check(std::fabs(c1) < 3.0f, "...and turns only a little toward it (deg)", std::fabs(c1), "< 3");
	check(c2 > 12.0f, "really there: it then goes after him (deg turned of 16)", c2, "> 12");
}

// The head's lag, measured from its reports (x70-head-lag.hpp): the speeds sent go through the same motion profile
// as on the head, acting `lag` s later; the head reports its motor's speed every 25 ms.
static void head_lag_tests()
{
	printf("\n== the head's lag, measured from its own reports as it runs\n");
	enum mode_e { clean, vstart, spells, standing, not_ours };
	auto run = [](float lag, mode_e mode, int &fits) {
		x70::head_lag_meter m;
		std::mt19937 rng(7);
		std::uniform_real_distribution<float> ud(0.0f, 1.0f);
		std::normal_distribution<float> nd(0.0f, 1.0f);
		const x70::profile_limits lim{0.7f * 16.0f, 1.2f * 16.0f,
					      4.0f * 16.0f}; // Normal, a picture 16 degrees wide
		std::deque<std::pair<double, float>> link;
		x70::profile_state hp;
		float want = 0.0f, cmd = 0.0f, target = 0.0f;
		double next_change = 0.0, next_tick = 0.0, next_report = 0.0;
		for (double t = 0.0; t < 120.0; t += 0.001) {
			if (t >= next_change) { // a move: 0.3-3 s at 1-8 degrees a second either way, or a stop
				const float u = ud(rng);
				want = mode == standing || u < 0.3f
					       ? 0.0f
					       : (ud(rng) < 0.5f ? -1.0f : 1.0f) * (1.0f + 7.0f * ud(rng));
				next_change = t + 0.3 + 2.7 * ud(rng);
			}
			if (t >= next_tick) { // the plugin's tick: the speed out (eased, as the law's are)
				next_tick += 1.0 / 30.0;
				cmd += (want - cmd) * 0.25f;
				m.sent(t, cmd, lim, mode != not_ours);
				link.push_back({t + lag, cmd});
				m.update(t, x70::head_lag_meter::v_low(16.0f));
			}
			while (!link.empty() && link.front().first <= t + 1e-9) {
				target = link.front().second;
				link.pop_front();
			}
			x70::profile_step(hp, target, lim, 0.001f);
			if (mode ==
			    vstart) { // the head's motor starts and stops at a full step a second (0.8 degrees/s)
				if (target == 0.0f && std::fabs(hp.v) < 0.8f)
					hp.v = hp.a = 0.0f;
			}
			if (t >= next_report) {
				next_report += 0.025;
				const bool spell = mode == spells &&
						   std::fmod(t, 5.0) > 4.6; // 0.4 s without a report every 5 s
				if (!spell)
					m.reported(t, std::round((hp.v + 0.01f * nd(rng)) * 100.0f) / 100.0f);
			}
		}
		fits = m.fits_n();
		return m.lag();
	};
	for (float lag : {0.01f, 0.08f, 0.15f, 0.30f}) {
		int n = 0;
		const float l = run(lag, clean, n);
		char what[96];
		snprintf(what, sizeof what, "a head %.0f ms late: measured (ms; %d fits)", 1000.0f * lag, n);
		check(std::fabs(l - lag) < 0.01f, what, 1000.0 * l, "within 10 ms");
	}
	int n = 0;
	const float lv = run(0.10f, vstart, n);
	check(std::fabs(lv - 0.10f) < 0.015f, "...its motor starting and stopping at a full step (ms)", 1000.0 * lv,
	      "100 +- 15");
	run(0.10f, spells, n);
	check(n == 0, "reports that stop for 0.4 s every 5 s: no window measured", n, "0");
	run(0.10f, standing, n);
	check(n == 0, "the camera standing: nothing to measure", n, "0");
	run(0.10f, not_ours, n);
	check(n == 0, "the head not the tracker's: nothing measured", n, "0");
	x70::head_lag_meter fresh;
	check(fresh.extra() == 0.0f && fresh.lag() < 0.0f, "until measured, the law is told nothing", fresh.extra(),
	      "0");
}

// Where the head is when its reports stop (x70-head-path.hpp): the speeds sent, rolled through its motion profile from
// the newest report. A simulated head first (the same profile, a known lag; its reports stop for a second while it
// turns, the speeds still get through), then the 20 Dec 2026 sermon's own spells: 32 of 0.3-1.1 s while the camera
// turned, with what the head reported before each, the speeds sent, and where its first report after found it.
static void head_path_tests()
{
	printf("\n== where the head is when its reports stop: the speeds sent, through its motion profile\n");
	{
		const float lag = 0.12f, W = 16.0f;
		const x70::profile_limits lim{0.7f * W, 1.2f * W, 4.0f * W};
		x70::head_path hp;
		x70::profile_state sp;
		std::deque<std::pair<double, float>> link;
		float target = 0.0f, pan = 0.0f, worst = 0.0f, worst_held = 0.0f;
		double last_rep_t = 0.0;
		float last_rep_p = 0.0f, last_rep_v = 0.0f;
		std::vector<x70::head_path::point> pts;
		for (double t = 0.0; t < 30.0; t += 0.001) {
			if (std::fmod(t, 1.0 / 30.0) < 0.001) { // the plugin: a move every 3 s, 0.5 s on, eased
				const double u = std::fmod(t, 3.0);
				const float want = u < 1.5 ? (std::fmod(t, 6.0) < 3.0 ? 7.0f : -5.0f) : 0.0f;
				const float cmd = want;
				hp.sent(t, cmd, 0.0f, lim, true);
				link.push_back({t + lag, cmd});
			}
			while (!link.empty() && link.front().first <= t + 1e-9) {
				target = link.front().second;
				link.pop_front();
			}
			const float v0 = sp.v;
			x70::profile_step(sp, target, lim, 0.001f);
			pan += 0.5f * (v0 + sp.v) * 0.001f;
			const bool spell = std::fmod(t, 3.0) > 0.4 &&
					   std::fmod(t, 3.0) < 1.4; // 1 s without reports, mid-move
			if (std::fmod(t, 0.025) < 0.001 && !spell) {
				hp.reported(t, pan, 0.0f, sp.v, 0.0f);
				last_rep_t = t;
				last_rep_p = pan;
				last_rep_v = sp.v;
			}
			if (spell && t > 3.0 && std::fmod(t, 0.1) < 0.001 && hp.path(t, lag, 0.01f, pts)) {
				worst = std::max(worst, std::fabs(pts.back().pan - pan));
				const float held = last_rep_p + last_rep_v * (float)std::min(0.25, t - last_rep_t);
				worst_held = std::max(worst_held, std::fabs(held - pan));
			}
		}
		printf("  (a simulated head, 1 s spells mid-move: the newest report carried on 0.25 s was %.2f deg off)\n",
		       worst_held);
		check(worst < 0.02f, "worked out from the speeds sent, at worst (deg off)", worst, "< 0.02");
	}
	std::ifstream f(g_data_dir + "/report-gaps-2026-12-20.csv");
	if (!f) {
		printf("  data file %s/report-gaps-2026-12-20.csv not found\n", g_data_dir.c_str());
		failures++;
		return;
	}
	struct row_s
	{
		int gap;
		char kind;
		double t;
		float pan, v, w;
	};
	std::vector<row_s> rows;
	std::string line;
	while (std::getline(f, line)) {
		if (line.empty() || line[0] == '#' || line[0] == 'g')
			continue;
		std::stringstream ss(line);
		std::vector<std::string> c;
		std::string x;
		while (std::getline(ss, x, ','))
			c.push_back(x);
		if (c.size() < 6)
			continue;
		rows.push_back({atoi(c[0].c_str()), c[1][0], atof(c[2].c_str()), (float)atof(c[3].c_str()),
				(float)atof(c[4].c_str()), (float)atof(c[5].c_str())});
	}
	std::vector<float> err, err_held;
	float err_253 = 99.0f, held_253 = 0.0f;
	for (size_t i = 0; i < rows.size();) {
		const int g = rows[i].gap;
		size_t j = i;
		while (j < rows.size() && rows[j].gap == g)
			j++;
		// the reports and the speeds sent, in time order; the first report after the spell
		std::vector<row_s> ev(rows.begin() + (long)i, rows.begin() + (long)j);
		std::stable_sort(ev.begin(), ev.end(), [](const row_s &a, const row_s &b) { return a.t < b.t; });
		x70::head_path hp;
		const row_s *after = nullptr, *last = nullptr;
		for (const auto &e : ev) {
			const x70::profile_limits lim{0.7f * e.w, 1.2f * e.w, 4.0f * e.w};
			if (e.kind == 's' && e.t <= 0.0)
				hp.sent(e.t, e.v, 0.0f, lim, true);
			else if (e.kind == 'r')
				hp.reported(e.t, e.pan, 0.0f, e.v, 0.0f), last = &e;
			else if (e.kind == 'a')
				after = &e;
		}
		// (speeds sent in the spell, as the plugin sent them while it had no report)
		for (const auto &e : ev)
			if (e.kind == 's' && e.t > 0.0 && after && e.t <= after->t)
				hp.sent(e.t, e.v, 0.0f, x70::profile_limits{0.7f * e.w, 1.2f * e.w, 4.0f * e.w}, true);
		std::vector<x70::head_path::point> pts;
		if (after && last && hp.path(after->t, 0.13f, 0.01f, pts)) {
			const float e1 = std::fabs(pts.back().pan - after->pan);
			const float e0 =
				std::fabs(last->pan + last->v * (float)std::min(0.25, after->t - last->t) - after->pan);
			err.push_back(e1);
			err_held.push_back(e0);
			if (after->t > 0.9 && std::fabs(after->pan) > 6.0f) { // 2:53:05 PM: 0.93 s, 6.6 degrees
				err_253 = e1;
				held_253 = e0;
			}
		}
		i = j;
	}
	auto pct = [](std::vector<float> v, float q) {
		if (v.empty())
			return 99.0f;
		std::sort(v.begin(), v.end());
		return v[(size_t)(q * (float)(v.size() - 1))];
	};
	printf("  (20 Dec: %zu spells; the newest report carried on 0.25 s: median %.2f, 90 %% %.2f, worst %.2f deg off)\n",
	       err.size(), pct(err_held, 0.5f), pct(err_held, 0.9f), pct(err_held, 1.0f));
	printf("  (worked out from the speeds sent: median %.2f, 90 %% %.2f, worst %.2f deg off)\n", pct(err, 0.5f),
	       pct(err, 0.9f), pct(err, 1.0f));
	check(err.size() == 32, "20 Dec: the sermon's spells, all worked out", (double)err.size(), "32");
	check(pct(err, 0.5f) < 0.6f * pct(err_held, 0.5f), "...where the next report found the head: median (deg off)",
	      pct(err, 0.5f), "< 0.6 x the newest report's");
	check(pct(err, 1.0f) < 0.5f * pct(err_held, 1.0f), "...at worst (deg off)", pct(err, 1.0f),
	      "< half the newest report's");
	check(err_253 < 1.0f, "2:53 PM, 0.93 s while it turned 6.6 degrees (deg off)", err_253, "< 1");
	printf("  (2:53 PM: the newest report carried on was %.2f deg off)\n", held_253);
}

// His pictures from a spell without reports are placed with the head's worked-out path, and placed again once the
// reports come (x70::stage_estimator::refresh); the first report after a spell bridges it with that path, put right
// by what it missed (x70::head_history::add). The camera turns at 5 degrees a second, he stands at 6 degrees.
static void spell_placement_tests()
{
	printf("\n== his pictures in a spell: placed with the worked-out path, placed again when the reports come\n");
	x70::camera_geometry g;
	g.width = 1920.0f;
	g.height = 1080.0f;
	g.f_px = 960.0f / std::tan(8.0f * 3.14159265f / 180.0f); // 16 degrees wide
	g.video_delay = 0.0f;
	const float him = 6.0f;
	auto cam = [](double t) { return 5.0f * (float)t; }; // where the camera really points
	auto picture = [&](double t) {
		x70::stage_estimator::measurement m;
		m.t_arrival = t;
		m.x = g.x_of(him - cam(t));
		m.y_head_top = 300.0f;
		m.body_h = 700.0f;
		m.precise = true;
		return m;
	};
	for (int k = 0; k < 2; k++) {
		const bool late = k == 1; // the reports from the spell come late (held up); else lost
		x70::head_history h;
		x70::stage_estimator est;
		for (double t = 0.0; t <= 1.0 + 1e-9; t += 0.025)
			h.add({t, cam(t), 0.0f, 5.0f, 0.0f});
		// the spell 1.0-1.8 s: a path that has the camera stopping (wrong: the speeds did not get through)
		std::vector<x70::head_history::sample> wrong;
		for (double t = 1.0; t <= 1.86; t += 0.01)
			wrong.push_back({t, cam(1.0) + 5.0f * (float)std::min(0.2, t - 1.0) * 0.5f, 0.0f, 0.0f, 0.0f});
		h.set_ahead(wrong);
		for (double t = 0.0; t <= 1.8 + 1e-9; t += 1.0 / 30.0)
			est.update(picture(t), g, h);
		const float off_spell = est.get().pan.p - him;
		const size_t pend = est.pending();
		if (late)
			for (double t = 1.025; t <= 1.85 + 1e-9; t += 0.025)
				h.add({t, cam(t), 0.0f, 5.0f, 0.0f});
		else
			h.add({1.85, cam(1.85), 0.0f, 5.0f, 0.0f});
		est.refresh(h);
		const float off_after = est.get().pan.p - him;
		printf("  -- reports from the spell %s: %zu pictures placed with the path, %.2f deg off him; after: %.2f\n",
		       late ? "come late" : "lost", pend, off_spell, off_after);
		check(pend > 20 && std::fabs(off_spell) > 1.0f, "a wrong path put him off in the spell (deg)",
		      std::fabs(off_spell), "> 1");
		check(std::fabs(off_after) < 0.15f && est.pending() == 0, "placed again: where he stands (deg off)",
		      std::fabs(off_after), "< 0.15");
	}
	{ // the bridge: a right path across a lost spell, put right by a small miss
		x70::head_history h;
		for (double t = 0.0; t <= 1.0 + 1e-9; t += 0.025)
			h.add({t, cam(t), 0.0f, 5.0f, 0.0f});
		std::vector<x70::head_history::sample> path;
		for (double t = 1.0; t <= 1.8 + 1e-9; t += 0.01)
			path.push_back(
				{t, cam(t) - 0.1f * (float)(t - 1.0), 0.0f, 5.0f, 0.0f}); // 0.08 short at the end
		h.set_ahead(path);
		h.add({1.8, cam(1.8), 0.0f, 5.0f, 0.0f});
		float p = 0.0f, tl = 0.0f;
		h.at(1.4, p, tl);
		check(std::fabs(p - cam(1.4)) < 0.01f, "the spell bridged with the path (deg off at its middle)",
		      std::fabs(p - cam(1.4)), "< 0.01");
		check(!h.known(1.2, 1.3) && !h.spanned(1.4), "...not counted as reported, nor as a straight line", 0,
		      "0");
		x70::head_history s;
		s.add({1.0, cam(1.0), 0.0f, 5.0f, 0.0f});
		s.add({1.8, cam(1.8), 0.0f, 5.0f, 0.0f});
		check(s.spanned(1.4), "without a path the spell is a straight line, not placed", 0, "0");
	}
}

// A tick much longer than usual (OBS held up for a moment) while the camera's speed is changing, and a place that is
// not a number. Lively's hand eases its speed twice over; taken in one step, a tick of a quarter second overshot, and
// one of half a second sent the camera off at full speed: the wrong way after he had stopped (audit, 28 Dec 2026).
static void held_up_tick_tests()
{
	printf("== a tick much longer than usual; a place that is not a number\n");
	struct rig
	{
		x70::framing_law law;
		std::mt19937 g{7};
		double t = 1000.0, cam = 0, camv = 0, him = 0, himv = 0, cmd = 0, vest = 0;
		float W = 9.0f;
		bool bad = false; // the next place is not a number
		x70::law_output step(float dt)
		{
			for (double left = dt; left > 1e-9; left -= 0.005) {
				const double h = std::min(left, 0.005);
				camv += (cmd - camv) * std::min(1.0, h / 0.12);
				cam += camv * h;
				him += himv * h;
			}
			t += dt;
			std::normal_distribution<double> n(0, 1);
			vest += (himv - vest) * std::min(1.0, dt / 0.25);
			x70::law_input in;
			in.t = t;
			in.found = true;
			in.subj_pan = bad ? NAN : (float)(him + 0.03 * n(g));
			in.subj_vpan = (float)(vest + 0.15 * n(g));
			in.subj_vpan_quick = (float)(vest + 0.3 * n(g));
			in.subj_vpan_pace = (float)vest;
			in.subj_age = 0.08f;
			in.body_deg = 5.0f;
			in.cam_pan = (float)cam;
			in.cam_vpan = (float)camv;
			in.width_deg = W;
			in.height_deg = W * 9 / 16;
			bad = false;
			const x70::law_output o = law.step(in, dt);
			cmd = std::isfinite(o.vpan) ? o.vpan : 320.0; // (what the head's speed limit made of it)
			return o;
		}
	};
	for (const bool lively : {true, false}) {
		double most = 0.0, back = 0.0;
		bool finite = true;
		for (const bool at_stop : {false, true})
			for (const float stall : {0.15f, 0.25f, 0.5f}) {
				rig r;
				if (lively)
					x70::feel_lively(r.law.set);
				else
					x70::feel_normal(r.law.set);
				for (int i = 0; i < 300; i++)
					r.step(1 / 60.f);
				r.himv =
					2.0; // he sets off, walks 4 s, stops; the long tick 0.3 s after the one or the other
				bool done = false;
				for (double tt = 0; tt < 8.0;) {
					float dt = 1 / 60.f;
					if (!done && tt >= (at_stop ? 4.3 : 0.3)) {
						dt = stall;
						done = true;
					}
					if (tt + dt >= 4.0)
						r.himv = 0.0;
					const x70::law_output o = r.step(dt);
					tt += dt;
					finite = finite && std::isfinite(o.vpan);
					if (done) {
						most = std::max(most, (double)o.vpan);
						back = std::min(back, (double)o.vpan);
					}
				}
			}
		const char *f = lively ? "Lively" : "Normal";
		printf("  %s:\n", f);
		check(finite, "the speed asked for is always a number", finite, "1");
		// (Normal sets off later and catches up: 3.1 deg/s with ticks of the usual length too)
		const double lim = lively ? 3.0 : 3.5;
		check(most <= lim, "he walks 2 deg/s: never asks for more than (deg/s)", most,
		      lively ? "<= 3.0" : "<= 3.5");
		check(back >= -0.4, "...and never turns back fast after he stopped (deg/s)", back, ">= -0.4");

		// one place that is not a number, in mid-walk: the camera stands for that tick and goes on with him
		rig r;
		if (lively)
			x70::feel_lively(r.law.set);
		else
			x70::feel_normal(r.law.set);
		for (int i = 0; i < 300; i++)
			r.step(1 / 60.f);
		r.himv = 2.0;
		bool ok = true;
		double top = 0.0, late = 0.0;
		for (int i = 0; i < 360; i++) {
			r.bad = i == 120;
			const x70::law_output o = r.step(1 / 60.f);
			ok = ok && std::isfinite(o.vpan) && std::isfinite(o.vtilt);
			top = std::max(top, std::fabs((double)o.vpan));
			if (i >= 300)
				late = std::max(late, (double)o.vpan);
		}
		check(ok, "a place that is not a number: the speed asked for stays a number", ok, "1");
		check(top <= lim, "...and stays his speed, not full speed (deg/s)", top, lively ? "<= 3.0" : "<= 3.5");
		check(late > 1.0, "...and the camera goes on with him afterwards (deg/s)", late, "> 1.0");
	}
}

int main(int argc, char **argv)
{
	profile_tests();
	tilt_flicker_test();
	config c;
	scenarios(c, "Normal feel, Medium box, video path 100 ms, follower", true);
	real_test_scenarios(c);
	scenarios(c, "Lively feel, Medium box, video path 100 ms, follower", false, true);
	lively_hand_test(c);
	{
		config c2 = c;
		c2.video_delay = 0.16f;
		c2.delay_error = 0.03f;
		c2.fpx_error = 0.10f;
		scenarios(c2, "stress: video 160 ms, delay calibration off by 30 ms, focal length off by 10 %", false);
	}
	{
		config c2 = c;
		c2.follower = false;
		scenarios(c2, "stress: detector looks only (4 a second, 90 ms each)", false);
		scenarios(c2, "Lively feel, detector looks only", false, true);
	}
	if (!g_predictive) { // the Predictive feel: the planner chooses the pan speed
		g_predictive = true;
		scenarios(c, "Predictive feel (planner), Medium box, video path 100 ms, follower", false);
		config c2 = c;
		c2.follower = false;
		scenarios(c2, "Predictive feel, detector looks only", false);
		g_predictive = false;
	}
	std::vector<stage_path> shots;
	const char *fn = argc > 1 ? argv[1] : "tests/data/footage-2026-11-28.csv";
	{ // the other data files are beside the footage file
		const std::string p = fn;
		const size_t slash = p.find_last_of('/');
		g_data_dir = slash == std::string::npos ? std::string(".") : p.substr(0, slash);
	}
	if (!load_footage(fn, shots)) {
		printf("\nfootage file %s not found\n", fn);
		failures++;
	} else {
		const x70::law_settings set = normal_settings();
		footage(shots, c, "Normal feel, Medium box, video 100 ms, follower, OBS 30 fps", true, set);
		config c2 = c;
		c2.tick = 1.0f / 60.0f;
		footage(shots, c2, "same at OBS 60 fps", true, set);
		c2 = c;
		c2.video_delay = 0.06f;
		footage(shots, c2, "video path 60 ms", true, set);
		c2 = c;
		c2.video_delay = 0.16f;
		c2.delay_error = -0.03f;
		c2.fpx_error = -0.10f;
		footage(shots, c2, "stress: video 160 ms, calibration off (-30 ms, -10 %)", false, set);
		c2 = c;
		c2.follower = false;
		footage(shots, c2, "stress: detector looks only", false, set);
		c2 = c;
		c2.spike_rate = 0.2f;
		footage(shots, c2, "stress: Wi-Fi spikes (200 ms, 1 every 5 s)", false, set);
		x70::law_settings calm = set, lively = set, large = set;
		x70::feel_calm(calm);
		x70::feel_lively(lively);
		large.comfort = 0.16f;
		footage(shots, c, "Calm feel", false, calm);
		footage(shots, c, "Lively feel", false, lively);
		footage(shots, c, "Large comfort box", false, large);
		x70::law_settings pred = set;
		x70::feel_predictive(pred);
		footage(shots, c, "Predictive feel (planner)", false, pred);
	}
	// Lost at the edge of the picture while followed: the camera goes on after him, driving blind. 13 Dec 2026, a
	// picture 9 degrees wide: he walked at 1.6 degrees a second and stopped at the edge; the camera went on for 2 s
	// at the 4.6 it had been catching up at, 10 degrees, and stood on an empty stage for 13 s.
	printf("\n== lost at the edge while followed: the camera goes on at his pace, and not far\n");
	{
		const float W = 9.0f;
		struct run_s
		{
			float deg = 0.0f, vmax = 0.0f, v_end = 0.0f;
			bool pursued = false;
		};
		// he is 4.3 degrees right of the framing point (near the edge) and walks right at `pace`; the camera comes
		// after him as the law asks; after 0.6 s he is lost (v_loss: what the law asked for at that moment)
		float v_loss = 0.0f, err_loss = 0.0f;
		auto run = [&](float pace, bool cam_unknown_at_loss, bool cam_unknown_later) {
			x70::framing_law law;
			law.set = normal_settings();
			x70::law_input in;
			in.width_deg = W;
			in.height_deg = W * 9.0f / 16.0f;
			in.body_deg = 4.6f;
			float cam = 0.0f, subj = 4.3f, v = 0.0f;
			const float dt = 1.0f / 60.0f;
			const double t_loss = 0.6;
			run_s r;
			for (int i = 0; i < 60 * 8; i++) {
				const double t = i * dt;
				const bool found = t < t_loss;
				if (found)
					subj += pace * dt;
				in.t = t;
				in.found = found;
				in.subj_pan = subj;
				in.subj_vpan = in.subj_vpan_quick = in.subj_vpan_pace = found ? pace : 0.0f;
				in.cam_pan = cam;
				in.cam_vpan = v;
				in.cam_unknown = !found && (t < t_loss + 0.3 ? cam_unknown_at_loss : cam_unknown_later);
				const x70::law_output o = law.step(in, dt);
				// (the head, simply: it comes to the asked speed at 12 degrees a second, each second)
				v += std::max(-12.0f * dt, std::min(12.0f * dt, o.vpan - v));
				cam += v * dt;
				if (found) {
					v_loss = o.vpan;
					err_loss = subj - cam;
				} else {
					r.deg += std::fabs(v) * dt;
					r.vmax = std::max(r.vmax, std::fabs(o.vpan));
					r.pursued = r.pursued || o.pmode == x70::pan_mode::pursue;
				}
				r.v_end = v;
			}
			return r;
		};
		const run_s a = run(1.6f, false, false);
		printf("  (at the loss: %.1f degrees off, the camera asked to catch up at %.1f deg/s, he walked at 1.6)\n",
		       err_loss, v_loss);
		check(v_loss > 2.5f && err_loss > 0.25f * W,
		      "the camera was catching up, faster than he walked (deg/s)", v_loss, "> 2.5");
		check(a.pursued, "he walked that way and was lost at the edge: the camera goes after him", a.pursued,
		      "yes");
		check(a.vmax <= 1.6f * 1.05f, "...at his pace, not at the catch-up speed (deg/s)", a.vmax, "<= 1.68");
		check(a.deg <= 0.85f * W, "...for 0.6 of the picture, and the braking (deg)", a.deg, "<= 7.65");
		check(std::fabs(a.v_end) < 0.05f, "...then it stands (deg/s)", std::fabs(a.v_end), "< 0.05");
		const run_s b = run(6.0f, false, false);
		check(b.pursued && b.deg <= 0.85f * W, "a fast walker: still inside one picture width (deg)", b.deg,
		      "<= 7.65");
		const run_s c = run(0.0f, false, false);
		check(!c.pursued && c.vmax < 0.01f,
		      "he was standing (the camera was only reframing): no going on (deg/s)", c.vmax, "0");
		const run_s d = run(1.6f, true, true);
		check(!d.pursued && d.vmax < 0.01f, "'lost' because the head's reports stopped: no going on (deg/s)",
		      d.vmax, "0");
		const run_s e = run(1.6f, false, true);
		check(e.deg < a.deg - 0.5f, "the reports stop while it goes after him: it stops (deg)", e.deg,
		      "< without");
	}
	tilt_nod_test();
	stuck_past_him_test();
	found_again_test();
	head_lag_tests();
	head_path_tests();
	spell_placement_tests();
	held_up_tick_tests();

	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}
