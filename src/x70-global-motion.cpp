#include "x70-global-motion.hpp"
#include <algorithm>
#include <cmath>

namespace x70 {

void gm_shrink_bgrx(const uint8_t *bgrx, int w, int h, int stride, int factor, std::vector<uint8_t> &grey, int &gw,
		    int &gh)
{
	gw = w / factor;
	gh = h / factor;
	grey.assign((size_t)gw * gh, 0);
	const int n = factor * factor;
	for (int y = 0; y < gh; y++) {
		for (int x = 0; x < gw; x++) {
			int sum = 0;
			for (int j = 0; j < factor; j++) {
				const uint8_t *p = bgrx + (size_t)(y * factor + j) * stride + (size_t)x * factor * 4;
				for (int i = 0; i < factor; i++, p += 4)
					sum += (p[0] + 2 * p[1] + p[2]) >> 2; // B + 2G + R, about the luminance
			}
			grey[(size_t)y * gw + x] = (uint8_t)(sum / n);
		}
	}
}

void gm_shrink_rgb(const uint8_t *rgb, int w, int h, int stride, int factor, std::vector<uint8_t> &grey, int &gw,
		   int &gh)
{
	gw = w / factor;
	gh = h / factor;
	grey.assign((size_t)gw * gh, 0);
	const int n = factor * factor;
	for (int y = 0; y < gh; y++) {
		for (int x = 0; x < gw; x++) {
			int sum = 0;
			for (int j = 0; j < factor; j++) {
				const uint8_t *p = rgb + (size_t)(y * factor + j) * stride + (size_t)x * factor * 3;
				for (int i = 0; i < factor; i++, p += 3)
					sum += (p[0] + 2 * p[1] + p[2]) >> 2;
			}
			grey[(size_t)y * gw + x] = (uint8_t)(sum / n);
		}
	}
}

// Smooth a profile with a Gaussian, skipping invalid (NaN) entries (normalised convolution).
static void smooth_profile(std::vector<float> &v, float sigma)
{
	const int n = (int)v.size(), r = (int)std::ceil(3.0f * sigma);
	std::vector<float> k(2 * r + 1);
	for (int i = -r; i <= r; i++)
		k[i + r] = std::exp(-0.5f * (float)(i * i) / (sigma * sigma));
	std::vector<float> out(n, std::nanf(""));
	for (int x = 0; x < n; x++) {
		if (std::isnan(v[x]))
			continue;
		float sw = 0.0f, sv = 0.0f;
		for (int i = -r; i <= r; i++) {
			const int j = x + i;
			if (j < 0 || j >= n || std::isnan(v[j]))
				continue;
			sw += k[i + r];
			sv += k[i + r] * v[j];
		}
		out[x] = sv / sw;
	}
	v.swap(out);
}

// Best shift of profile b against profile a (b[x] ~ gain * a[x - s] + offset): whole-pixel search by normalised
// correlation, then Gauss-Newton refinement of the shift together with a brightness gain and offset (an exposure
// change must not look like movement). Tested against known sub-pixel shifts of a real stage picture: 0.99 of the
// true movement (comparing slopes, or refining with a parabola, read 0.5-0.8).
static bool best_shift(const std::vector<float> &a, const std::vector<float> &b, int smax, float &shift, float &conf)
{
	const int n = (int)a.size();
	std::vector<float> score(2 * smax + 1, -2.0f);
	for (int s = -smax; s <= smax; s++) {
		double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
		int cnt = 0;
		for (int x = std::max(0, s); x < std::min(n, n + s); x++) {
			const float va = a[x - s], vb = b[x];
			if (std::isnan(va) || std::isnan(vb))
				continue;
			sa += va;
			sb += vb;
			saa += va * va;
			sbb += vb * vb;
			sab += va * vb;
			cnt++;
		}
		if (cnt < std::max(8, (int)(0.4 * n)))
			continue;
		const double cov = sab - sa * sb / cnt;
		const double var_a = saa - sa * sa / cnt, var_b = sbb - sb * sb / cnt;
		if (var_a <= 1e-9 || var_b <= 1e-9)
			continue;
		score[s + smax] = (float)(cov / std::sqrt(var_a * var_b));
	}
	int best = -1;
	for (int i = 0; i < (int)score.size(); i++)
		if (best < 0 || score[i] > score[best])
			best = i;
	if (best < 0 || score[best] <= -1.5f)
		return false;
	double s_est = (double)(best - smax);
	for (int it = 0; it < 8; it++) {
		// regress b on [a(x - s), -a'(x - s), 1]: b ~ gain * a - gain * ds * a' + offset
		double m[3][3] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}}, y[3] = {0, 0, 0};
		int cnt = 0;
		for (int x = 0; x < n; x++) {
			const double u = x - s_est;
			const int i0 = (int)std::floor(u);
			if (i0 < 1 || i0 + 2 >= n)
				continue;
			const double fr = u - i0;
			const float a0 = a[i0], a1 = a[i0 + 1], am = a[i0 - 1], a2 = a[i0 + 2], vb = b[x];
			if (std::isnan(a0) || std::isnan(a1) || std::isnan(am) || std::isnan(a2) || std::isnan(vb))
				continue;
			const double av = a0 + (a1 - a0) * fr;
			const double g = 0.5 * (a1 - am) * (1.0 - fr) + 0.5 * (a2 - a0) * fr;
			const double f[3] = {av, -g, 1.0};
			for (int i = 0; i < 3; i++) {
				y[i] += f[i] * vb;
				for (int j = 0; j < 3; j++)
					m[i][j] += f[i] * f[j];
			}
			cnt++;
		}
		if (cnt < 8)
			break;
		// solve the 3x3 system (Cramer)
		auto det3 = [](double q[3][3]) {
			return q[0][0] * (q[1][1] * q[2][2] - q[1][2] * q[2][1]) -
			       q[0][1] * (q[1][0] * q[2][2] - q[1][2] * q[2][0]) +
			       q[0][2] * (q[1][0] * q[2][1] - q[1][1] * q[2][0]);
		};
		const double d = det3(m);
		if (std::fabs(d) < 1e-12)
			break;
		double q[3][3];
		for (int i = 0; i < 3; i++)
			for (int j = 0; j < 3; j++)
				q[i][j] = m[i][j];
		double sol[3];
		for (int c = 0; c < 3; c++) {
			for (int i = 0; i < 3; i++)
				for (int j = 0; j < 3; j++)
					q[i][j] = j == c ? y[i] : m[i][j];
			sol[c] = det3(q) / d;
		}
		const double gain = sol[0];
		if (std::fabs(gain) < 1e-6)
			break;
		const double ds = sol[1] / gain;
		s_est += std::max(-1.0, std::min(1.0, ds));
		if (std::fabs(ds) < 1e-4)
			break;
	}
	if (std::fabs(s_est - (best - smax)) > 1.5)
		s_est = best - smax; // the refinement wandered off: keep the whole-pixel answer
	shift = (float)s_est;
	conf = std::max(0.0f, score[best]);
	return true;
}

