#include "x70-v2.hpp"
#include <obs-module.h>
#include <util/platform.h>
#include <algorithm>
#include <cmath>
#include "plugin-macros.generated.h"

static const float RADF = 3.14159265f / 180.0f;

x70v2_state::~x70v2_state()
{
	if (solver.joinable())
		solver.join();
}

void x70v2_state::apply(const x70v2_settings &s, uint32_t w, uint32_t h)
{
	if (s.f_per_width != set.f_per_width)
		zoom_factor = 1.0f; // a new calibration: the zoom it was made at is the reference again
	set = s;
	if (w > 0 && h > 0) {
		width = w;
		height = h;
	}
	x70::law_settings ls;
	if (set.feel == "calm")
		x70::feel_calm(ls);
	else if (set.feel == "lively")
		x70::feel_lively(ls);
	else
		x70::feel_normal(ls);
	ls.comfort = set.comfort;
	ls.frame_x = set.frame_x;
	ls.headroom = set.head_y; // the law's "headroom" is the place of the tracked head point (middle of the face)
	ls.lead = set.lead;
	ls.pan_only = set.pan_only;
	ls.tilt_locked = set.tilt_locked;
	ls.pursuit = set.pursuit;
	law.set = ls;
	geom.width = (float)width;
	geom.height = (float)height;
	geom.f_px = set.f_per_width > 0.0f ? set.f_per_width * (float)width * zoom_factor : 0.0f;
	geom.video_delay = set.delay;
	cal.width = (float)width;
}

void x70v2_state::frame(double t, bool ok, float dx, float dy, float conf)
{
	gm_recent.push_back({t, ok ? dx : 0.0f, ok ? dy : 0.0f, ok ? conf : 0.0f});
	while (!gm_recent.empty() && t - gm_recent.front().t > 3.0)
		gm_recent.erase(gm_recent.begin());
	if (cal.active())
		cal.add_picture(t, ok ? dx : 0.0f, ok ? dy : 0.0f, ok ? conf : 0.0f);
}

bool x70v2_state::camera_shift(double t_from, double t_to, float &dx, float &dy) const
{
	if (!geom.valid())
		return false;
	float p1, t1, p2, t2;
	if (!hist.at(t_from - geom.video_delay, p1, t1) || !hist.at(t_to - geom.video_delay, p2, t2))
		return false;
	// the camera turns right: the picture's content slides left; it tilts up: the content slides down
	dx = -geom.f_px * std::tan((p2 - p1) * RADF);
	dy = geom.f_px * std::tan((t2 - t1) * RADF);
	return true;
}

// Does the picture follow the head? With the switcher's program feed, the picture is another camera's whenever the
// X70 is off air: the head turns and nothing slides. Then tracking holds (10 s, doubling to a minute while it
// repeats) instead of steering the X70 by someone else's picture. While it does follow, the same comparison measures
// a zoom made since the calibration and keeps the degrees per pixel right.
void x70v2_state::check_picture_follows(double now, float second)
{
	if (notlive_left > 0.0f)
		notlive_left = std::max(0.0f, notlive_left - second);
	if (now - check_t < 0.5 || gm_recent.size() < 4 || !geom.valid())
		return;
	check_t = now;
	double expected = 0.0, measured = 0.0;
	for (size_t i = 1; i < gm_recent.size(); i++) {
		if (now - gm_recent[i].t > 1.0)
			continue;
		float p1, t1, p2, t2;
		if (!hist.at(gm_recent[i - 1].t - geom.video_delay, p1, t1) ||
		    !hist.at(gm_recent[i].t - geom.video_delay, p2, t2))
			continue;
		const double e = -geom.f_px * std::tan((p2 - p1) * RADF);
		if (gm_recent[i].conf < 0.6f)
			continue;
		expected += std::fabs(e);
		measured += gm_recent[i].dx * (e >= 0 ? 1.0 : -1.0);
	}
	if (expected < 0.03 * width)
		return; // the camera hardly turned: nothing to judge
	const double ratio = measured / expected;
	if (set.program_feed) {
		if (ratio < 0.3) {
			notlive_t += 0.5f;
		} else {
			notlive_t = std::max(0.0f, notlive_t - 0.5f);
			if (ratio > 0.6)
				notlive_next = 0.0f; // it followed: the next hold starts short again
		}
		if (notlive_t >= 1.5f) {
			notlive_t = 0.0f;
			notlive_left = notlive_next > 0.0f ? notlive_next : 10.0f;
			notlive_next = std::min(60.0f, 2.0f * notlive_left);
			minute_notlive++;
			blog(LOG_INFO,
			     "X70: the picture does not follow the head (is the X70 on air in this picture?): tracking holds for %.0f s",
			     notlive_left);
		}
	}
	// a zoom since the calibration: the picture slides more (or less) per degree than it did
	if (expected > 0.05 * width && ratio > 0.7 && ratio < 1.4) {
		const float before = zoom_factor;
		zoom_factor = std::max(0.5f, std::min(2.0f, zoom_factor * (float)std::pow(ratio, 0.25)));
		geom.f_px = set.f_per_width * (float)width * zoom_factor;
		if (std::fabs(std::log(zoom_factor / before)) > 0.0 && std::fabs(zoom_factor - 1.0f) > 0.1f &&
		    std::fabs(before - 1.0f) <= 0.1f)
			blog(LOG_INFO,
			     "X70: the picture is %.0f%% %s than at the calibration (zoomed?): tracking adjusted; calibrate again "
			     "when convenient",
			     100.0f * std::fabs(zoom_factor - 1.0f), zoom_factor > 1.0f ? "narrower" : "wider");
	}
}

