#include "x70-stage-estimator.hpp"
#include <algorithm>
#include <cmath>

namespace x70 {

static const float RAD = 3.14159265358979f / 180.0f;
static const float ACC_BH = 3.0f;      // body heights / s^2 the movement model allows for (as the presenter tracker)
static const float ACC_BH_TILT = 2.0f; // up and down people move less
static const float MEAS_FOL = 0.015f;  // follower noise, body heights (0.3-0.4 % of the width on service footage)
static const float MEAS_DET = 0.03f;   // detector box / pose noise, body heights
static const double PACE_S = 1.0;      // s of measurements his pace is taken over
static const float MEAS_TILT = 0.03f;
// A measurement farther from the estimate than he can have moved is a jump: four times the filter's own uncertainty,
// at least JUMP_MIN_BH and at most JUMP_BH body heights. (On the real head a box that took in two people moved the
// measurement 0.55 body heights in one step; read as a speed, that was a walk at 6.6 degrees a second.)
static const float JUMP_BH = 0.6f;
static const float JUMP_MIN_BH = 0.25f;
static const float JUMP_SAME_BH = 0.25f;  // jumps within this of each other are the same new place
static const double JUMP_CONFIRM_S = 0.3; // ... seen this long: the estimate starts again there, standing still
static const int JUMPS_TO_RESET = 3;      // ... and at least this many times
// After a gap in the readings it uses (pictures dropped, a head-angle report that stalled, readings refused as a jump),
// the estimate's speed is uncertain, and one precise follower reading set it on its own. On 6 Dec (277 s) his readings
// ran away at 5-7 degrees/s for half a second and snapped back, twice (most likely the head's reported angle standing
// still while it turned); after the first snap the estimate took the run up as a walk within three pictures and the
// camera swung a third of the picture away from him while he stood still (pressure test, 10 Dec). One bad box after a
// 0.2 s gap did the same at 6.8 degrees/s. For CAUTIOUS_S after such a gap the follower's readings count as CAUTIOUS_BH
// body heights of noise, so it takes several of them, agreeing, to set his speed again, and the quick speed starts
// again from the readings after the gap. A gap is GAP_S: three or more of the follower's pictures in a row missing or
// refused at 26-30 a second (not two: at 30 a second that is 0.1 s to the rounding, and one picture in five on someone
// else opened the window again and again), or two and a half of its usual intervals when it runs slower than about 20 a
// second. Detector looks always come with gaps between them and keep their own noise (MEAS_DET).
// (Measured with the closed loop on the 29 Nov and 6 Dec recordings: 0.06-0.08 body heights still let the 277 s swing
// through, 0.12-0.2 stop it and two bad boxes after a gap; a window of 0.1-0.15 s is too short for the 277 s runs.)
static const double GAP_S = 0.12;
static const double CAUTIOUS_S = 0.2;
static const float CAUTIOUS_BH = 0.15f;
// His speed is never taken above V_MAX_BH body heights a second, whatever the readings say. A brisk walk is 1.5 m/s,
// 0.9 of his height a second; on the 29 Nov and 6 Dec sermons his pace over a second was at most 1.0 of his height a
// second 999 times in 1000 (1.3 at the very most) and over a quarter second 1.5 (1.9 at most); the speeds that
// glitches and false detections made up were 2.2-3. The body box is what is seen of him: at waist level (head to waist,
// 0.55 of his height) two boxes a second are still 1.1 heights, 1.9 m/s for a 1.7 m man, above his pace 999 times in
// 1000. The box height for this is held up for BODY_HOLD_S when it shrinks (he bends, the lectern hides his legs), so
// the limit does not drop with it.
static const float V_MAX_BH = 2.0f;
static const float BODY_HOLD_S = 10.0f;
// Without a reading for this long his place is held and his speeds are reported as 0
static const float HOLD_S = 0.5f;

float camera_geometry::pan_of(float x_px) const
{
	return std::atan((x_px - 0.5f * width) / f_px) / RAD;
}
float camera_geometry::tilt_of(float y_px) const
{
	return -std::atan((y_px - 0.5f * height) / (f_px * tilt_k)) / RAD;
}
float camera_geometry::x_of(float pan_deg) const
{
	return 0.5f * width + f_px * std::tan(pan_deg * RAD);
}
float camera_geometry::y_of(float tilt_deg) const
{
	return 0.5f * height - f_px * tilt_k * std::tan(tilt_deg * RAD);
}
float camera_geometry::width_deg() const
{
	return 2.0f * std::atan(0.5f * width / f_px) / RAD;
}
float camera_geometry::height_deg() const
{
	return 2.0f * std::atan(0.5f * height / (f_px * tilt_k)) / RAD;
}
float camera_geometry::deg_per_px() const
{
	return 1.0f / (f_px * RAD);
}

void head_history::add(const sample &s)
{
	if (!buf.empty() && s.t <= buf.back().t)
		return; // out of order or repeated: the newest wins
	// The first report after a spell without them: the head's path across the spell is the one worked out from the
	// speeds sent (set_ahead), put right by what it missed here, a little more the later (not a straight line from
	// the report before: the camera sped up or slowed down in it, 6.6 degrees in 0.93 s on 20 Dec 2026)
	if (!buf.empty() && s.t - buf.back().t > GAP_S && ahead.size() >= 2 && s.t <= ahead.back().t + 0.1) {
		const double t0 = buf.back().t;
		float mp = 0.0f, mt = 0.0f;
		if (at(s.t, mp, mt)) {
			const float dp = s.pan - mp, dt = s.tilt - mt;
			for (const sample &a : ahead) {
				if (a.t <= t0 || a.t >= s.t)
					continue;
				const float u = (float)((a.t - t0) / (s.t - t0));
				sample b = a;
				b.pan += dp * u;
				b.tilt += dt * u;
				b.worked_out = true;
				buf.push_back(b);
			}
		}
	}
	buf.push_back(s);
	ahead.clear(); // (worked out from the report before this one)
	// keep about 4 s
	size_t drop = 0;
	while (drop < buf.size() && s.t - buf[drop].t > 4.0)
		drop++;
	if (drop > 0 && buf.size() - drop >= 2)
		buf.erase(buf.begin(), buf.begin() + (long)drop);
}

bool head_history::latest(sample &s) const
{
	if (buf.empty())
		return false;
	s = buf.back();
	return true;
}

bool head_history::at(double t, float &pan, float &tilt) const
{
	if (buf.empty())
		return false;
	if (t >= buf.back().t) {
		if (ahead.size() >= 2 && t <= ahead.back().t) {
			// along the path worked out from the speeds sent (it starts at the newest report)
			size_t lo = 0, hi = ahead.size() - 1;
			while (hi - lo > 1) {
				const size_t mid = (lo + hi) / 2;
				if (ahead[mid].t <= t)
					lo = mid;
				else
					hi = mid;
			}
			const sample &a = ahead[lo], &b = ahead[hi];
			const float u = b.t > a.t ? (float)((t - a.t) / (b.t - a.t)) : 1.0f;
			pan = a.pan + (b.pan - a.pan) * u;
			tilt = a.tilt + (b.tilt - a.tilt) * u;
			return true;
		}
		const sample &b = ahead.size() >= 2 ? ahead.back() : buf.back();
		const float dt = (float)std::min(0.25, t - b.t);
		pan = b.pan + b.vpan * dt;
		tilt = b.tilt + b.vtilt * dt;
		return true;
	}
	if (t <= buf.front().t) {
		pan = buf.front().pan;
		tilt = buf.front().tilt;
		return t > buf.front().t - 0.5; // a little before the history began is still the same place
	}
	// binary search for the pair around t
	size_t lo = 0, hi = buf.size() - 1;
	while (hi - lo > 1) {
		const size_t mid = (lo + hi) / 2;
		if (buf[mid].t <= t)
			lo = mid;
		else
			hi = mid;
	}
	const sample &a = buf[lo], &b = buf[hi];
	const float u = (float)((t - a.t) / (b.t - a.t));
	pan = a.pan + (b.pan - a.pan) * u;
	tilt = a.tilt + (b.tilt - a.tilt) * u;
	return true;
}

bool head_history::spanned(double t) const
{
	if (buf.size() < 2 || t <= buf.front().t || t >= buf.back().t)
		return false;
	const auto b = std::upper_bound(buf.begin(), buf.end(), t, [](double v, const sample &x) { return v < x.t; });
	return b != buf.begin() && b->t - (b - 1)->t > GAP_S;
}

bool head_history::known(double t_from, double t_to) const
{
	if (buf.empty() || t_from < buf.front().t - 0.5 || t_to > buf.back().t + GAP_S)
		return false;
	for (size_t i = 1; i < buf.size(); i++)
		if ((buf[i].t - buf[i - 1].t > GAP_S || buf[i].worked_out || buf[i - 1].worked_out) &&
		    buf[i - 1].t < t_to && buf[i].t > t_from)
			return false;
	return true;
}

// Least-squares slope of the angles over time (degrees per second); false with fewer than min_n points.
template<class V> static bool lsq_slope(const V &pts, size_t min_n, float &slope)
{
	if (pts.size() < min_n)
		return false;
	double st_ = 0, sp = 0, stt = 0, stp = 0;
	const double t0 = pts.front().t;
	for (const auto &r : pts) {
		const double x = r.t - t0;
		st_ += x;
		sp += r.p;
		stt += x * x;
		stp += x * r.p;
	}
	const double n = (double)pts.size();
	const double den = n * stt - st_ * st_;
	if (den <= 1e-9)
		return false;
	slope = (float)((n * stp - st_ * sp) / den);
	return true;
}

static void ax_init(stage_estimator::axis &a, float p, float r)
{
	a.p = p;
	a.v = 0.0f;
	a.pp = r * r;
	a.pv = 0.0f;
	a.vv = 0.0f;
}

static void ax_predict(stage_estimator::axis &a, float dt, float q)
{
	a.p += a.v * dt;
	const float dt2 = dt * dt;
	a.pp += dt * (2.0f * a.pv + dt * a.vv) + q * q * dt2 * dt2 * 0.25f;
	a.pv += dt * a.vv + q * q * dt2 * dt * 0.5f;
	a.vv += q * q * dt2;
}

static void ax_update(stage_estimator::axis &a, float z, float r)
{
	const float s = a.pp + r * r;
	const float kp = a.pp / s, kv = a.pv / s;
	const float y = z - a.p;
	a.p += kp * y;
	a.v += kv * y;
	const float pp = a.pp, pv = a.pv;
	a.pp = (1.0f - kp) * pp;
	a.pv = (1.0f - kp) * pv;
	a.vv -= kv * pv;
}

bool stage_estimator::update(const measurement &m, const camera_geometry &g, const head_history &h)
{
	head_history::sample newest;
	const double tc = m.t_arrival - g.video_delay;
	const bool ahead_of_reports = h.latest(newest) && tc > newest.t;
	if (!pend.empty() && !ahead_of_reports)
		refresh(h);
	// (one the head's path does not reach is not placed now, nor later)
	if (ahead_of_reports && (tc - newest.t <= 0.25 || h.modelled(tc))) {
		if (pend.size() >= PEND_MAX)
			pend.clear(); // a long spell: what was placed stays
		if (pend.empty())
			base = save();
		pend.push_back({m, g});
	}
	return place(m, g, h);
}

void stage_estimator::refresh(const head_history &h)
{
	if (pend.empty())
		return;
	head_history::sample newest;
	if (!h.latest(newest))
		return;
	std::vector<pending_s> todo;
	todo.swap(pend);
	const int resets_now = resets; // (a count of what happened: it does not go back)
	load(base);
	for (const auto &p : todo) {
		if (p.m.t_arrival - p.g.video_delay > newest.t) {
			if (pend.empty())
				base = save();
			pend.push_back(p);
		}
		place(p.m, p.g, h);
	}
	resets = std::max(resets, resets_now);
}

bool stage_estimator::place(const measurement &m, const camera_geometry &g, const head_history &h)
{
	if (!g.valid() || !(m.body_h > 1.0f))
		return false;
	// (a measurement that is not a number passed every test here, each a comparison, and stayed in the estimate)
	if (!std::isfinite(m.x) || !std::isfinite(m.y_head_top) || !std::isfinite(m.body_h) ||
	    !std::isfinite(m.y_eyes) || !std::isfinite(m.t_arrival))
		return false;
	const double tc = m.t_arrival - g.video_delay;
	float hp, ht;
	if (!h.at(tc, hp, ht))
		return false;
	// A picture taken more than a quarter second after the head's newest report (its reports stopped: a Wi-Fi spell)
	// is placed with the head's path worked out from the speeds sent to it (head_history::set_ahead), and placed again
	// when the reports come (refresh). Without that path it is not placed: where the camera pointed is not known (the
	// angle held at the newest report made him seem to slow down while he walked, and the camera was sent back the
	// wrong way when the reports returned); nor in a spell that the history only spans with a straight line.
	head_history::sample newest;
	if ((h.latest(newest) && tc - newest.t > 0.25 && !h.modelled(tc)) || h.spanned(tc))
		return false;
	const float zp = hp + g.pan_of(m.x);
	const float zt = ht + g.tilt_of(m.y_head_top);
	const float body = m.body_h * g.deg_per_px();
	const float rp = (m.precise ? MEAS_FOL : MEAS_DET) * body;
	const float rt = MEAS_TILT * body;
	if (m.precise) {
		// the follower's usual interval between pictures (quick to come down, slow to go up: dropped pictures are
		// not its rate), for what is a gap in its readings
		const float di = (float)(tc - t_last_fol);
		if (di > 1e-4f && di < 0.5f)
			fol_dt = fol_dt <= 0.0f ? di : fol_dt + (di < fol_dt ? 0.3f : 0.02f) * (di - fol_dt);
		t_last_fol = tc;
	}
	if (!st.valid) {
		st = state();
		st.valid = true;
		st.t = tc;
		ax_init(st.pan, zp, rp);
		ax_init(st.tilt, zt, rt);
		st.body_deg = body;
		st.t_last_meas = tc;
		jumps = 0;
		recent.clear();
		pace_pts.clear();
		body_hold = body;
		cautious_until = -1e18;
	} else {
		if (tc < st.t - 1e-4)
			return false; // a picture older than the estimate (a detector look while the follower runs)
		const float dt = (float)std::min(1.0, tc - st.t);
		axis p = st.pan, t = st.tilt;
		ax_predict(p, dt, ACC_BH * st.body_deg);
		ax_predict(t, dt, ACC_BH_TILT * st.body_deg);
		const float gate = std::max(JUMP_MIN_BH * st.body_deg,
					    std::min(JUMP_BH * st.body_deg, 4.0f * std::sqrt(p.pp + rp * rp)));
		// (while a jump waits to be confirmed the estimate's uncertainty grows, and with it the gate: a measurement
		// nearer the jump's place than the estimate's still belongs to the jump)
		const float d = std::fabs(zp - p.p);
		if (d > gate || (jumps > 0 && std::fabs(zp - jump_p) < d)) {
			// not used, and never read as a speed
			if (jumps == 0 || std::fabs(zp - jump_p) > JUMP_SAME_BH * st.body_deg) {
				jumps = 1;
				jump_t0 = tc;
				jump_p = zp;
				return false;
			}
			jump_p += 0.5f * (zp - jump_p);
			if (++jumps < JUMPS_TO_RESET || tc - jump_t0 < JUMP_CONFIRM_S)
				return false;
			// it really is somewhere else now (the follower was restarted on him, say): start again there
			ax_init(p, zp, rp);
			ax_init(t, zt, rt);
			recent.clear();
			pace_pts.clear();
			resets++;
		}
		jumps = 0;
		float rp_use = rp;
		if (m.precise) {
			if (tc - st.t_last_meas > std::max(GAP_S, 2.5 * fol_dt)) {
				cautious_until = tc + CAUTIOUS_S; // the first reading after a gap: see CAUTIOUS_S
				recent.clear();
			}
			if (tc < cautious_until)
				rp_use = std::max(rp, CAUTIOUS_BH * body);
		}
		ax_update(p, zp, rp_use);
		ax_update(t, zt, rt);
		st.pan = p;
		st.tilt = t;
		st.t = tc;
		st.t_last_meas = tc;
		st.body_deg += 0.2f * (body - st.body_deg);
		body_hold =
			std::max(st.body_deg, body_hold + (st.body_deg - body_hold) * std::min(1.0f, dt / BODY_HOLD_S));
	}
	// quick speed: least-squares slope of the raw angles over the last 0.25 s
	recent.push_back({tc, zp});
	while (!recent.empty() && tc - recent.front().t > 0.25)
		recent.erase(recent.begin());
	if (!lsq_slope(recent, 3, st.vpan_quick))
		st.vpan_quick = st.pan.v;
	// his pace: the same over the last second. A walking body speeds up and slows down with every step (1-4 degrees/s
	// within one walk on the 6 Dec sermon); over a second the steps average out, and the camera follows that.
	pace_pts.push_back({tc, zp});
	while (!pace_pts.empty() && tc - pace_pts.front().t > PACE_S)
		pace_pts.erase(pace_pts.begin());
	if (pace_pts.back().t - pace_pts.front().t < 0.3 || !lsq_slope(pace_pts, 5, st.vpan_pace))
		st.vpan_pace = st.pan.v; // too little of his walk seen yet
	const float vmax = V_MAX_BH * body_hold;
	st.pan.v = std::max(-vmax, std::min(vmax, st.pan.v));
	st.vpan_quick = std::max(-vmax, std::min(vmax, st.vpan_quick));
	st.vpan_pace = std::max(-vmax, std::min(vmax, st.vpan_pace));
	st.head_top_deg = st.tilt.p;
	if (m.eyes_known) {
		const float ze = ht + g.tilt_of(m.y_eyes);
		st.eye_deg = st.eye_known ? st.eye_deg + 0.3f * (ze - st.eye_deg) : ze;
		st.eye_known = true;
	}
	return true;
}

bool stage_estimator::predict(double t, float &pan, float &vpan, float &tilt, float &vtilt) const
{
	if (!st.valid)
		return false;
	// Moved forward with his speed for up to 0.5 s without a new picture; after that where he is is held, and so is
	// the speed reported: 0. (The place used to stop moving at 0.5 s while the speed stayed until the estimate
	// expired, and the law's feed-forward kept the camera turning past him through a gap in the pictures:
	// independent audit, 1 Dec. Gaps up to 0.5 s, as between slow detector looks, are as before.)
	const float dt_raw = std::max(0.0f, (float)(t - st.t));
	const float dt = std::min(HOLD_S, dt_raw);
	const bool held = dt_raw > HOLD_S;
	pan = st.pan.p + st.pan.v * dt;
	vpan = held ? 0.0f : st.pan.v;
	tilt = st.tilt.p + st.tilt.v * dt;
	vtilt = held ? 0.0f : st.tilt.v;
	return true;
}

void stage_estimator::expire(double t_now, double max_age)
{
	if (st.valid && t_now - st.t_last_meas > max_age)
		st.valid = false;
}

} // namespace x70
