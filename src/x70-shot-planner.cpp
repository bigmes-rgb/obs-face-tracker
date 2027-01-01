#include "x70-shot-planner.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace x70 {

shot_settings shot_settings::live()
{
	shot_settings s;
	s.step_ms = 25;
	s.slack = 0.040f;
	s.centre = 0.63f;
	s.still_price = 0.54f;
	s.ride_price = 0.036f;
	s.stand = 0.068f;
	s.ride = 1.3f;
	s.creep = 0.0037f;
	s.push = 0.019f;
	s.push_l1 = 0.0108f;
	s.hard_price = 0.305f;
	s.jerk = 0.0001f;
	s.jerk_l1 = 0.0005f;
	s.smooth = 0.064f;
	s.speed_span = 0.06f;
	s.span = 2.26f;
	s.tail_fade = 1.81f;
	s.tail_weight = 1.78f;
	s.with_him = 3.33f;
	s.with_share = 0.69f;
	s.guess_dead = 0.036f;
	s.speed_noise = 0.042f;
	s.lost_pull = 0.5f; // (moving costs more here than with the stream held back: the pull back has to be firmer)
	s.cam_guess = 0.5f;
	// From the loop with the real law and a simulated head (tests/test-x70-v2.cpp, "smooth-shot"), where the settings
	// up to here left him further off in a long walk than the camera alone did: in a walk the picture is not slower
	// than the motor, it closes what it is behind, goes on to him when he stops, and is never behind the camera.
	// (margin_plan: at 0.93 the crop ran to the end of its room and then had to copy the motor's hard start: 16 hard
	// pushes in 75 s of the recording of 31 December, 10 with this, and he is as well centred.)
	s.margin_plan = 0.78f;
	s.hard_price = 0.5f;
	s.cam_follows = 1.0f;
	s.walk = 1.0f;
	s.walk_after = 0.15f;
	s.close_s = 2.0f;
	s.land_s = 0.5f;
	s.land_fade = 0.45f;
	s.not_behind = 25.0f;
	s.go_speed = 0.09f;
	return s;
}

// The motor following the picture: the plan stays as it is for a motor that does its own thing. Tried and worse: the
// plan freed from the camera ('led' 1: the head taken to go where the plan went, his whole speed in a walk whatever
// the motor does). The picture was rougher (rms push 14 to 17 against 10.6) and no nearer: it is the plan's own
// wariness of the camera that keeps the two together and the loop soft. See docs/SHOT-PLANNER.md.
// Searched in the plugin's loop (the real law and core, a simulated head) on 40 made-up movements drawn at random
// (tools/shot-lab/looprand.cpp, seeds 1 to 40), the tuning recordings and a piece of the late part of 31 December,
// with "softness, calm, out-and-back moves and the start of a move no worse than with live()" as conditions; judged
// on 30 other movements (seeds 101 to 130) and on recordings it has not seen (docs/SHOT-PLANNER.md). What it found:
// with the motor coming along, the picture can close what it is behind while it moves, fast (over 0.6 s, up to three
// quarters of its speed again), where live() must go easy on its room; it starts on less of a move, with less of
// his speed.
shot_settings shot_settings::live_led()
{
	shot_settings s = live();
	s.stand = 0.0465f;
	s.with_share = 0.47f;
	s.push = 0.035f;
	s.hard_price = 0.30f;
	s.close_s = 0.63f;
	s.close_share = 0.76f;
	s.land_fade = 0.47f;
	s.walk_after = 0.22f;
	s.margin_plan = 0.95f;
	s.cam_guess = 0.87f;
	s.not_behind = 5.5f;
	// A walk that begins as a slow drift is not taken for swaying until he is far off: off the middle and still
	// going away, the picture goes with him (on the 30 held-back movements the worst moment of a walk 9.8 % off
	// instead of 12.7). And after a spell without the head's reports the plan takes the picture up where it is.
	s.away = 0.71f;
	s.away_from = 0.049f;
	s.away_over = 0.035f;
	s.resume = 1.0f;
	return s;
}

// Not held back: the live settings. Held back 2 s: the released ones. (In between, the live ones under 0.65 s; short
// holds are no longer measured or checked.)
shot_settings shot_settings::for_hold(float seconds)
{
	return seconds < 0.65f ? live() : pan();
}

shot_settings shot_settings::tilt_for_hold(float seconds)
{
	return seconds < 0.65f ? live_tilt() : tilt();
}

// The height of his face with the stream not held back: the tilt settings, planned in the shorter steps.
shot_settings shot_settings::live_tilt()
{
	shot_settings s = tilt();
	s.step_ms = 25;
	s.span = 1.6f;
	s.tail_fade = 0.26f;
	s.push = 0.2f; // softer still: sitting down is followed late anyway, and a late quick tilt is what shows
	s.lost_pull = 0.5f;
	s.cam_guess = 0.5f;
	s.margin_plan = 0.70f;
	s.guess_dead = 0.02f;
	return s;
}

// Not searched on recordings (there are none of the height of his face): what stood most in the search for pan, with a
// wider still zone, nothing freed by a quick movement of the head, a slower drift and gentler pushes (a tilt is seen
// more readily than a pan). Checked on made-up nods, bows and sitting down (tests/test-x70-shot.cpp).
shot_settings shot_settings::tilt()
{
	shot_settings s;
	s.slack = 0.07f;
	s.centre = 0.43f;
	s.still_price = 0.28f;
	s.ride_price = 0.013f;
	s.stand = 0.10f;
	s.ride = 0.59f;
	s.creep = 0.003f;
	s.push = 0.06f;
	s.push_l1 = 0.0029f;
	s.hard_price = 0.25f;
	s.jerk = 0.0008f;
	s.jerk_l1 = 0.0003f;
	s.smooth = 0.20f;
	s.speed_span = 0.285f;
	s.tail_fade = 0.02f;
	s.tail_weight = 1.87f;
	return s;
}

