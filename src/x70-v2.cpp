#include "x70-v2.hpp"
#include <obs-module.h>
#include <util/platform.h>
#include <algorithm>
#include <cmath>
#include <ctime>
#include "plugin-macros.generated.h"
#ifndef X70_BUILD
#define X70_BUILD 0
#endif

static const float RADF = 3.14159265f / 180.0f;

x70v2_state::~x70v2_state()
{
	if (solver.joinable())
		solver.join();
	if (session)
		fclose(session);
	if (cpu_info)
		os_cpu_usage_info_destroy((os_cpu_usage_info_t *)cpu_info);
}

void x70v2_state::apply(const x70v2_settings &s, uint32_t w, uint32_t h)
{
	if (s.f_per_width != set.f_per_width)
		zoom_factor = 1.0f; // a new calibration: the zoom it was made at is the reference again
	if (set.f_per_width <= 0.0f && s.f_per_width > 0.0f && s.cal_source == "button")
		delay_known = play_known = true; // the button's calibration, stored: all measured
	set = s;
	if (set.delay < x70::VIDEO_DELAY_MIN) {
		// a delay no picture can have (stored while the camera link was out of step, 29 Nov): measured again
		if (!stored_delay_warned)
			blog(LOG_WARNING,
			     "X70: the stored video delay (%.0f ms) cannot be right (a picture takes at least %.0f ms from "
			     "the lens to OBS); measuring it again from the camera's movement",
			     1000.0 * set.delay, 1000.0 * x70::VIDEO_DELAY_MIN);
		stored_delay_warned = true;
		set.delay = 0.12f; // a usual lens-to-OBS delay, until it is measured
		delay_known = false;
	}
	if (w > 0 && h > 0) {
		width = w;
		height = h;
	}
	x70::law_settings ls;
	if (set.feel == "calm")
		x70::feel_calm(ls);
	else if (set.feel == "predictive")
		x70::feel_predictive(ls);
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
	cal.width = autocal.width = (float)width;
	if (!set.session_log && session) {
		fclose(session);
		session = nullptr;
	}
}

