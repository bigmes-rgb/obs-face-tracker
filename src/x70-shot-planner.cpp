#include "x70-shot-planner.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace x70 {

shot_settings shot_settings::tilt()
{
	shot_settings s;
	s.slack = 0.05f;
	s.centre = 0.08f;
	s.still_price = 0.10f;
	s.stand = 0.03f;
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
	hb[i] = r;
	hn++;
}

void shot_planner::camera(double t, float deg)
{
	if (!std::isfinite(deg))
		return;
	if (cn > 0 && t <= cb[cn - 1].t)
		return;
	if (cn == NC) {
		const int drop = NC / 4;
		std::memmove(cb, cb + drop, sizeof(report) * (size_t)(NC - drop));
		cn -= drop;
	}
	cb[cn++] = {t, (double)deg};
}

// Where the motor pointed at time t: between two reports on a straight line; up to a quarter second past the newest
// one at its last speed. False when it is not known.
bool shot_planner::camera_at(double t, double &deg) const
{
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
	const double u = (t - cb[a].t) / (cb[b].t - cb[a].t);
	deg = cb[a].v + (cb[b].v - cb[a].v) * u;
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
	const double r = std::max(0.03, (double)set.smooth);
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
		return t - hb[a].t <= STEP ? 1 : -1;
	}
	if (hb[b].lost)
		return t - hb[a].t <= STEP ? (deg = hb[a].v, 1) : 0;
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
	const double h = STEP;
	const double t_h = hn ? hb[hn - 1].t : -1e18; // his newest reading
	const double t_c = cn ? cb[cn - 1].t : -1e18; // the camera's newest report
	const double t0 = (double)first * h;
	int known = (int)std::floor((t_h - t0) / h + 1e-9) + 1; // steps with his place known
	known = std::max(0, std::min(known, std::min(NMAX - 8, (int)std::lround(set.horizon / h))));
	const int n = std::max(8, std::min(NMAX, known + (int)std::lround(set.tail / h)));
	const double org = free ? (cn ? cb[cn - 1].v : (hn ? hb[hn - 1].v : 0.0)) : past_deg[0];

	// his place at the steps: NBACK before the plan (for his speed) and the known ones
	double x[NBACK + NMAX];
	signed char st[NBACK + NMAX]; // 1 seen, 0 not seen, -1 not known
	int lo = 0;
	for (int k = -NBACK; k < known; k++) {
		double d = 0.0;
		st[k + NBACK] = (signed char)his_place(t0 + k * h, lo, d);
		x[k + NBACK] = (d - org) / w;
	}
	// beyond what is known: he slows down and stands
	int last = known - 1; // the last step with his place
	while (last >= -NBACK && st[last + NBACK] != 1)
		last--;
	const bool end_seen = last >= -NBACK && last == known - 1;
	double v_end = 0.0;
	if (end_seen) {
		const int span = std::max(1, (int)std::lround(set.speed_span / h));
		int a = last;
		while (a > -NBACK && last - a < span && st[a - 1 + NBACK] == 1)
			a--;
		if (a < last)
			v_end = (x[last + NBACK] - x[a + NBACK]) / ((last - a) * h);
		v_end = std::max(-0.6, std::min(0.6, v_end));
	}
	const bool silent = t_c - t_h > set.lost_after; // his readings have stopped while the camera's go on
	for (int k = known; k < n; k++) {
		const double dt = (k - last) * h;
		if (end_seen && !(silent && t0 + k * h - t_h > set.lost_after)) {
			const double f = set.tail_fade > 1e-3 ? set.tail_fade : 1e-3;
			x[k + NBACK] = x[last + NBACK] + v_end * f * (1.0 - std::exp(-dt / f));
			st[k + NBACK] = 2; // guessed
		} else {
			x[k + NBACK] = 0.0;
			st[k + NBACK] = 0;
		}
	}
	// his speed, the camera, and how far the picture may be from it
	double vs[NMAX], q[NMAX];
	bool qk[NMAX];
	const int span = std::max(1, (int)std::lround(set.speed_span / h));
	double q_last = 0.0;
	bool q_any = false;
	for (int k = 0; k < n; k++) {
		vs[k] = 0.0;
		if (st[k + NBACK] == 1) {
			int a = k, b = k;
			while (a > -NBACK && k - a < span && st[a - 1 + NBACK] == 1)
				a--;
			while (b < known - 1 && b - k < span && st[b + 1 + NBACK] == 1)
				b++;
			if (b > a)
				vs[k] = (x[b + NBACK] - x[a + NBACK]) / ((b - a) * h);
		} else if (st[k + NBACK] == 2) {
			const double f = set.tail_fade > 1e-3 ? set.tail_fade : 1e-3;
			vs[k] = v_end * std::exp(-(k - last) * h / f);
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

	const double c1[2] = {1.0 / h, -1.0 / h};
	const double c2[3] = {1.0 / (h * h), -2.0 / (h * h), 1.0 / (h * h)};
	const double c3[4] = {1.0 / (h * h * h), -3.0 / (h * h * h), 3.0 / (h * h * h), -1.0 / (h * h * h)};
	const double ev = 0.004, ea = 0.02, ej = 0.3;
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
				const double wt = (s == 2 ? set.tail_weight : 1.0) * h *
						  (set.centre + std::max(0.0, e - set.slack) / std::max(e, 1e-6));
				B.a[k][0] += wt;
				B.b[k] += wt * x[k + NBACK];
			} else if (q_any) { // not seen: back to the middle of the camera's picture
				B.a[k][0] += set.lost_pull * h;
				B.b[k] += set.lost_pull * h * q[k];
			}
			if (qk[k]) { // inside the margin
				const double f = c[k] - q[k];
				if (std::fabs(f) > mp) {
					B.a[k][0] += 300.0 * h;
					B.b[k] += 300.0 * h * (q[k] + (f > 0 ? mp : -mp));
				}
			}
			// (a free plan has no steps before it)
			if (k >= 1 || !free) { // speed
				const double v = (pos(k) - pos(k - 1)) / h;
				const double free_v = s >= 1 ? set.creep : std::max(set.creep, set.lost_speed);
				const double up = std::max(free_v, (double)set.ride * vs[k] - set.stand);
				const double dn = std::max(free_v, -(double)set.ride * vs[k] - set.stand);
				B.add(k, 2, c1, up,
				      h * set.still_price / (4.0 * std::sqrt((v - up) * (v - up) + ev * ev)), past);
				B.add(k, 2, c1, -dn,
				      h * set.still_price / (4.0 * std::sqrt((v + dn) * (v + dn) + ev * ev)), past);
				B.add(k, 2, c1, 0.0, h * set.ride_price / (2.0 * std::sqrt(v * v + ev * ev)), past);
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
	plan_seen = st[NBACK] == 1;
	n_plans++;
}

// A new start at time t (the first frame, a cut, a jump in time): the path may begin anywhere.
void shot_planner::begin(double t, double w)
{
	const int64_t k = (int64_t)std::floor(t / STEP);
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

float shot_planner::at(double t, float width_deg)
{
	double w = width_deg;
	if (!(w > 1e-6))
		w = last_w > 0.0 ? last_w : 1.0;
	last_w = w;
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
	double cam = 0.0;
	if (!camera_at(t, cam)) {
		if (cn == 0)
			return 0.0f;
		cam = t > cb[cn - 1].t ? cb[cn - 1].v : cb[0].v;
	}
	// inside the margin, coming to it softly
	const double m = set.margin * w, lin = m * std::max(0.0f, std::min(0.98f, set.margin_plan));
	double off = mid - cam;
	const double ao = std::fabs(off);
	if (ao > lin) {
		const double room = m - lin;
		off = (off > 0 ? 1.0 : -1.0) * (lin + room * std::tanh((ao - lin) / room));
	}
	last_t = t;
	last_mid = cam + off;
	last_seen = plan_seen;
	return (float)off;
}

} // namespace x70