shot_planner::shot_planner(const shot_settings &s) : set(s) {}

void shot_planner::reset(double t)
{
	cut = true;
	cut_t = t;
}

void shot_planner::him(double t, float deg, float conf)
{
	if (!(conf > 0.0f) || !std::isfinite(deg))
		return;
	add_reading({t, (double)deg, std::min(conf, 1.0f), false});
}

void shot_planner::sure(double t, float p, int dir)
{
	if (!std::isfinite(p))
		return;
	p = std::max(0.0f, std::min(1.0f, p));
	dir = dir > 0 ? 1 : dir < 0 ? -1 : 0;
	const bool goes = p > 0.5f && dir != 0;
	if (goes && !(sure_p > 0.5f && sure_dir == dir && t - sure_t < 0.4))
		sure_since = t;
	sure_t = t;
	sure_p = p;
	sure_dir = dir;
}

void shot_planner::lost(double t)
{
	add_reading({t, 0.0, 0.0f, true});
}

void shot_planner::add_reading(const reading &r)
{
	if (hn == NH) { // full: the oldest quarter goes
		const int drop = NH / 4;
		std::memmove(hb, hb + drop, sizeof(reading) * (size_t)(NH - drop));
		hn -= drop;
	}
	int i = hn;
	while (i > 0 && hb[i - 1].t > r.t) { // rarely: one that comes out of order
		hb[i] = hb[i - 1];
		i--;
	}
	if (i == hn && i >= 2 && !r.lost && !hb[i - 1].lost && !hb[i - 2].lost) {
		// how far this reading lies off the line through the two before it (as if the three were evenly spaced):
		// their jitter, and only a little of his own moves. A running mean that single large ones do not carry off.
		const double d1 = r.t - hb[i - 1].t, d0 = hb[i - 1].t - hb[i - 2].t;
		if (d1 > 0.01 && d0 > 0.01 && d1 < 0.3 && d0 < 0.3) {
			const double rho = d1 / d0;
			const double d = std::fabs(r.v - hb[i - 1].v - (hb[i - 1].v - hb[i - 2].v) * rho) *
					 std::sqrt(6.0 / (1.0 + (1.0 + rho) * (1.0 + rho) + rho * rho));
			if (jit_n < 20)
				jit_deg += (d - jit_deg) / ++jit_n;
			else
				jit_deg +=
					0.02 * (std::min(d, 4.0 * jit_deg + 0.005) - jit_deg); // (never stuck at none)
		}
	}
	hb[i] = r;
	hn++;
}

void shot_planner::camera(double t, float deg)
{
	if (!std::isfinite(deg))
		return;
	if (cn == NC) {
		const int drop = NC / 4;
		std::memmove(cb, cb + drop, sizeof(report) * (size_t)(NC - drop));
		cn -= drop;
	}
	int i = cn;
	while (i > 0 && cb[i - 1].t > t) { // rarely: reports held up on the way that come after newer ones
		cb[i] = cb[i - 1];
		i--;
	}
	if (i > 0 && cb[i - 1].t == t) { // the same moment twice: the later word counts
		cb[i - 1].v = deg;
		std::memmove(cb + i, cb + i + 1, sizeof(report) * (size_t)(cn - i));
		return;
	}
	cb[i] = {t, (double)deg};
	cn++;
}

// Where the motor pointed at time t: between two reports on a straight line; up to a quarter second past the newest
// one at its last speed. False when it is not known: no report yet, or t lies in a hole in the reports (they were
// lost on the way): a straight line across a hole says nothing about a head that was turning.
bool shot_planner::camera_at(double t, double &deg, double *speed) const
{
	if (speed)
		*speed = 0.0;
	if (cn == 0)
		return false;
	if (t >= cb[cn - 1].t) {
		const double past = t - cb[cn - 1].t;
		if (past > 0.25)
			return false;
		double v = 0.0;
		if (cn >= 2 && cb[cn - 1].t - cb[cn - 2].t < 0.2)
			v = (cb[cn - 1].v - cb[cn - 2].v) / (cb[cn - 1].t - cb[cn - 2].t);
		deg = cb[cn - 1].v + v * past;
		if (speed)
			*speed = v;
		return true;
	}
	if (t <= cb[0].t) {
		deg = cb[0].v;
		return cb[0].t - t < 0.25;
	}
	int a = 0, b = cn - 1; // cb[a].t < t <= cb[b].t
	while (b - a > 1) {
		const int m = (a + b) / 2;
		if (cb[m].t < t)
			a = m;
		else
			b = m;
	}
	if (cb[b].t - cb[a].t > HOLE_S)
		return false;
	const double u = (t - cb[a].t) / (cb[b].t - cb[a].t);
	deg = cb[a].v + (cb[b].v - cb[a].v) * u;
	if (speed)
		*speed = (cb[b].v - cb[a].v) / (cb[b].t - cb[a].t);
	return true;
}

