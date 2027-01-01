#include "x70-v2.hpp"
#include <obs-module.h>
#include <util/platform.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include "plugin-macros.generated.h"
#ifndef X70_BUILD
#define X70_BUILD 0
#endif

static const float RADF = 3.14159265f / 180.0f;
// How far the zoom since the calibration may go (the X70's zoom is 12 times; the picture checks bound it further)
static constexpr float ZOOM_MIN = 0.2f, ZOOM_MAX = 5.0f;
using x70::by_head;
using x70::by_link;
using x70::by_obs;
using x70::by_person;
using x70::by_plugin;
using x70::by_tracker;

x70v2_state::~x70v2_state()
{
	if (solver.joinable())
		solver.join();
	if (session)
		fclose(session);
	if (events)
		fclose(events);
	if (srt_f) {
		// the second so far (OBS is closing, or a newer tracking carries the subtitles on from here)
		fputs(srt.stop(t_now).c_str(), srt_f);
		fclose(srt_f);
	}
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
		sized = true;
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
	geom.tilt_k = tilt_sure ? tilt_k : tilt_k * TILT_UNSURE;
	geom.video_delay = set.delay;
	cal.width = autocal.width = (float)width;
	if (!set.session_log && session) {
		fclose(session);
		session = nullptr;
	}
	if (!set.session_log && events) {
		fclose(events);
		events = nullptr;
	}
	// a reversed axis holds tilt until moves show the right direction again
	law.set.pan_only = set.pan_only || tilt_reversed;
}

bool x70v2_state::shot_ask(double t, float margin, float weight, float &x, float &y)
{
	row.shot_w = weight;
	return shot.ask(t_now, t, margin, hist, geom, x, y);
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
	row.gm_dy = ok ? dy : 0.0f;
	row.gm_t = t;
}

bool x70v2_state::camera_shift(double t_from, double t_to, float &dx, float &dy) const
{
	if (!geom.valid())
		return false;
	// Across a spell without reports the camera's movement is not known: no shift then. The looks and the follower saw
	// the picture move as it did. (When the reports came back, the whole spell's movement, 640 px, was applied in one
	// step to where the person was: the next look of him was "a body height away", became a new person, and he was
	// lost in plain sight.)
	float p1, t1, p2, t2;
	if (!hist.known(t_from - geom.video_delay, t_to - geom.video_delay) ||
	    !hist.at(t_from - geom.video_delay, p1, t1) || !hist.at(t_to - geom.video_delay, p2, t2))
		return false;
	// the camera turns right: the picture's content slides left; it tilts up: the content slides down (by tilt's own
	// scale, as measured: not the half strength the law may use)
	dx = -geom.f_px * std::tan((p2 - p1) * RADF);
	dy = geom.f_px * tilt_k * std::tan((t2 - t1) * RADF);
	return true;
}

// The head's path from its newest report to now (at most PATH_MAX_S on), worked out from the speeds sent since: the
// motors' angles through the gears' play to the lens's, as the reports are (tick_drive).
void x70v2_state::update_ahead(double now)
{
	std::vector<x70::head_history::sample> a;
	x70::head_history::sample nr{};
	std::vector<x70::head_path::point> pts;
	const float lag = lag_meter.lag() >= 0.0f ? lag_meter.lag() : x70::head_path::LAG_DEFAULT;
	if (lens_init && hist.latest(nr) && sent_path.path(std::min(now, nr.t + PATH_MAX_S), lag, PATH_STEP_S, pts) &&
	    pts.size() >= 2) {
		float lp = nr.pan, lt = nr.tilt;
		const float hp = 0.5f * set.back_pan, ht = 0.5f * set.back_tilt;
		a.push_back(nr);
		for (size_t i = 1; i < pts.size(); i++) {
			const auto &q = pts[i];
			float vlp = q.vpan, vlt = q.vtilt;
			if (q.pan - lp > hp)
				lp = q.pan - hp;
			else if (q.pan - lp < -hp)
				lp = q.pan + hp;
			else
				vlp = 0.0f;
			if (q.tilt - lt > ht)
				lt = q.tilt - ht;
			else if (q.tilt - lt < -ht)
				lt = q.tilt + ht;
			else
				vlt = 0.0f;
			a.push_back({q.t, lp, lt, vlp, vlt});
		}
	}
	hist.set_ahead(a);
}

