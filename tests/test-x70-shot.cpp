// Tests of the shot planner (the delayed cameraman, src/x70-shot-planner.hpp) in closed loop: the plugin's real
// estimator, law and motion profile turn a simulated head after a made-up presenter (x70-sim.hpp); the planner is fed
// what the plugin would have (his place per analysed picture, the head's reports) and asked, for every outgoing frame
// at 60 a second, where the picture looks. The stream runs LOOK seconds late, so the planner knows that much ahead.
// Exit code = number of failed checks.
//
// The same checks with the crop left in the middle (the motor alone) must NOT all pass: run with "motor" and the exit
// code is the number of checks the motor alone fails.
//
// Build and run (from the repository root):
//   g++ -O2 -std=c++17 tests/test-x70-shot.cpp src/x70-shot-planner.cpp src/x70-framing-law.cpp
//       src/x70-stage-estimator.cpp -o test-x70-shot   (one line)
//   ./test-x70-shot               (the planner, two seconds ahead: every check must pass)
//   ./test-x70-shot motor         (the motor alone: must fail)
//   ./test-x70-shot live          (the stream not held back: its own checks, see live_checks)
//   ./test-x70-shot live 0.25     (... held back a quarter second; 0.5: half a second)
//   ./test-x70-shot live motor    (the motor alone against the live checks: must fail)
#include "x70-sim.hpp"
#include "../src/x70-shot-planner.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>

using namespace x70sim;

// Every request for memory is counted, to show that the planner makes none while it runs (the live checks).
static long memory_requests = 0;
void *operator new(std::size_t n)
{
	memory_requests++;
	void *p = std::malloc(n ? n : 1);
	if (!p)
		throw std::bad_alloc();
	return p;
}
void operator delete(void *p) noexcept
{
	std::free(p);
}
void operator delete(void *p, std::size_t) noexcept
{
	std::free(p);
}

static int failures = 0;
static void check(bool ok, const char *what, double value, const char *cond)
{
	printf("  [%s] %-66s %8.3f   (pass: %s)\n", ok ? " ok " : "FAIL", what, value, cond);
	if (!ok)
		failures++;
}

static const float HFOV = 13.0f;   // the outgoing picture, degrees across
static const float BODY = 6.5f;    // his body box height, degrees (half the width: a full-body shot)
static const float MARGIN = 0.08f; // the crop's room each side, share of the width
static const double LOOK = 2.0;    // s the stream is held back beyond the analysis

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

// Made-up movement: eased moves (a human shape: no instant starts), each 'dist' of the width between t0 and t1, one
// after the other; and a sway (a sine) on top.
struct piece
{
	float t0, t1, dist;
};
static const float VFOV = HFOV * 9.0f / 16.0f; // the picture's height, degrees (near enough at these angles)
static stage_path made_up(std::initializer_list<piece> moves, float T, float sway = 0.0f, float sway_hz = 0.4f,
			  std::initializer_list<piece> head_moves = {})
{
	stage_path p;
	for (double t = 0; t <= T; t += 1.0 / 240) {
		float x = 0.0f, y = 0.0f;
		for (const piece &m : moves)
			x += m.dist * smoothstep((float)((t - m.t0) / (m.t1 - m.t0)));
		x += sway * std::sin(2.0f * 3.14159265f * sway_hz * (float)t);
		for (const piece &m : head_moves) // the height of his head, shares of the picture's height
			y += m.dist * smoothstep((float)((t - m.t0) / (m.t1 - m.t0)));
		p.t.push_back(t);
		p.pan.push_back(x * HFOV);
		p.head.push_back(head_place() + y * VFOV);
		p.body.push_back(BODY);
	}
	return p;
}

// The plugin's analysed pictures, as the law sees them: when each was ready, where he was in it, where the head
// pointed when it was taken.
struct frame_tap
{
	double t_ready;
	float x, cam;
};
struct tap_law : x70::framing_law
{
	std::vector<frame_tap> *tap = nullptr;
	void on_frame(double now, float x, float cam, float) { tap->push_back({now, x, cam}); }
};

struct feed
{
	double look = LOOK;
	double clock = 0.0;     // s the outgoing frames' times are off against the measurements' clock
	double gap_t0 = -1.0;   // from here no reading reaches the planner ...
	double gap_len = 0.0;   // ... for this long
	bool told = false;      // ... and it is told so (lost())
	double cut_at = -1.0;   // reset() at this time
	double blind_t0 = -1.0; // from here the head's reports are lost (Wi-Fi) ...
	double blind_len = 0.0; // ... for this long
	float margin = MARGIN;
	int readings_per_second = 17; // analysed pictures a second
	float noise = 0.003f;         // jitter of his place in the picture, share of the width
	bool tilt = false;            // the other axis: the height of his head, with the planner's tilt settings
	// The stream not held back (look below zero: the news of him is that old when the picture goes out), with the
	// planner's settings for that.
	bool live = false;
	float hold = 0.0f; // ... or held back only this long, s, with the settings for that
	// The news of him older for a while (the fresher source has stopped): from old_t0 for old_len s it is old_extra s
	// older than 'look' says; up to three such spells, old_every s apart
	double old_t0 = -1.0, old_len = 0.0, old_extra = 0.0, old_every = 0.0;
	// Word for the planner on whether he is setting off (sure()): from word_t0 to word_t1, how sure (0 .. 1), which way
	double word_t0 = -1.0, word_t1 = -1.0;
	float word_p = 0.5f;
	int word_dir = 0;
};

struct shot
{
	std::vector<double> t;            // outgoing frames, 60 a second
	std::vector<float> him, cam, pic; // degrees: where he is, where the motor points, where the picture looks
	std::vector<float> off;           // the crop's offset, degrees
	double us_per_frame = 0.0;
	long planner_memory = 0; // requests for memory made inside the planner's calls
	float W = HFOV;          // the picture's width (for the tilt axis: its height), degrees
};

static bool motor_alone = false;

