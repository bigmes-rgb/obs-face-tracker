#pragma once
// Closed-loop simulation of the X70 tracking chain, running the plugin's real code (stage estimator, framing law,
// motion profile) against a model of everything around it:
//   stage -> lens -> video path delay -> plugin (follower every frame, or detector looks) -> estimator -> law
//   -> VISCA over Wi-Fi -> head (the same motion profile as the firmware) -> head angle reports back -> estimator
// Units: degrees and seconds. The picture is 1920x1080 with the field of view given in the configuration.

#include "../src/x70-framing-law.hpp"
#include "../src/x70-head-lag.hpp"
#include "../src/x70-stage-estimator.hpp"
#include <algorithm>
#include <cmath>
#include <deque>
#include <random>
#include <type_traits>
#include <utility>
#include <vector>

namespace x70sim {

struct config
{
	float hfov = 13.0f;                    // degrees across the picture (full-body shot from about 20 m)
	float video_delay = 0.10f;             // s, lens to plugin (never measured: 0.06-0.20 plausible)
	float delay_error = 0.0f;              // s, error of the calibrated video delay
	float fpx_error = 0.0f;                // relative error of the calibrated focal length
	bool follower = true;                  // follower on every frame; false = detector looks only
	float frame_rate = 30.0f;              // frames analysed per second while following
	float follower_ms = 12.0f;             // compute + hand-over
	float look = 0.25f, look_proc = 0.09f; // detector only: a look every 'look' s, answered after 'look_proc'
	float noise = 0.004f;                  // measurement jitter, share of the width (0.3-0.4 % measured on footage)
	float tick = 1.0f / 30.0f;             // OBS frame interval (the law runs on every tick)
	float wifi = 0.008f;                   // s, one way
	float spike_rate = 0.0f;               // Wi-Fi spikes per second (each delays commands by spike_len)
	float spike_len = 0.2f;
	float head_report = 0.025f; // s between head angle reports
	unsigned seed = 1;
	// the plugin measures how long the head takes to act on a speed (x70-head-lag.hpp) and the law allows for what it
	// takes beyond the head it was tuned with; false: the law is told nothing (as before 21 Dec 2026)
	bool lag_meter = true;
	// faults seen on the real head (29 Nov 2026 test), off unless set:
	bool looks_too = false; // with the follower, also detector looks (every 'look' s) that see the right person
	float slide_t0 = -1.0f, slide_len = 0.0f, slide_deg = 0.0f; // the follower slides onto someone else this far
	float slide_v = 0.0f; // ... at this many degrees a second (0: it jumps there), then snaps back after slide_len
	float stuck_t0 = -1.0f;    // from here the measured head height stays where it was in the picture, at the
				   // top edge (the follower's box stuck there while he moves on)
	float report_stale = 0.0f; // s: the head's angle reports carry where it was this long ago (a camera link out
				   // of step, 29 Nov 2026: every answer read one or more requests late)
	// every bad_every s the follower gives no reading for bad_gap s, then bad_n readings bad_off of the width to the
	// right of him (a box on something else for a picture or two after a gap: pressure test, 10 Dec 2026)
	float bad_every = 0.0f, bad_gap = 0.2f, bad_off = 0.10f;
	int bad_n = 1;
};

struct trace
{
	std::vector<double> t;
	std::vector<float> subj, cam, vcam, vsubj, err, cmd; // pan
	std::vector<float> subj_tilt, cam_tilt, vcam_tilt;   // tilt (head top)
	std::vector<int> mode, tmode;
	std::vector<float> est_p, est_v, est_vq, err_tilt;           // what the plugin believed
	float width_deg = 13.0f, height_deg = 7.3f, body_deg = 5.0f; // as the plugin believes them
	float true_width_deg = 13.0f, true_height_deg = 7.3f;        // as they are
	double dt = 0.0;
	// the head's lag as the plugin measured it (x70-head-lag.hpp): the last value (-1: never known), the fits made,
	// and the allowance the law was given, averaged over the run
	float lag = -1.0f, lag_extra_mean = 0.0f;
	int lag_fits = 0;
};

// pan(t), head_top(t) of the presenter on the stage, degrees; body box height in degrees.
struct stage_path
{
	std::vector<double> t;
	std::vector<float> pan, head, body;
	std::vector<float> meas; // optional: where the detector puts him (pan, degrees) when that is not his body (an
				 // arm held out widens the box); empty: where he is
	bool visible(size_t) const { return true; }
};

// Any law with a 'set' (x70::law_settings) and step(law_input, dt) -> law_output can drive the simulated head.
// A law that also has on_frame(now, x, cam, width) sees every analysed picture as it arrives: where he is in it
// (share of the width from the left) and the head's pan when it was taken (for laws that work in the picture, as
// other trackers do).
template<class Law> inline trace run_law(const stage_path &path, const config &c, Law law);
template<class L, class = void> struct has_on_frame : std::false_type {};
template<class L>
struct has_on_frame<L, std::void_t<decltype(std::declval<L &>().on_frame(0.0, 0.0f, 0.0f, 0.0f))>> : std::true_type {};

inline trace run(const stage_path &path, const config &c, x70::law_settings set)
{
	x70::framing_law law;
	law.set = set;
	return run_law(path, c, law);
}

template<class Law> inline trace run_law(const stage_path &path, const config &c, Law law)
{
	const x70::law_settings set = law.set;
	const double dt = 1.0 / 240.0;
	std::mt19937 rng(c.seed);
	std::normal_distribution<float> nd(0.0f, 1.0f);
	std::uniform_real_distribution<float> ud(0.0f, 1.0f);

	// picture geometry: the true one, and the plugin's calibrated one
	x70::camera_geometry truth;
	truth.width = 1920.0f;
	truth.height = 1080.0f;
	truth.f_px = 0.5f * truth.width / std::tan(0.5f * c.hfov * 3.14159265f / 180.0f);
	truth.video_delay = c.video_delay;
	x70::camera_geometry g = truth;
	g.f_px *= 1.0f + c.fpx_error;
	g.video_delay = c.video_delay + c.delay_error;

	x70::stage_estimator est;
	x70::head_history hist;
	x70::head_lag_meter lagm;
	double extra_sum = 0.0;
	long extra_n = 0;
	x70::profile_state hp, ht; // head pan / tilt profile states
	x70::profile_limits lim_p{1, 1, 1}, lim_t{1, 1, 1};
	bool have_lim = false;
	// the camera starts framed on him, as an operator would have left it
	float cam_p = path.pan[0] - g.pan_of(set.frame_x * g.width);
	float cam_t = path.head[0] - g.tilt_of(set.headroom * g.height);
	float target_p = 0.0f, target_t = 0.0f;

	struct cmd_msg
	{
		double at;
		float vp, vt;
		x70::profile_limits lp, lt;
	};
	std::deque<cmd_msg> link; // plugin -> head
	struct frame_msg
	{
		double ready;
		double arrival;
		float x, y_top, body;
		bool precise;
		float cam; // the head's pan when the picture was taken
	};
	std::deque<frame_msg> frames;               // pictures on their way to / through the follower
	std::deque<x70::head_history::sample> past; // the head's own angles, for reports that come late
	double next_frame = 0.0, next_tick = 0.0, next_report = 0.0, next_send = 0.0, spike_until = -1.0;
	double next_look = 0.0;
	bool stuck_set = false;
	float stuck_y = 0.0f;
	double next_bad = c.bad_every > 0.0f ? c.bad_every : 1e18, bad_gap_until = -1.0;
	int bad_left = 0;
	float sent_p = 1e9f, sent_t = 1e9f;
	double last_send = -1.0;

	trace tr;
	tr.dt = dt;
	tr.width_deg = g.width_deg();
	tr.height_deg = g.height_deg();
	tr.true_width_deg = truth.width_deg();
	tr.true_height_deg = truth.height_deg();
	tr.body_deg = path.body.empty() ? 5.0f : path.body[0];
	x70::law_output out;
	size_t k = 0;
	const double T = path.t.back();
	for (double now = 0.0; now <= T; now += dt) {
		while (k + 1 < path.t.size() && path.t[k + 1] <= now)
			k++;
		const float sp = path.pan[k], sh = path.head[k], sb = path.body[k];
		const float sm = path.meas.empty() ? sp : path.meas[k]; // what the detector sees of him

		// the lens takes a picture every frame; it reaches the plugin video_delay later
		const double period = c.follower ? 1.0 / c.frame_rate : c.look;
		const bool sliding = c.slide_t0 >= 0.0f && now >= c.slide_t0 && now < c.slide_t0 + c.slide_len;
		const bool stuck = c.stuck_t0 >= 0.0f && now >= c.stuck_t0;
		if (stuck && !stuck_set) {
			stuck_y = std::min(truth.y_of(sh - cam_t), 0.0f); // at (or above) the top edge
			stuck_set = true;
		}
		if (now >= next_frame) {
			next_frame += period;
			float xp = truth.x_of(sm - cam_p) + nd(rng) * c.noise * truth.width;
			float yt = truth.y_of(sh - cam_t) + nd(rng) * c.noise * truth.width;
			if (sliding && c.follower) {
				float off = c.slide_deg;
				if (c.slide_v > 0.0f)
					off = std::copysign(std::min(std::fabs(c.slide_deg),
								     c.slide_v * (float)(now - c.slide_t0)),
							    c.slide_deg);
				xp = truth.x_of(sp + off - cam_p) + nd(rng) * c.noise * truth.width;
			}
			if (stuck)
				yt = stuck_y + nd(rng) * c.noise * truth.width;
			const float body_px = sb / truth.deg_per_px();
			const double arrival = now + c.video_delay;
			if (now >= next_bad) {
				next_bad += c.bad_every;
				bad_gap_until = now + c.bad_gap;
				bad_left = c.bad_n;
			}
			const bool in_gap = now < bad_gap_until;
			if (!in_gap && bad_left > 0) {
				bad_left--;
				xp += c.bad_off * truth.width;
			}
			if (!in_gap)
				frames.push_back({arrival + (c.follower ? c.follower_ms * 1e-3 : c.look_proc), arrival, xp,
						  yt, body_px, c.follower, cam_p});
		}
		if (c.follower && c.looks_too &&
		    now >= next_look) { // a detector look: the right person (slower, noisier)
			next_look += c.look;
			const float xp = truth.x_of(sm - cam_p) + nd(rng) * 2.0f * c.noise * truth.width;
			float yt = truth.y_of(sh - cam_t) + nd(rng) * 2.0f * c.noise * truth.width;
			if (stuck)
				yt = stuck_y; // the box is cut at the top edge in the looks too
			const double arrival = now + c.video_delay;
			frames.push_back({arrival + c.look_proc, arrival, xp, yt, sb / truth.deg_per_px(), false, cam_p});
		}
		std::stable_sort(frames.begin(), frames.end(),
				 [](const frame_msg &a, const frame_msg &b) { return a.ready < b.ready; });
		while (!frames.empty() && frames.front().ready <= now) {
			const frame_msg f = frames.front();
			frames.pop_front();
			x70::stage_estimator::measurement m;
			m.t_arrival = f.arrival;
			m.x = f.x;
			m.y_head_top = f.y_top;
			m.body_h = f.body;
			m.precise = f.precise;
			est.update(m, g, hist);
			if constexpr (has_on_frame<Law>::value)
				law.on_frame(now, f.x / truth.width, f.cam, g.width_deg());
		}

		// the head reports its angle (timestamped; the plugin knows the clock offset)
		past.push_back({now, cam_p, cam_t, hp.v, ht.v});
		while (past.size() > 1 && past[1].t <= now - c.report_stale)
			past.pop_front();
		if (now >= next_report) {
			next_report += c.head_report;
			const auto &r = past.front(); // where the head was report_stale ago, stamped now
			hist.add({now, r.pan, r.tilt, r.vpan, r.vtilt});
			lagm.reported(now, r.vpan);
		}

		// OBS tick: the law
		if (now >= next_tick) {
			next_tick += c.tick;
			float p, vp, h, vh;
			x70::law_input in;
			in.t = now;
			in.found = est.predict(now, p, vp, h, vh);
			in.subj_pan = p;
			in.subj_vpan = vp;
			in.subj_vpan_quick = est.get().vpan_quick;
			in.subj_vpan_pace = est.get().vpan_pace;
			in.precise = c.follower;
			in.subj_age = (float)std::max(0.0, now - est.get().t);
			in.subj_head = h;
			in.subj_vtilt = vh;
			in.body_deg = est.get().body_deg;
			x70::head_history::sample hs;
			if (hist.latest(hs)) {
				const float age = (float)(now - hs.t);
				in.cam_pan = hs.pan + hs.vpan * age;
				in.cam_tilt = hs.tilt + hs.vtilt * age;
				in.cam_vpan = hs.vpan;
				in.cam_vtilt = hs.vtilt;
			}
			in.width_deg = g.width_deg();
			in.height_deg = g.height_deg();
			in.frame_x_deg = g.pan_of(law.set.frame_x * g.width);
			in.head_y_deg = g.tilt_of(law.set.headroom * g.height);
			in.head_cut = stuck || truth.y_of(sh - cam_t) < 0.0f;
			if (c.lag_meter) {
				lagm.update(now, x70::head_lag_meter::v_low(g.width_deg()));
				in.head_lag = lagm.extra();
			}
			extra_sum += in.head_lag;
			extra_n++;
			out = law.step(in, (float)c.tick);
			// VISCA: changed speeds at most 50 a second, a repeat every 0.2 s
			const bool changed = std::fabs(out.vpan - sent_p) > 1e-3f ||
					     std::fabs(out.vtilt - sent_t) > 1e-3f;
			if (now >= next_send && (changed || now - last_send > 0.2)) {
				double at = now + c.wifi;
				if (now < spike_until)
					at = spike_until + c.wifi;
				link.push_back({at, out.vpan, out.vtilt, out.pan_lim, out.tilt_lim});
				lagm.sent(now, out.vpan, out.pan_lim, true);
				sent_p = out.vpan;
				sent_t = out.vtilt;
				last_send = now;
				next_send = now + 0.02;
			}
			if (c.spike_rate > 0.0f && ud(rng) < c.spike_rate * c.tick)
				spike_until = now + c.spike_len;
		}

		// the head: commands arrive, the profile moves the motors
		while (!link.empty() && link.front().at <= now) {
			target_p = link.front().vp;
			target_t = link.front().vt;
			lim_p = link.front().lp;
			lim_t = link.front()
					.lp; // the head has one profile for both axes: the pan limits (as x70-v2.cpp sends)
			have_lim = true;
			link.pop_front();
		}
		if (have_lim) {
			x70::profile_step(hp, target_p, lim_p, (float)dt);
			x70::profile_step(ht, target_t, lim_t, (float)dt);
		}
		cam_p += hp.v * (float)dt;
		cam_t += ht.v * (float)dt;

		tr.t.push_back(now);
		tr.subj.push_back(sp);
		tr.cam.push_back(cam_p);
		tr.vcam.push_back(hp.v);
		tr.err.push_back(sp - cam_p - g.pan_of(law.set.frame_x * g.width));
		tr.cmd.push_back(out.vpan);
		tr.mode.push_back((int)out.pmode);
		tr.subj_tilt.push_back(sh);
		tr.cam_tilt.push_back(cam_t);
		tr.vcam_tilt.push_back(ht.v);
		tr.tmode.push_back((int)out.tmode);
		{
			float p2 = 0, vp2 = 0, h2 = 0, vh2 = 0;
			est.predict(now, p2, vp2, h2, vh2);
			tr.est_p.push_back(p2);
			tr.est_v.push_back(vp2);
			tr.est_vq.push_back(est.get().vpan_quick);
			tr.err_tilt.push_back(out.err_tilt);
		}
	}
	tr.lag = lagm.lag();
	tr.lag_fits = lagm.fits_n();
	tr.lag_extra_mean = extra_n ? (float)(extra_sum / (double)extra_n) : 0.0f;
	// subject speed (smoothed over 0.17 s), for the measures
	const size_t n = tr.t.size();
	tr.vsubj.assign(n, 0.0f);
	const int w = 20;
	for (size_t i = 0; i < n; i++) {
		const size_t a = i >= (size_t)w ? i - w : 0, b = std::min(n - 1, i + w);
		tr.vsubj[i] = (float)((tr.subj[b] - tr.subj[a]) / ((b - a) * dt));
	}
	return tr;
}

// The stream numbers of docs/AUDIT.md Section 8, from a trace.
struct measures
{
	float travel_while_moving = 0; // share of the camera's travel while he moves
	float calm = 0;                // share of his standing time during which the camera moves
	float lag = 0;                 // s, best cross-correlation of his speed and the camera's
	float reversals_per_min = 0;
	float off_p99 = 0; // share of the width
	float tilt_moves_per_min = 0;
};

inline measures measure(const trace &tr, float body_deg)
{
	measures m;
	const size_t n = tr.t.size();
	const double dt = tr.dt;
	double tw = 0, tt = 0;
	long still = 0, still_mv = 0;
	for (size_t i = 0; i < n; i++) {
		const float vs = std::fabs(tr.vsubj[i]), vc = std::fabs(tr.vcam[i]);
		tt += vc * dt;
		if (vs > 0.15f * body_deg)
			tw += vc * dt;
		if (vs < 0.08f * body_deg) {
			still++;
			if (vc > 0.02f * body_deg)
				still_mv++;
		}
	}
	m.travel_while_moving = tt > 0 ? (float)(tw / tt) : 1.0f;
	m.calm = still ? (float)still_mv / (float)still : 0.0f;
	// reversals: pan direction changes between moves less than 2 s apart
	int last_sign = 0;
	double last_t = -10;
	int rev = 0;
	for (size_t i = 0; i < n; i++) {
		const int s = tr.vcam[i] > 0.02f * body_deg ? 1 : (tr.vcam[i] < -0.02f * body_deg ? -1 : 0);
		if (s != 0) {
			if (last_sign != 0 && s != last_sign && tr.t[i] - last_t < 2.0)
				rev++;
			last_sign = s;
			last_t = tr.t[i];
		}
	}
	const double minutes = (tr.t.back() - tr.t.front()) / 60.0;
	m.reversals_per_min = minutes > 0 ? (float)(rev / minutes) : 0.0f;
	// tilt moves
	int tm = 0;
	bool was = false;
	for (size_t i = 0; i < n; i++) {
		const bool mv = std::fabs(tr.vcam_tilt[i]) > 0.02f * body_deg;
		if (mv && !was)
			tm++;
		was = mv;
	}
	m.tilt_moves_per_min = minutes > 0 ? (float)(tm / minutes) : 0.0f;
	// lag: best correlation over 0-4 s in 50 ms steps
	double best_r = -2;
	float best = 0;
	const int step = (int)std::round(0.05 / dt);
	for (int L = 0; L <= (int)std::round(4.0 / dt); L += step) {
		double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
		long cnt = 0;
		for (size_t i = 0; i + L < n; i += 4) {
			const double a = tr.vsubj[i], b = tr.vcam[i + L];
			sa += a;
			sb += b;
			saa += a * a;
			sbb += b * b;
			sab += a * b;
			cnt++;
		}
		if (cnt < 10)
			break;
		const double cov = sab / cnt - (sa / cnt) * (sb / cnt);
		const double va = saa / cnt - (sa / cnt) * (sa / cnt), vb = sbb / cnt - (sb / cnt) * (sb / cnt);
		const double r = (va > 0 && vb > 0) ? cov / std::sqrt(va * vb) : 0;
		if (r > best_r) {
			best_r = r;
			best = (float)(L * dt);
		}
	}
	m.lag = best;
	std::vector<float> off(n);
	for (size_t i = 0; i < n; i++)
		off[i] = std::fabs(tr.err[i]) / tr.width_deg;
	std::sort(off.begin(), off.end());
	m.off_p99 = n ? off[(size_t)(0.99 * (n - 1))] : 0;
	return m;
}

} // namespace x70sim