// Whether the head's reports say where the lens pointed at time t: a report at most a quarter second before t, and the
// next one (if there is one yet) at most a quarter second after that one. In a spell without reports (Wi-Fi) the head's
// history has the path worked out from the speeds sent (or the newest report's angle), and once they return it draws
// the spell with that path (or a straight line): none of it was measured, so the picture checks, which judge the
// head's angles against the picture, leave those pictures out. (The held angle against a picture that still slid
// made a turning camera look reversed, and the head was held for 3 s while he walked out of the shot.)
bool x70v2_state::head_known_at(double t) const
{
	const auto next = std::lower_bound(head_recent.begin(), head_recent.end(), t,
					   [](const head_s &h, double v) { return h.t < v; });
	if (next == head_recent.begin())
		return false;
	const double before = (next - 1)->t;
	return t - before <= 0.25 && (next == head_recent.end() || next->t - before <= 0.25);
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
		say(by_obs, "on-air", LOG_INFO, "%s",
		    source_on_air
			    ? "the tracker watches a source that is on air in OBS. If it is the switcher's "
			      "program, tracking holds while another camera is on air (the picture does not follow "
			      "the head then)."
			    : "the tracker watches a source that is not on air in OBS: the X70's own feed. It "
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
		if (gm_recent[i].conf < 0.6f || !head_known_at(gm_recent[i - 1].t - geom.video_delay) ||
		    !head_known_at(gm_recent[i].t - geom.video_delay) ||
		    !hist.at(gm_recent[i - 1].t - geom.video_delay, p1, t1) ||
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
			say(by_tracker, "offair-hold", LOG_INFO,
			    "the picture does not follow the head (the lens turned %.1f degrees in the last %s, the "
			    "picture slid %.0f%% of that%s: is the X70 on air in this picture?): tracking holds for %.0f s",
			    e / geom.f_px / RADF, quick ? "second" : "3 seconds", 100.0 * m / e,
			    m < -0.4 * e ? ", the wrong way: is pan reversed on the head?" : "", notlive_left);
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
		zoom_factor = std::max(ZOOM_MIN, std::min(ZOOM_MAX, zoom_factor * (float)step));
		geom.f_px = set.f_per_width * (float)width * zoom_factor;
		if (std::fabs(zoom_factor - 1.0f) > 0.1f && std::fabs(before - 1.0f) <= 0.1f)
			say(by_tracker, "zoom", LOG_INFO,
			    "the picture is %.0f%% %s than at the calibration (zoomed?): tracking adjusted",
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
	if (!auto_cal || now - auto_last_try < every)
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
		say(by_plugin, "calibration", -1, "Calibrate finished: %s", result.message.c_str());
		button_answers++;
		button_ok = result.ok;
		button_message = result.message;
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
			check_width();
			pan_ref_t = drive_t; // (the picture told pan's scale just now)
			tilt_from_result();
			est.reset();
			law.reset();
			save_calibration = true;
		}
		return;
	}
	// automatic: only a close fit counts, and only the values the movement could tell apart are used
	say(by_plugin, "auto-calibration", LOG_INFO,
	    "automatic calibration try: %s fit %.2f%%, picture %.2f degrees wide, delay %.0f ms (%s), gear play "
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
	pan_ref_t = drive_t;
	tilt_from_result();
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
	check_width();
	if (big_change) {
		est.reset();
		law.reset();
	}
	save_calibration = true;
}

bool x70v2_state::tick(double now, float second, ptz_backend *camera, presenter_tracker &pt, bool head_cut,
		       bool following, bool paused, const x70v2_extra &extra, bool &save_calibration)
{
	t_now = now;
	if (t_wall0 <= 0.0) {
		wall0 = (double)std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::system_clock::now().time_since_epoch())
				.count() *
			1e-3;
		t_wall0 = now;
	}
	// what the plugin saw (people, OBS) came before this tick's decisions
	tel_notes(now);
	// the plugin's connection to the camera, with the second line beside it (x70-fast-line.hpp)
	x70::head_dev head(camera, fast);
	x70::head_dev *dev = camera ? &head : nullptr;
	head.begin(now);
	if (fast.answers(now) != tel_fast) {
		tel_fast = !tel_fast;
		if (tel_fast && !tel_fast_said)
			blog(LOG_INFO,
			     "X70: the head answers on the second line (speeds and reports that do not wait for "
			     "lost ones)");
		say(by_link, "second-line", -1,
		    tel_fast ? "the head answers on the second line" : "no answer on the second line for 1 s");
		tel_fast_said = tel_fast_said || tel_fast;
	}
	// the camera link, as the tracking sees it
	const int link = dev ? (dev->link_up() ? 1 : 0) : -1;
	if (link != tel_link) {
		if (link == 0)
			say(by_link, "link", -1, "the camera does not answer");
		else if (link == 1 && tel_link == 0)
			say(by_link, "link", -1, "the camera answers again");
		tel_link = link;
	}
	row.link_up = link == 1;
	const int proto = dev ? dev->protocol() : -1;
	if (proto != tel_protocol) {
		if (proto >= 0)
			say(by_link, "protocol", -1, "%s",
			    proto == 2 ? "an X70 head with protocol 2 (tracking in degrees)"
				       : (proto == 1 ? "an X70 head without protocol 2 (the older tracking)"
						     : "a camera that is not an X70 head"));
		tel_protocol = proto;
	}
	const bool drove = tick_drive(now, second, dev, pt, head_cut, following, paused, extra, save_calibration);
	head.end();
	update_status(now, dev, pt, paused, extra);
	// Not on protocol 2 (an older head, or its protocol answer lost on a reconnect): the tracking cannot drive in
	// degrees, but the session log keeps going (it went blank for 225 s on 6 Dec, exactly when something had gone
	// wrong). Its protocol and link columns show why.
	if (dev && protocol < 2) {
		row.paused = paused;
		row.head_cut = head_cut;
		row.pt_ok = pt.predict(now, row.pt_x0, row.pt_y0, row.pt_x1, row.pt_y1);
		session_write(now, extra, (int)pt.state());
	}
	srt_tick(now);
	return drove;
}

// The status everyone sees: the dock, the filter's window, and (through the head) the phone pages.
void x70v2_state::update_status(double now, x70::head_dev *dev, presenter_tracker &pt, bool paused,
				const x70v2_extra &extra)
{
	x70::status_in in;
	// switched off in OBS: "Tracking is off" for everyone (the dock, the X70 Head window, the phone pages), not only
	// the dock (which used to override it by itself while the head kept showing the last live words)
	in.enabled = filter_on;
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
	// No new picture from the capture for a while (a frozen Cam Link, a stalled capture): the looks stop too, so the
	// presenter's state would stay "on him" and the card green while he walks out of the shot. Pictures come 12 to
	// 30 times a second; 1.5 s without one means the tracker is blind. The camera already holds (his estimate
	// expires); say so, in red.
	// The presenter tracker still calls him seen (no look has missed him yet: the first looks after a stall of OBS's
	// ticks), but the law has no place for him (his estimate ran out): "On him" showed for a second while he was out
	// of the picture. Lost sight of him for a moment, until the looks say which.
	if (ps == presenter_tracker::st_locked && out.active && !out.found)
		in.presenter = (int)presenter_tracker::st_coast;
	const double pic_age = gm_recent.empty() ? 1e9 : now - gm_recent.back().t;
	const bool no_picture = geom.valid() && !paused && pic_age > 1.5;
	if (no_picture && (ps == presenter_tracker::st_locked || ps == presenter_tracker::st_coast))
		in.presenter = (int)presenter_tracker::st_lost;
	in.manual = pt.manual;
	// the answer to the latest LOCK, for the head's pages (which pressed it, or saw it pressed in OBS)
	if (pt.lock_answers != lock_answers_seen) {
		lock_answers_seen = pt.lock_answers;
		lock_answer_t = now;
		lock_answer_found = pt.lock_found;
	}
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
	// a blind tracker or a reversed pan (which the tracker holds) is a problem: red on the dock and the phone pages
	if ((no_picture || pan_reversed) && st.level != x70::status_level::off)
		st.level = x70::status_level::problem;
	// What the dock and the phone pages show changes at most once a second between the ordinary states (on him,
	// following, coming to rest, lost sight for a moment, ...): the card flickered between them several times a
	// second at the church. A problem (red), and what the operator just did (joystick, preset, pause,
	// calibrating, filter off), show at once.
	{
		const bool at_once = st.level == x70::status_level::problem ||
				     shown.level == x70::status_level::problem || st.id == x70::st_driving ||
				     st.id == x70::st_preset || st.id == x70::st_paused ||
				     st.id == x70::st_calibrating || st.id == x70::st_blocked || st.id == x70::st_off;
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
		say(by_tracker, "status", -1, "status: %s", h.c_str());
		last_status_id = (int)st.id;
	}
	row.status_id = (int)st.id;
	if (tilt_reversed || pan_reversed) {
		const char *axis = tilt_reversed && pan_reversed ? "Tilt and pan" : (tilt_reversed ? "Tilt" : "Pan");
		h += pan_reversed ? " (pan held: reversed)" : " (tilt held: reversed)";
		d = std::string(axis) +
		    " turns the camera the opposite way to what the head reports, so the tracker would chase the wrong "
		    "way" +
		    (pan_reversed ? " (the tracker holds the head until this is fixed; a joystick move the right way "
				    "frees it)"
				  : " (tilt is held until this is fixed)") +
		    ". On the head's page: Setup, Advanced calibration, " +
		    (pan_reversed && tilt_reversed ? "Flip left / right and Flip up / down"
						   : (tilt_reversed ? "Flip up / down" : "Flip left / right")) +
		    ". Then check the joystick's direction; if it is now reversed, use Reverse on the joystick box's "
		    "page. " +
		    d;
	}
	if (no_picture) {
		char b[64];
		if (pic_age < 900.0)
			snprintf(b, sizeof b, " (no picture for %.0f s)", pic_age);
		else
			snprintf(b, sizeof b, " (no picture)");
		h += b;
		d = "The tracker has had no new picture from the camera's capture, so it cannot see anyone and holds the "
		    "camera. Check the capture device (Cam Link) in OBS: its picture may be frozen or unplugged. "
		    "Tracking comes back by itself when pictures do. " +
		    d;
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
		// 32 "Choosing the person" is Manual, 64 a LOCK took in the last 4 s, 128 a LOCK found nobody in the last 6 s:
		// the phone page lights its LOCK button and answers a press with what happened (pages.h)
		const double since = lock_answer_t < 0.0 ? 1e9 : now - lock_answer_t;
		m.flags = (uint8_t)(st.cal_flags | (st.tilt_moving ? 16 : 0) | (pt.manual ? 32 : 0) |
				    (lock_answer_found && since < 4.0 ? 64 : 0) |
				    (!lock_answer_found && since < 6.0 ? 128 : 0));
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

bool x70v2_state::tick_drive(double now, float second, x70::head_dev *dev, presenter_tracker &pt, bool head_cut,
			     bool following, bool paused, const x70v2_extra &extra, bool &save_calibration)
{
	save_calibration = false;
	out.active = false;
	out.calibrating = cal.active() || (solving && !solving_auto);
	// (whether the tick before this one stepped the law: see "starts afresh" below)
	const bool law_skipped = law_t >= 0.0 && drive_t > law_t;
	drive_t = now;
	protocol = dev ? dev->protocol() : 0;
	if (!dev || protocol < 2)
		return false;
	if (!learned_loaded && !session_dir.empty())
		learned_load();
	std::vector<ptz_backend::head_report> reps;
	dev->take_reports(reps);
	row.sent_vpan = 0.0f;
	for (const auto &r : reps) {
		x70::head_history::sample prev{}, end{};
		const bool after_spell = hist.latest(prev) && r.t - prev.t > SPELL_SAY_S;
		float wp = 0.0f, wt = 0.0f; // where the speeds sent said the lens would be
		const bool worked = after_spell && hist.ahead_end(end) && r.t <= end.t + 0.1 && hist.at(r.t, wp, wt);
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
		if (after_spell) {
			// how far the head's path worked out from the speeds sent was from where it really was (and the angle held
			// at the report before the spell): the field check of x70-head-path.hpp
			const float held_p = prev.pan + prev.vpan * (float)std::min(0.25, r.t - prev.t);
			if (worked)
				say(by_link, "spell", -1,
				    "no report from the head for %.2f s (it turned %.1f degrees): its path worked out from the "
				    "speeds sent was %.2f degrees off, the last report's angle %.2f",
				    r.t - prev.t, lens_p - prev.pan, lens_p - wp, lens_p - held_p);
			else
				say(by_link, "spell", -1,
				    "no report from the head for %.2f s (it turned %.1f degrees): longer than its path is worked "
				    "out for from the speeds sent, or the head was not the tracker's",
				    r.t - prev.t, lens_p - prev.pan);
		}
		hist.add({r.t, lens_p, lens_t, vlp, vlt});
		shot.lens(r.t, lens_p, lens_t);
		lag_meter.reported(r.t,
				   r.vpan); // the motor's own speed: what the head's profile made of the speeds sent
		sent_path.reported(r.t, r.pan, r.tilt, r.vpan, r.vtilt);
		motor_pan = r.pan;
		motor_tilt = r.tilt;
		head_recent.push_back({r.t, r.pan, r.tilt});
		if (cal.active())
			cal.add_head(r.t, r.pan, r.tilt);
		minute_reports++;
	}
	while (!head_recent.empty() && now - head_recent.front().t > 20.0)
		head_recent.pop_front();
	update_ahead(now);
	if (!reps.empty())
		est.refresh(hist);
	{
		x70::head_history::sample nr{};
		row.report_age_ms = hist.latest(nr) ? (float)(1000.0 * (now - nr.t)) : -1.0f;
	}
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
			say(by_plugin, "calibration", -1,
			    "Calibrate not started: the head is not free (tracking blocked, joystick, motors off or a "
			    "preset)");
		} else {
			if (solving) { // an automatic one is running: let it finish first, then start
				want_calibration = true;
			} else {
				cal.width = (float)width;
				cal.known_delay = delay_known && set.delay >= x70::VIDEO_DELAY_MIN ? set.delay : -1.0f;
				cal.begin(now);
				blog(LOG_INFO,
				     "X70 calibration: started (the camera moves a few degrees and comes back, about 10 s)");
				say(by_plugin, "calibration", -1,
				    "Calibrate started: the camera moves a few degrees and comes back (about 10 s)");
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
			say(by_person, "calibration", -1,
			    "Calibrate stopped: the head was taken over (joystick, blocked, motors off)");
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
		sent_path.sent(now, vp, vt, x70::profile_limits{8.0f, 14.0f, 60.0f}, true);
		row.sent_vpan = vp;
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
		// (while the box runs off the top of the picture the crown is not in sight: as it was)
		if (m.crown > 0.0f && !head_cut) {
			const float dt = crown_t > 0.0 ? (float)std::max(0.0, std::min(1.0, m.t - crown_t)) : 1e3f;
			crown += (m.crown - crown) * std::min(1.0f, dt / 1.5f);
			crown_t = m.t;
		}
		if (est.update(em, geom, hist)) {
			minute_meas++;
			meas_t = now;
			shot.look(m.t, m.x, m.y_head);
		}
	}
	est.expire(now, 1.5);
	check_picture_follows(now, second);
	check_directions(now);
	measure_scale(now, save_calibration);

	// ---- the operator
	const int h0 = dev->head_state(0), h1 = dev->head_state(1);
	int reason = 0;
	for (int hs : {h0, h1})
		if (reason == 0 && (hs == 1 || hs == 2 || hs == 4 || hs == 5))
			reason = hs;
	// The head has gone silent (-1): it is as it last said. (Blocked on the head, a Wi-Fi outage of 10 s read as "the
	// head is free again" after a second, and the tracker set off to catch up with somebody; 27 Dec 2026, 2:56 PM.)
	if (h0 >= 0 || h1 >= 0)
		head_reason = reason;
	else
		reason = head_reason;
	if (reason == 0 && notlive_left > 0.0f)
		reason = 6;
	if (reason == 0 && (paused || !filter_on))
		reason = 7;
	const bool held = reason != 0;
	row.hs[0] = h0;
	row.hs[1] = h1;
	row.paused = paused;
	row.precise = following;
	row.head_cut = head_cut;
	row.head_flags = have_flags ? last_flags : -1;
	for (int a = 0; a < 2; a++) {
		const int hs_now = a == 0 ? h0 : h1;
		if (hs_now != tel_hs[a]) {
			// (blocked, joystick, motors off and presets are the holds below; a limit is the head's own)
			if (hs_now == 3)
				say(by_head, "limit", -1, "%s is at its limit", a == 0 ? "pan" : "tilt");
			tel_hs[a] = hs_now;
		}
	}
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
	// (his quick speed and pace stay as last measured while his place is held: zeroing them there lost the walk's
	// feed-forward, and a brisk walk out of a tight shot was lost for good more often)
	in.subj_vpan_quick = est.get().vpan_quick;
	in.subj_vpan_pace = est.get().vpan_pace;
	in.subj_age = (float)std::max(0.0, now - est.get().t);
	in.body_deg = est.get().body_deg;
	// where the head is now: the newest report, or where the speeds sent since have taken it (head_history::set_ahead;
	// in a spell without reports too), carried on at its speed for a quarter second at most
	x70::head_history::sample hs;
	if (hist.ahead_end(hs) || hist.latest(hs)) {
		const float age = (float)std::min(0.25, std::max(0.0, now - hs.t));
		in.cam_pan = hs.pan + hs.vpan * age;
		in.cam_tilt = hs.tilt + hs.vtilt * age;
		in.cam_vpan = hs.vpan;
		in.cam_vtilt = hs.vtilt;
	}
	in.width_deg = geom.width_deg();
	in.height_deg = geom.height_deg();
	// Where he belongs is meant in the picture that goes out: with the smooth shot on, that is a crop of the camera's.
	const float closer = shot.closer();
	const float place_y = x70::head_place(set.head_y, closer * crown / (float)height);
	belongs_x = 0.5f + (set.frame_x - 0.5f) / closer;
	belongs_y = 0.5f + (place_y - 0.5f) / closer;
	in.frame_x_deg = geom.pan_of(belongs_x * (float)width);
	in.head_y_deg = geom.tilt_of(belongs_y * (float)height);
	in.head_cut = head_cut;
	// Pan that turns the picture the wrong way runs away: every correction moves him further off, and the next is
	// bigger (about 14 degrees in 2 s on the X70's own feed, where the off-air check never holds). Hold the head
	// while it is reversed, and for 3 s after a single wrong-way stretch, so a first one costs about a second of
	// motion and a false one lets go by itself. Joystick moves in the right direction clear it.
	const bool pan_hold = pan_reversed || (pan_dir_score <= -1 && now - dir_ev_t[0] < 3.0);
	in.obeyed = !held && !pan_hold;
	in.precise = following;
	shot.tick(now, hist, geom, seen && !held && !paused, !set.pan_only && !tilt_reversed, in.frame_x_deg,
		  in.head_y_deg);
	{ // where the camera points is not being heard: what the law is told about him is old
		x70::head_history::sample nr{};
		in.cam_unknown = !hist.latest(nr) || now - nr.t > x70::head_history::GAP_S;
	}
	row.subj_age = in.subj_age;
	row.pt_ok = pt.predict(now, row.pt_x0, row.pt_y0, row.pt_x1, row.pt_y1);
	law.set.pan_only = set.pan_only || tilt_reversed;
	// Released, or nobody chosen (the presenter tracker looks for someone): the camera follows nobody. The law forgets
	// whom it followed, so it does not turn after him (it took a Release while he walked for "lost at the edge of the
	// picture" and kept turning his way for 2 s: 13 degrees in a picture 8 degrees wide, under "Following nobody").
	// And when the ticks went on without it for a while (the head on protocol 1, the Calibrate button's moves), what
	// it remembers is old: it starts afresh and waits to see him (back from 3 s of protocol 1 it turned 7 degrees at
	// his speed of 3 s before, with no sighting). (A stall of OBS's ticks is not such a gap: the law carries on.)
	if (ps == presenter_tracker::st_search || (law_skipped && now - law_t > LAW_GAP_S))
		law.reset();
	law_t = now;
	// how much slower to act the head is than the one the law was tuned with: the link and the head, as measured
	lag_meter.update(now, x70::head_lag_meter::v_low(geom.width_deg()));
	in.head_lag = lag_meter.extra();
	out.law = law.step(in, second);
	// The motor follows the picture (shot_leads): the smooth shot plans where the outgoing picture looks, with him and
	// softly, and the head is turned to where that picture will look, so that the crop stays near the middle of its
	// room instead of waiting at its end for a motor that sets off a second after him. Pan only. Whenever there is
	// nothing to follow (nobody asks for the crop, he is not seen, the head is held, its reports are missing: a
	// place that is only carried forward must not be chased), the law's own speed is sent as always.
	shot.leads(shot_leads);
	{
		float plan_p = 0.0f, plan_v = 0.0f;
		leading = shot_leads && seen && !held && !paused && !pan_hold && !in.cam_unknown &&
			  shot.planned(now, now + lead_ahead, plan_p, plan_v);
		if (leading) {
			const float W = geom.width_deg(), gap = plan_p - in.cam_pan;
			// it sets off for 1.5 % of the width or a picture faster than 3 % a second, and rests within 0.4 %
			if (!lead_moving && (std::fabs(gap) > lead_start_w * W || std::fabs(plan_v) > lead_start_v * W))
				lead_moving = true;
			else if (lead_moving && std::fabs(gap) < lead_rest_w * W && std::fabs(plan_v) < lead_rest_v * W)
				lead_moving = false;
			const float top = law.set.v_max * W;
			float v = lead_moving ? std::max(-top, std::min(top, plan_v + lead_pull * gap)) : 0.0f;
			if (lead_ease >
			    0.0f) // (the plan beyond the pictures already sent is still being revised: its jitter is not sent on)
				v = lead_v += (v - lead_v) * std::min(1.0f, second / lead_ease);
			lead_v = v;
			// He is getting away (the law, which has been watching all along, turns after him, and he is far
			// off the camera's middle): never slower towards him than the law would be. The picture is soft
			// and may be behind a sudden dash; the head must not lose him for it.
			if (std::fabs(out.law.err_pan) > lead_far_w * W)
				v = out.law.err_pan > 0.0f ? std::max(v, out.law.vpan) : std::min(v, out.law.vpan);
			out.law.vpan = v;
		} else {
			lead_moving = false;
			lead_v = out.law.vpan;
		}
	}
	// No report from the head for a while (a Wi-Fi spell): where the camera points is not known, so pictures taken
	// since are not placed on the stage (stage_estimator::update) and the law steers on his estimate moved forward.
	// Once nothing has been placed for BLIND_AFTER_S, the camera eases to a hold (over BLIND_EASE_S), and holds until
	// a picture of him is placed again. (A spell of 1-1.5 s while he walked made his estimated place fall back: the
	// camera was sent the wrong way and he was lost. Held at once instead, a spell mid-walk loses him; never held,
	// the camera ran 4 degrees past him when he stopped during the spell. Measured in the loop's stress test.)
	{
		x70::head_history::sample nr{};
		const bool reported = hist.latest(nr);
		const bool reports_late = !reported || now - nr.t > 0.25;
		if (blind_t < 0.0 && reports_late && now - meas_t > BLIND_AFTER_S) {
			blind_t = now;
			say(by_link, "blind", -1,
			    "no report from the head for %.1f s: where the camera points is not known, it holds",
			    reported ? now - nr.t : 0.0);
		}
		if (blind_t >= 0.0 && meas_t > blind_t) {
			blind_t = -1.0;
			say(by_link, "blind", -1,
			    "he is placed on the stage again: the hold for the head's reports ends");
		}
		blind_k = blind_t >= 0.0 ? std::max(0.0f, blind_k - second / BLIND_EASE_S) : 1.0f;
	}
	// the head has one profile for both axes: the pan limits (tilt asks for small, slow moves only)
	dev->set_profile(out.law.pan_lim.accel, out.law.pan_lim.decel, out.law.pan_lim.jerk);
	float send_p = (held || pan_hold) ? 0.0f : blind_k * out.law.vpan;
	float send_t = (held || pan_hold || set.pan_only) ? 0.0f : blind_k * out.law.vtilt;
	// After a turn-round the motor takes up the gears' play before the lens turns. Taken up at the move's own speed,
	// the gears met at that speed and the picture went from still to 2-2.7 degrees a second in one frame (13 Dec 2026,
	// a close shot: "it shakes when it first pans"; the same in the simulator). The play is crossed at a speed the
	// picture can start at without a jolt (PLAY_CREEP_W of its width a second; faster for a big play, which is
	// crossed in PLAY_MAX_S at most, and for a fast move: PLAY_SHARE of the speed asked for, so a brisk walk is not
	// kept waiting), and the head's own ramp takes the move on from there. With the X70's 0.1 degrees of play the
	// picture starts about 40 % slower and the move 0.02-0.04 s later. (A play measured too small lets go early: the gears then meet faster, never
	// faster than before.)
	if (lens_init) {
		auto cap = [&](float send, float back, float motor, float lens) {
			if (back <= PLAY_MIN || send == 0.0f)
				return send;
			const float left = 0.5f * back - (send > 0.0f ? 1.0f : -1.0f) * (motor - lens);
			if (left <= PLAY_LEFT)
				return send;
			const float creep = std::max(std::max(PLAY_CREEP_MIN, PLAY_CREEP_W * geom.width_deg()),
						     std::max(back / PLAY_MAX_S, PLAY_SHARE * std::fabs(send)));
			return std::max(-creep, std::min(creep, send));
		};
		send_p = cap(send_p, set.back_pan, motor_pan, lens_p);
		send_t = cap(send_t, set.back_tilt, motor_tilt, lens_t);
	}
	dev->set_speed_deg(send_p, send_t);
	lag_meter.sent(now, send_p, out.law.pan_lim, !held && !pan_hold);
	sent_path.sent(now, send_p, send_t, out.law.pan_lim, !held);
	row.sent_vpan = send_p;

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

// One line for each decision, in the OBS log and the event log, with what decided it, so a service can be followed
// afterwards: who had the head, why the camera started following (he walked out of the comfort box, he was far off,
// he drifted out slowly), why it stopped, reframed, refused to swing back, braked, and what tilt did.
void x70v2_state::log_decisions(const x70::law_input &in)
{
	const float W = std::max(0.5f, in.width_deg), bh = std::max(0.2f, in.body_deg);
	const auto &lw = out.law;
	if (out.held_reason != last_held) {
		static const char *why[] = {"",
					    "tracking blocked on the head",
					    "joystick in hand",
					    "",
					    "motors off",
					    "going to a preset",
					    "the X70 is not on air",
					    "tracking paused or switched off"};
		// a person did it (the block switch, the joystick, the motors, a preset, pause), or OBS (off air)
		const int who = out.held_reason == 6 ? by_obs : by_person;
		if (out.held_reason)
			say(who, "hold", LOG_INFO, "holding: %s", why[std::min(7, std::max(0, out.held_reason))]);
		else if (last_held > 0)
			say(last_held == 6 ? by_obs : by_person, "hold", LOG_INFO, "the head is free again");
		last_held = out.held_reason;
	}
	const int pm = (int)lw.pmode;
	const float off = 100.0f * lw.err_pan / W;
	const char *side = lw.err_pan > 0 ? "right" : "left";
	if (pm != last_pmode) {
		switch (lw.pmode) {
		case x70::pan_mode::follow:
			if (lw.start_why == x70::START_FAR)
				say(by_tracker, "follow", LOG_INFO,
				    "camera follows: he is far off (%.0f%% %s of the framing point), catching up",
				    std::fabs(off), side);
			else if (lw.start_why == x70::START_SOFT)
				say(by_tracker, "follow", LOG_INFO,
				    "camera follows (he moves %s at %.2f body heights/s, pace %.2f, %.0f%% off the framing "
				    "point: softly, from the start)",
				    in.subj_vpan > 0 ? "right" : "left", std::fabs(in.subj_vpan) / bh,
				    std::fabs(lw.pace) / bh, std::fabs(off));
			else if (lw.start_why == x70::START_DRIFT)
				say(by_tracker, "follow", LOG_INFO,
				    "camera follows: he drifted slowly %s out of the comfort box and kept going (%.0f%% off)",
				    side, std::fabs(off));
			else
				say(by_tracker, "follow", LOG_INFO,
				    "camera follows (he moves %s at %.2f body heights/s, pace %.2f, %.0f%% off the framing "
				    "point, heading out of the comfort box)",
				    in.subj_vpan > 0 ? "right" : "left", std::fabs(in.subj_vpan) / bh,
				    std::fabs(lw.pace) / bh, std::fabs(off));
			break;
		case x70::pan_mode::hold:
			say(by_tracker, "stop", LOG_INFO,
			    "camera stops (he stopped: %.2f body heights/s, %.0f%% %s of the framing point)",
			    std::fabs(in.subj_vpan_quick) / bh, std::fabs(off), side);
			break;
		case x70::pan_mode::reframe:
			say(by_tracker, "reframe", LOG_INFO,
			    "camera reframes slowly (he has stood %.0f%% %s of the framing point, outside the comfort box)",
			    std::fabs(off), side);
			break;
		case x70::pan_mode::pursue:
			say(by_tracker, "pursue", LOG_INFO, "camera turns after him (lost at the edge of the picture)");
			break;
		default:
			// (following can end in still within one step, when the camera had already stopped: say that it
			// stopped following, not only that it is still)
			if (lw.flags & x70::LF_NOT_OURS) {
				// the hold above says it
			} else if (lw.flags & x70::LF_LOST)
				say(by_tracker, "still", LOG_INFO, "camera still (he is not seen)");
			else if (last_pmode == (int)x70::pan_mode::follow)
				say(by_tracker, "stop", LOG_INFO,
				    "camera stops (he stopped, %.0f%% %s of the framing point)", std::fabs(off), side);
			else if (last_pmode == (int)x70::pan_mode::reframe)
				say(by_tracker, "still", LOG_INFO,
				    "camera still: reframed (%.0f%% off the framing point)", std::fabs(off));
			else if (last_pmode >= 0)
				say(by_tracker, "still", LOG_INFO, "camera still (%.0f%% off the framing point)",
				    std::fabs(off));
			break;
		}
		last_pmode = pm;
		if (lw.pmode == x70::pan_mode::follow)
			minute_follow_starts++;
	}
	// within a follow: the moments that shape it (each said once when it begins, at most every 2 s)
	{
		struct fl_s
		{
			unsigned bit;
			const char *what, *text;
		};
		static const fl_s fl[] = {
			{x70::LF_STOPPING, "slowing",
			 "slows with him: his speed over the last quarter second fell below half his pace"},
			{x70::LF_NO_SWING_BACK, "no-swing-back", "will not swing back against his walk: stops instead"},
			{x70::LF_TURN_BACK, "turn-back",
			 "turns back to him: he is far off on the other side (a wrong reading, or he turned round)"},
			{x70::LF_AHEAD_BRAKE, "ahead-brake",
			 "brakes at once: the camera got ahead of him by more than the comfort box"},
			{x70::LF_TRIM_CAPPED, "trim-capped",
			 "catches up no faster than it can brake before the framing point"},
		};
		for (const auto &f : fl) {
			const bool on = (lw.flags & f.bit) != 0, was = (tel_flags & f.bit) != 0;
			int k = 0;
			while (k < 31 && !((f.bit >> k) & 1u))
				k++;
			if (on && !was && in.t - tel_flag_t[k] >= 2.0) {
				say(by_tracker, f.what, -1, "%s (%.0f%% %s of the framing point)", f.text,
				    std::fabs(off), side);
				tel_flag_t[k] = in.t;
			}
		}
		tel_flags = lw.flags;
	}
	const int tm = (int)lw.tmode;
	if (tm != last_tmode) {
		const float H = std::max(0.3f, in.height_deg);
		const float toff = 100.0f * lw.err_tilt / H;
		if (lw.tmode == x70::tilt_mode::must)
			say(by_tracker, "tilt", LOG_INFO, "tilt moves at once (%s)",
			    in.head_cut ? "his head is cut off at the top of the picture"
					: "the head is near the edge of the picture");
		else if (lw.tmode == x70::tilt_mode::reframe)
			say(by_tracker, "tilt", LOG_INFO,
			    "tilt reframes slowly (head %.0f%% of the height %s its place)", std::fabs(toff),
			    toff > 0 ? "above" : "below");
		else if (lw.tmode == x70::tilt_mode::follow)
			say(by_tracker, "tilt", LOG_INFO, "tilt follows (he moves %s)",
			    in.subj_vtilt > 0 ? "up" : "down");
		else if (last_tmode > 0)
			say(by_tracker, "tilt", -1, "tilt still");
		last_tmode = tm;
	}
	if (lw.tilt_unsure) {
		say(by_tracker, "tilt-unsure", LOG_INFO,
		    "tilt stops: the head point moved with the camera (not his head: the box stuck at the edge of the "
		    "picture? or is tilt reversed on the head?); waiting for the detector to show him");
		minute_tilt_unsure++;
	}
	if (est.restarts() != last_est_restarts) {
		if (last_est_restarts >= 0) {
			say(by_tracker, "jump", LOG_INFO,
			    "his position jumped (a box moved onto someone else, or took in two people?); not read as a "
			    "walk, started again where he is now");
			minute_jumps += est.restarts() - last_est_restarts;
		}
		last_est_restarts = est.restarts();
	}
}

// One line a minute in the OBS log ("X70-STATS2"): the stream numbers of docs/AUDIT.md (how much of the camera's
// travel happens while he moves, how often it moves while he stands, its lag, back-and-forth, how far off the framing
// point he is, tilt moves), why the head was not free, the link's health, the vision's timing, OBS's own lag and CPU,
// and the calibration in use.
void x70v2_state::stats(float second, const x70::law_input &in, bool found, x70::head_dev *dev,
			const x70v2_extra &extra)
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
	char line[2400];
	snprintf(
		line, sizeof line,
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
		set.cal_source.empty() ? "none" : set.cal_source.c_str(), auto_accepted, auto_rejected,
		set.feel.c_str(), 200.0f * set.comfort, set.pan_only ? "off" : (set.tilt_locked ? "locked" : "calm"),
		minute_jumps, minute_tilt_unsure);
	blog(LOG_INFO, "%s", line);
	{
		x70::tel_event ev;
		ev.t = t_now;
		ev.who = by_plugin;
		ev.what = "minute";
		ev.detail = line + 11; // (without "X70-STATS2 ")
		tel(ev);               // (not into the subtitles: too long to read)
	}
	{ // the second line to the head, and what it was worth
		const x70::fast_line::counts c = fast.take_counts();
		if (c.sent > 0) {
			char l2[240];
			snprintf(
				l2, sizeof l2,
				"X70-LINE2 sent=%d answered=%d longest_silence_s=%.2f first_line_longest_silence_s=%.2f "
				"reports_used=%d",
				c.sent, c.answered, c.silence, c.first_silence, c.used);
			blog(LOG_INFO, "%s", l2);
			x70::tel_event ev;
			ev.t = t_now;
			ev.who = by_link;
			ev.what = "line2";
			ev.detail = l2 + 10;
			tel(ev);
		}
	}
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

// The session log: one row up to 30 times a second for as long as OBS runs with the X70 head, in the recordings
// folder ("sessions"), the newest 40 kept (and at most 3 GB of them). The first columns are the flight recorder's
// protocol-2 columns, so tools/score_recording.py scores a whole service; the columns after motor_tilt say what decided
// each step (law_flags: x70::LF_* in x70-framing-law.hpp), what the head said of each axis (head_st_*: 0 obeys,
// 1 blocked, 2 joystick, 3 at a limit, 4 motors off, 5 preset), the person's box, the background's vertical shift
// and the status on the dock. Next to it, "<same name>.events.csv": the event log (x70-telemetry.hpp).
void x70v2_state::session_open(double now)
{
	os_mkdirs(session_dir.c_str());
	// keep the newest 40 logs, and no more than 3 GB of them (with their event logs)
	struct f_s
	{
		std::string name;
		long long size;
	};
	std::vector<f_s> names;
	if (os_dir_t *d = os_opendir(session_dir.c_str())) {
		while (struct os_dirent *e = os_readdir(d)) {
			const std::string nm = e->d_name;
			if (!e->directory && nm.rfind("session ", 0) == 0 && nm.size() > 11 &&
			    nm.compare(nm.size() - 4, 4, ".csv") == 0 &&
			    nm.compare(nm.size() - 11, 11, ".events.csv") != 0) {
				const std::string full = session_dir + "/" + nm;
				const std::string ev = full.substr(0, full.size() - 4) + ".events.csv";
				long long sz = os_get_file_size(full.c_str());
				if (os_file_exists(ev.c_str()))
					sz += os_get_file_size(ev.c_str());
				names.push_back({nm, sz});
			}
		}
		os_closedir(d);
	}
	std::sort(names.begin(), names.end(), [](const f_s &x, const f_s &y) { return x.name < y.name; });
	long long total = 0;
	for (const auto &f : names)
		total += f.size;
	const long long cap = 3LL * 1024 * 1024 * 1024;
	for (size_t i = 0; i < names.size(); i++) {
		if (names.size() - i < 40 && total < cap)
			break;
		const std::string full = session_dir + "/" + names[i].name;
		os_unlink(full.c_str());
		os_unlink((full.substr(0, full.size() - 4) + ".events.csv").c_str());
		total -= names[i].size;
	}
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
	std::string base = session_dir + "/" + fn;
	for (int k = 2; os_file_exists((base + ".csv").c_str()) && k < 100; k++)
		base = session_dir + "/" + fn + " (" + std::to_string(k) + ")";
	const std::string path = base + ".csv";
	session = os_fopen(path.c_str(), "w");
	if (!session) {
		session_failed = true;
		blog(LOG_WARNING, "X70: could not write the session log %s", path.c_str());
		return;
	}
	session_stamp = base;
	blog(LOG_INFO,
	     "X70: session log %s (up to 30 rows a second; tools/score_recording.py scores it), event log %s.events.csv",
	     path.c_str(), base.c_str());
	fprintf(session, "# X70 session log, plugin %s, tracking build %d; t %.3f = %s\n", PLUGIN_VERSION,
		(int)X70_BUILD, now, clock_text(now).c_str());
	fprintf(session,
		"t,pic_w,pic_h,v2,v2_found,v2_calibrating,held,held_reason,cam_pan,cam_tilt,cam_vpan,"
		"cam_vtilt,subj_pan,subj_vpan,subj_vq,subj_head,body_deg,err_pan,err_tilt,cmd_vpan,cmd_vtilt,"
		"pan_mode,tilt_mode,f_px,video_delay,zoom,presenter_state,people,look_age_ms,det_ms,gm_dx,"
		"gm_conf,protocol,motor_pan,motor_tilt,"
		"subj_pace,subj_age,precise,law_flags,start_why,vff,trim,v_rule,head_st_pan,head_st_tilt,head_flags,"
		"link_up,on_air,paused,head_cut,status_id,pt_x0,pt_y0,pt_x1,pt_y1,gm_dy,gm_t,tilt_check,pan_check,"
		"tilt_reversed,pan_reversed,tilt_scale,tilt_sure,head_lag_ms,sent_vpan,report_age_ms,"
		"shot_t,shot_x,shot_y,shot_w\n");
	events = os_fopen((base + ".events.csv").c_str(), "w");
	if (events) {
		fprintf(events,
			"# X70 event log, plugin %s, tracking build %d. who: person = someone did it on purpose, "
			"tracker = the tracking decided it, head / obs / link / plugin = the system\n",
			PLUGIN_VERSION, (int)X70_BUILD);
		fprintf(events, "t,clock,who,what,detail\n");
		for (const auto &e : events_wait)
			tel(e);
		events_wait.clear();
	}
}

void x70v2_state::session_write(double now, const x70v2_extra &extra, int presenter_state)
{
	if (!set.session_log || session_dir.empty() || session_failed)
		return;
	// The head has been silent for minutes (switched off after the service, OBS left open): nothing moves, and 37 MB an
	// hour of it filled the log server's disk (31 Dec 2026). One row in ten seconds then, and all of them again as
	// soon as the head answers.
	if (row.link_up || session_link_t < 0.0 || now < session_link_t)
		session_link_t = now;
	const bool idle = now - session_link_t > SESSION_IDLE_AFTER;
	if (now < (idle ? session_idle_next : session_next - 0.002))
		return;
	session_idle_next = now + SESSION_IDLE_STEP;
	session_next += 1.0 / 30.0; // on a fixed schedule: at most 30 rows a second whatever the tick rate
	if (session_next < now - 0.2)
		session_next = now + 1.0 / 30.0;
	if (!session) {
		session_open(now);
		if (!session)
			return;
	}
	const auto &o = out;
	const auto &r = row;
	fprintf(session,
		"%.3f,%u,%u,%d,%d,%d,%d,%d,%.4f,%.4f,%.3f,%.3f,%.4f,%.3f,%.3f,%.4f,%.3f,%.4f,%.4f,%.3f,%.3f,%d,%d,%.1f,"
		"%.3f,%.3f,%d,%d,%.0f,%d,%.2f,%.2f,%d,%.4f,%.4f,"
		"%.3f,%.3f,%d,%u,%d,%.3f,%.3f,%.3f,%d,%d,%d,%d,%d,%d,%d,%d,%.0f,%.0f,%.0f,%.0f,%.2f,%.3f,%.2f,%.2f,%d,%d,"
		"%.3f,%d,%.0f,%.3f,%.0f,%.3f,%.4f,%.4f,%.2f\n",
		now, width, height, (int)o.active, (int)o.found, (int)o.calibrating, (int)o.held, o.held_reason,
		o.cam_pan, o.cam_tilt, o.cam_vpan, o.cam_vtilt, o.subj_pan, o.subj_vpan, o.subj_vq, o.subj_head,
		o.body_deg, o.law.err_pan, o.law.err_tilt, o.law.vpan, o.law.vtilt, (int)o.law.pmode, (int)o.law.tmode,
		geom.f_px, geom.video_delay, zoom_factor, presenter_state, extra.people, extra.look_age_ms,
		extra.det_ms, o.gm_dx, o.gm_conf, protocol, motor_pan, motor_tilt, o.law.pace, r.subj_age,
		(int)r.precise, o.law.flags, o.law.start_why, o.law.vff, o.law.trim, o.law.v_rule, r.hs[0], r.hs[1],
		r.head_flags, (int)r.link_up, (int)source_on_air, (int)r.paused, (int)r.head_cut, r.status_id,
		r.pt_ok ? r.pt_x0 : -1.0f, r.pt_ok ? r.pt_y0 : -1.0f, r.pt_ok ? r.pt_x1 : -1.0f,
		r.pt_ok ? r.pt_y1 : -1.0f, r.gm_dy, r.gm_t, dir_last_ratio[1], dir_last_ratio[0], (int)tilt_reversed,
		(int)pan_reversed, tilt_k, (int)tilt_sure, lag_meter.lag() < 0.0f ? -1.0f : 1000.0f * lag_meter.lag(),
		r.sent_vpan, r.report_age_ms, shot.said_t, shot.said_x, shot.said_y, r.shot_w);
	if (++session_rows % 30 == 0 || idle)
		fflush(session); // once a second: a crash loses at most a second
}

// ---------------- telemetry: the event log and the recording's subtitles

void x70v2_state::note(double t, int who, const char *what, const char *detail)
{
	x70::tel_event e;
	e.t = t;
	e.who = who;
	e.what = what ? what : "";
	e.detail = detail ? detail : "";
	inbox.push(e);
}

void x70v2_state::presenter_event(const std::string &e)
{
	if (!e.empty())
		say(by_tracker, "presenter", -1, "%s", e.c_str());
}

std::string x70v2_state::clock_text(double t) const
{
	if (t_wall0 <= 0.0)
		return std::string();
	const double w = wall0 + (t - t_wall0);
	const time_t tt = (time_t)std::floor(w);
	struct tm lt;
#ifdef _WIN32
	localtime_s(&lt, &tt);
#else
	localtime_r(&tt, &lt);
#endif
	char b[48], c[64];
	strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", &lt);
	snprintf(c, sizeof c, "%s.%03d", b, std::min(999, (int)((w - std::floor(w)) * 1000.0)));
	return c;
}

void x70v2_state::tel(const x70::tel_event &e)
{
	if (!set.session_log)
		return;
	if (!events) {
		if (events_wait.size() < 2000)
			events_wait.push_back(e);
		return;
	}
	fprintf(events, "%.3f,%s,%s,%s,%s\n", e.t, clock_text(e.t).c_str(), x70::actor_name(e.who),
		x70::csv_field(e.what).c_str(), x70::csv_field(e.detail).c_str());
	fflush(events); // events are few: each one is on disk at once
	events_rows++;
}

void x70v2_state::say(int who, const char *what, int log_level, const char *fmt, ...)
{
	char b[1200];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	if (log_level >= 0)
		blog(log_level, "X70: %s", b);
	x70::tel_event e;
	e.t = t_now;
	e.who = who;
	e.what = what;
	e.detail = b;
	tel(e);
	// (not in the subtitles: the status, which each second's line already says, and the setup the tracking finds
	// at its start)
	if (strcmp(what, "status") != 0 && strcmp(what, "protocol") != 0 && strcmp(what, "on-air") != 0)
		srt.event(e);
}

static std::string file_name_of(const std::string &path)
{
	const size_t k = path.find_last_of("/\\");
	return k == std::string::npos ? path : path.substr(k + 1);
}

// What the plugin saw: written as it came. A recording's notes also open, split, pause and close its subtitles.
void x70v2_state::tel_notes(double now)
{
	std::vector<x70::tel_event> in;
	inbox.take(in);
	for (auto &e : in) {
		if (e.what == "recording-start" || e.what == "recording-file") {
			const std::string video = e.detail;
			if (srt.on())
				srt_close(e.t);
			e.detail = (e.what == "recording-start" ? "OBS recording started: "
								: "OBS recording, next file: ") +
				   file_name_of(video);
			tel(e);
			srt_open(video, e.t, 0.0, now);
			srt.event(e);
			continue;
		}
		if (e.what == "recording-continue") {
			// "<t0> <paused> <path>": a newer tracking carries on the subtitles of a recording already running
			double t0 = 0.0, paused = 0.0;
			int used = 0;
			if (sscanf(e.detail.c_str(), "%lf %lf %n", &t0, &paused, &used) >= 2 && used > 0) {
				const std::string video = e.detail.substr((size_t)used);
				if (srt.on())
					srt_close(e.t);
				srt_open(video, t0, paused, now);
				e.detail =
					"OBS recording continues (a newer tracking took over): " + file_name_of(video);
			}
			tel(e);
			continue;
		}
		if (e.what == "recording-stop") {
			e.detail = "OBS recording stopped";
			tel(e);
			srt.event(e);
			srt_close(e.t);
			continue;
		}
		if (e.what == "recording-pause") {
			e.detail = "OBS recording paused";
			tel(e);
			srt.event(e);
			srt.pause(e.t);
			continue;
		}
		if (e.what == "recording-resume") {
			srt.resume(e.t);
			e.detail = "OBS recording resumed";
			tel(e);
			srt.event(e);
			continue;
		}
		tel(e);
		srt.event(e);
	}
}

// The subtitles go next to the video: "<video name>.srt" (VLC and most players show them by themselves), or
// "<video name>.x70.srt" when an .srt of that name is already there.
void x70v2_state::srt_open(const std::string &video, double t0, double paused, double now)
{
	if (!set.session_log || video.empty())
		return;
	const size_t slash = video.find_last_of("/\\"), dot = video.find_last_of('.');
	const std::string base = (dot != std::string::npos && (slash == std::string::npos || dot > slash))
					 ? video.substr(0, dot)
					 : video;
	const bool carry_on = paused > 0.0 || now - t0 > 2.0; // "recording-continue": add to the same file
	std::string path = base + ".srt";
	if (carry_on && !os_file_exists(path.c_str()) && os_file_exists((base + ".x70.srt").c_str()))
		path = base + ".x70.srt";
	else if (!carry_on && os_file_exists(path.c_str()))
		path = base + ".x70.srt";
	// carried on: the cues go on from the last number in the file
	long next_no = 1;
	if (carry_on) {
		if (FILE *f = os_fopen(path.c_str(), "r")) {
			char line[1024], prev[1024] = "";
			while (fgets(line, sizeof line, f)) {
				if (strstr(line, " --> "))
					next_no = std::max(next_no, atol(prev) + 1);
				snprintf(prev, sizeof prev, "%s", line);
			}
			fclose(f);
		}
	}
	srt_f = os_fopen(path.c_str(), carry_on ? "a" : "w");
	if (!srt_f) {
		blog(LOG_WARNING, "X70: could not write the recording's subtitles %s", path.c_str());
		return;
	}
	srt_path = path;
	srt.start(t0, paused, next_no, carry_on ? now : -1.0);
	blog(LOG_INFO, "X70: subtitles for the recording: %s (what the camera did, and who caused each event)",
	     path.c_str());
}

void x70v2_state::srt_close(double now)
{
	const std::string text = srt.stop(now);
	if (srt_f) {
		fputs(text.c_str(), srt_f);
		fclose(srt_f);
		srt_f = nullptr;
	}
}

void x70v2_state::srt_tick(double now)
{
	if (!srt.on())
		return;
	const std::string text = srt.tick(now, state_line());
	if (!text.empty() && srt_f) {
		fputs(text.c_str(), srt_f);
		fflush(srt_f);
	}
}

// What the camera is doing, in one line for the subtitles.
std::string x70v2_state::state_line() const
{
	char b[300];
	if (protocol < 2)
		return protocol == 1 ? "X70 head without protocol 2: the older tracking"
				     : (protocol == 0 ? "no X70 head answering" : "");
	if (out.calibrating)
		return "CALIBRATING (the camera's own moves)";
	if (!geom.valid())
		return "learning the camera (the older tracking meanwhile)";
	const float W = std::max(0.5f, geom.width_deg());
	const float bh = std::max(0.2f, out.body_deg);
	std::string pan;
	if (out.held) {
		static const char *why[] = {"",
					    "TRACKING BLOCKED ON THE HEAD",
					    "JOYSTICK IN HAND",
					    "",
					    "MOTORS OFF",
					    "GOING TO A PRESET",
					    "ANOTHER CAMERA ON AIR",
					    "PAUSED"};
		pan = std::string("HELD: ") + why[std::min(7, std::max(0, out.held_reason))];
	} else {
		switch (out.law.pmode) {
		case x70::pan_mode::follow:
			snprintf(b, sizeof b, "FOLLOWING %s at %.1f deg/s (his pace %.2f body h/s)",
				 out.law.vpan >= 0 ? "right" : "left", std::fabs(out.law.vpan),
				 std::fabs(out.law.pace) / bh);
			pan = b;
			break;
		case x70::pan_mode::hold:
			pan = "STOPPING (he stopped)";
			break;
		case x70::pan_mode::reframe:
			pan = "REFRAMING slowly";
			break;
		case x70::pan_mode::pursue:
			pan = "TURNING AFTER HIM (lost at the edge)";
			break;
		default:
			pan = "STILL";
			break;
		}
	}
	std::string him;
	if (!out.found) {
		him = "him: not seen";
	} else {
		const float off = 100.0f * out.law.err_pan / W;
		if (std::fabs(off) < 1.0f)
			him = "him: on the mark";
		else {
			snprintf(b, sizeof b, "him: %.0f%% %s of the mark", std::fabs(off), off > 0 ? "right" : "left");
			him = b;
		}
	}
	std::string tilt;
	if (tilt_reversed)
		tilt = "tilt: HELD (reversed on the head?)";
	else if (set.pan_only)
		tilt = "tilt: off";
	else {
		static const char *tn[] = {"still", "reframing", "following", "moving at once"};
		tilt = std::string("tilt: ") + tn[std::min(3, std::max(0, (int)out.law.tmode))];
	}
	return pan + " | " + him + " | " + tilt;
}

// Does each axis move the picture the way the head says it turns? (6 Dec 2026: the head reported tilting up while the
// picture showed the camera tilting down: its tilt direction was set the wrong way round on the head, and the tracker
// kept asking for more "up"; the camera "just moved down".) Every half second, over the last 1.5 s: where the lens
// turned (by the head's reports), the background must slide one way; when it clearly slides the other way, in two
// separate stretches of movement, that axis is reversed. Tilt is then held, and the dock says what to do. A reversed
// pan holds the head (tick_drive): the "picture does not follow" check only holds while the source is on air, and the
// tracker usually watches a source that is not. Cleared once moves show the right direction again (after the head's
// setting is changed; joystick moves count).
void x70v2_state::check_directions(double now)
{
	if (now - dir_check_t < 0.5 || !geom.valid() || gm_recent.size() < 4)
		return;
	dir_check_t = now;
	double e[2] = {0.0, 0.0}, m[2] = {0.0, 0.0};
	for (size_t i = gm_recent.size() - 1; i >= 1; i--) {
		if (now - gm_recent[i].t > 1.5)
			break;
		float p1, t1, p2, t2;
		if (gm_recent[i].conf < 0.6f || !head_known_at(gm_recent[i - 1].t - geom.video_delay) ||
		    !head_known_at(gm_recent[i].t - geom.video_delay) ||
		    !hist.at(gm_recent[i - 1].t - geom.video_delay, p1, t1) ||
		    !hist.at(gm_recent[i].t - geom.video_delay, p2, t2))
			continue;
		// the camera turns right: the background slides left; it tilts up: the background slides down
		const double ep = -geom.f_px * std::tan((p2 - p1) * RADF);
		const double et = geom.f_px * tilt_k * std::tan((t2 - t1) * RADF);
		e[0] += std::fabs(ep);
		m[0] += gm_recent[i].dx * (ep >= 0.0 ? 1.0 : -1.0);
		e[1] += std::fabs(et);
		m[1] += gm_recent[i].dy * (et >= 0.0 ? 1.0 : -1.0);
	}
	for (int a = 0; a < 2; a++) {
		const double need = 0.03 * (a == 0 ? width : height); // 3 % of the picture
		dir_last_ratio[a] = e[a] >= need ? (float)(m[a] / e[a]) : 0.0f;
		if (e[a] < need || now - dir_ev_t[a] < 1.5) // one answer for each stretch of 1.5 s
			continue;
		const double r = m[a] / e[a];
		int &score = a == 0 ? pan_dir_score : tilt_dir_score;
		if (r < -0.4) {
			score = std::min(score, 0) - 1;
			dir_ev_t[a] = now;
		} else if (r > 0.4) {
			score = std::max(score, 0) + 1;
			dir_ev_t[a] = now;
		}
		bool &rev = a == 0 ? pan_reversed : tilt_reversed;
		const char *axis = a == 0 ? "pan" : "tilt";
		if (!rev && score <= -dir_need[a]) {
			rev = true;
			say(by_head, a == 0 ? "pan-reversed" : "tilt-reversed", LOG_WARNING,
			    "%s moves the picture the opposite way to what the head reports (the background slid %.0f%% of "
			    "the expected amount, the wrong way, twice): %s is reversed on the head%s. On the head's page: "
			    "Setup, Advanced calibration, %s",
			    axis, 100.0 * std::fabs(r), axis,
			    a == 1 ? "; tilt is held until it is fixed"
				   : "; the tracker holds the head until it is fixed",
			    a == 0 ? "Flip left / right" : "Flip up / down");
			if (a == 1)
				law.set.pan_only = true;
		} else if (rev && score >= 2) {
			rev = false;
			say(by_head, a == 0 ? "pan-reversed" : "tilt-reversed", LOG_INFO,
			    "%s moves the picture the right way again%s", axis,
			    a == 1 ? ": tilt is free again" : ": the tracker drives pan again");
			if (a == 1)
				law.set.pan_only = set.pan_only;
		}
	}
}

// ---- the picture's scale, one whole move at a time (x70-scale.hpp)
// Every picture whose moment the head has reported past goes to the two meters, with the slide the scale in use
// expects; each move they finish says what the scale is. Pan: two or three moves in a row agreeing on a picture that slides
// much more or less than expected is the picture's width, taken at once and stored like an automatic calibration (the
// slower checks need a close match first: on 20 Dec the picture slid 1.8-2.1 times as far for eight minutes). Tilt:
// two moves agreeing give tilt's own scale against pan's, remembered from one session to the next.
void x70v2_state::measure_scale(double now, bool &save_calibration)
{
	if (!geom.valid())
		return;
	if (notlive_t > 0.0f || notlive_left > 0.0f || pan_reversed || tilt_reversed) {
		// another camera's picture may be the one analysed, or an axis turns it the wrong way: nothing is measured
		pan_meter.reset();
		tilt_meter.reset();
		if (!gm_recent.empty())
			meter_t = gm_recent.back().t;
		return;
	}
	x70::head_history::sample newest;
	if (!hist.latest(newest))
		return;
	auto it = std::upper_bound(gm_recent.begin(), gm_recent.end(), meter_t,
				   [](double v, const gm_s &g) { return v < g.t; });
	if (it == gm_recent.begin() && it != gm_recent.end())
		++it; // (the first picture has none before it to slide from)
	for (; it != gm_recent.end(); ++it) {
		const gm_s &g = *it, &g0 = *(it - 1);
		const double a = g0.t - geom.video_delay, b = g.t - geom.video_delay;
		if (b > newest.t)
			break; // the head has not reported past this picture yet
		meter_t = g.t;
		float p1 = 0.0f, t1 = 0.0f, p2 = 0.0f, t2 = 0.0f;
		const bool known = head_known_at(a) && head_known_at(b) && hist.at(a, p1, t1) && hist.at(b, p2, t2);
		const bool ok = known && g.conf >= 0.6f;
		const double ep = known ? -geom.f_px * std::tan((p2 - p1) * RADF) : 0.0;
		const double et = known ? geom.f_px * tilt_k * std::tan((t2 - t1) * RADF) : 0.0;
		pan_meter.add(g.t, ep, g.dx, ok, (float)width);
		tilt_meter.add(g.t, et, g.dy, ok, (float)height);
	}

	// (a ratio far outside 0.25-4 is not this camera's picture sliding, or someone filling it: no measurement)
	float r = 0.0f, share = 0.0f;
	while (pan_meter.take(r, share))
		if (r > 0.25f && r < 4.0f) {
			pan_implied.push_back({now, geom.f_px * r});
			pan_ref_t = now;
		}
	while (!pan_implied.empty() && (now - pan_implied.front().t > 120.0 || pan_implied.size() > 3))
		pan_implied.pop_front();
	// Two moves that agree closely on a picture far from the one in use are a zoom, and enough: a move measures it to
	// about 3 % (27 Dec 2026: 1.87, 1.92 and 1.97 after a zoom from 39 to 21 degrees, and the third move that was waited
	// for came 21 s later, each move in between running past him). Less far off or less alike, three moves decide.
	const size_t np = pan_implied.size();
	float f_new = 0.0f;
	bool two = false;
	if (np >= 2 && set.f_per_width > 0.0f) {
		const float a = pan_implied[np - 2].v, b = pan_implied[np - 1].v, f2 = std::sqrt(a * b);
		two = std::max(a, b) <= SCALE_TWO_ALIKE * std::min(a, b) &&
		      (f2 > SCALE_TWO_OFF * geom.f_px || f2 * SCALE_TWO_OFF < geom.f_px);
		if (two)
			f_new = f2;
	}
	if (!two && np == 3 && set.f_per_width > 0.0f) {
		float v[3] = {pan_implied[0].v, pan_implied[1].v, pan_implied[2].v};
		std::sort(v, v + 3);
		if (v[2] <= 1.3f * v[0] && (v[1] > 1.2f * geom.f_px || v[1] < 0.83f * geom.f_px))
			f_new = v[1];
	}
	if (f_new > 0.0f) {
		const float ratio = f_new / geom.f_px;
		const float w_new = 2.0f * std::atan(0.5f * (float)width / f_new) / RADF;
		if (w_new >= 2.0f && w_new <= 140.0f) {
			const float w_old = geom.width_deg();
			x70v2_settings s2 = set;
			s2.f_per_width = f_new / (float)width;
			s2.cal_source = "automatic";
			auto_f.assign(1, s2.f_per_width); // the reference the automatic answers refine from now on
			auto_pending_f = 0.0f;
			apply(s2, width, height); // (a new width: the zoom since starts again from 1)
			check_width();
			est.reset();
			law.reset();
			save_calibration = true;
			// tilt's scale, if the picture taught it against the pan scale that was off, may be off by as much (or
			// it was right, and the zoom changed since): of the two the gentler, at half strength, until two of its
			// moves confirm it
			const bool tilt_again = tilt_sure && !tilt_ref;
			say(by_tracker, "picture-scale", LOG_INFO,
			    "the picture slid %.2f times as far as expected on each of the last %s pan moves (a zoom since "
			    "the calibration, or one made at another zoom): the picture is %.1f degrees wide, not %.1f; "
			    "taken at once%s",
			    ratio, two ? "two" : "three", w_new, w_old,
			    tilt_again ? "; tilt's scale is to be confirmed again (half strength)" : "");
			if (tilt_again)
				set_tilt_scale(std::max(tilt_k, tilt_k / ratio), false, false);
			pan_implied.clear();
		}
	}

	// Tilt's scale against pan's: judged against pan's own scale as its moves measured it in the last two minutes
	// (the same zoom, most likely), or the calibration in use if pan has not moved since. (20 Dec 2026: a calibration
	// from another zoom was 1.7 times off for pan and tilt alike; tilt's own part was the head's gear numbers, 1.77.)
	float rp = 1.0f;
	const bool ref = now - pan_ref_t <= 120.0;
	{
		std::vector<float> f;
		for (const auto &p : pan_implied)
			if (now - p.t <= 120.0)
				f.push_back(p.v);
		if (!f.empty()) {
			std::sort(f.begin(), f.end());
			rp = f[f.size() / 2] / geom.f_px;
		}
	}
	while (tilt_meter.take(r, share))
		if (r > 0.25f && r < 4.0f)
			tilt_implied.push_back({now, tilt_k * r / rp, ref});
	while (!tilt_implied.empty() && (now - tilt_implied.front().t > 300.0 || tilt_implied.size() > 2))
		tilt_implied.pop_front();
	if (tilt_implied.size() == 2) {
		const float a = tilt_implied[0].v, b = tilt_implied[1].v;
		if (std::max(a, b) <= 1.3f * std::min(a, b)) { // two moves agree
			const float k = std::sqrt(a * b), off = k / tilt_k;
			// Tilt's scale is the head's own gears: once it was confirmed against what pan measured, it does
			// not change by itself. What then looks like a change is a zoom since pan last moved, or two short
			// tilts read badly (27 Dec 2026: 1.77 became 2.02, 1.58 and 2.37 in one service): it moves there
			// by small steps, and not at all without a fresh pan move to judge it against.
			const bool known = tilt_sure && tilt_ref, fresh = tilt_implied[0].ref && tilt_implied[1].ref;
			if (known && !fresh) {
				tilt_implied.clear();
				return;
			}
			const bool jump = !known && (off > 1.15f || off < 0.87f);
			const float k_new = jump    ? k
					    : known ? tilt_k * std::max(0.96f, std::min(1.04f, std::sqrt(off)))
						    : tilt_k * std::sqrt(off);
			if (jump || !tilt_sure)
				say(by_tracker, "tilt-scale", LOG_INFO,
				    "tilt moved the picture %.2f times as far as expected on its last two moves: tilt's scale is "
				    "now %.2f of pan's (was %.2f%s)%s",
				    off, k_new, tilt_k, tilt_sure ? "" : ", not confirmed: half strength",
				    k_new > 1.3f || k_new < 0.77f
					    ? " (the head's pan and tilt gear numbers disagree by that much; the tracking allows for it)"
					    : "");
			set_tilt_scale(k_new, true, fresh);
			if (jump) {
				est.reset();
				law.reset();
			}
			tilt_implied.clear();
		}
	}
}

void x70v2_state::set_tilt_scale(float k, bool sure, bool ref)
{
	tilt_k = std::max(TILT_K_MIN, std::min(TILT_K_MAX, k));
	tilt_sure = sure;
	tilt_ref = ref;
	geom.tilt_k = tilt_sure ? tilt_k : tilt_k * TILT_UNSURE;
	learned_save();
}

// A calibration (the button's or an automatic one) whose movement had enough tilt in it, fitted closely, measured
// tilt's scale against pan's.
void x70v2_state::tilt_from_result()
{
	if (!result.ok || result.f_px <= 0.0f || result.f_px_tilt <= 0.0f || result.r2_tilt < 0.95f ||
	    result.moved_tilt < 10.0f)
		return;
	const float k = result.f_px_tilt / result.f_px;
	if (k < TILT_K_MIN || k > TILT_K_MAX)
		return;
	if (!tilt_sure || std::fabs(k / tilt_k - 1.0f) > 0.15f)
		say(by_tracker, "tilt-scale", LOG_INFO,
		    "the calibration measured tilt's scale: %.2f of pan's (was %.2f)", k, tilt_k);
	set_tilt_scale(k, true, true); // (pan's and tilt's scale from the same moves)
}

// What the picture taught and the stored calibration does not hold (tilt's scale against pan's), kept in the
// session folder from one session to the next.
void x70v2_state::learned_load()
{
	learned_loaded = true;
	FILE *f = os_fopen((session_dir + "/x70-learned.txt").c_str(), "r");
	if (!f)
		return;
	char line[160];
	while (fgets(line, sizeof line, f)) {
		float k = 0.0f;
		int sure = 0, ref = -1;
		if (sscanf(line, "tilt_k %f %d %d", &k, &sure, &ref) >= 2 && k >= TILT_K_MIN && k <= TILT_K_MAX) {
			tilt_k = k;
			tilt_sure = sure != 0;
			tilt_ref = ref < 0 ? tilt_sure : ref != 0;
			saved_tilt_k = tilt_k;
			saved_tilt_sure = tilt_sure;
			geom.tilt_k = tilt_sure ? tilt_k : tilt_k * TILT_UNSURE;
			say(by_tracker, "tilt-scale", LOG_INFO, "tilt's scale as learnt before: %.2f of pan's%s",
			    tilt_k, tilt_sure ? "" : " (not confirmed yet: half strength)");
		}
	}
	fclose(f);
}

void x70v2_state::learned_save()
{
	if (session_dir.empty() || (std::fabs(tilt_k - saved_tilt_k) < 0.02f * tilt_k && tilt_sure == saved_tilt_sure))
		return;
	os_mkdirs(session_dir.c_str());
	FILE *f = os_fopen((session_dir + "/x70-learned.txt").c_str(), "w");
	if (!f)
		return;
	fprintf(f, "tilt_k %.4f %d %d\n", tilt_k, tilt_sure ? 1 : 0, tilt_ref ? 1 : 0);
	fclose(f);
	saved_tilt_k = tilt_k;
	saved_tilt_sure = tilt_sure;
}

void x70v2_state::direction_fine(int axis, bool said_now)
{
	if (axis < 0 || axis > 1)
		return;
	bool &rev = axis == 0 ? pan_reversed : tilt_reversed;
	int &score = axis == 0 ? pan_dir_score : tilt_dir_score;
	const bool was = rev;
	rev = false;
	score = 0;
	dir_need[axis] = 4;
	if (axis == 1)
		law.set.pan_only = set.pan_only;
	if (said_now || was)
		say(by_person, axis == 0 ? "pan-fine" : "tilt-fine", LOG_INFO,
		    "%s turns the right way, says the operator%s: the check now needs four wrong-way stretches",
		    axis ? "tilt" : "pan", was ? " (the reversed warning is cleared and tilt is free)" : "");
}

// The X70's lens is 29 mm (35 mm equivalent) at its widest: about 64 degrees across a 16:9 picture, less with
// SteadyShot's crop. Degrees here are the head's own (its gear numbers turn motor steps into degrees), so a picture
// measured wider than X70_WIDEST means the head counts more degrees than the camera turns: a pan gear number too low.
// Tracking still works (it calibrates in the head's degrees), but speeds and limits in degrees are off by as much.
// (19 Dec 2026: 77-83 degrees measured with pan gear 2.27; the pan and tilt axes also disagreed by 1.6 times.) Not
// seen when zoomed in: comparing the pan and tilt answers (f_px_tilt) would catch it at any zoom (not done yet).
static constexpr float X70_WIDEST = 72.0f; // degrees: 64-66 and a margin for the scatter of answers (5 %)

static float width_deg_of(float f_per_width)
{
	return f_per_width > 0.0f ? 2.0f * std::atan(0.5f / f_per_width) / RADF : 0.0f;
}

void x70v2_state::check_width()
{
	const float w = width_deg_of(set.f_per_width);
	if (w <= X70_WIDEST) {
		too_wide_said = false;
		return;
	}
	if (too_wide_said)
		return;
	too_wide_said = true;
	say(by_plugin, "calibration", LOG_WARNING,
	    "the picture measured %.0f degrees wide in the head's degrees, wider than the X70 can see (about 64 at its "
	    "widest). The head counts more degrees than the camera turns: check its pan gear number (Setup tab, "
	    "Gears: count the teeth of the big gear and of the motor's gear; big / small). Tracking still works.",
	    w);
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
	if (width_deg_of(set.f_per_width) > X70_WIDEST)
		return std::string(b) +
		       " That is wider than the X70 can see (about 64 degrees): check the head's pan gear "
		       "number.";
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