static shot run(const stage_path &p, const feed &f)
{
	config c;
	c.hfov = HFOV;
	c.video_delay = 0.18f;
	c.wifi = 0.05f;
	c.frame_rate = (float)f.readings_per_second;
	c.noise = f.noise;
	c.follower = true;
	c.looks_too = false;
	x70::law_settings set;
	x70::feel_lively(set);
	set.comfort = 0.10f;
	set.lead = 0.0f;
	std::vector<frame_tap> tap;
	tap_law law;
	law.set = set;
	law.tap = &tap;
	const trace tr = run_law(p, c, law);
	const double dt = tr.dt;
	const size_t n = tr.t.size();
	const float f_px = 0.5f * 1920.0f / std::tan(0.5f * c.hfov * 3.14159265f / 180.0f);
	const double lat = c.video_delay + c.follower_ms * 1e-3; // lens to the reading
	auto index = [&](double t) {
		const long j = std::lround(t / dt);
		return (size_t)std::max(0L, std::min((long)n - 1, j));
	};
	// tilt: where the picture's middle belongs is his head less the head's place in the picture (as the camera was
	// left at the start); his readings are taken at the same moments as for pan, with the same jitter
	const float head_place_deg = tr.subj_tilt[0] - tr.cam_tilt[0];
	const std::vector<float> &subj = f.tilt ? tr.subj_tilt : tr.subj;
	const std::vector<float> &cam = f.tilt ? tr.cam_tilt : tr.cam;
	const float span = f.tilt ? tr.true_height_deg : HFOV;
	std::mt19937 rng(7);
	std::normal_distribution<float> nd(0.0f, 1.0f);

	x70::shot_settings ps =
		f.tilt ? (f.live ? x70::shot_settings::tilt_for_hold(f.hold) : x70::shot_settings::tilt())
		       : (f.live ? x70::shot_settings::for_hold(f.hold) : x70::shot_settings::pan());
	ps.margin = f.margin;
	x70::shot_planner pl(ps);
	pl.reset(0.0);
	shot s;
	size_t ih = 0;
	long ic = 0;
	const double T = tr.t.back() - f.look - 0.3;
	double spent = 0.0;
	bool cut_done = false;
	for (long k = 0;; k++) {
		const double tf = (double)k / 60.0; // the frame was taken at tf and goes out at tf + lat + look
		if (tf > T)
			break;
		const double now = tf + lat + f.look;
		double older = 0.0;
		for (int i = 0; i < 3 && f.old_t0 >= 0.0; i++)
			if (tf >= f.old_t0 + i * f.old_every && tf < f.old_t0 + i * f.old_every + f.old_len)
				older = f.old_extra;
		const auto t0 = std::chrono::steady_clock::now();
		const long mem0 = memory_requests;
		if (f.cut_at >= 0.0 && !cut_done && tf >= f.cut_at) {
			pl.reset(tf - f.clock);
			cut_done = true;
		}
		// what has reached the plugin by now, in the order it came
		for (;;) {
			const double tc = (double)ic * 0.025; // the head reports its angle 40 times a second
			const bool hc = tc <= now, hh = ih < tap.size() && tap[ih].t_ready <= now - older;
			if (!hc && !hh)
				break;
			if (hc && (!hh || tc <= tap[ih].t_ready)) {
				if (!(f.blind_t0 >= 0.0 && tc >= f.blind_t0 && tc < f.blind_t0 + f.blind_len))
					pl.camera(tc, cam[index(tc)]);
				ic++;
			} else {
				const double t_taken = tap[ih].t_ready - lat;
				const float ang = std::atan((tap[ih].x - 0.5f) * 1920.0f / f_px) * 180.0f / 3.14159265f;
				const bool gap = f.gap_t0 >= 0.0 && t_taken >= f.gap_t0 &&
						 t_taken < f.gap_t0 + f.gap_len;
				const float place =
					f.tilt ? subj[index(t_taken)] - head_place_deg + nd(rng) * f.noise * HFOV
					       : tap[ih].cam + ang;
				if (!gap)
					pl.him(t_taken, place, 1.0f);
				if (t_taken >= f.word_t0 && t_taken < f.word_t1)
					pl.sure(t_taken, f.word_p, f.word_dir);
				else if (f.told)
					pl.lost(t_taken);
				ih++;
			}
		}
		float off = pl.at(tf - f.clock, span);
		s.planner_memory += memory_requests - mem0;
		const auto t1 = std::chrono::steady_clock::now();
		spent += (double)std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
		if (motor_alone)
			off = 0.0f;
		const size_t j = index(tf);
		s.t.push_back(tf);
		s.him.push_back(f.tilt ? subj[j] - head_place_deg : subj[j]);
		s.cam.push_back(cam[j]);
		s.pic.push_back(cam[j] + off);
		s.off.push_back(off);
	}
	s.W = span;
	s.us_per_frame = spent * 1e-3 / (double)std::max<size_t>(1, s.t.size());
	return s;
}

// --- what a viewer notices, between two times (shares of the width) ---