// His place at time t, from the readings within 'smooth' s either side (a straight line fitted to them, the nearer
// ones counting more: no lag, and the jitter of single readings averaged out). A gap in the readings is bridged with a
// straight line. lo: where to start looking (kept between calls with rising t). 1: his place; 0: not seen then;
// -1: nothing known about that time.
int shot_planner::his_place(double t, int &lo, double &deg) const
{
	if (hn == 0)
		return -1;
	const double r = std::max(std::max(0.03, (double)set.smooth), reach_s);
	lo = std::max(0, std::min(lo, hn - 1));
	while (lo < hn && hb[lo].t < t - r)
		lo++;
	while (lo > 0 && hb[lo - 1].t >= t - r)
		lo--;
	double s0 = 0, s1 = 0, s2 = 0, y0 = 0, y1 = 0, gone = 0, ref = 0;
	int n = 0;
	for (int i = lo; i < hn && hb[i].t <= t + r; i++) {
		const double d = hb[i].t - t;
		const double k = 1.0 - std::fabs(d) / r;
		if (hb[i].lost) {
			gone += k;
			continue;
		}
		if (n == 0)
			ref = hb[i].v;
		const double w = k * hb[i].conf, y = hb[i].v - ref;
		s0 += w;
		s1 += w * d;
		s2 += w * d * d;
		y0 += w * y;
		y1 += w * d * y;
		n++;
	}
	if (gone > s0)
		return 0;
	if (n >= 2 && s0 > 1e-4) {
		const double s2r = s2 + 0.02 * r * r * s0; // keeps a line through two close readings from swinging
		deg = ref + (s2r * y0 - s1 * y1) / (s0 * s2r - s1 * s1);
		return 1;
	}
	// too few around: the readings before and after
	int b = lo;
	while (b < hn && hb[b].t <= t)
		b++;
	const int a = b - 1;
	if (a < 0)
		return -1;
	if (hb[a].lost)
		return 0;
	if (b >= hn) {
		deg = hb[a].v;
		return t - hb[a].t <= step_s() ? 1 : -1;
	}
	if (hb[b].lost)
		return t - hb[a].t <= step_s() ? (deg = hb[a].v, 1) : 0;
	if (hb[b].t - hb[a].t > set.gap_bridge)
		return 0;
	deg = hb[a].v + (hb[b].v - hb[a].v) * (t - hb[a].t) / (hb[b].t - hb[a].t);
	return 1;
}

namespace {

// The plan's equations: a symmetric band matrix (three either side of the diagonal) and its right-hand side.
struct band
{
	int n = 0;
	double a[SHOT_PLAN_MAX][4]; // a[i][m] = A(i, i - m)
	double b[SHOT_PLAN_MAX];
	void clear(int n_)
	{
		n = n_;
		for (int i = 0; i < n; i++) {
			a[i][0] = a[i][1] = a[i][2] = a[i][3] = 0.0;
			b[i] = 0.0;
		}
	}
	// adds w * (sum_i co[i] * c[k - i] - target)^2; places before the plan (k - i < 0) are fixed: past[-(k - i) - 1]
	void add(int k, int nco, const double *co, double target, double w, const double *past)
	{
		double fixed = 0.0;
		for (int i = 0; i < nco; i++)
			if (k - i < 0)
				fixed += co[i] * past[i - k - 1];
		const double tg = target - fixed;
		for (int i = 0; i < nco && k - i >= 0; i++) {
			b[k - i] += w * co[i] * tg;
			for (int j = i; j < nco && k - j >= 0; j++)
				a[k - i][j - i] += w * co[i] * co[j];
		}
	}
	// adds lin * (sum_i co[i] * c[k - i]) (a slope)
	void slope(int k, int nco, const double *co, double lin)
	{
		for (int i = 0; i < nco && k - i >= 0; i++)
			b[k - i] -= 0.5 * lin * co[i];
	}
	// solves in place (LDL'); the answer is left in b
	void solve()
	{
		for (int i = 0; i < n; i++) {
			const int j0 = std::max(0, i - 3);
			for (int j = j0; j < i; j++) {
				double s = a[i][i - j];
				for (int p = std::max(j0, j - 3); p < j; p++)
					s -= a[i][i - p] * a[p][0] * a[j][j - p];
				a[i][i - j] = s / a[j][0];
			}
			double d = a[i][0];
			for (int p = j0; p < i; p++)
				d -= a[i][i - p] * a[i][i - p] * a[p][0];
			a[i][0] = d > 1e-12 ? d : 1e-12;
		}
		for (int i = 0; i < n; i++)
			for (int p = std::max(0, i - 3); p < i; p++)
				b[i] -= a[i][i - p] * b[p];
		for (int i = 0; i < n; i++)
			b[i] /= a[i][0];
		for (int i = n - 1; i >= 0; i--)
			for (int q = i + 1; q <= std::min(n - 1, i + 3); q++)
				b[i] -= a[q][q - i] * b[q];
	}
};

} // namespace

