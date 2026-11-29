#include "x70-calibration.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace x70 {

static const double PI = 3.14159265358979;

// One step of the script: from t0 to t1 the head turns at (pan, tilt) times the calibration speeds.
struct script_step
{
	double t1;
	float pan, tilt;
};
// still, +pan, still, -pan (a reversal), still, +pan (another reversal), still, +tilt, still, -tilt, still,
// -pan back to the start, still. Net movement zero: the camera ends where it began.
static const script_step SCRIPT[] = {
	{0.6, 0, 0}, {1.6, 1, 0}, {2.4, 0, 0},  {3.4, -1, 0}, {4.2, 0, 0},  {4.7, 1, 0}, {5.5, 0, 0},
	{6.1, 0, 1}, {6.8, 0, 0}, {7.4, 0, -1}, {8.2, 0, 0},  {8.7, -1, 0}, {9.4, 0, 0},
};

bool camera_calibrator::script(double t, float &vpan, float &vtilt) const
{
	vpan = vtilt = 0.0f;
	for (const auto &s : SCRIPT) {
		if (t < s.t1) {
			vpan = s.pan * pan_speed;
			vtilt = s.tilt * tilt_speed;
			return true;
		}
	}
	return false;
}

double camera_calibrator::duration() const
{
	return SCRIPT[sizeof(SCRIPT) / sizeof(SCRIPT[0]) - 1].t1;
}

void camera_calibrator::begin(double t_now)
{
	started = true;
	t0 = t_now;
	head.clear();
	pics.clear();
}

void camera_calibrator::add_head(double t, float pan, float tilt)
{
	if (!started)
		return;
	if (!head.empty() && t <= head.back().t)
		return;
	head.push_back({t, pan, tilt});
}

void camera_calibrator::add_picture(double t_arrival, float dx, float dy, float conf)
{
	if (!started)
		return;
	pics.push_back({t_arrival, dx, dy, conf});
}

// angle at time t, linearly interpolated (held at the ends)
static bool interp(const std::vector<double> &t, const std::vector<float> &v, double at, float &out)
{
	if (t.empty())
		return false;
	if (at <= t.front()) {
		out = v.front();
		return true;
	}
	if (at >= t.back()) {
		out = v.back();
		return true;
	}
	const size_t hi = (size_t)(std::upper_bound(t.begin(), t.end(), at) - t.begin());
	const size_t lo = hi - 1;
	const double u = (at - t[lo]) / (t[hi] - t[lo]);
	out = (float)(v[lo] + (v[hi] - v[lo]) * u);
	return true;
}

// Fit  X(t) = k * backlash(theta(t - d), b) + c  for the best d (and b, if fit_b), least squares in k and c.
struct fit_s
{
	double rss = 1e300, k = 0, c = 0, d = 0, b = 0, tss = 0;
	int n = 0;
};

static fit_s fit_axis(const std::vector<double> &ht, const std::vector<float> &ha, const std::vector<double> &pt,
		      const std::vector<float> &px, const std::vector<char> &use, double d_lo, double d_hi,
		      double d_step, double b_max)
{
	fit_s best;
	const size_t n = pt.size();
	std::vector<float> th(n);
	for (double d = d_lo; d <= d_hi + 1e-9; d += d_step) {
		for (size_t i = 0; i < n; i++)
			interp(ht, ha, pt[i] - d, th[i]);
		for (double b = 0.0; b <= b_max + 1e-9; b += 0.01) {
			// the gears' contact at the start is not known: try resting on either side, and in the middle
			for (int start = -1; start <= 1; start++) {
				double e = th[0] + start * 0.5 * b;
				double s1 = 0, sx = 0, sy = 0, sxx = 0, sxy = 0, syy = 0;
				for (size_t i = 0; i < n; i++) {
					const double v = th[i];
					if (v - e > 0.5 * b)
						e = v - 0.5 * b;
					else if (v - e < -0.5 * b)
						e = v + 0.5 * b;
					if (!use[i])
						continue;
					s1 += 1;
					sx += e;
					sy += px[i];
					sxx += e * e;
					sxy += e * px[i];
					syy += (double)px[i] * px[i];
				}
				const double den = s1 * sxx - sx * sx;
				if (s1 < 10 || den <= 1e-12)
					continue;
				const double k = (s1 * sxy - sx * sy) / den;
				const double c = (sy - k * sx) / s1;
				const double rss =
					syy - 2 * k * sxy - 2 * c * sy + k * k * sxx + 2 * k * c * sx + c * c * s1;
				if (rss < best.rss) {
					best.rss = rss;
					best.k = k;
					best.c = c;
					best.d = d;
					best.b = b;
					best.n = (int)s1;
					best.tss = syy - sy * sy / s1;
				}
				if (b == 0.0)
					break; // no play: the start does not matter
			}
		}
	}
	return best;
}