static size_t at_time(const shot &s, double t)
{
	const long i = std::lround(t * 60.0);
	return (size_t)std::max(0L, std::min((long)s.t.size() - 1, i));
}
// the picture's speed, widths / s, over a fifth of a second (what the eye follows)
static float speed(const shot &s, size_t i)
{
	const size_t a = i >= 6 ? i - 6 : 0, b = std::min(s.t.size() - 1, i + 6);
	return (s.pic[b] - s.pic[a]) / (float)(s.t[b] - s.t[a]) / s.W;
}
static float his_speed(const shot &s, size_t i)
{
	const size_t a = i >= 6 ? i - 6 : 0, b = std::min(s.t.size() - 1, i + 6);
	return (s.him[b] - s.him[a]) / (float)(s.t[b] - s.t[a]) / s.W;
}
// how far the picture travels, widths; with 'seen', only while it moves faster than that (widths / s): the slow drift
// to the middle, which nobody sees, is left out
static float travel(const shot &s, double t0, double t1, float seen = 0.0f)
{
	double sum = 0;
	for (size_t i = at_time(s, t0) + 1; i <= at_time(s, t1); i++)
		if (seen <= 0.0f || std::fabs(speed(s, i)) > seen)
			sum += std::fabs(s.pic[i] - s.pic[i - 1]);
	return (float)sum / s.W;
}
static const float SEEN = 0.008f; // widths / s
static float worst_off(const shot &s, double t0, double t1)
{
	float m = 0;
	for (size_t i = at_time(s, t0); i <= at_time(s, t1); i++)
		m = std::max(m, std::fabs(s.him[i] - s.pic[i]) / s.W);
	return m;
}
static float mean_off(const shot &s, double t0, double t1)
{
	double m = 0;
	const size_t a = at_time(s, t0), b = at_time(s, t1);
	for (size_t i = a; i <= b; i++)
		m += std::fabs(s.him[i] - s.pic[i]) / s.W;
	return (float)(m / (double)(b - a + 1));
}
static float top_speed(const shot &s, double t0, double t1)
{
	float m = 0;
	for (size_t i = at_time(s, t0); i <= at_time(s, t1); i++)
		m = std::max(m, std::fabs(speed(s, i)));
	return m;
}
// the hardest push: the picture's change of speed over a fifth of a second, widths / s2
static float top_push(const shot &s, double t0, double t1)
{
	float m = 0;
	for (size_t i = std::max<size_t>(6, at_time(s, t0)); i + 6 < s.t.size() && i <= at_time(s, t1); i++)
		m = std::max(m, std::fabs(speed(s, i + 6) - speed(s, i - 6)) / 0.2f);
	return m;
}
// frame to frame, at 60 a second: the largest change of the step between frames, as an acceleration (widths / s2).
// A path made of 15 or 20 steps a second shows here as a jolt at each step.
static float jolt60(const shot &s, double t0, double t1)
{
	float m = 0;
	for (size_t i = std::max<size_t>(2, at_time(s, t0)); i <= at_time(s, t1); i++)
		m = std::max(m, std::fabs(s.pic[i] - 2 * s.pic[i - 1] + s.pic[i - 2]) * 3600.0f / s.W);
	return m;
}
// how far the picture goes one way and then back the other (the smaller of the two), widths; moves that can be seen
// only (faster than 0.012 widths / s)
static float out_and_back(const shot &s, double t0, double t1)
{
	const size_t a = at_time(s, t0), b = at_time(s, t1);
	std::vector<float> p(b - a + 1, 0.0f); // the path made of its visible moves
	for (size_t i = a + 1; i <= b; i++)
		p[i - a] = p[i - a - 1] + (std::fabs(speed(s, i)) > 0.012f ? s.pic[i] - s.pic[i - 1] : 0.0f);
	// for every moment: the rise (fall) before it and the fall (rise) after it
	const size_t n = p.size();
	std::vector<float> rise(n), fall(n);
	float mn = p[0], mx = p[0];
	for (size_t i = 0; i < n; i++) {
		mn = std::min(mn, p[i]);
		mx = std::max(mx, p[i]);
		rise[i] = p[i] - mn;
		fall[i] = mx - p[i];
	}
	float best = 0;
	mn = mx = p[n - 1];
	for (size_t i = n; i-- > 0;) {
		mn = std::min(mn, p[i]);
		mx = std::max(mx, p[i]);
		best = std::max(best, std::max(std::min(rise[i], p[i] - mn), std::min(fall[i], mx - p[i])));
	}
	return best / s.W;
}
// s the picture moves (faster than v) while he does not (slower than 0.02 widths / s)
static float moves_while_he_stands(const shot &s, double t0, double t1, float v = 0.012f)
{
	int cnt = 0;
	for (size_t i = at_time(s, t0); i <= at_time(s, t1); i++)
		if (std::fabs(his_speed(s, i)) < 0.02f && std::fabs(speed(s, i)) > v)
			cnt++;
	return (float)cnt / 60.0f;
}
static float worst_crop(const shot &s)
{
	float m = 0;
	for (float o : s.off)
		m = std::max(m, std::fabs(o) / s.W);
	return m;
}

// The stream NOT held back: the picture goes out as it comes in, and the news of where he is is 0.12 s old by then (0.2
// in one check, none in another). Nobody knows the next second here. What is asked of the crop is what the motor alone
// cannot do: set off soon after him and not a second later, as softly as the motor does, with no hard push while he
// stands; drift so slowly while he only sways that nobody sees it; never turn back; and bring him back to the middle.
// The limits (shares of the width; pushes in widths / s2) are in one place, each with what the motor alone does.
static const double L_LAG_STEP = 0.55;    // s the picture sets off after him on a quick step (motor alone 0.9)
static const double L_LAG_WALK = 0.75;    // ... on a walk (motor alone 1.1)
static const double L_LAG_FRESH = 0.45;   // ... on a quick step with news that is not old at all
static const double L_START = 0.55;       // s after him that the picture has gone 1 % of the width, a quick step
static const double L_START_TOLD = 0.25;  // ... told that he goes, and which way, 0.3 s before he moves
static const double L_LEAN_BACK = 0.03;   // a lean: how far the picture goes out and back with it
static const double L_LEAN_PUSH = 0.18;   // ... and its hardest push
static const double L_STEP_PUSH = 0.30;   // a quick step: the hardest push (his own is harder)
static const double L_SWAY_SPEED = 0.025; // swaying: the picture's top speed (nobody sees 0.02)
static const double L_WALK_WORST = 0.165, L_WALK_MEAN = 0.115, L_WALK_PUSH = 0.21;
static const double L_STOP_WORST = 0.155, L_STOP_PUSH = 0.26;
static const double L_FOUND_PUSH = 0.20;
static const double L_GAP_WORST = 0.19, L_GAP_PUSH = 0.29;
static const double L_CLOCK_PUSH = 0.25;
static const double L_OLD_WORST = 0.18, L_OLD_PUSH = 0.27;
static const double L_TILT_PUSH = 0.15;

// s by which the picture's speed comes after his own between two times: the shift at which the two go together best
static double sets_off_after(const shot &s, double t0, double t1)
{
	const size_t a = at_time(s, t0), b = at_time(s, t1);
	double best = -1e30;
	int best_l = 0;
	for (int l = 0; l <= 90; l++) {
		double sum = 0.0;
		for (size_t i = a; i <= b && i + (size_t)l < s.t.size(); i++)
			sum += (double)his_speed(s, i) * speed(s, i + (size_t)l);
		if (sum > best) {
			best = sum;
			best_l = l;
		}
	}
	return best_l / 60.0;
}