global_motion::result global_motion::update(const std::vector<uint8_t> &grey, int w, int h,
					    const std::vector<gm_rect> &ignore)
{
	result r;
	if (prev.size() != grey.size() || pw != w || ph != h) {
		prev = grey;
		pw = w;
		ph = h;
		prev_ignore = ignore;
		return r;
	}
	// the same mask on both pictures: everything outside the areas to ignore, now and before
	std::vector<uint8_t> valid((size_t)w * h, 1);
	auto cut = [&](const gm_rect &q) {
		for (int y = std::max(0, q.y0); y < std::min(h, q.y1); y++)
			for (int x = std::max(0, q.x0); x < std::min(w, q.x1); x++)
				valid[(size_t)y * w + x] = 0;
	};
	for (const auto &q : ignore)
		cut(q);
	for (const auto &q : prev_ignore)
		cut(q);
	// Bands: the horizontal shift is measured in 4 bands of rows, the vertical one in 4 bands of columns. Within a
	// band, a column that the presenter (or any area to ignore) touches is left out entirely. (Averaging only the
	// visible part of such a column puts edges into the profile that stay where the mask is and pull the answer
	// toward zero: 20-40 % short in the rendered tests.) The bands' answers are combined robustly.
	const int NB = 4;
	const float nan = std::nanf("");
	auto combine = [](std::vector<float> &sh, std::vector<float> &cf, float &out, float &conf) {
		std::vector<float> good;
		for (size_t i = 0; i < sh.size(); i++)
			if (cf[i] >= 0.5f)
				good.push_back(sh[i]);
		if (good.empty())
			return false;
		std::vector<float> sorted = good;
		std::sort(sorted.begin(), sorted.end());
		const float med = sorted[sorted.size() / 2];
		double sw = 0, sv = 0, sc = 0;
		for (size_t i = 0; i < sh.size(); i++) {
			if (cf[i] < 0.5f || std::fabs(sh[i] - med) > 0.5f)
				continue;
			sw += cf[i];
			sv += cf[i] * sh[i];
			sc += cf[i];
		}
		if (sw <= 0)
			return false;
		out = (float)(sv / sw);
		int n = 0;
		for (size_t i = 0; i < sh.size(); i++)
			n += (cf[i] >= 0.5f && std::fabs(sh[i] - med) <= 0.5f);
		conf = (float)(sc / n);
		return true;
	};
	std::vector<float> shx, cfx, shy, cfy;
	for (int bnd = 0; bnd < NB; bnd++) {
		// horizontal: a band of rows
		{
			const int y0 = bnd * h / NB, y1 = (bnd + 1) * h / NB;
			std::vector<float> pa(w, nan), pb(w, nan);
			int nvalid = 0;
			for (int x = 0; x < w; x++) {
				double sa = 0, sb = 0;
				bool all = true;
				for (int y = y0; y < y1 && all; y++) {
					const size_t i = (size_t)y * w + x;
					if (!valid[i])
						all = false;
					sa += prev[i];
					sb += grey[i];
				}
				if (all) {
					pa[x] = (float)(sa / (y1 - y0));
					pb[x] = (float)(sb / (y1 - y0));
					nvalid++;
				}
			}
			if (nvalid >= w * 2 / 5) {
				smooth_profile(pa, 1.5f);
				smooth_profile(pb, 1.5f);
				float sh = 0, cf = 0;
				if (best_shift(pa, pb, std::min(max_shift, w / 3), sh, cf)) {
					shx.push_back(sh);
					cfx.push_back(cf);
				}
			}
		}
		// vertical: a band of columns
		{
			const int x0 = bnd * w / NB, x1 = (bnd + 1) * w / NB;
			std::vector<float> pa(h, nan), pb(h, nan);
			int nvalid = 0;
			for (int y = 0; y < h; y++) {
				double sa = 0, sb = 0;
				bool all = true;
				for (int x = x0; x < x1 && all; x++) {
					const size_t i = (size_t)y * w + x;
					if (!valid[i])
						all = false;
					sa += prev[i];
					sb += grey[i];
				}
				if (all) {
					pa[y] = (float)(sa / (x1 - x0));
					pb[y] = (float)(sb / (x1 - x0));
					nvalid++;
				}
			}
			if (nvalid >= h * 2 / 5) {
				smooth_profile(pa, 1.5f);
				smooth_profile(pb, 1.5f);
				float sh = 0, cf = 0;
				if (best_shift(pa, pb, std::min(max_shift, h / 3), sh, cf)) {
					shy.push_back(sh);
					cfy.push_back(cf);
				}
			}
		}
	}
	float sx = 0, sy = 0, kx = 0, ky = 0;
	const bool okx = combine(shx, cfx, sx, kx);
	const bool oky = combine(shy, cfy, sy, ky);
	r.ok = okx && oky;
	r.dx = sx;
	r.dy = sy;
	r.conf_x = kx;
	r.conf_y = ky;
	prev = grey;
	prev_ignore = ignore;
	return r;
}

} // namespace x70
