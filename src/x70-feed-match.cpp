#include "x70-feed-match.hpp"
#include <algorithm>
#include <cmath>

namespace x70 {

void feed_shrink(const uint8_t *luma, int step, int stride, int width, int height, feed_thumb &out)
{
	out.v.assign(FEED_N, 0.0f);
	out.contrast = 0.0f;
	if (!luma || width < FEED_W * 2 || height < FEED_H * 2)
		return;
	static constexpr int K = 4; // points a cell, each way
	double mean = 0.0;
	for (int y = 0; y < FEED_ROWS; y++) {
		for (int j = 0; j < K; j++) {
			const int py = (int)(((int64_t)(2 * (y * K + j) + 1) * height) / (2 * FEED_H * K));
			const uint8_t *row = luma + (ptrdiff_t)py * stride;
			for (int x = 0; x < FEED_W * K; x++)
				out.v[(size_t)(y * FEED_W + x / K)] +=
					row[(ptrdiff_t)(((int64_t)(2 * x + 1) * width) / (2 * FEED_W * K)) * step];
		}
	}
	for (float &v : out.v) {
		v /= (float)(K * K);
		mean += v;
	}
	mean /= FEED_N;
	double s = 0.0;
	for (float &v : out.v) {
		v -= (float)mean;
		s += (double)v * v;
	}
	out.contrast = (float)std::sqrt(s / FEED_N);
	const float k = out.contrast > 1e-3f ? 1.0f / out.contrast : 0.0f;
	for (float &v : out.v)
		v *= k;
}

void feed_cut(const feed_thumb &a, feed_patches &out)
{
	static constexpr int N = PATCH_W * PATCH_H;
	for (int p = 0; p < PATCHES; p++) {
		float *o = out.v[p], mean = 0.0f, s = 0.0f;
		out.seen[p] = false;
		if (a.v.size() != (size_t)FEED_N)
			continue;
		const float *from =
			a.v.data() + (p / (FEED_W / PATCH_W)) * PATCH_H * FEED_W + (p % (FEED_W / PATCH_W)) * PATCH_W;
		for (int y = 0; y < PATCH_H; y++)
			for (int x = 0; x < PATCH_W; x++)
				mean += o[y * PATCH_W + x] = from[y * FEED_W + x];
		mean /= N;
		for (int i = 0; i < N; i++) {
			o[i] -= mean;
			s += o[i] * o[i];
		}
		// (the picture's own spread is 1: what is far below it is noise)
		static constexpr float FLOOR = 0.003f;
		out.seen[p] = s / N > 2.0f * FLOOR;
		const float k = 1.0f / std::sqrt(s + FLOOR * N);
		for (int i = 0; i < N; i++)
			o[i] *= k;
	}
}

float feed_alike(const feed_patches &a, const feed_patches &b)
{
	float c[PATCHES];
	int n = 0;
	for (int p = 0; p < PATCHES; p++) {
		if (!a.seen[p] && !b.seen[p])
			continue;
		float s = 0.0f;
		for (int i = 0; i < PATCH_W * PATCH_H; i++)
			s += a.v[p][i] * b.v[p][i];
		c[n++] = s;
	}
	if (n < 6)
		return 0.0f;
	std::nth_element(c, c + n / 2, c + n);
	const float hi = c[n / 2];
	return n % 2 ? hi : 0.5f * (hi + *std::max_element(c, c + n / 2));
}

void feed_match::reset()
{
	*this = feed_match();
}

void feed_match::own(feed_thumb &&f)
{
	if (!owns.empty() && f.t <= owns.back().t)
		owns.clear();
	live_own(f);
	owns.push_back(std::move(f));
	while (owns.size() > 2 && owns.front().t < owns.back().t - 2.0)
		owns.pop_front();
}

void feed_match::program(feed_thumb &&f)
{
	if (!progs.empty() && f.t <= progs.back().t) {
		progs.clear();
		judged = 0;
		fresh.clear();
	}
	live_program(f);
	progs.push_back(std::move(f));
	while (judged > 0 && progs.size() > 2 && progs.front().t < progs.back().t - 1.0) {
		progs.pop_front();
		judged--;
	}
}

void feed_match::live_program(const feed_thumb &f)
{
	fresh_s n{f.t, {}};
	feed_cut(f, n.p);
	// (the one before that too: a switcher, or a converter behind it, may send one picture that is half of each)
	const size_t k = fresh.size();
	const bool first = k == 0 || f.t - fresh[k - 1].t > 0.1 || f.contrast < 3.0f ||
			   feed_alike(fresh[k - 1].p, n.p) < GOES_ON ||
			   (k > 1 && fresh[k - 2].t >= run_t && f.t - fresh[k - 2].t < 0.05 &&
			    feed_alike(fresh[k - 2].p, n.p) < GOES_ON_2);
	const double dt = fresh.empty() ? 0.0 : f.t - fresh.back().t;
	if (first) {
		run_t = f.t;
		verdict = 0;
	}
	fresh.push_back(n);
	while (fresh.size() > 2 && fresh.front().t < f.t - 0.5)
		fresh.pop_front();
	if (f.contrast < 3.0f)
		live_on = false;
	else if (verdict != 0 && f.t - verdict_t <= VERDICT_S)
		live_on = verdict > 0;
	else
		live_on = f.t - own_t_new <= OWN_OLD_S && feed_alike(own_p_new, n.p) >= CLEAR;
	const float to = live_on ? 1.0f : 0.0f;
	if (f.t - run_t < LATE_S)
		live_w = to; // just cut to
	else
		live_w += std::max(-(float)(dt / FADE_S), std::min((float)(dt / FADE_S), to - live_w));
}

void feed_match::live_own(const feed_thumb &f)
{
	feed_cut(f, own_p_new);
	own_t_new = f.contrast >= 3.0f ? f.t : -1e18;
	if (f.contrast < 3.0f)
		return;
	// the program frame of the same moment: at the offset, a frame or two either side; while that is not known, anywhere
	float s = -1.0f;
	double at = 0.0;
	const double about = f.t + off, wide = off_known ? 0.026 : 0.35;
	for (const fresh_s &q : fresh) {
		if (q.t < run_t || std::fabs(q.t - about) > wide)
			continue;
		const float a = feed_alike(own_p_new, q.p);
		if (a > s) {
			s = a;
			at = q.t;
		}
	}
	if (s < -0.5f)
		return; // (its moment is not in this run, or not there yet)
	verdict = s >= SAME ? 1 : -1;
	verdict_t = at;
}

bool feed_match::own_at(double t, feed_patches &out)
{
	auto i = std::lower_bound(owns.begin(), owns.end(), t, [](const feed_thumb &a, double x) { return a.t < x; });
	if (i == owns.end() || i == owns.begin())
		return false;
	const feed_thumb &b = *i, &a = *(i - 1);
	if (b.t - a.t > 0.25 || std::min(a.contrast, b.contrast) < 3.0f)
		return false;
	const float k = (float)((t - a.t) / (b.t - a.t));
	tmp.v.resize(FEED_N);
	for (size_t q = 0; q < (size_t)FEED_N; q++)
		tmp.v[q] = a.v[q] + k * (b.v[q] - a.v[q]);
	feed_cut(tmp, out);
	return true;
}

void feed_match::measure(double t)
{
	// only while the picture moves can the offset be told
	if (moved < 0.0005f)
		return;
	double s[LAGS];
	for (int i = 0; i < LAGS; i++) {
		if (!own_at(t - (i - LAGS / 2) * LAG_STEP, own_p))
			return;
		s[i] = feed_alike(own_p, now_p);
	}
	// (a slow average: about the last 20 s in which the picture moved)
	const double w = std::min(1.0f, moved / 0.005f), keep = 1.0 - w / 1200.0;
	for (int i = 0; i < LAGS; i++)
		sum[i] = sum[i] * keep + w * s[i];
	sum_w = sum_w * keep + w;
	if (sum_w < 20.0)
		return;
	const int m = (int)(std::max_element(sum, sum + LAGS) - sum);
	if (m == 0 || m == LAGS - 1)
		return;
	const double a = sum[m - 1], b = sum[m], c = sum[m + 1], d = a - 2.0 * b + c;
	// a clear peak: a tenth of a second off is worse
	const double side = std::max(m >= 6 ? sum[m - 6] : sum[0], m + 6 < LAGS ? sum[m + 6] : sum[LAGS - 1]);
	if ((b - side) / sum_w < 0.001 || d >= 0.0)
		return;
	const double now = (m - LAGS / 2 + 0.5 * (a - c) / d) * LAG_STEP;
	off = off_known ? off + 0.05 * (now - off) : now;
	off_known = true;
}

void feed_match::judge(const feed_thumb &p)
{
	float s = 0.0f;
	bool can = false;
	moved = 0.0f;
	for (size_t i = 0; i < before.size() && i < p.v.size(); i++)
		moved += (p.v[i] - before[i]) * (p.v[i] - before[i]) / (2.0f * FEED_N);
	before = p.v;
	if (p.contrast >= 3.0f) {
		feed_cut(p, now_p);
		// where the offset is known, right there and a frame either side; else anywhere it may be
		const int n = off_known ? 2 : LAGS / 2;
		for (int i = -n; i <= n; i += off_known ? 1 : 2) {
			if (!own_at(p.t - off - i * LAG_STEP, own_p))
				continue;
			can = true;
			s = std::max(s, feed_alike(own_p, now_p));
		}
	}
	last_score = s;
	if (can || p.contrast < 3.0f) // (judged, not a gap in the own feed)
		scores.push_back({p.t, s});
	while (!scores.empty() && scores.front().first < p.t - 1.5)
		scores.pop_front();
	if (can && s >= ON)
		measure(p.t);
	// the own feed has a gap: nothing can be told, it stays as it is for a while
	if (can || p.contrast < 3.0f)
		told_t = p.t;
	else if (p.t - told_t < BLIND_S)
		return;
	const bool wants = on ? !(can && s >= OFF) : can && s >= ON;
	if (!wants) {
		since = -1.0;
		return;
	}
	if (since < 0.0)
		since = p.t;
	const double need = on ? OFF_FOR : ON_FOR;
	if (p.t - since < need)
		return;
	// (after a gap in the own feed: not further back, what went out by now cannot be changed)
	since = std::max(since, p.t - need - 0.05);
	on = !on;
	// A cut or a fade? At a cut the frame just before is another picture altogether; through a fade of half a second the
	// likeness changes by less than 0.2 in that time.
	float then = 0.0f, low = 1.0f, high = 0.0f;
	for (const auto &q : scores) {
		if (q.first <= since)
			then = q.second;
		if (q.first < since && q.first >= since - CUT_S) {
			low = std::min(low, q.second);
			high = std::max(high, q.second);
		}
	}
	const bool cut = on ? then - low > JUMP : high - then > JUMP;
	if (on)
		spells.push_back({cut ? since : since - 0.35, cut ? since : since + 0.15, -1.0, -1.0});
	else if (!spells.empty()) {
		spells.back().b = cut ? since : since - 0.35;
		spells.back().b2 = cut ? since : since + 0.05;
	}
	since = -1.0;
	while (spells.size() > 1 && spells.front().b >= 0.0 && spells.front().b2 < p.t - 5.0)
		spells.pop_front();
}

void feed_match::work(double now)
{
	while (judged < progs.size() && progs[judged].t <= now - JUDGE_S)
		judge(progs[judged++]);
}

float feed_match::weight(double t) const
{
	const auto up = [](double x, double a, double b) {
		if (b <= a) // a cut: there exactly (a hair before, for the rounding of times)
			return x >= a - 1e-4 ? 1.0f : 0.0f;
		const float q = (float)std::min(1.0, std::max(0.0, (x - a) / (b - a)));
		return q * q * (3.0f - 2.0f * q);
	};
	float w = 0.0f;
	for (const spell &s : spells) {
		float x = up(t, s.a, s.a2);
		if (s.b >= 0.0)
			x = std::min(x, 1.0f - up(t, s.b, s.b2));
		w = std::max(w, x);
	}
	return w;
}

} // namespace x70