// One plan: the path from step 'first' on that costs least, given the three steps before it ('past', newest first;
// free: there are none, the path may start anywhere). Leaves the path in plan[] (degrees).
void shot_planner::solve(int64_t first, const double *past_deg, bool free, double w)
{
	const double h = step_s();
	const double t_h = hn ? hb[hn - 1].t : -1e18; // his newest reading
	const double t_c = cn ? cb[cn - 1].t : -1e18; // the camera's newest report
	const double t0 = (double)first * h;
	// (jitter of his place of s, two readings T apart: a speed off by 1.41 s / T; the mean distance above is 1.95 s)
	reach_s = set.speed_noise > 0.0f && jit_n >= 5 ? std::min(0.4, 1.41 * jit_deg / 1.95 / w / set.speed_noise)
						       : 0.0;
	// Steps with his place known (the count is limited before it becomes an int). Live, with no delay, his newest
	// reading is older than the plan's first step: the count is then below zero, down to the readings kept behind
	// the plan, and the whole plan is made on a guess of where he goes from there.
	const int kend =
		std::min((int)std::max((double)-NBACK, std::min((double)NMAX, std::floor((t_h - t0) / h + 1e-9) + 1.0)),
			 std::min(NMAX - 8, (int)std::lround(set.horizon / h)));
	const int known = std::max(0, kend);
	// the plan is the same length whatever is known ahead, so that it weighs staying against going the same way
	const int n = std::max(
		8, std::min(NMAX, std::max(known + (int)std::lround(set.tail / h), (int)std::lround(set.span / h))));
	const double org = free ? (cn ? cb[cn - 1].v : (hn ? hb[hn - 1].v : 0.0)) : past_deg[0];

	// his place at the steps: NBACK before the plan (for his speed) and the known ones
	double x[NBACK + NMAX];
	signed char st[NBACK + NMAX]; // 1 seen, 0 not seen, -1 not known
	int lo = 0;
	for (int k = -NBACK; k < kend; k++) {
		double d = 0.0;
		st[k + NBACK] = (signed char)his_place(t0 + k * h, lo, d);
		x[k + NBACK] = (d - org) / w;
	}
	// beyond what is known: he slows down and stands
	int last = kend - 1; // the last step with his place
	while (last >= -NBACK && st[last + NBACK] != 1)
		last--;
	const bool end_seen = last >= -NBACK && last == kend - 1;
	double v_end = 0.0, v_raw = 0.0; // his speed at the end of what is known: as the guess uses it, and as it is
	// Word on whether he is setting off, while it is fresh: -1 a lean for sure .. 0 no idea .. 1 he goes for sure
	const bool told = set.with_him > 0.0f && kend <= 0 && t_h - sure_t < 0.4 && sure_t - t_h < 0.4;
	const double lean_go = told ? 2.0 * sure_p - 1.0 : 0.0;
	double kept = 0.0, going = 0.0; // 0 .. 1: he has kept going one way, it is a walk; and 'walk' of that
	if (end_seen) {
		const int span = std::max(1, (int)std::lround(std::max((double)set.speed_span, reach_s) / h));
		int a = last;
		while (a > -NBACK && last - a < span && st[a - 1 + NBACK] == 1)
			a--;
		if (a < last)
			v_end = (x[last + NBACK] - x[a + NBACK]) / ((last - a) * h);
		v_end = std::max(-0.6, std::min(0.6, v_end));
		v_raw = v_end;
	}
	// How long and how far he has kept going one way (one plan is made for every step, so a plan is a step of time).
	// A stop of under a third of a second does not end it.
	bool real_walk = false;
	if (free) { // a new start: nothing is carried over
		walk_dir = 0;
		walk_time = walk_dist = still_time = land_allow = 0.0;
	}
	if (set.walk > 0.0f || set.cam_follows > 0.0f || set.land_s > 0.0f) {
		const int dir = end_seen && std::fabs(v_raw) > 0.03 ? (v_raw > 0 ? 1 : -1) : 0;
		const double here = end_seen ? x[last + NBACK] * w + org : walk_here;
		if (dir != 0 && dir == walk_dir) {
			walk_time += h + still_time;
			walk_dist += std::fabs(here - walk_here) / w;
			still_time = 0.0;
		} else if (dir != 0) {
			walk_dir = dir;
			walk_time = walk_dist = still_time = 0.0;
		} else if (walk_dir != 0) {
			still_time += h;
			if (still_time > 0.3) {
				walk_dir = 0;
				walk_time = walk_dist = still_time = 0.0;
			}
		}
		walk_here = here;
		if (dir != 0) {
			kept = std::max(0.0,
					std::min(1.0, (walk_time - set.walk_from) / std::max(0.05f, set.walk_over)));
			going = walk_dist >= set.walk_after ? set.walk * kept : 0.0;
			real_walk = kept >= 1.0 && walk_dist >= set.land_after;
		}
	}
	if (end_seen) {
		// (a speed this small at the end of what is known is the jitter of his readings as likely as a move: it
		// is not carried on into the guess)
		if (set.guess_dead > 0.0f) {
			// (told that he goes: less of it, the start of the move is believed sooner)
			const double dead = set.guess_dead * (lean_go > 0.0 ? 1.0 - set.told_dead * lean_go : 1.0);
			v_end -= std::max(-dead, std::min(dead, v_end));
		}
	}
	// Word on whether he is setting off, while it is fresh: his speed is then expected to last longer (he goes) or
	// to end sooner (a lean) than by the speed alone.
	const double fade_told = told ? set.tail_fade * (1.0 + 0.6 * lean_go) : set.tail_fade;
	// (word that he goes, and which way, before his place shows it: he is taken to be setting off, slowly at first)
	const bool go_told = told && lean_go > 0.0 && sure_dir != 0 && end_seen && sure_dir * v_end > -0.02;
	double vg[NBACK + NMAX];                        // (then) his speed at the guessed steps
	const bool silent = t_c - t_h > set.lost_after; // his readings have stopped while the camera's go on
	for (int k = kend; k < n; k++) {
		const double dt = (k - last) * h;
		if (end_seen && !(silent && t0 + k * h - t_h > set.lost_after)) {
			const double f = fade_told > 1e-3 ? fade_told : 1e-3;
			x[k + NBACK] = x[last + NBACK] + v_end * f * (1.0 - std::exp(-dt / f));
			st[k + NBACK] = 2; // guessed
			if (go_told) {
				const double since = std::max(0.0, t0 + k * h - sure_since);
				const double go =
					lean_go * set.go_speed * (1.0 - std::exp(-since / 0.4)) * std::exp(-dt / f);
				double v = v_end * std::exp(-dt / f);
				if (go > sure_dir * v)
					v = sure_dir * go;
				vg[k + NBACK] = v;
				x[k + NBACK] = x[k - 1 + NBACK] + v * h;
			}
		} else {
			x[k + NBACK] = 0.0;
			st[k + NBACK] = 0;
		}
	}
	// his speed, the camera, and how far the picture may be from it
	double vs[NMAX], q[NMAX];
	double vw[NMAX]; // his whole speed at the guessed steps (nothing taken off), for a walk
	bool qk[NMAX];
	const int span = std::max(1, (int)std::lround(std::max((double)set.speed_span, reach_s) / h));
	double q_last = 0.0;
	bool q_any = false;
	for (int k = 0; k < n; k++) {
		vs[k] = 0.0;
		vw[k] = 0.0;
		if (st[k + NBACK] == 1) {
			int a = k, b = k;
			while (a > -NBACK && k - a < span && st[a - 1 + NBACK] == 1)
				a--;
			while (b < kend - 1 && b - k < span && st[b + 1 + NBACK] == 1)
				b++;
			if (b > a)
				vs[k] = (x[b + NBACK] - x[a + NBACK]) / ((b - a) * h);
		} else if (st[k + NBACK] == 2) {
			const double f = fade_told > 1e-3 ? fade_told : 1e-3;
			vs[k] = go_told ? vg[k + NBACK] : v_end * std::exp(-(k - last) * h / f);
			vw[k] = v_raw * std::exp(-(k - last) * h / f);
		}
		double d = 0.0;
		qk[k] = t0 + k * h <= t_c + 1e-9 && camera_at(t0 + k * h, d);
		if (qk[k]) {
			q[k] = (d - org) / w;
			q_last = q[k];
			q_any = true;
		} else {
			q[k] = q_last;
		}
	}
	if (!q_any && cn) {
		q_last = (cb[cn - 1].v - org) / w;
		for (int k = 0; k < n; k++)
			q[k] = q_last;
		q_any = true;
	}
	// With little or no hold the head's reports end a tenth of a second ahead, and the plan would run into a
	// margin it cannot see. For cam_guess s beyond the newest report the head is taken to go on as it went, more
	// and more slowly: the margin is then in the plan (as a softer wall), and the picture comes to it eased.
	bool qg[NMAX];
	for (int k = 0; k < n; k++)
		qg[k] = false;
	if (set.cam_guess > 0.0f && cn >= 2) {
		double at_end = 0.0, v_c = 0.0;
		if (camera_at(t_c, at_end, &v_c)) {
			// (in a walk the motor does not stop: it keeps following him, so its speed goes towards his own; from
			// standing it takes the motor the better part of a second, and the plan must not count on it sooner)
			const double follows = set.cam_follows * kept;
			const double tau = 0.3 + 0.5 * follows;
			const double vh0 = follows * v_raw;
			double walked = 0.0, dt_before = 0.0;
			int led_from = -1; // the first step beyond the head's reports
			for (int k = 0; k < n; k++) {
				const double dt = t0 + k * h - t_c;
				if (qk[k] || dt <= 0.0 || dt > set.cam_guess)
					continue;
				if (follows > 0.0) {
					walked += follows * vw[k] * (dt - dt_before);
					dt_before = dt;
				}
				q[k] = (at_end + (v_c - vh0 * w) * tau * (1.0 - std::exp(-dt / tau)) - org) / w +
				       walked;
				qg[k] = true;
				// (the motor follows the picture: it goes where the plan before this one went from here)
				if (set.led > 0.0f && !free && first == plan_first + 1 && k + 1 < plan_n) {
					if (led_from < 0)
						led_from = k;
					q[k] = (at_end - org + plan[k + 1] - plan[led_from + 1]) / w;
				}
			}
		}
	}

	// where to start the search: the last plan moved on one step, or (free) on him
	double c[NMAX];
	const double mp = set.margin * set.margin_plan;
	for (int k = 0; k < n; k++) {
		if (!free && k + 1 < plan_n && first == plan_first + 1)
			c[k] = (plan[k + 1] - org) / w;
		else if (!free && k > 0)
			c[k] = c[k - 1];
		else if (!free)
			c[k] = 0.0;
		else {
			c[k] = st[k + NBACK] >= 1 ? x[k + NBACK] : (k > 0 ? c[k - 1] : q[0]);
			if (qk[k])
				c[k] = std::max(q[k] - mp, std::min(q[k] + mp, c[k]));
		}
	}
	double past[3] = {0, 0, 0};
	if (!free)
		for (int i = 0; i < 3; i++)
			past[i] = (past_deg[i] - org) / w;
	const double v_start = free ? 0.0 : (past[0] - past[1]) / h; // the picture's speed where the plan begins
	// What the picture may keep of its speed to go on to him once he stops: all of it while he really walks (for
	// half a second and a tenth of the width, not a lean), fading from then on, and never more than it has.
	if (set.land_s > 0.0f) {
		if (real_walk)
			land_allow = std::fabs(v_start);
		else
			land_allow = std::min(land_allow * std::exp(-h / set.land_fade), std::fabs(v_start));
	}
	double land[NMAX], away[NMAX];
	for (int k = 0; k < n; k++)
		land[k] = away[k] = 0.0;
	// the motor's own speed lately, widths / s
	double cam_v = 0.0;
	if (set.walk > 0.0f && cn >= 2) {
		double a0 = 0.0, a1 = 0.0;
		if (camera_at(t_c, a1) && camera_at(t_c - 0.15, a0))
			cam_v = (a1 - a0) / 0.15 / w;
	}

	const double c1[2] = {1.0 / h, -1.0 / h};
	const double c2[3] = {1.0 / (h * h), -2.0 / (h * h), 1.0 / (h * h)};
	const double c3[4] = {1.0 / (h * h * h), -3.0 / (h * h * h), 3.0 / (h * h * h), -1.0 / (h * h * h)};
	const double ev = 0.001, ea = 0.02, ej = 0.3;
	band B;
	const int rounds = std::max(1, set.iterations) + (free ? 6 : 0);
	for (int it = 0; it < rounds; it++) {
		B.clear(n);
		auto pos = [&](int k) { return k >= 0 ? c[k] : past[-k - 1]; };
		for (int k = 0; k < n; k++) {
			B.a[k][0] += 1e-7;
			const int s = st[k + NBACK];
			if (s >= 1) { // off-centre
				const double e = std::fabs(x[k + NBACK] - c[k]);
				const double wt =
					(s == 2 ? set.tail_weight : 1.0) * h *
					(set.centre + set.beyond * std::max(0.0, e - set.slack) / std::max(e, 1e-6));
				B.a[k][0] += wt;
				B.b[k] += wt * x[k + NBACK];
			} else if (q_any) { // not seen: back to the middle of the camera's picture
				B.a[k][0] += set.lost_pull * h;
				B.b[k] += set.lost_pull * h * q[k];
			}
			if (qk[k] || qg[k]) { // inside the margin
				const double f = c[k] - q[k], wall = qk[k] ? 300.0 : 100.0;
				if (std::fabs(f) > mp) {
					B.a[k][0] += wall * h;
					B.b[k] += wall * h * (q[k] + (f > 0 ? mp : -mp));
				}
			}
			// Never behind the camera: a picture that looks to the far side of the camera's middle from him shows
			// him further off than no crop at all would. It is drawn back to the camera's middle.
			// (Not while he is within a hundredth of the camera's middle himself, in full from four hundredths.)
			if (set.not_behind > 0.0f && s >= 1 && (qk[k] || qg[k] || q_any) &&
			    (c[k] - q[k]) * (x[k + NBACK] - q[k]) < 0.0) {
				const double far = std::fabs(x[k + NBACK] - q[k]);
				const double wt =
					set.not_behind * h * std::max(0.0, std::min(1.0, (far - 0.01) / 0.03));
				B.a[k][0] += wt;
				B.b[k] += wt * q[k];
			}
			// (a free plan has no steps before it)
			if (k >= 1 || !free) { // speed
				const double v = (pos(k) - pos(k - 1)) / h;
				const double free_v = s >= 1 ? set.creep : std::max(set.creep, set.lost_speed);
				double up = std::max(free_v, (double)set.ride * vs[k] - set.stand);
				double dn = std::max(free_v, -(double)set.ride * vs[k] - set.stand);
				if (going > 0.0) { // a walk: his whole speed is free, and what closes the gap
					up = std::max(up, going * vw[k] * (1.0 + set.close_share));
					dn = std::max(dn, -going * vw[k] * (1.0 + set.close_share));
				}
				// Off the middle and still going away: his whole speed is free then, however slow he is.
				away[k] = 0.0;
				// (Only where the camera's place is known or guessed: the picture does not run ahead of a
				// camera it cannot see.)
				if (set.away > 0.0f && s >= 1 && (qk[k] || qg[k])) {
					const double e = x[k + NBACK] - c[k], vh = s == 2 ? vw[k] : vs[k];
					if (e * vh > 0.0) {
						away[k] = set.away * vh *
							  std::max(0.0, std::min(1.0, (std::fabs(e) - set.away_from) /
											      std::max(0.005f,
												       set.away_over)));
						if (away[k] > 0.0)
							up = std::max(up, away[k] * (1.0 + set.close_share));
						else
							dn = std::max(dn, -away[k] * (1.0 + set.close_share));
					}
				}
				land[k] = 0.0;
				if (set.land_s > 0.0f && s >= 1 &&
				    !free) { // going on to him at what is left of its own speed
					const double e = x[k + NBACK] - c[k];
					if (e * v_start > 0.0) {
						land[k] = land_allow * std::exp(-(k + 1) * h / set.land_fade);
						const double fv =
							std::min(std::max(0.0, std::fabs(e) - set.land_to) / set.land_s,
								 land[k]);
						land[k] = fv;
						if (e > 0)
							up = std::max(up, fv);
						else
							dn = std::max(dn, fv);
					}
				}
				B.add(k, 2, c1, up,
				      h * set.still_price / (4.0 * std::sqrt((v - up) * (v - up) + ev * ev)), past);
				B.add(k, 2, c1, -dn,
				      h * set.still_price / (4.0 * std::sqrt((v + dn) * (v + dn) + ev * ev)), past);
				// (live, while he is not seen: nothing holds the picture back on its way to the camera's middle)
				if (!(set.with_him > 0.0f && s == 0))
					B.add(k, 2, c1, 0.0, h * set.ride_price / (2.0 * std::sqrt(v * v + ev * ev)),
					      past);
			}
			// With him: the picture's speed is drawn to his own (what 'stand' leaves of it, times 'ride', times
			// with_share), so that it sets off when he does and not only once he has left the still zone. While he
			// stands or sways the same term holds the picture back.
			if (set.with_him > 0.0f && (k >= 1 || !free) && s != 0) {
				// (told that he goes: all of his speed, from the first of it; that it is a lean: less of it, later)
				const double stand_k =
					set.stand * (lean_go > 0.0 ? 1.0 - lean_go : 1.0 - 0.5 * lean_go);
				const double share_k = lean_go > 0.0 ? set.with_share + (1.0 - set.with_share) * lean_go
								     : set.with_share * (1.0 + lean_go);
				const double a = std::fabs(vs[k]) * set.ride - stand_k;
				double vt = a > 0.0 ? (vs[k] > 0 ? a : -a) * share_k : 0.0;
				if (going > 0.0) { // a walk: at least the motor's own speed his way, up to his own
					const double sg = vw[k] > 0 ? 1.0 : -1.0;
					const double with_cam =
						set.led > 0.0f ? std::fabs(vw[k])
							       : std::max(0.0, std::min(std::fabs(vw[k]), sg * cam_v));
					if (with_cam > std::fabs(vt))
						vt += going * (sg * with_cam - vt);
				}
				// ... and it closes what it is behind him: slowly while it moves with him anyway, and when he
				// stops it goes on to him, more and more slowly (never faster than it is going already)
				const double e = x[k + NBACK] - c[k];
				// (off the middle and still going away, also slowly: it goes with him, and does not wait for
				// a speed that tells a walk from a sway; around the middle a sway is still left alone)
				if (std::fabs(away[k]) > std::fabs(vt) && away[k] * e > 0.0)
					vt = away[k];
				// (he is coming back towards the middle of the picture: it lets him come, and goes with him
				// again once he is nearly there)
				if (set.come > 0.0f && s >= 1 && e * vt < 0.0)
					vt *= 1.0 -
					      set.come * std::max(0.0, std::min(1.0, (std::fabs(e) - 0.01) / 0.02));
				double cap = set.close_s > 0.0f && s >= 1 ? set.close_share * std::fabs(vt) : 0.0;
				double tau = set.close_s;
				if (land[k] > 0.0 && e * vt >= 0.0) {
					const double more = land[k] - std::fabs(vt);
					if (more > (cap > 0.0 ? std::min(std::fabs(e) / set.close_s, cap) : 0.0)) {
						cap = more;
						tau = 0.0; // (what is left of its own speed, already no more than the distance allows)
					}
				}
				if (cap > 0.0) {
					const double gap = tau > 0.0 ? e / tau : (e > 0 ? 1e9 : -1e9);
					if (std::fabs(gap) < cap) {
						const double cc[2] = {1.0 / h + 1.0 / tau, -1.0 / h};
						B.add(k, 2, cc, vt + x[k + NBACK] / tau, h * set.with_him, past);
					} else {
						B.add(k, 2, c1, vt + (gap > 0 ? cap : -cap), h * set.with_him, past);
					}
				} else {
					B.add(k, 2, c1, vt, h * set.with_him, past);
				}
			}
			if (k >= 2 || !free) { // push
				const double a = (pos(k) - 2 * pos(k - 1) + pos(k - 2)) / (h * h);
				const double ph = set.push_hard;
				B.add(k, 3, c2, 0.0, h * (set.push + set.push_l1 / (2.0 * std::sqrt(a * a + ea * ea))),
				      past);
				B.add(k, 3, c2, ph,
				      h * set.hard_price / (4.0 * std::sqrt((a - ph) * (a - ph) + ea * ea)), past);
				B.add(k, 3, c2, -ph,
				      h * set.hard_price / (4.0 * std::sqrt((a + ph) * (a + ph) + ea * ea)), past);
			}
			if (k >= 3 || !free) { // jerk
				const double j = (pos(k) - 3 * pos(k - 1) + 3 * pos(k - 2) - pos(k - 3)) / (h * h * h);
				B.add(k, 4, c3, 0.0, h * (set.jerk + set.jerk_l1 / (2.0 * std::sqrt(j * j + ej * ej))),
				      past);
			}
		}
		B.solve();
		for (int k = 0; k < n; k++)
			c[k] = B.b[k];
	}
	for (int k = 0; k < n; k++) {
		if (qk[k]) // never outside the margin
			c[k] = std::max(q[k] - set.margin, std::min(q[k] + set.margin, c[k]));
		plan[k] = org + c[k] * w;
	}
	plan_n = n;
	plan_first = first;
	plan_seen = st[NBACK] >= 1;
	n_plans++;
}