bool x70v2_state::tick(double now, float second, ptz_backend *dev, presenter_tracker &pt, bool head_cut, bool following,
		       bool paused, bool &save_calibration)
{
	save_calibration = false;
	out.active = false;
	out.calibrating = cal.active() || solving;
	if (!dev || dev->protocol() < 2)
		return false;
	std::vector<ptz_backend::head_report> reps;
	dev->take_reports(reps);
	for (const auto &r : reps) {
		hist.add({r.t, r.pan, r.tilt, r.vpan, r.vtilt});
		if (cal.active())
			cal.add_head(r.t, r.pan, r.tilt);
		minute_reports++;
	}
	if (!reps.empty() && (reps.back().flags & 3) != 3) {
		static bool said = false;
		if (!said)
			blog(LOG_WARNING,
			     "X70: the head does not know its gear ratios yet (guided setup on the head's page): "
			     "tracking in degrees is not possible until then");
		said = true;
		return false;
	}

	// ---- camera calibration
	if (want_calibration && !cal.active() && !solving) {
		want_calibration = false;
		const int h0 = dev->head_state(0), h1 = dev->head_state(1);
		if ((h0 != 0 && h0 != 3) || (h1 != 0 && h1 != 3)) {
			blog(LOG_WARNING,
			     "X70 calibration: not started, the head is not free (tracking blocked, joystick in hand, "
			     "motors off or going to a preset)");
		} else {
			cal.width = (float)width;
			cal.begin(now);
			blog(LOG_INFO,
			     "X70 calibration: started (the camera moves a few degrees and comes back, about 10 s)");
		}
	}
	if (cal.active()) {
		const int h0 = dev->head_state(0), h1 = dev->head_state(1);
		float vp = 0.0f, vt = 0.0f;
		if ((h0 != 0 && h0 != 3) || (h1 != 0 && h1 != 3)) {
			cal.end();
			blog(LOG_WARNING,
			     "X70 calibration: stopped, the head was taken over (joystick, blocked, motors off)");
		} else if (!cal.script(now - cal.started_at(), vp, vt)) {
			cal.end();
			solving = true;
			solved = false;
			if (solver.joinable())
				solver.join();
			solver = std::thread([this]() {
				result = cal.solve();
				solved = true;
			});
			vp = vt = 0.0f;
		}
		dev->set_profile(8.0f, 14.0f, 60.0f);
		dev->set_speed_deg(vp, vt);
		out.active = out.calibrating = true;
		return true;
	}
	if (solving) {
		if (!solved) {
			dev->set_speed_deg(0.0f, 0.0f);
			out.active = out.calibrating = true;
			return true;
		}
		solver.join();
		solving = false;
		solved = false;
		blog(result.ok ? LOG_INFO : LOG_WARNING, "X70 calibration: %s", result.message.c_str());
		if (result.ok) {
			x70v2_settings s2 = set;
			s2.f_per_width = result.f_px / (float)width;
			s2.delay = result.delay;
			s2.back_pan = result.backlash_pan;
			s2.back_tilt = result.backlash_tilt;
			apply(s2, width, height);
			est.reset();
			law.reset();
			save_calibration = true;
		}
	}
	if (!geom.valid())
		return false; // not calibrated: the older law keeps driving (with the head's exact-speed command)

	// ---- the presenter on the stage
	std::vector<presenter_tracker::measurement> ms;
	pt.take_measurements(ms);
	for (const auto &m : ms) {
		x70::stage_estimator::measurement em;
		em.t_arrival = m.t;
		em.x = m.x;
		em.y_head_top = m.y_head; // the tracked head point: the middle of the face
		em.body_h = m.body_h;
		em.precise = m.precise;
		if (est.update(em, geom, hist))
			minute_meas++;
	}
	est.expire(now, 1.5);
	check_picture_follows(now, second);

	// ---- the operator
	const int h0 = dev->head_state(0), h1 = dev->head_state(1);
	const bool held = h0 == 1 || h0 == 2 || h0 == 4 || h0 == 5 || h1 == 1 || h1 == 2 || h1 == 4 || h1 == 5 ||
			  notlive_left > 0.0f || paused;
	x70::law_input in;
	in.t = now;
	float p = 0, vp = 0, hh = 0, vh = 0;
	const presenter_tracker::state_e ps = pt.state();
	const bool seen = ps == presenter_tracker::st_locked || ps == presenter_tracker::st_coast;
	in.found = seen && est.predict(now, p, vp, hh, vh);
	in.subj_pan = p;
	in.subj_vpan = vp;
	in.subj_head = hh;
	in.subj_vtilt = vh;
	in.subj_vpan_quick = est.get().vpan_quick;
	in.subj_age = (float)std::max(0.0, now - est.get().t);
	in.body_deg = est.get().body_deg;
	x70::head_history::sample hs;
	if (hist.latest(hs)) {
		const float age = (float)std::min(0.25, std::max(0.0, now - hs.t));
		in.cam_pan = hs.pan + hs.vpan * age;
		in.cam_tilt = hs.tilt + hs.vtilt * age;
		in.cam_vpan = hs.vpan;
		in.cam_vtilt = hs.vtilt;
	}
	in.width_deg = geom.width_deg();
	in.height_deg = geom.height_deg();
	in.frame_x_deg = geom.pan_of(set.frame_x * (float)width);
	in.head_y_deg = geom.tilt_of(set.head_y * (float)height);
	in.head_cut = head_cut;
	in.obeyed = !held;
	in.precise = following;
	out.law = law.step(in, second);
	// the head has one profile for both axes: the pan limits (tilt asks for small, slow moves only)
	dev->set_profile(out.law.pan_lim.accel, out.law.pan_lim.decel, out.law.pan_lim.jerk);
	dev->set_speed_deg(held ? 0.0f : out.law.vpan, (held || set.pan_only) ? 0.0f : out.law.vtilt);

	out.active = true;
	out.found = in.found;
	out.held = held;
	out.subj_pan = p;
	out.subj_vpan = vp;
	out.subj_head = hh;
	out.body_deg = in.body_deg;
	out.cam_pan = in.cam_pan;
	out.cam_tilt = in.cam_tilt;
	out.cam_vpan = in.cam_vpan;
	out.cam_vtilt = in.cam_vtilt;
	stats(second, in, in.found);
	return true;
}