// s after him that the picture has gone a hundredth of the width from where it was at t0 (he: from where he was)
static double starts_after(const shot &s, double t0, double t1)
{
	const size_t a = at_time(s, t0), b = at_time(s, t1);
	double t_him = -1.0, t_pic = -1.0;
	for (size_t i = a; i <= b; i++) {
		if (t_him < 0.0 && std::fabs(s.him[i] - s.him[a]) > 0.01f * s.W)
			t_him = s.t[i];
		if (t_pic < 0.0 && std::fabs(s.pic[i] - s.pic[a]) > 0.01f * s.W)
			t_pic = s.t[i];
	}
	return t_him < 0.0 ? 0.0 : t_pic < 0.0 ? t1 - t_him : t_pic - t_him;
}

static int live_checks()
{
	const float hold = 0.0f;
	printf(motor_alone ? "THE MOTOR ALONE, the stream not held back: these checks must not all pass\n"
			   : "The shot planner with the stream not held back: every check must pass\n");
	feed normal;
	normal.live = true;
	normal.hold = hold;
	normal.look = hold - 0.12; // with no hold the news of him is 0.12 s old when the picture goes out
	normal.readings_per_second = 30;
	float crop_worst = 0.0f, jolt_worst = 0.0f;
	double us = 0.0;
	long memory = 0;
	int runs = 0;
	auto note = [&](const shot &s, bool jolts = true) {
		crop_worst = std::max(crop_worst, worst_crop(s));
		if (jolts)
			jolt_worst = std::max(jolt_worst, jolt60(s, 2.0, s.t.back()));
		us += s.us_per_frame;
		memory += s.planner_memory;
		runs++;
	};
	auto below = [](double value, double limit, const char *what) {
		char cond[32];
		snprintf(cond, sizeof cond, "< %.3g", limit);
		check(value < limit, what, value, cond);
	};

	printf("A quick step: 10 %% of the width in 0.7 s, and he stays there\n");
	{
		const shot s = run(made_up({{6.0f, 6.7f, 0.10f}}, 22.0f), normal);
		note(s);
		below(sets_off_after(s, 5.0, 9.0), L_LAG_STEP,
		      "the picture sets off soon after him (s its speed comes after his)");
		below(starts_after(s, 5.0, 9.0), L_START,
		      "... and has begun half a second after him (s until it has gone 1 %)");
		below(top_push(s, 4.0, 20.0), L_STEP_PUSH, "with a push softer than his own (widths/s2)");
		below(out_and_back(s, 4.0, 20.0), 0.005, "it does not go past him and come back (widths)");
		below(mean_off(s, 16.0, 20.0), 0.03, "he is near the middle 10 s later (off-centre)");
		// ... and the same step with news that is not old at all (the follower on the programme picture)
		feed f = normal;
		f.look = hold;
		const shot fresh = run(made_up({{6.0f, 6.7f, 0.10f}}, 22.0f), f);
		note(fresh);
		below(sets_off_after(fresh, 5.0, 9.0), L_LAG_FRESH, "with news that is not old: sooner still (s)");
	}

	printf("Word that he goes (sure()): the same quick step, told 0.3 s before he moves, and which way\n");
	{
		feed f = normal;
		f.word_t0 = 5.7;
		f.word_t1 = 6.7;
		f.word_p = 1.0f;
		f.word_dir = 1;
		const shot s = run(made_up({{6.0f, 6.7f, 0.10f}}, 22.0f), f);
		note(s);
		below(starts_after(s, 5.0, 9.0), L_START_TOLD,
		      "the picture starts almost with him (s after him, 1 % of the width)");
		below(top_push(s, 4.0, 20.0), L_STEP_PUSH, "... as softly (widths/s2)");
		below(out_and_back(s, 4.0, 20.0), 0.005, "... and does not go past him (widths)");
		// the same word, and he only leans: the word was wrong
		f.word_t1 = 6.5;
		const shot w = run(made_up({{6.0f, 6.5f, 0.05f}, {6.6f, 7.2f, -0.05f}}, 16.0f), f);
		note(w);
		below(out_and_back(w, 4.0, 14.0), 0.04,
		      "wrong word on a lean: the picture goes out and back only a little");
		below(top_push(w, 4.0, 14.0), L_STEP_PUSH, "... softly (widths/s2)");
	}

	printf("A lean: 5 %% of the width out in 0.5 s, back at once\n");
	{
		const shot s = run(made_up({{6.0f, 6.5f, 0.05f}, {6.6f, 7.2f, -0.05f}}, 16.0f), normal);
		note(s);
		below(out_and_back(s, 4.0, 14.0), L_LEAN_BACK,
		      "the picture goes with a lean only a little (out and back, widths)");
		below(top_push(s, 4.0, 14.0), L_LEAN_PUSH, "... and softly (hardest push, widths/s2)");
	}

	printf("A small step: 4 %% and he stays there\n");
	{
		const shot s = run(made_up({{6.0f, 6.6f, 0.04f}}, 26.0f), normal);
		note(s);
		below(top_push(s, 4.0, 26.0), 0.10, "no push to speak of for a small step (widths/s2)");
		below(mean_off(s, 20.0, 24.0), 0.02, "he is back near the middle 15 s later (off-centre)");
	}

	printf("A walk: 45 %% of the width in 4 s\n");
	{
		const shot s = run(made_up({{6.0f, 10.0f, 0.45f}}, 22.0f), normal);
		note(s);
		const float his_top = 0.45f * 1.5f / 4.0f;
		below(sets_off_after(s, 5.0, 12.5), L_LAG_WALK,
		      "the picture goes with him (s its speed comes after his)");
		below(worst_off(s, 4.0, 20.0), L_WALK_WORST,
		      "he stays in the middle part all the way (worst off-centre)");
		below(mean_off(s, 6.0, 10.0), L_WALK_MEAN, "... on average while he walks");
		below(travel(s, 11.5, 20.0, SEEN), 0.02,
		      "it stands 1.5 s after he does (travel seen from there, widths)");
		below(top_push(s, 4.0, 20.0), L_WALK_PUSH, "one soft motion (hardest push, widths/s2)");
		below(out_and_back(s, 4.0, 20.0), 0.005, "it does not go past him and come back (widths)");
		below(top_speed(s, 4.0, 20.0) / his_top, 1.25, "never much faster than he is (top speed against his)");
	}

	printf("Swaying: 2.5 %% either side, every 2.5 s, for 20 s\n");
	{
		const shot s = run(made_up({}, 26.0f, 0.025f, 0.4f), normal);
		note(s);
		below(top_speed(s, 4.0, 24.0), L_SWAY_SPEED,
		      "the picture drifts so slowly that nobody sees it (top speed, widths/s)");
		below(top_push(s, 4.0, 24.0), 0.06, "... with no push (widths/s2)");
	}

	printf("A stop in the middle of a walk: 20 %%, 1.2 s standing, 20 %% more\n");
	{
		const shot s = run(made_up({{6.0f, 8.0f, 0.20f}, {9.2f, 11.2f, 0.20f}}, 22.0f), normal);
		note(s);
		below(worst_off(s, 4.0, 20.0), L_STOP_WORST, "he stays in the middle part (worst off-centre)");
		below(out_and_back(s, 4.0, 20.0), 0.005, "the picture never turns back (widths)");
		below(top_push(s, 4.0, 20.0), L_STOP_PUSH, "no hard push (widths/s2)");
		below(travel(s, 12.7, 20.0, SEEN), 0.02,
		      "it stands 1.5 s after he does (travel seen from there, widths)");
	}

	printf("Not seen for 3 s (and told so), then seen again 6 %% further on\n");
	{
		feed f = normal;
		f.gap_t0 = 8.0;
		f.gap_len = 3.0;
		f.told = true;
		const shot s = run(made_up({{6.0f, 7.0f, 0.10f}, {9.0f, 10.0f, 0.06f}}, 24.0f), f);
		note(s);
		below(std::fabs(s.off[at_time(s, 10.9)]) / s.W, 0.06,
		      "while he is not seen the crop goes towards the middle of the camera's picture");
		below(top_push(s, 7.5, 16.0), L_FOUND_PUSH, "found again: eased in, no jump (hardest push, widths/s2)");
		below(jolt60(s, 7.5, 16.0), 1.5, "... nor a jolt between two frames (widths/s2)");
	}

	printf("No news of him for 0.6 s in the middle of a walk (not told)\n");
	{
		feed f = normal;
		f.gap_t0 = 7.6;
		f.gap_len = 0.6;
		const shot s = run(made_up({{6.0f, 10.0f, 0.45f}}, 22.0f), f);
		note(s);
		below(worst_off(s, 4.0, 20.0), L_GAP_WORST, "he stays in the picture (worst off-centre)");
		below(top_push(s, 4.0, 20.0), L_GAP_PUSH, "no hard push where the news comes back (widths/s2)");
		below(out_and_back(s, 4.0, 20.0), 0.005, "the picture never turns back (widths)");
	}

	printf("The head's reports lost for 1.5 s while he walks (Wi-Fi)\n");
	{
		feed f = normal;
		f.blind_t0 = 7.0;
		f.blind_len = 1.5;
		const shot s = run(made_up({{6.0f, 10.0f, 0.45f}}, 22.0f), f);
		note(s);
		below(jolt60(s, 4.0, 20.0), 1.5,
		      "no jump when they stop or come back (jolt between frames, widths/s2)");
		below(top_push(s, 4.0, 20.0), 0.42, "the push stays under the motor's own limit (widths/s2)");
		below(out_and_back(s, 4.0, 20.0), 0.01, "the picture never turns back (widths)");
	}

	printf("A cut to this camera while he stands 6 %% off the camera's middle\n");
	{
		feed f = normal;
		f.cut_at = 12.0;
		const shot s = run(made_up({{6.0f, 6.8f, 0.06f}}, 22.0f), f);
		note(s, false); // the picture may jump at the cut: nobody saw the frame before
		const size_t i = at_time(s, 12.0 + 0.02);
		below(std::fabs(s.him[i] - s.pic[i]) / s.W, 0.03,
		      "the first frame after the cut has him in the middle");
		below(travel(s, 12.1, 20.0, SEEN), 0.005,
		      "... and the picture stands from there (travel seen, widths)");
	}

	printf("The outgoing frames' clock 30 ms off, either way: a walk, then standing\n");
	for (int sign = -1; sign <= 1; sign += 2) {
		feed f = normal;
		f.clock = 0.03 * sign;
		const shot s = run(made_up({{6.0f, 10.0f, 0.45f}}, 24.0f), f);
		note(s);
		below(top_push(s, 4.0, 22.0), L_CLOCK_PUSH,
		      sign < 0 ? "-30 ms: no hard push (widths/s2)" : "+30 ms: no hard push (widths/s2)");
		below(travel(s, 12.0, 22.0, SEEN), 0.02,
		      "        the picture stands 2 s after he does (travel seen, widths)");
	}

	printf("The news now 0.05 s old, now 0.14 s (the fresher source stops for 2 s at a time): standing, a walk, standing\n");
	{
		feed f = normal;
		f.look = hold - 0.05;
		f.old_t0 = 3.0; // older from 3 to 5 (he stands), 7 to 9 (he walks), 11 to 13 (he stands again)
		f.old_len = 2.0;
		f.old_every = 4.0;
		f.old_extra = 0.09;
		const shot s = run(made_up({{6.0f, 10.0f, 0.45f}}, 18.0f), f);
		note(s);
		below(travel(s, 2.5, 5.5, SEEN), 0.005,
		      "no bump while he stands (travel seen from 2.5 to 5.5 s, widths)");
		below(top_push(s, 2.5, 5.5), 0.03, "... nor a push (widths/s2)");
		below(top_push(s, 6.0, 10.5), L_WALK_PUSH,
		      "the walk is as soft as with steady news (hardest push, widths/s2)");
		below(jolt60(s, 6.0, 10.5), 1.0, "... with no jolt between frames where the news changes (widths/s2)");
		below(out_and_back(s, 4.0, 16.0), 0.005, "the picture never turns back (widths)");
		below(top_push(s, 11.5, 14.5), 0.06, "no push where it changes after he has stopped (widths/s2)");
	}

	printf("Older and rougher news: 0.2 s old, 17 readings a second, twice the jitter; a walk, then standing\n");
	{
		feed f = normal;
		f.look = hold - 0.2;
		f.readings_per_second = 17;
		f.noise = 0.006f;
		const shot s = run(made_up({{6.0f, 10.0f, 0.45f}}, 30.0f), f);
		note(s);
		below(worst_off(s, 4.0, 28.0), L_OLD_WORST, "he stays in the picture (worst off-centre)");
		below(moves_while_he_stands(s, 12.0, 28.0), 0.3,
		      "the picture stands once he does (s moving afterwards)");
		below(top_push(s, 4.0, 28.0), L_OLD_PUSH, "no hard push (widths/s2)");
	}

	printf("A quick walk the motor cannot keep up with: 60 %% in 2.4 s\n");
	{
		const shot s = run(made_up({{6.0f, 8.4f, 0.60f}}, 20.0f), normal);
		note(s);
		below(worst_crop(s), MARGIN + 1e-4, "the crop never passes its margin (share of the width)");
		below(jolt60(s, 4.0, 18.0), 1.5, "no jolt between frames (widths/s2)");
		below(out_and_back(s, 4.0, 18.0), 0.01, "the picture does not swing back afterwards (widths)");
	}

	printf("The height of his head (shares of the picture's height)\n");
	{
		feed f = normal;
		f.tilt = true;
		const shot nod = run(made_up({}, 16.0f, 0, 0.4f, {{6.0f, 6.4f, -0.06f}, {6.5f, 6.9f, 0.06f}}), f);
		note(nod);
		below(travel(nod, 4.0, 14.0, SEEN), 0.005, "a nod moves nothing (travel seen)");
		const shot bow = run(made_up({}, 22.0f, 0, 0.4f, {{6.0f, 6.8f, -0.07f}, {10.8f, 11.6f, 0.07f}}), f);
		note(bow);
		below(out_and_back(bow, 4.0, 20.0), 0.01, "a bow over his notes for 4 s: no move down and another up");
		const shot sit = run(made_up({}, 30.0f, 0, 0.4f, {{6.0f, 7.5f, -0.16f}}), f);
		note(sit);
		below(worst_off(sit, 4.0, 28.0), 0.17, "he sits down (16 % lower): his head stays inside (worst off)");
		below(top_push(sit, 4.0, 28.0), L_TILT_PUSH, "... gently (hardest push, heights/s2)");
		below(out_and_back(sit, 4.0, 28.0), 0.005, "... in one motion (no turning back)");
	}

	printf("Everything above together\n");
	below(crop_worst, MARGIN + 1e-4, "the crop never passed its margin (share of the width)");
	below(jolt_worst, 1.5, "smooth at 60 frames a second (largest jolt between frames, widths/s2)");
	below((double)memory, 0.5, "the planner asks for no memory while it runs (requests in all its calls)");
	// one axis; pan and tilt together must stay under 1 % of a core at 60 frames a second: 83 microseconds each
	below(us / runs, 50.0, "cost for one axis, with the feeding (microseconds a frame)");

	printf(motor_alone ? "\n%d check(s) fail for the motor alone\n" : "\n%d check(s) failed\n", failures);
	return failures;
}