// A new start at time t (the first frame, a cut, a jump in time): the path may begin anywhere.
void shot_planner::begin(double t, double w)
{
	const int64_t k = (int64_t)std::floor(t / step_s());
	solve(k - 2, nullptr, true, w);
	// steps k-2, k-1, k are fixed (pts holds the last four: the first is not used until three more are there)
	pts[0] = pts[1] = plan[0];
	pts[2] = plan[1];
	pts[3] = plan[2];
	next = k + 1;
	// keep the rest of this plan as the next one's starting point
	for (int i = 0; i + 2 < plan_n; i++)
		plan[i] = plan[i + 2];
	plan_n -= 2;
	plan_first = k;
	started = true;
	cut = false;
	blind = false;
	ease_t0 = -1e18;
	last_rate = 0.0;
}

// Fixes one more step of the path.
void shot_planner::step(double w)
{
	const double past[3] = {pts[3], pts[2], pts[1]};
	solve(next, past, false, w);
	pts[0] = pts[1];
	pts[1] = pts[2];
	pts[2] = pts[3];
	pts[3] = plan[0];
	next++;
}

bool shot_planner::planned(double t, double &deg, double &speed) const
{
	if (!started)
		return false;
	const double STEP = step_s();
	const int64_t k = (int64_t)std::floor(t / STEP);
	const double u = t / STEP - (double)k;
	double p[4]; // the steps k - 1 .. k + 2: fixed ones, and the plan beyond them
	for (int i = 0; i < 4; i++) {
		const int64_t j = k - 1 + i;
		if (j < next) {
			if (j < next - 4)
				return false;
			p[i] = pts[j - (next - 4)];
		} else {
			if (plan_n <= 0 || j < plan_first)
				return false;
			p[i] = plan[std::min<int64_t>(j - plan_first, plan_n - 1)];
		}
	}
	const double u2 = u * u, u3 = u2 * u, o = 1.0 - u;
	deg = (o * o * o * p[0] + (3 * u3 - 6 * u2 + 4) * p[1] + (-3 * u3 + 3 * u2 + 3 * u + 1) * p[2] + u3 * p[3]) /
	      6.0;
	speed = (-3 * o * o * p[0] + (9 * u2 - 12 * u) * p[1] + (-9 * u2 + 6 * u + 3) * p[2] + 3 * u2 * p[3]) /
		(6.0 * STEP);
	return true;
}