calib_result camera_calibrator::solve() const
{
	calib_result r;
	char msg[300];
	if (head.size() < 20 || pics.size() < 60) {
		r.message = "Not enough data: the head did not report its angle, or too few pictures arrived.";
		return r;
	}
	std::vector<double> ht;
	std::vector<float> hp, htl;
	for (const auto &h : head) {
		ht.push_back(h.t);
		hp.push_back(h.pan);
		htl.push_back(h.tilt);
	}
	// cumulative background shift; a picture that could not be matched adds nothing and is left out of the fit
	std::vector<double> pt;
	std::vector<float> X, Y;
	std::vector<char> use;
	double cx = 0, cy = 0;
	int bad = 0;
	for (const auto &p : pics) {
		const bool good = p.conf >= 0.6f;
		if (good) {
			cx += p.dx;
			cy += p.dy;
		} else {
			bad++;
		}
		pt.push_back(p.t);
		X.push_back((float)cx);
		Y.push_back((float)cy);
		use.push_back(good ? 1 : 0);
	}
	r.low_texture = (float)bad / (float)pics.size();
	if (r.low_texture > 0.25f) {
		snprintf(
			msg, sizeof msg,
			"The background could not be matched in %.0f%% of the pictures. Point the camera at a part of the stage "
			"with some texture (not a plain wall or a projector screen) and try again.",
			100.0 * r.low_texture);
		r.message = msg;
		return r;
	}
	// pan: delay and backlash
	const fit_s fp = fit_axis(ht, hp, pt, X, use, 0.0, 0.40, 0.002, 1.5);
	// tilt, with the delay just found
	const fit_s ftl = fit_axis(ht, htl, pt, Y, use, fp.d, fp.d, 1.0, 1.5);
	// pan of +1 degree slides the background left by f * pi / 180 pixels
	r.f_px = (float)(-fp.k * 180.0 / PI);
	r.f_px_tilt = (float)(ftl.k * 180.0 / PI);
	r.delay = (float)fp.d;
	r.backlash_pan = (float)fp.b;
	r.backlash_tilt = (float)ftl.b;
	r.rms_px = fp.n ? (float)std::sqrt(std::max(0.0, fp.rss) / fp.n) : 0.0f;
	r.r2 = fp.tss > 0 ? (float)(1.0 - fp.rss / fp.tss) : 0.0f;
	const float moved = (float)std::sqrt(std::max(0.0, fp.tss / std::max(1, fp.n)));
	if (r.f_px <= 0.0f || moved < 10.0f) {
		r.message =
			"The picture did not move with the head. Is the X70 the camera in this picture (on air), and are "
			"tracking and the motors allowed on the head?";
		return r;
	}
	if (r.r2 < 0.98f) {
		snprintf(
			msg, sizeof msg,
			"The picture followed the head only loosely (fit %.1f%%). Someone may have walked through the picture, "
			"or the camera was zoomed during the test. Try again with the stage still.",
			100.0 * r.r2);
		r.message = msg;
		return r;
	}
	if (r.delay >= 0.395f) {
		r.message =
			"The video delay came out at the edge of the range searched (0.4 s). Check the capture device's "
			"buffering in OBS and try again.";
		return r;
	}
	r.ok = true;
	const float hfov = (float)(2.0 * std::atan(0.5 * width / r.f_px) * 180.0 / PI);
	snprintf(msg, sizeof msg,
		 "Calibrated: picture %.1f degrees wide, video delay %.0f ms, gear play pan %.2f / tilt %.2f "
		 "degrees, fit %.2f%% (%.1f px).",
		 hfov, 1000.0 * r.delay, r.backlash_pan, r.backlash_tilt, 100.0 * r.r2, r.rms_px);
	r.message = msg;
	return r;
}

} // namespace x70