int main(int argc, char **argv)
{
	bool live = false;
	for (int a = 1; a < argc; a++) {
		motor_alone = motor_alone || !strcmp(argv[a], "motor");
		live = live || !strcmp(argv[a], "live");
	}
	if (live)
		return live_checks();
	printf(motor_alone ? "THE MOTOR ALONE (the crop left in the middle): these checks must not all pass\n"
			   : "The shot planner: every check must pass\n");
	const feed normal;
	float crop_worst = 0.0f, jolt_worst = 0.0f;
	double us = 0.0;
	int runs = 0;
	auto note = [&](const shot &s, bool jolts = true) {
		crop_worst = std::max(crop_worst, worst_crop(s));
		if (jolts)
			jolt_worst = std::max(jolt_worst, jolt60(s, 2.0, s.t.back()));
		us += s.us_per_frame;
		runs++;
	};

	printf("A lean: 7 %% of the width out in 0.6 s, back at once\n");
	{
		const shot s = run(made_up({{6.0f, 6.6f, 0.07f}, {6.7f, 7.4f, -0.07f}}, 16.0f), normal);
		note(s);
		check(travel(s, 4.0, 14.0, SEEN) < 0.005f, "the picture does not go after a lean (travel seen, widths)",
		      travel(s, 4.0, 14.0, SEEN), "< 0.005");
		check(top_speed(s, 4.0, 14.0) < 0.010f, "... nor is it seen to move (top speed, widths/s)",
		      top_speed(s, 4.0, 14.0), "< 0.010");
	}

	printf("A step out and back: 9 %% out, 1.5 s there, back\n");
	{
		const shot s = run(made_up({{6.0f, 6.8f, 0.09f}, {8.3f, 9.1f, -0.09f}}, 18.0f), normal);
		note(s);
		check(out_and_back(s, 4.0, 16.0) < 0.01f,
		      "no move out and another back (the smaller of the two, widths)", out_and_back(s, 4.0, 16.0),
		      "< 0.01");
		check(top_push(s, 4.0, 16.0) < 0.06f, "no push to speak of (widths/s2)", top_push(s, 4.0, 16.0),
		      "< 0.06");
		check(worst_off(s, 4.0, 16.0) < 0.085f, "he stays well inside the picture (worst off-centre)",
		      worst_off(s, 4.0, 16.0), "< 0.085");
	}

	printf("A small step: 6 %% and he stays there\n");
	{
		const shot s = run(made_up({{6.0f, 6.8f, 0.06f}}, 26.0f), normal);
		note(s);
		check(top_speed(s, 4.0, 26.0) < 0.010f, "no move that is seen for a small step (top speed, widths/s)",
		      top_speed(s, 4.0, 26.0), "< 0.010");
		check(top_push(s, 4.0, 26.0) < 0.03f, "... and no push (widths/s2)", top_push(s, 4.0, 26.0), "< 0.03");
		check(mean_off(s, 20.0, 24.0) < 0.02f, "he is back near the middle 15 s later (off-centre)",
		      mean_off(s, 20.0, 24.0), "< 0.02");
	}

	printf("A walk: 45 %% of the width in 4 s\n");
	{
		const shot s = run(made_up({{6.0f, 10.0f, 0.45f}}, 22.0f), normal);
		note(s);
		const float his_top = 0.45f * 1.5f / 4.0f;
		check(worst_off(s, 4.0, 20.0) < 0.115f, "he stays in the middle part all the way (worst off-centre)",
		      worst_off(s, 4.0, 20.0), "< 0.115");
		check(mean_off(s, 6.0, 10.0) < 0.07f, "... on average while he walks", mean_off(s, 6.0, 10.0),
		      "< 0.07");
		// the picture is under way when he is: its speed when he reaches half his top speed, as a share of his
		size_t i = at_time(s, 4.0);
		while (i + 1 < s.t.size() && his_speed(s, i) < 0.5f * his_top)
			i++;
		check(speed(s, i) > 0.2f * his_top, "the picture is under way when he is (its speed at his half speed)",
		      speed(s, i) / his_top, "> 0.2 of his top speed");
		check(travel(s, 11.5, 20.0, SEEN) < 0.01f,
		      "it stands 1.5 s after he does (travel seen from there, widths)", travel(s, 11.5, 20.0, SEEN),
		      "< 0.01");
		check(top_push(s, 4.0, 20.0) < 0.23f, "one eased motion (hardest push, widths/s2)",
		      top_push(s, 4.0, 20.0), "< 0.23");
		check(out_and_back(s, 4.0, 20.0) < 0.005f, "it does not go past him and come back (widths)",
		      out_and_back(s, 4.0, 20.0), "< 0.005");
		check(top_speed(s, 4.0, 20.0) < 1.25f * his_top, "never much faster than he is (top speed against his)",
		      top_speed(s, 4.0, 20.0) / his_top, "< 1.25 of his");
	}

	printf("Swaying: 2.5 %% either side, every 2.5 s, for 20 s\n");
	{
		const shot s = run(made_up({}, 26.0f, 0.025f, 0.4f), normal);
		note(s);
		check(travel(s, 4.0, 24.0, SEEN) < 0.005f,
		      "the picture stands through the sway (travel seen in 20 s, widths)", travel(s, 4.0, 24.0, SEEN),
		      "< 0.005");
		check(top_speed(s, 4.0, 24.0) < 0.008f, "... and is never seen to move (top speed, widths/s)",
		      top_speed(s, 4.0, 24.0), "< 0.008");
	}

	printf("A stop in the middle of a walk: 20 %%, 1.2 s standing, 20 %% more\n");
	{
		const shot s = run(made_up({{6.0f, 8.0f, 0.20f}, {9.2f, 11.2f, 0.20f}}, 22.0f), normal);
		note(s);
		check(worst_off(s, 4.0, 20.0) < 0.10f, "he stays in the middle part (worst off-centre)",
		      worst_off(s, 4.0, 20.0), "< 0.10");
		check(out_and_back(s, 4.0, 20.0) < 0.005f, "the picture never turns back (widths)",
		      out_and_back(s, 4.0, 20.0), "< 0.005");
		check(top_push(s, 4.0, 20.0) < 0.20f, "no hard push (widths/s2)", top_push(s, 4.0, 20.0), "< 0.20");
		check(travel(s, 12.7, 20.0, SEEN) < 0.01f,
		      "it stands 1.5 s after he does (travel seen from there, widths)", travel(s, 12.7, 20.0, SEEN),
		      "< 0.01");
	}

	printf("Not seen for 3 s (and told so), then seen again 6 %% further on\n");
	{
		feed f = normal;
		f.gap_t0 = 8.0;
		f.gap_len = 3.0;
		f.told = true;
		const shot s = run(made_up({{6.0f, 7.0f, 0.10f}, {9.0f, 10.0f, 0.06f}}, 24.0f), f);
		note(s);
		const float off_then = std::fabs(s.off[at_time(s, 10.9)]) / s.W;
		check(off_then < 0.02f, "while he is not seen the crop goes to the middle of the camera's picture",
		      off_then, "< 0.02 at the end");
		check(top_push(s, 7.5, 16.0) < 0.20f, "found again: eased in, no jump (hardest push, widths/s2)",
		      top_push(s, 7.5, 16.0), "< 0.20");
		check(jolt60(s, 7.5, 16.0) < 1.5f, "... nor a jolt between two frames (widths/s2)",
		      jolt60(s, 7.5, 16.0), "< 1.5");
		check(mean_off(s, 14.0, 20.0) < 0.06f, "he is in the picture's middle part again (off-centre)",
		      mean_off(s, 14.0, 20.0), "< 0.06");
	}

	printf("Readings missing for 0.6 s in the middle of a walk (not told)\n");
	{
		feed f = normal;
		f.gap_t0 = 7.6;
		f.gap_len = 0.6;
		const shot s = run(made_up({{6.0f, 10.0f, 0.45f}}, 22.0f), f);
		note(s);
		check(worst_off(s, 4.0, 20.0) < 0.115f, "he stays in the middle part (worst off-centre)",
		      worst_off(s, 4.0, 20.0), "< 0.115");
		check(top_push(s, 4.0, 20.0) < 0.23f, "no hard push where the readings come back (widths/s2)",
		      top_push(s, 4.0, 20.0), "< 0.23");
		check(out_and_back(s, 4.0, 20.0) < 0.005f, "the picture never turns back (widths)",
		      out_and_back(s, 4.0, 20.0), "< 0.005");
	}

	printf("The head's reports lost for 1.5 s while he walks (Wi-Fi)\n");
	{
		feed f = normal;
		f.blind_t0 = 7.0;
		f.blind_len = 1.5;
		const shot s = run(made_up({{6.0f, 10.0f, 0.45f}}, 22.0f), f);
		note(s);
		check(jolt60(s, 4.0, 20.0) < 1.5f,
		      "no jump when they stop or come back (jolt between frames, widths/s2)", jolt60(s, 4.0, 20.0),
		      "< 1.5");
		// (while they are lost the picture goes with the motor, which is catching up with him: its push, not ours)
		check(top_push(s, 4.0, 20.0) < 0.42f, "the push stays under the motor's own limit (widths/s2)",
		      top_push(s, 4.0, 20.0), "< 0.42");
		check(worst_off(s, 4.0, 20.0) < 0.15f, "he stays in the picture's middle part (worst off-centre)",
		      worst_off(s, 4.0, 20.0), "< 0.15");
		check(out_and_back(s, 4.0, 20.0) < 0.01f, "the picture never turns back (widths)",
		      out_and_back(s, 4.0, 20.0), "< 0.01");
	}

	printf("A cut to this camera while he stands 6 %% off the camera's middle\n");
	{
		feed f = normal;
		f.cut_at = 12.0;
		const shot s = run(made_up({{6.0f, 6.8f, 0.06f}}, 22.0f), f);
		note(s, false); // the picture may jump at the cut: nobody saw the frame before
		const size_t i = at_time(s, 12.0 + 0.02);
		check(std::fabs(s.him[i] - s.pic[i]) / s.W < 0.02f,
		      "the first frame after the cut has him in the middle", std::fabs(s.him[i] - s.pic[i]) / s.W,
		      "< 0.02");
		check(travel(s, 12.1, 20.0, SEEN) < 0.005f,
		      "... and the picture stands from there (travel seen, widths)", travel(s, 12.1, 20.0, SEEN),
		      "< 0.005");
		check(jolt60(s, 12.1, 20.0) < 1.5f, "... smoothly (largest jolt between frames, widths/s2)",
		      jolt60(s, 12.1, 20.0), "< 1.5");
	}

	printf("The outgoing frames' clock 50 ms off, either way: a walk, then standing\n");
	for (int sign = -1; sign <= 1; sign += 2) {
		feed f = normal;
		f.clock = 0.05 * sign;
		const shot s = run(made_up({{6.0f, 10.0f, 0.45f}}, 24.0f), f);
		note(s);
		check(worst_off(s, 4.0, 22.0) < 0.125f,
		      sign < 0 ? "-50 ms: he stays in the middle part (worst off-centre)"
			       : "+50 ms: he stays in the middle part (worst off-centre)",
		      worst_off(s, 4.0, 22.0), "< 0.125");
		check(top_push(s, 4.0, 22.0) < 0.26f, "        no hard push (widths/s2)", top_push(s, 4.0, 22.0),
		      "< 0.26");
		check(travel(s, 12.0, 22.0, SEEN) < 0.01f,
		      "        the picture stands 2 s after he does (travel seen, widths)", travel(s, 12.0, 22.0, SEEN),
		      "< 0.01");
	}

	printf("Fewer and rougher readings: 9 a second, twice the jitter; a walk and a sway\n");
	{
		feed f = normal;
		f.readings_per_second = 9;
		f.noise = 0.006f;
		const shot s = run(made_up({{6.0f, 10.0f, 0.45f}}, 30.0f, 0.02f, 0.4f), f);
		note(s);
		check(worst_off(s, 4.0, 28.0) < 0.135f, "he stays in the middle part (worst off-centre)",
		      worst_off(s, 4.0, 28.0), "< 0.135");
		check(moves_while_he_stands(s, 12.0, 28.0) < 0.2f,
		      "the picture stands through the sway afterwards (s moving)", moves_while_he_stands(s, 12.0, 28.0),
		      "< 0.2");
		check(top_push(s, 4.0, 28.0) < 0.23f, "no hard push (widths/s2)", top_push(s, 4.0, 28.0), "< 0.23");
	}

	printf("A quick walk the motor cannot keep up with: 60 %% in 2.4 s (the crop reaches its margin)\n");
	{
		const shot s = run(made_up({{6.0f, 8.4f, 0.60f}}, 20.0f), normal);
		note(s);
		check(worst_crop(s) <= MARGIN + 1e-4f, "the crop never passes its margin (share of the width)",
		      worst_crop(s), "<= 0.08");
		check(worst_crop(s) > 0.8f * MARGIN || motor_alone, "... and uses it (share of the width)",
		      worst_crop(s), "> 0.064");
		check(jolt60(s, 4.0, 18.0) < 1.5f, "it comes to the margin softly (jolt between frames, widths/s2)",
		      jolt60(s, 4.0, 18.0), "< 1.5");
		check(out_and_back(s, 4.0, 18.0) < 0.01f, "the picture does not swing back afterwards (widths)",
		      out_and_back(s, 4.0, 18.0), "< 0.01");
	}

	printf("The height of his head (the tilt settings; shares of the picture's height)\n");
	{
		feed f = normal;
		f.tilt = true;
		// a nod: 6 %% of the height down and up again within a second
		const shot nod = run(made_up({}, 16.0f, 0, 0.4f, {{6.0f, 6.4f, -0.06f}, {6.5f, 6.9f, 0.06f}}), f);
		note(nod);
		check(travel(nod, 4.0, 14.0, SEEN) < 0.005f, "a nod moves nothing (travel seen)",
		      travel(nod, 4.0, 14.0, SEEN), "< 0.005");
		// he bows over his notes: 7 %% lower for 4 s
		const shot bow = run(made_up({}, 22.0f, 0, 0.4f, {{6.0f, 6.8f, -0.07f}, {10.8f, 11.6f, 0.07f}}), f);
		note(bow);
		check(out_and_back(bow, 4.0, 20.0) < 0.01f, "a bow over his notes for 4 s: no move down and another up",
		      out_and_back(bow, 4.0, 20.0), "< 0.01");
		// he sits down: 16 %% lower, and stays
		const shot sit = run(made_up({}, 30.0f, 0, 0.4f, {{6.0f, 7.5f, -0.16f}}), f);
		note(sit);
		check(worst_off(sit, 4.0, 28.0) < 0.12f, "he sits down (16 % lower): his head stays inside (worst off)",
		      worst_off(sit, 4.0, 28.0), "< 0.12");
		check(mean_off(sit, 20.0, 28.0) < 0.075f, "... and ends inside the still zone (off its place)",
		      mean_off(sit, 20.0, 28.0), "< 0.075");
		// (the crop reaches its margin and then goes with the motor's own tilt: no harder than that)
		check(top_push(sit, 4.0, 28.0) < 0.15f, "... gently (hardest push, heights/s2)",
		      top_push(sit, 4.0, 28.0), "< 0.15");
		check(out_and_back(sit, 4.0, 28.0) < 0.005f, "... in one motion (no turning back)",
		      out_and_back(sit, 4.0, 28.0), "< 0.005");
	}

	printf("Everything above together\n");
	check(crop_worst <= MARGIN + 1e-4f, "the crop never passed its margin (share of the width)", crop_worst,
	      "<= 0.08");
	check(jolt_worst < 1.5f, "smooth at 60 frames a second (largest jolt between frames, widths/s2)", jolt_worst,
	      "< 1.5");
	// one axis; pan and tilt together must stay under 1 %% of a core at 60 frames a second: 83 microseconds each
	check(us / runs < 40.0, "cost for one axis, with the feeding (microseconds a frame)", us / runs, "< 40");

	printf(motor_alone ? "\n%d check(s) fail for the motor alone\n" : "\n%d check(s) failed\n", failures);
	return failures;
}