void x70v2_state::frame(double t, bool ok, float dx, float dy, float conf)
{
	gm_recent.push_back({t, ok ? dx : 0.0f, ok ? dy : 0.0f, ok ? conf : 0.0f});
	while (!gm_recent.empty() && t - gm_recent.front().t > 20.0)
		gm_recent.pop_front();
	if (cal.active())
		cal.add_picture(t, ok ? dx : 0.0f, ok ? dy : 0.0f, ok ? conf : 0.0f);
	out.gm_dx = ok ? dx : 0.0f;
	out.gm_conf = ok ? conf : 0.0f;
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
// repeats) instead of steering the X70 by someone else's picture. Judged every tick on the last second: once the lens
// has turned 6 % of the picture width with the background sliding less than a third of that, it holds at once (a
// wrong picture feeds itself: the head turns, he seems to run, the head turns faster, so waiting costs degrees).
// The lens angle comes through the gears' play, so a turn-round does not look like a picture that stays put. While
// it does follow, the same comparison measures a zoom made since the calibration and keeps the degrees per pixel
// right.
void x70v2_state::check_picture_follows(double now, float second)
{
	if ((int)source_on_air != last_on_air) {
		blog(LOG_INFO, "%s",
		     source_on_air
			     ? "X70: the tracker watches a source that is on air in OBS. If it is the switcher's "
			       "program, tracking holds while another camera is on air (the picture does not follow "
			       "the head then)."
			     : "X70: the tracker watches a source that is not on air in OBS: the X70's own feed. It "
			       "keeps tracking whatever the switcher shows.");
		last_on_air = (int)source_on_air;
		if (!source_on_air)
			notlive_left = 0.0f;
	}
	if (notlive_left > 0.0f)
		notlive_left = std::max(0.0f, notlive_left - second);
	notlive_t = std::max(0.0f, notlive_t - second);
	if (gm_recent.size() < 4 || !geom.valid())
		return;
	// how far the background should have slid with the lens (e) and how far it did (m), over the last second (a quick
	// turn) and the last 3 s (a slow drift)
	double e1 = 0.0, m1 = 0.0, e3 = 0.0, m3 = 0.0;
	double e1_min = 1e30, e1_max = 0.0; // per picture, last second: a steady turn has them close together
	int e1_sign = 0;
	bool e1_one_way = true;
	for (size_t i = gm_recent.size() - 1; i >= 1; i--) {
		if (now - gm_recent[i].t > 3.0)
			break;
		float p1, t1, p2, t2;
		if (gm_recent[i].conf < 0.6f || !hist.at(gm_recent[i - 1].t - geom.video_delay, p1, t1) ||
		    !hist.at(gm_recent[i].t - geom.video_delay, p2, t2))
			continue;
		const double e = -geom.f_px * std::tan((p2 - p1) * RADF);
		const double m = gm_recent[i].dx * (e >= 0 ? 1.0 : -1.0);
		e3 += std::fabs(e);
		m3 += m;
		if (now - gm_recent[i].t <= 1.0) {
			e1 += std::fabs(e);
			m1 += m;
			e1_min = std::min(e1_min, std::fabs(e));
			e1_max = std::max(e1_max, std::fabs(e));
			const int sg = e > 0.0 ? 1 : (e < 0.0 ? -1 : 0);
			if (sg != 0 && e1_sign != 0 && sg != e1_sign)
				e1_one_way = false;
			if (sg != 0)
				e1_sign = sg;
		}
	}
	const double enough = 0.06 * width; // 6 % of the picture
	const bool quick = e1 >= enough && m1 < 0.3 * e1, slow = e3 >= enough && m3 < 0.3 * e3;
	if (quick || slow) {
		notlive_t = 12.5f;                           // no automatic calibration over this
		if (source_on_air && notlive_left <= 0.0f) { // the X70's own feed never holds for this
			notlive_left = notlive_next > 0.0f ? notlive_next : 10.0f;
			notlive_next = std::min(60.0f, 2.0f * notlive_left);
			minute_notlive++;
			const double e = quick ? e1 : e3, m = quick ? m1 : m3;
			blog(LOG_INFO,
			     "X70: the picture does not follow the head (the lens turned %.1f degrees in the last %s, the "
			     "picture slid %.0f%% of that: is the X70 on air in this picture?): tracking holds for %.0f s",
			     e / geom.f_px / RADF, quick ? "second" : "3 seconds", 100.0 * std::max(0.0, m / e),
			     notlive_left);
		}
		return;
	}
	if (e1 < 0.03 * width)
		return; // the camera hardly turned in the last second: nothing more to judge
	const double ratio = m1 / e1;
	if (ratio > 0.6)
		notlive_next = 0.0f; // it followed: the next hold starts short again
	// A zoom since the calibration: the picture slides more (or less) per degree than it did. Measured twice a second,
	// only once the delay and the gears' play are known, and only over a steady one-way turn (speeding up, slowing
	// down or turning round, a few milliseconds of delay error would read as a zoom); at most 2.5 % a step.
	const bool steady = e1_one_way && e1_max <= 1.5 * e1_min;
	if (delay_known && play_known && steady && now - check_t >= 0.5 && e1 > 0.05 * width && ratio > 0.7 &&
	    ratio < 1.4) {
		check_t = now;
		const float before = zoom_factor;
		const double step = std::pow(std::max(0.9, std::min(1.1, ratio)), 0.25);
		zoom_factor = std::max(0.5f, std::min(2.0f, zoom_factor * (float)step));
		geom.f_px = set.f_per_width * (float)width * zoom_factor;
		if (std::fabs(zoom_factor - 1.0f) > 0.1f && std::fabs(before - 1.0f) <= 0.1f)
			blog(LOG_INFO,
			     "X70: the picture is %.0f%% %s than at the calibration (zoomed?): tracking adjusted",
			     100.0f * std::fabs(zoom_factor - 1.0f), zoom_factor > 1.0f ? "narrower" : "wider");
	}
}

// Automatic calibration: whenever the last 12 s held enough turning of the head (joystick, a preset, tracking) and the
// background could be matched, fit the picture's movement to the head's. The fit is accepted only when the picture
// followed the head closely (the X70 was on air and nobody walked through), so an off-air camera or a busy stage
// simply gives no answer. Not calibrated yet: the first good answer is taken. Calibrated: answers refine it slowly,
// and a different answer (a zoom, a moved camera) is taken only after two agree.
void x70v2_state::start_auto_calibration(double now)
{
	if (notlive_t > 0.0f || notlive_left > 0.0f)
		auto_block_until = std::max(auto_block_until, now + 12.5); // not over another camera's picture
	if (solving || cal.active() || now < auto_block_until)
		return;
	// every 4 s until the picture width, delay and gear play are all known, then every 30 s
	const double every = geom.valid() && delay_known && play_known ? 30.0 : 4.0;
	if (now - auto_last_try < every)
		return;
	const double t0 = now - 12.0;
	double travel = 0.0;
	float last_pan = 0.0f;
	bool have = false;
	int n_head = 0;
	for (const auto &h : head_recent) {
		if (h.t < t0)
			continue;
		if (have)
			travel += std::fabs(h.pan - last_pan);
		last_pan = h.pan;
		have = true;
		n_head++;
	}
	int n_pic = 0, n_good = 0;
	for (const auto &g : gm_recent) {
		if (g.t < t0)
			continue;
		n_pic++;
		n_good += g.conf >= 0.6f;
	}
	if (travel < 2.0 || n_head < 100 || n_pic < 60 || n_good < 0.8 * n_pic)
		return;
	auto_last_try = now;
	auto_tries++;
	autocal.width = (float)width;
	autocal.known_delay = delay_known && geom.valid() && set.delay >= x70::VIDEO_DELAY_MIN ? set.delay : -1.0f;
	autocal.begin(now);
	for (const auto &h : head_recent)
		if (h.t >= t0)
			autocal.add_head(h.t, h.pan, h.tilt);
	for (const auto &g : gm_recent)
		if (g.t >= t0)
			autocal.add_picture(g.t, g.dx, g.dy, g.conf);
	autocal.end();
	solving = true;
	solved = false;
	solving_auto = true;
	if (solver.joinable())
		solver.join();
	solver = std::thread([this]() {
		result = autocal.solve();
		solved = true;
	});
}

static void push5(std::deque<float> &q, float v)
{
	q.push_back(v);
	while (q.size() > 5)
		q.pop_front();
}

static float median(const std::deque<float> &q, float none)
{
	if (q.empty())
		return none;
	std::vector<float> v(q.begin(), q.end());
	std::sort(v.begin(), v.end());
	return v[v.size() / 2];
}

void x70v2_state::finish_solve(bool &save_calibration)
{
	solver.join();
	solving = false;
	solved = false;
	if (!solving_auto) {
		blog(result.ok ? LOG_INFO : LOG_WARNING, "X70 calibration: %s", result.message.c_str());
		if (result.ok && result.delay_impossible)
			blog(LOG_WARNING,
			     "X70 calibration: the video delay came out at %.0f ms, which cannot be (a picture takes at least "
			     "%.0f ms from the lens to OBS): %s",
			     1000.0 * result.delay, 1000.0 * x70::VIDEO_DELAY_MIN,
			     delay_known ? "the delay in use is kept"
					 : "it will be measured from the camera's movement");
		if (result.ok) {
			x70v2_settings s2 = set;
			s2.f_per_width = result.f_px / (float)width;
			if (result.delay_measured)
				s2.delay = result.delay;
			s2.back_pan = result.backlash_pan;
			s2.back_tilt = result.backlash_tilt;
			s2.cal_source = "button";
			// the button's answer starts the automatic refinement afresh
			auto_f.assign(1, s2.f_per_width);
			if (result.delay_measured)
				auto_d.assign(1, s2.delay);
			auto_bp.assign(1, s2.back_pan);
			auto_bt.assign(1, s2.back_tilt);
			auto_pending_f = 0.0f;
			delay_known = delay_known || result.delay_measured;
			play_known = true;
			apply(s2, width, height);
			est.reset();
			law.reset();
			save_calibration = true;
		}
		return;
	}
	// automatic: only a close fit counts, and only the values the movement could tell apart are used
	blog(LOG_INFO,
	     "X70: automatic calibration try: %s fit %.2f%%, picture %.2f degrees wide, delay %.0f ms (%s), gear play "
	     "pan %.2f (%s) / tilt %.2f (%s) degrees",
	     result.ok && result.r2 >= 0.99f ? "accepted," : "not used,", 100.0 * result.r2,
	     result.f_px > 0.0f ? 2.0 * std::atan(0.5 * width / result.f_px) / RADF : 0.0, 1000.0 * result.delay,
	     result.delay_measured ? "measured" : (result.delay_impossible ? "impossible: not used" : "not measurable"),
	     result.backlash_pan, result.backlash_pan_measured ? "measured" : "not measurable", result.backlash_tilt,
	     result.backlash_tilt_measured ? "measured" : "not measurable");
	if (!result.ok || result.r2 < 0.99f) {
		auto_rejected++;
		return;
	}
	auto_accepted++;
	const float f_new = result.f_px / (float)width;
	char what[160];
	snprintf(what, sizeof what, "picture %.1f degrees wide%s%s", 2.0 * std::atan(0.5 / f_new) / RADF,
		 result.delay_measured ? "" : ", delay not measurable in this movement",
		 result.backlash_pan_measured ? "" : ", gear play not measurable in this movement");
	x70v2_settings s3 = set;
	bool big_change = false, width_waits = false;
	if (!geom.valid()) {
		auto_f.assign(1, f_new);
		auto_d.clear();
		auto_bp.clear();
		auto_bt.clear();
		big_change = true;
		blog(LOG_INFO, "X70: calibrated itself from the camera's movement: %s (%s)", result.message.c_str(),
		     what);
	} else {
		if (auto_f.empty()) // calibrated in an earlier session: the values in use are the reference
			auto_f.assign(1, geom.f_px / (float)width);
		if (auto_d.empty() && delay_known)
			auto_d.assign(1, set.delay);
		if (auto_bp.empty())
			auto_bp.assign(1, set.back_pan);
		if (auto_bt.empty())
			auto_bt.assign(1, set.back_tilt);
		const float f_now = geom.f_px / (float)width; // with any zoom measured since
		// (zoomed in, answers for the same picture scatter by up to 5 %: 8 % is the same width)
		if (std::fabs(f_new / f_now - 1.0f) < 0.08f) {
			auto_pending_f = 0.0f;
			push5(auto_f, f_new);
		} else if (auto_pending_f > 0.0f && std::fabs(f_new / auto_pending_f - 1.0f) < 0.08f) {
			// two answers in a row agree on a different picture width: a zoom or a moved camera
			auto_f.assign({auto_pending_f, f_new});
			auto_pending_f = 0.0f;
			big_change = true;
			blog(LOG_INFO,
			     "X70: the picture's width changed (zoom or a moved camera?): recalibrated itself: %s",
			     result.message.c_str());
		} else {
			// a single different answer: the width waits for a second one (the delay and the play are still taken:
			// a zoom does not change them, and on 29 Nov a good delay was thrown away here)
			auto_pending_f = f_new;
			width_waits = true;
		}
	}
	if (result.delay_measured) {
		push5(auto_d, result.delay);
		delay_known = true;
	}
	if (result.backlash_pan_measured) {
		push5(auto_bp, result.backlash_pan);
		play_known = true;
	}
	if (result.backlash_tilt_measured)
		push5(auto_bt, result.backlash_tilt);
	s3.f_per_width = width_waits ? set.f_per_width : median(auto_f, f_new);
	s3.delay = median(auto_d, set.delay);
	s3.back_pan = median(auto_bp, set.back_pan);
	s3.back_tilt = median(auto_bt, set.back_tilt);
	const bool changed = big_change || std::fabs(s3.f_per_width / (geom.f_px / (float)width) - 1.0f) > 0.002f ||
			     std::fabs(s3.delay - set.delay) > 0.002f ||
			     std::fabs(s3.back_pan - set.back_pan) > 0.02f ||
			     std::fabs(s3.back_tilt - set.back_tilt) > 0.02f;
	if (!changed)
		return;
	s3.cal_source = "automatic";
	apply(s3, width, height);
	if (big_change) {
		est.reset();
		law.reset();
	}
	save_calibration = true;
}

bool x70v2_state::tick(double now, float second, ptz_backend *dev, presenter_tracker &pt, bool head_cut, bool following,
		       bool paused, const x70v2_extra &extra, bool &save_calibration)
{
	const bool drove = tick_drive(now, second, dev, pt, head_cut, following, paused, extra, save_calibration);
	update_status(now, dev, pt, paused, extra);
	return drove;
}

// The status everyone sees: the dock, the filter's window, and (through the head) the phone pages.
void x70v2_state::update_status(double now, ptz_backend *dev, presenter_tracker &pt, bool paused,
				const x70v2_extra &extra)
{
	x70::status_in in;
	in.device = dev != nullptr;
	in.link_up = dev && dev->link_up();
	in.protocol = protocol;
	if (have_flags) {
		in.gears = (last_flags & 3) == 3;
		in.tracking = (last_flags & 4) != 0;
		in.motors = (last_flags & 8) != 0;
	}
	int reason = 0;
	if (dev && protocol >= 2)
		for (int a = 0; a < 2; a++) {
			const int hs = dev->head_state(a);
			if (reason == 0 && (hs == 1 || hs == 2 || hs == 4 || hs == 5))
				reason = hs;
		}
	in.held_reason = reason;
	in.calibrated = geom.valid();
	in.delay_known = delay_known;
	in.play_known = play_known;
	in.automatic = set.cal_source == "automatic";
	in.calibrating = cal.active() || (solving && !solving_auto);
	in.cal_progress = cal.active() ? (float)((now - cal.started_at()) / std::max(1.0, cal.duration())) : 1.0f;
	in.offair_left = notlive_left;
	in.paused = paused;
	const presenter_tracker::state_e ps = pt.state();
	if (ps == presenter_tracker::st_lost) {
		if (lost_since < 0.0)
			lost_since = now;
	} else {
		lost_since = -1.0;
	}
	in.presenter = (int)ps;
	in.manual = pt.manual;
	in.lost_for = lost_since < 0.0 ? 0.0f : (float)(now - lost_since);
	in.lock_hold = pt.lock_hold;
	in.pan_mode = out.active ? (int)out.law.pmode : 0;
	in.tilt_mode = out.active ? (int)out.law.tmode : 0;
	in.subj_vpan = out.subj_vpan;
	in.cam_vpan = out.cam_vpan;
	in.width_deg = geom.valid() ? geom.width_deg() : 0.0f;
	in.delay_s = set.delay;
	in.play_deg = set.back_pan;
	in.people = extra.people;
	x70::status st = x70::make_status(in);
	// What the dock and the phone pages show changes at most once a second between the ordinary states (on him,
	// following, coming to rest, lost sight for a moment, ...): the card flickered between them several times a
	// second at the church. A problem (red), and what the operator just did (joystick, preset, pause,
	// calibrating, filter off), show at once.
	{
		const bool at_once = st.level == x70::status_level::problem ||
				     shown.level == x70::status_level::problem || st.id == x70::st_driving ||
				     st.id == x70::st_preset || st.id == x70::st_paused ||
				     st.id == x70::st_calibrating || st.id == x70::st_off;
		if (shown_since < 0.0 || st.id == shown.id || at_once || now - shown_since >= STATUS_DWELL_S) {
			if (st.id != shown.id || shown_since < 0.0)
				shown_since = now;
			shown = st;
		} else {
			st = shown;
		}
	}
	std::string h, d, c;
	x70::status_words(st, h, d, c);
	if ((int)st.id != last_status_id) {
		// the decisions have their own lines; this one names the state everyone sees
		blog(LOG_INFO, "X70 status: %s (%s)", h.c_str(), x70::level_name(st.level));
		last_status_id = (int)st.id;
	}
	{
		std::lock_guard<std::mutex> lk(status_mutex);
		status_now = st;
		status_headline = h;
		status_detail = d;
		status_cal = c;
	}
	if (dev && protocol >= 2) {
		ptz_backend::tracker_status m;
		m.id = (uint8_t)st.id;
		m.level = (uint8_t)st.level;
		m.dir = (uint8_t)(st.dir < 0 ? 1 : (st.dir > 0 ? 2 : 0));
		m.countdown = (uint8_t)(st.countdown < 0 ? 255 : std::min(254, st.countdown));
		m.progress = (uint8_t)(st.progress < 0 ? 255 : std::min(100, st.progress));
		m.flags = (uint8_t)(st.cal_flags | (st.tilt_moving ? 16 : 0));
		m.people = (uint8_t)std::min(15, std::max(0, st.people));
		m.width10 = (uint16_t)std::min(4095.0f, std::max(0.0f, std::round(10.0f * st.width_deg)));
		m.delay_ms = (uint16_t)std::min(4095.0f, std::max(0.0f, std::round(1000.0f * st.delay_s)));
		m.play100 = (uint8_t)std::min(255.0f, std::max(0.0f, std::round(100.0f * st.play_deg)));
		dev->set_tracker_status(m);
	}
}

void x70v2_state::get_status(x70::status &st, std::string &headline, std::string &detail,
			     std::string &calibration) const
{
	std::lock_guard<std::mutex> lk(status_mutex);
	st = status_now;
	headline = status_headline;
	detail = status_detail;
	calibration = status_cal;
}

bool x70v2_state::tick_drive(double now, float second, ptz_backend *dev, presenter_tracker &pt, bool head_cut,
			     bool following, bool paused, const x70v2_extra &extra, bool &save_calibration)
{
	save_calibration = false;
	out.active = false;
	out.calibrating = cal.active() || (solving && !solving_auto);
	protocol = dev ? dev->protocol() : 0;
	if (!dev || protocol < 2)
		return false;
	std::vector<ptz_backend::head_report> reps;
	dev->take_reports(reps);
	for (const auto &r : reps) {
		// The head reports its motor's angle; the lens follows through the gears' play (measured by the
		// calibration): after a turn-round the motor takes up the play before the lens moves. Everything that
		// needs where the camera pointed uses the lens angle; the calibration fits the play itself from the motor's.
		if (!lens_init) {
			lens_p = r.pan;
			lens_t = r.tilt;
			lens_init = true;
		}
		float vlp = r.vpan, vlt = r.vtilt;
		const float hp = 0.5f * set.back_pan, ht = 0.5f * set.back_tilt;
		if (r.pan - lens_p > hp)
			lens_p = r.pan - hp;
		else if (r.pan - lens_p < -hp)
			lens_p = r.pan + hp;
		else
			vlp = 0.0f;
		if (r.tilt - lens_t > ht)
			lens_t = r.tilt - ht;
		else if (r.tilt - lens_t < -ht)
			lens_t = r.tilt + ht;
		else
			vlt = 0.0f;
		hist.add({r.t, lens_p, lens_t, vlp, vlt});
		motor_pan = r.pan;
		motor_tilt = r.tilt;
		head_recent.push_back({r.t, r.pan, r.tilt});
		if (cal.active())
			cal.add_head(r.t, r.pan, r.tilt);
		minute_reports++;
	}
	while (!head_recent.empty() && now - head_recent.front().t > 20.0)
		head_recent.pop_front();
	{ // the head's own angle, for the session log, also while the older law drives
		x70::head_history::sample hs;
		if (hist.latest(hs)) {
			out.cam_pan = hs.pan;
			out.cam_tilt = hs.tilt;
			out.cam_vpan = hs.vpan;
			out.cam_vtilt = hs.vtilt;
		}
	}
	if (!reps.empty()) {
		last_flags = reps.back().flags;
		have_flags = true;
	}
	const int presenter_state = (int)pt.state();
	if (!reps.empty() && (reps.back().flags & 3) != 3) {
		static bool said = false;
		if (!said)
			blog(LOG_WARNING, "X70: the head does not know its gear ratios yet (guided setup on the head's "
					  "page): tracking in degrees is not possible until then");
		said = true;
		session_write(now, extra, presenter_state);
		return false;
	}

	// ---- calibration: the button (scripted moves), or automatically from ordinary movement
	if (cal.active() || (solving && !solving_auto))
		auto_block_until = now + 12.5; // no automatic window over the button's scripted moves
	if (want_calibration && !cal.active() && !(solving && !solving_auto)) {
		want_calibration = false;
		const int h0 = dev->head_state(0), h1 = dev->head_state(1);
		if ((h0 != 0 && h0 != 3) || (h1 != 0 && h1 != 3)) {
			blog(LOG_WARNING,
			     "X70 calibration: not started, the head is not free (tracking blocked, joystick "
			     "in hand, motors off or going to a preset)");
		} else {
			if (solving) { // an automatic one is running: let it finish first, then start
				want_calibration = true;
			} else {
				cal.width = (float)width;
				cal.known_delay = delay_known && set.delay >= x70::VIDEO_DELAY_MIN ? set.delay : -1.0f;
				cal.begin(now);
				blog(LOG_INFO,
				     "X70 calibration: started (the camera moves a few degrees and comes back, about 10 s)");
			}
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
			solving_auto = false;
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
		session_write(now, extra, presenter_state);
		return true;
	}
	if (solving && solved)
		finish_solve(save_calibration);
	if (solving && !solving_auto) {
		dev->set_speed_deg(0.0f, 0.0f);
		out.active = out.calibrating = true;
		session_write(now, extra, presenter_state);
		return true;
	}
	start_auto_calibration(now);
	if (!geom.valid()) {
		// not calibrated yet: the older law keeps driving (with the head's exact-speed command) while the automatic
		// calibration watches its moves
		session_write(now, extra, presenter_state);
		return false;
	}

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
	int reason = 0;
	for (int hs : {h0, h1})
		if (reason == 0 && (hs == 1 || hs == 2 || hs == 4 || hs == 5))
			reason = hs;
	if (reason == 0 && notlive_left > 0.0f)
		reason = 6;
	if (reason == 0 && paused)
		reason = 7;
	const bool held = reason != 0;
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
	in.subj_vpan_pace = est.get().vpan_pace;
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
	out.held_reason = reason;
	out.subj_pan = p;
	out.subj_vpan = vp;
	out.subj_vq = in.subj_vpan_quick;
	out.subj_head = hh;
	out.body_deg = in.body_deg;
	out.cam_pan = in.cam_pan;
	out.cam_tilt = in.cam_tilt;
	out.cam_vpan = in.cam_vpan;
	out.cam_vtilt = in.cam_vtilt;
	log_decisions(in);
	stats(second, in, in.found, dev, extra);
	session_write(now, extra, presenter_state);
	return true;
}

// One line in the OBS log for each decision, so a service can be followed afterwards.
void x70v2_state::log_decisions(const x70::law_input &in)
{
	const float W = std::max(0.5f, in.width_deg), bh = std::max(0.2f, in.body_deg);
	if (out.held_reason != last_held) {
		static const char *why[] = {"",
					    "tracking blocked on the head",
					    "joystick in hand",
					    "",
					    "motors off",
					    "going to a preset",
					    "the X70 is not on air",
					    "tracking paused"};
		if (out.held_reason)
			blog(LOG_INFO, "X70: holding: %s", why[std::min(7, std::max(0, out.held_reason))]);
		else if (last_held > 0)
			blog(LOG_INFO, "X70: the head is free again");
		last_held = out.held_reason;
	}
	const int pm = (int)out.law.pmode;
	if (pm != last_pmode) {
		const float off = 100.0f * out.law.err_pan / W;
		switch (out.law.pmode) {
		case x70::pan_mode::follow:
			blog(LOG_INFO,
			     "X70: camera follows (he moves %s at %.2f body heights/s, %.0f%% off the framing point)",
			     in.subj_vpan > 0 ? "right" : "left", std::fabs(in.subj_vpan) / bh, off);
			break;
		case x70::pan_mode::hold:
			blog(LOG_INFO, "X70: camera stops (he stopped, %.0f%% off the framing point)", off);
			break;
		case x70::pan_mode::reframe:
			blog(LOG_INFO, "X70: camera reframes slowly (he stands %.0f%% off the framing point)", off);
			break;
		case x70::pan_mode::pursue:
			blog(LOG_INFO, "X70: camera turns after him (lost at the edge of the picture)");
			break;
		default:
			// (following can end in still within one step, when the camera had already stopped: say that it
			// stopped following, not only that it is still)
			if (last_pmode == (int)x70::pan_mode::follow)
				blog(LOG_INFO, "X70: camera stops (he stopped, %.0f%% off the framing point)", off);
			else if (last_pmode >= 0)
				blog(LOG_INFO, "X70: camera still (%.0f%% off the framing point)", off);
			break;
		}
		last_pmode = pm;
		if (out.law.pmode == x70::pan_mode::follow)
			minute_follow_starts++;
	}
	const int tm = (int)out.law.tmode;
	if (tm != last_tmode) {
		const float H = std::max(0.3f, in.height_deg);
		const float off = 100.0f * out.law.err_tilt / H;
		if (out.law.tmode == x70::tilt_mode::must)
			blog(LOG_INFO, "X70: tilt moves at once (the head is at the edge of the picture)");
		else if (out.law.tmode == x70::tilt_mode::reframe)
			blog(LOG_INFO, "X70: tilt reframes slowly (head %.0f%% of the height from its place)", off);
		else if (out.law.tmode == x70::tilt_mode::follow)
			blog(LOG_INFO, "X70: tilt follows (he moves up or down)");
		last_tmode = tm;
	}
	if (out.law.tilt_unsure) {
		blog(LOG_INFO, "X70: tilt stops: the head point moved with the camera (not his head: the box stuck at "
			       "the edge of the picture?); waiting for the detector to show him");
		minute_tilt_unsure++;
	}
	if (est.restarts() != last_est_restarts) {
		if (last_est_restarts >= 0) {
			blog(LOG_INFO,
			     "X70: his position jumped (a box moved onto someone else, or took in two people?); "
			     "not read as a walk, started again where he is now");
			minute_jumps += est.restarts() - last_est_restarts;
		}
		last_est_restarts = est.restarts();
	}
}

// One line a minute in the OBS log ("X70-STATS2"): the stream numbers of docs/AUDIT.md (how much of the camera's
// travel happens while he moves, how often it moves while he stands, its lag, back-and-forth, how far off the framing
// point he is, tilt moves), why the head was not free, the link's health, the vision's timing, OBS's own lag and CPU,
// and the calibration in use.
void x70v2_state::stats(float second, const x70::law_input &in, bool found, ptz_backend *dev, const x70v2_extra &extra)
{
	const float W = std::max(0.5f, in.width_deg);
	// the movement numbers count only the time the head was the tracker's (not the joystick's, a preset's, ...)
	const bool ours = out.held_reason == 0;
	if (ours) {
		sample_s smp;
		smp.vs = found ? in.subj_vpan : 0.0f;
		smp.vc = in.cam_vpan;
		smp.vct = in.cam_vtilt;
		smp.off = found ? std::fabs(out.law.err_pan) / W : -1.0f;
		minute.push_back(smp);
		minute_ours_t += second;
	}
	if (minute_t == 0.0f) {
		lagged0 = obs_get_lagged_frames();
		total0 = obs_get_total_frames();
		if (!cpu_info)
			cpu_info = os_cpu_usage_info_start();
		if (extra_follow_results0 < 0) {
			extra_follow_results0 = extra.follow_results;
			extra_follow_ms0 = extra.follow_ms_sum;
			extra_follow_starts0 = extra.follow_starts;
		}
	}
	minute_t += second;
	if (found) {
		minute_body = in.body_deg;
		minute_seen_t += second;
	}
	const int mi = (int)out.law.pmode;
	if (ours && mi >= 0 && mi < 5)
		minute_mode_t[mi] += second;
	if (out.held_reason >= 0 && out.held_reason < 8)
		minute_held_t[out.held_reason] += second;
	if (extra.look_age_ms > 0.0f) {
		minute_look_age += extra.look_age_ms;
		minute_look_n++;
	}
	minute_people_max = std::max(minute_people_max, extra.people);
	minute_det_ms_max = std::max(minute_det_ms_max, extra.det_ms);
	minute_fw_ms += extra.frame_worker_ms;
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
			if (last_sign != 0 && sg != last_sign && (float)(i - last_i) * minute_ours_t / (float)n < 2.0f)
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
	float lag = 0.0f;
	{
		const double dt = minute_ours_t / (double)std::max<size_t>(1, n);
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
	ptz_backend::link_stats ls;
	if (dev)
		dev->take_link_stats(ls);
	const uint32_t lagged = obs_get_lagged_frames() - lagged0, total = obs_get_total_frames() - total0;
	const double cpu = cpu_info ? os_cpu_usage_info_query((os_cpu_usage_info_t *)cpu_info) : 0.0;
	const int fol_n = extra.follow_results - extra_follow_results0;
	const int fol_ms = extra.follow_ms_sum - extra_follow_ms0;
	const float m = minute_t;
	blog(LOG_INFO,
	     "X70-STATS2 secs=%.0f tracker_secs=%.0f travel_while_moving=%.0f%% moving_while_still=%.1f%% lag_s=%.2f reversals_per_min=%.1f "
	     "off_p99=%.1f%% tilt_moves=%d seen=%.0f%% follows=%d | rest=%.0f%% follow=%.0f%% hold=%.0f%% reframe=%.0f%% "
	     "pursue=%.0f%% | held_blocked=%.0f%% held_joystick=%.0f%% held_motors=%.0f%% held_preset=%.0f%% "
	     "held_offair=%.0f%% held_paused=%.0f%% notlive_events=%d | link_per_s=%.0f rtt_ms=%.0f rtt_p95_ms=%.0f "
	     "rtt_max_ms=%.0f link_fail=%d reconnects=%d reports_per_s=%.0f | meas_per_s=%.0f look_age_ms=%.0f "
	     "det_ms_max=%d follower_ms=%.1f follower_restarts=%d people_max=%d frame_worker_ms=%.1f | "
	     "obs_lagged=%.1f%% obs_cpu=%.0f%% | picture_deg=%.1f zoom=%.2f delay_ms=%.0f backlash_pan=%.2f "
	     "backlash_tilt=%.2f calibration=%s auto_ok=%d auto_rejected=%d | feel=%s box=%.0f%% tilt=%s | "
	     "position_jumps=%d tilt_unsure=%d",
	     m, minute_ours_t, tt > 0 ? 100.0 * tw / tt : 100.0, still ? 100.0 * still_mv / still : 0.0, lag,
	     minute_ours_t > 1.0f ? rev * 60.0f / minute_ours_t : 0.0f, 100.0f * off99, tilt_moves,
	     100.0f * minute_seen_t / m, minute_follow_starts, 100.0f * minute_mode_t[0] / m,
	     100.0f * minute_mode_t[1] / m, 100.0f * minute_mode_t[2] / m, 100.0f * minute_mode_t[3] / m,
	     100.0f * minute_mode_t[4] / m, 100.0f * minute_held_t[1] / m, 100.0f * minute_held_t[2] / m,
	     100.0f * minute_held_t[4] / m, 100.0f * minute_held_t[5] / m, 100.0f * minute_held_t[6] / m,
	     100.0f * minute_held_t[7] / m, minute_notlive, ls.exchanges / m, ls.rtt_median_ms, ls.rtt_p95_ms,
	     ls.rtt_max_ms, ls.failures, ls.reconnects, minute_reports / m, minute_meas / m,
	     minute_look_n ? minute_look_age / minute_look_n : 0.0, minute_det_ms_max,
	     fol_n > 0 ? (float)fol_ms / fol_n : 0.0f, extra.follow_starts - extra_follow_starts0, minute_people_max,
	     n ? (float)(minute_fw_ms / n) : 0.0f, total ? 100.0 * lagged / total : 0.0, cpu, geom.width_deg(),
	     zoom_factor, 1000.0f * geom.video_delay, set.back_pan, set.back_tilt,
	     set.cal_source.empty() ? "none" : set.cal_source.c_str(), auto_accepted, auto_rejected, set.feel.c_str(),
	     200.0f * set.comfort, set.pan_only ? "off" : (set.tilt_locked ? "locked" : "calm"), minute_jumps,
	     minute_tilt_unsure);
	minute_jumps = minute_tilt_unsure = 0;
	minute.clear();
	minute_t = minute_seen_t = minute_ours_t = 0.0f;
	minute_reports = minute_meas = minute_notlive = minute_follow_starts = 0;
	for (float &v : minute_mode_t)
		v = 0.0f;
	for (float &v : minute_held_t)
		v = 0.0f;
	minute_look_age = 0.0;
	minute_look_n = minute_people_max = minute_det_ms_max = 0;
	minute_fw_ms = 0.0;
	extra_follow_results0 = extra.follow_results;
	extra_follow_ms0 = extra.follow_ms_sum;
	extra_follow_starts0 = extra.follow_starts;
	auto_accepted = auto_rejected = 0;
}

// The session log: one row 10 times a second for as long as OBS runs with the X70 head, in the recordings folder
// ("sessions"), the newest 40 kept. Columns as the flight recorder's protocol-2 columns, so
// tools/score_recording.py scores a whole service.
void x70v2_state::session_write(double now, const x70v2_extra &extra, int presenter_state)
{
	if (!set.session_log || session_dir.empty() || session_failed || now < session_next - 0.005)
		return;
	session_next += 0.1; // on a fixed schedule: ten rows a second whatever the tick rate
	if (session_next < now - 0.2)
		session_next = now + 0.1;
	if (!session) {
		os_mkdirs(session_dir.c_str());
		// keep the newest 40 logs
		std::vector<std::string> names;
		if (os_dir_t *d = os_opendir(session_dir.c_str())) {
			while (struct os_dirent *e = os_readdir(d)) {
				const std::string nm = e->d_name;
				if (!e->directory && nm.rfind("session ", 0) == 0 && nm.size() > 4 &&
				    nm.compare(nm.size() - 4, 4, ".csv") == 0)
					names.push_back(nm);
			}
			os_closedir(d);
		}
		std::sort(names.begin(), names.end());
		for (size_t i = 0; i + 39 < names.size(); i++)
			os_unlink((session_dir + "/" + names[i]).c_str());
		const time_t tt = time(nullptr);
		struct tm lt;
#ifdef _WIN32
		localtime_s(&lt, &tt);
#else
		localtime_r(&tt, &lt);
#endif
		char fn[64];
		strftime(fn, sizeof fn, "session %Y-%m-%d %H-%M-%S", &lt);
		// never over an earlier log (a tracking update switched to within the same second starts its own)
		std::string path = session_dir + "/" + fn + ".csv";
		for (int k = 2; os_file_exists(path.c_str()) && k < 100; k++)
			path = session_dir + "/" + fn + " (" + std::to_string(k) + ").csv";
		session = os_fopen(path.c_str(), "w");
		if (!session) {
			session_failed = true;
			blog(LOG_WARNING, "X70: could not write the session log %s", path.c_str());
			return;
		}
		blog(LOG_INFO, "X70: session log %s (10 rows a second; tools/score_recording.py scores it)",
		     path.c_str());
		fprintf(session, "# X70 session log, plugin %s, tracking build %d\n", PLUGIN_VERSION, (int)X70_BUILD);
		fprintf(session,
			"t,pic_w,pic_h,v2,v2_found,v2_calibrating,held,held_reason,cam_pan,cam_tilt,cam_vpan,"
			"cam_vtilt,subj_pan,subj_vpan,subj_vq,subj_head,body_deg,err_pan,err_tilt,cmd_vpan,cmd_vtilt,"
			"pan_mode,tilt_mode,f_px,video_delay,zoom,presenter_state,people,look_age_ms,det_ms,gm_dx,"
			"gm_conf,protocol,motor_pan,motor_tilt\n");
	}
	const auto &o = out;
	fprintf(session,
		"%.3f,%u,%u,%d,%d,%d,%d,%d,%.4f,%.4f,%.3f,%.3f,%.4f,%.3f,%.3f,%.4f,%.3f,%.4f,%.4f,%.3f,%.3f,%d,%d,%.1f,"
		"%.3f,%.3f,%d,%d,%.0f,%d,%.2f,%.2f,%d,%.4f,%.4f\n",
		now, width, height, (int)o.active, (int)o.found, (int)o.calibrating, (int)o.held, o.held_reason,
		o.cam_pan, o.cam_tilt, o.cam_vpan, o.cam_vtilt, o.subj_pan, o.subj_vpan, o.subj_vq, o.subj_head,
		o.body_deg, o.law.err_pan, o.law.err_tilt, o.law.vpan, o.law.vtilt, (int)o.law.pmode, (int)o.law.tmode,
		geom.f_px, geom.video_delay, zoom_factor, presenter_state, extra.people, extra.look_age_ms,
		extra.det_ms, o.gm_dx, o.gm_conf, protocol, motor_pan, motor_tilt);
	if (++session_rows % 10 == 0)
		fflush(session); // once a second: a crash loses at most a second
}

std::string x70v2_state::calibration_text() const
{
	if (set.cal_source != "automatic")
		return result.message;
	char when[32] = "";
	const time_t now = time(nullptr);
	struct tm lt;
#ifdef _WIN32
	const bool have = localtime_s(&lt, &now) == 0;
#else
	const bool have = localtime_r(&now, &lt) != nullptr;
#endif
	if (have)
		strftime(when, sizeof when, "%d %b %H:%M", &lt);
	char b[300];
	snprintf(b, sizeof b,
		 "Calibrated itself from the camera's movement (%s): picture %.1f degrees wide, video delay %.0f ms, "
		 "gear play pan %.2f / tilt %.2f degrees. It keeps refining this while the camera moves.",
		 when, set.f_per_width > 0.0f ? 2.0 * std::atan(0.5 / set.f_per_width) / RADF : 0.0,
		 1000.0f * set.delay, set.back_pan, set.back_tilt);
	return b;
}

std::string x70v2_state::status_text() const
{
	char b[400];
	if (protocol < 2) {
		snprintf(b, sizeof b,
			 protocol == 1
				 ? "X70 head without protocol 2: update the head (System, Update both) for the new "
				   "tracking. The earlier tracking is in use."
				 : "No X70 head answering yet (connection below).");
		return b;
	}
	if (!geom.valid()) {
		snprintf(
			b, sizeof b,
			"X70 head ready. Calibrating itself: move the camera with the joystick (slowly, a few degrees) "
			"while the X70 is on air, or press Calibrate. Until then the earlier tracking is in use.");
		return b;
	}
	snprintf(b, sizeof b,
		 "X70 head: tracking in degrees. Picture %.1f degrees wide, video delay %.0f ms, gear play %.2f / "
		 "%.2f degrees (%s calibration)%s.",
		 geom.width_deg(), 1000.0f * geom.video_delay, set.back_pan, set.back_tilt,
		 set.cal_source.empty() ? "stored" : set.cal_source.c_str(),
		 std::fabs(zoom_factor - 1.0f) > 0.05f ? ", zoom corrected" : "");
	return b;
}