float shot_planner::at(double t, float width_deg)
{
	double w = width_deg;
	if (!(w > 1e-6))
		w = last_w > 0.0 ? last_w : 1.0;
	last_w = w;
	if (set.step_ms != step_used) { // the plan's steps changed: the steps made so far mean nothing now
		step_used = set.step_ms;
		started = false;
	}
	const double STEP = step_s();
	int64_t k = (int64_t)std::floor(t / STEP);
	// the curve between steps k and k+1 needs steps k-1 .. k+2
	if (!started || (cut && t >= cut_t) || k + 3 - next > 60 || next - (k + 3) > 2)
		begin(t, w);
	while (next < k + 3)
		step(w);
	double u = t / STEP - (double)k;
	if (next > k + 3) { // a time just before the last one asked: the start of the present piece
		k = next - 3;
		u = 0.0;
	}
	const double u2 = u * u, u3 = u2 * u, o = 1.0 - u;
	const double mid = (o * o * o * pts[0] + (3 * u3 - 6 * u2 + 4) * pts[1] +
			    (-3 * u3 + 3 * u2 + 3 * u + 1) * pts[2] + u3 * pts[3]) /
			   6.0;
	// the picture's own speed, degrees / s
	const double vmid =
		(-3 * o * o * pts[0] + (9 * u2 - 12 * u) * pts[1] + (-9 * u2 + 6 * u + 3) * pts[2] + 3 * u2 * pts[3]) /
		(6.0 * STEP);
	const double dt = std::max(0.0, std::min(0.1, t - last_t));
	last_t = t;
	last_seen = plan_seen;
	// inside the margin, coming to it softly: straight up to 'lin', then bent so that the margin is never reached
	const double m = set.margin * w, lin = m * std::max(0.0f, std::min(0.98f, set.margin_plan));
	auto inside = [&](double raw) {
		const double a = std::fabs(raw), room = m - lin;
		return a <= lin || room <= 0.0 ? std::max(-m, std::min(m, raw))
					       : (raw > 0 ? 1.0 : -1.0) * (lin + room * std::tanh((a - lin) / room));
	};
	double cam = 0.0, vcam = 0.0;
	if (!camera_at(t, cam, &vcam)) {
		// Where the head pointed for this frame is not known: the crop is not set against a guess. It keeps
		// going as it went, more and more slowly, and then stays (the picture goes with the motor).
		blind = cn > 0;
		last_rate *= std::exp(-dt / 0.15);
		last_raw += last_rate * dt;
		last_mid = mid;
		return (float)inside(last_raw);
	}
	double raw = mid - cam;
	if (blind && set.resume > 0.0f) {
		// Known again, and the plan takes the picture up where it is and at the speed it has: the steps behind it
		// are moved onto the picture as it went (a straight line added to them moves the curve and its speed
		// exactly), and what it does from there costs what every move costs. Nothing is blended.
		blind = false;
		const double a = last_raw - raw, b = (last_rate - (vmid - vcam)) * STEP;
		for (int i = 0; i < 4; i++)
			pts[i] += a + b * ((double)(k - 1 + i) - t / STEP);
		for (int i = 0; i < plan_n; i++)
			plan[i] += a;
		raw = last_raw;
	} else if (blind) { // known again: from the held crop to where it belongs, eased in place and in speed
		blind = false;
		ease = last_raw - raw;
		ease_v = last_rate - (vmid - vcam);
		ease_t0 = t;
	}
	const double eu = (t - ease_t0) / EASE_S;
	if (eu >= 0.0 && eu < 1.0)
		raw += ease * (1.0 - eu * eu * (3.0 - 2.0 * eu)) + ease_v * EASE_S * eu * (1.0 - eu) * (1.0 - eu);
	if (dt > 0.0)
		last_rate = std::max(-2.0 * m, std::min(2.0 * m, (raw - last_raw) / dt));
	last_raw = raw;
	const double off = inside(raw);
	last_mid = cam + off;
	return (float)off;
}

} // namespace x70