// One line a minute in the OBS log ("X70-STATS2"), with the stream numbers of docs/AUDIT.md: how much of the camera's
// travel happens while he moves, how often it moves while he stands, its lag behind him, back-and-forth, how far off
// the framing point he is, tilt moves; and the link's health.
void x70v2_state::stats(float second, const x70::law_input &in, bool found)
{
	const float W = std::max(0.5f, in.width_deg);
	sample_s smp;
	smp.vs = found ? in.subj_vpan : 0.0f;
	smp.vc = in.cam_vpan;
	smp.vct = in.cam_vtilt;
	smp.off = found ? std::fabs(out.law.err_pan) / W : -1.0f;
	minute.push_back(smp);
	minute_t += second;
	if (found)
		minute_body = in.body_deg;
	const int mi = (int)out.law.pmode;
	if (mi >= 0 && mi < 5)
		minute_mode_t[mi] += second;
	if (minute_t < 60.0f)
		return;
	const float bh = std::max(0.2f, minute_body);
	const size_t n = minute.size();
	double tw = 0, tt = 0;
	long still = 0, still_mv = 0;
	int rev = 0, last_sign = 0, tilt_moves = 0;
	size_t last_i = 0;
	bool tilt_was = false;
	std::vector<float> offs;
	for (size_t i = 0; i < n; i++) {
		const sample_s &q = minute[i];
		const float vs = std::fabs(q.vs), vc = std::fabs(q.vc);
		tt += vc;
		if (vs > 0.15f * bh)
			tw += vc;
		if (vs < 0.08f * bh) {
			still++;
			still_mv += vc > 0.02f * bh;
		}
		const int sg = q.vc > 0.02f * bh ? 1 : (q.vc < -0.02f * bh ? -1 : 0);
		if (sg != 0) {
			if (last_sign != 0 && sg != last_sign && (float)(i - last_i) * minute_t / (float)n < 2.0f)
				rev++;
			last_sign = sg;
			last_i = i;
		}
		const bool tm = std::fabs(q.vct) > 0.02f * bh;
		tilt_moves += tm && !tilt_was;
		tilt_was = tm;
		if (q.off >= 0.0f)
			offs.push_back(q.off);
	}
	std::sort(offs.begin(), offs.end());
	const float off99 = offs.empty() ? 0.0f : offs[(size_t)(0.99 * (offs.size() - 1))];
	// lag: best correlation of his speed and the camera's over 0-4 s
	float lag = 0.0f;
	{
		const double dt = minute_t / (double)n;
		double best = -2;
		for (int L = 0; L * dt <= 4.0; L += std::max(1, (int)std::round(0.1 / dt))) {
			double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
			long c = 0;
			for (size_t i = 0; i + L < n; i++) {
				const double a = minute[i].vs, b = minute[i + L].vc;
				sa += a;
				sb += b;
				saa += a * a;
				sbb += b * b;
				sab += a * b;
				c++;
			}
			if (c < 30)
				break;
			const double va = saa / c - (sa / c) * (sa / c), vb = sbb / c - (sb / c) * (sb / c);
			const double r = (va > 1e-9 && vb > 1e-9) ? (sab / c - (sa / c) * (sb / c)) / std::sqrt(va * vb)
								  : -2;
			if (r > best) {
				best = r;
				lag = (float)(L * dt);
			}
		}
	}
	blog(LOG_INFO,
	     "X70-STATS2 secs=%.0f travel_while_moving=%.0f%% moving_while_still=%.1f%% lag_s=%.2f reversals_per_min=%.1f "
	     "off_p99=%.1f%% tilt_moves=%d rest=%.0f%% follow=%.0f%% hold=%.0f%% reframe=%.0f%% notlive=%d reports_per_s=%.0f "
	     "meas_per_s=%.0f picture_deg=%.1f zoom=%.2f delay_ms=%.0f feel=%s box=%.0f%%",
	     minute_t, tt > 0 ? 100.0 * tw / tt : 100.0, still ? 100.0 * still_mv / still : 0.0, lag,
	     rev * 60.0f / minute_t, 100.0f * off99, tilt_moves, 100.0f * minute_mode_t[0] / minute_t,
	     100.0f * minute_mode_t[1] / minute_t, 100.0f * minute_mode_t[2] / minute_t,
	     100.0f * minute_mode_t[3] / minute_t, minute_notlive, minute_reports / minute_t, minute_meas / minute_t,
	     geom.width_deg(), zoom_factor, 1000.0f * geom.video_delay, set.feel.c_str(), 200.0f * set.comfort);
	minute.clear();
	minute_t = 0.0f;
	minute_reports = minute_meas = minute_notlive = 0;
	for (float &m : minute_mode_t)
		m = 0.0f;
}
