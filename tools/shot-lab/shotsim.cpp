// Lab harness for the shot planner: the closed-loop motor simulator (tests/x70-sim.hpp, the plugin's real law) on a
// movement recording, then the planner on what the plugin would have had (his place per analysed picture, the head's
// reports), for every outgoing frame at 60 a second.  Output: binary rows of 6 float32: recording, t, him, motor,
// picture middle, offset.  Prints frames, ns_per_frame, worst_ns, over_margin (largest |offset| / width less the
// margin: must be <= 0), max_accel60 (largest jolt between two frames, widths / s2).
//   shotsim <stage.csv> <width_deg> <normal|lively|calm> <out.bin> key=value ...
// A recording is a csv: rec,t,pan,body (which stretch, s, his place in degrees, his height in degrees), 15 rows a second.
// Keys: L (s his news runs ahead of the frame asked for; below zero: that old), camlead (s the head's angle is known
// ahead; default as his news), liveset / tiltset (the planner's presets), p.<name> (one planner setting), clock, drop,
// gap_every / gap_len / lostcall, sure / sure_acc / sure_dir / sure_lead (word on whether he goes, from the truth;
// sure=2 with sure_hit / sure_false / sure_p / sure_min: as a detector would tell it),
// camgap_every / camgap_len, stale / stale_len, cut_every, wide, and the simulator's and
// the law's own (fps, noise, wifi, delay_error, seed, hand_k, comfort, ...).
#include "x70-sim.hpp"
#include "x70-shot-planner.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

using namespace x70sim;

static bool load(const char *fn, std::vector<stage_path> &out)
{
	std::ifstream f(fn);
	if (!f)
		return false;
	std::string line;
	int cur = -1;
	std::vector<double> t;
	std::vector<float> z, b;
	auto flush = [&]() {
		if (t.size() < 300)
			return;
		stage_path p;
		const size_t n = t.size();
		for (size_t i = 0; i < n; i++) {
			const size_t a = i >= 7 ? i - 7 : 0, c = std::min(n - 1, i + 7);
			double s = 0;
			for (size_t j = a; j <= c; j++)
				s += z[j];
			p.t.push_back(t[i]);
			p.pan.push_back((float)(s / (double)(c - a + 1)));
			p.meas.push_back(z[i]);
			p.head.push_back(0.0f);
			p.body.push_back(b[i]);
		}
		out.push_back(p);
	};
	while (std::getline(f, line)) {
		if (line.empty() || line[0] == '#' || line[0] == 'r')
			continue;
		std::stringstream ss(line);
		std::string a, tt, pan, body;
		std::getline(ss, a, ',');
		std::getline(ss, tt, ',');
		std::getline(ss, pan, ',');
		std::getline(ss, body, ',');
		const int r = atoi(a.c_str());
		if (r != cur) {
			flush();
			t.clear();
			z.clear();
			b.clear();
			cur = r;
		}
		t.push_back(atof(tt.c_str()));
		z.push_back((float)atof(pan.c_str()));
		b.push_back((float)atof(body.c_str()));
	}
	flush();
	return !out.empty();
}

struct frame_tap
{
	double t_proc;
	float x, cam;
};
struct tap_law : x70::framing_law
{
	std::vector<frame_tap> *tap = nullptr;
	void on_frame(double now, float x, float cam, float) { tap->push_back({now, x, cam}); }
};

#include "shotsim-params.inc"

int main(int argc, char **argv)
{
	std::vector<stage_path> shots;
	if (argc < 5 || !load(argv[1], shots)) {
		printf("usage/load failed\n");
		return 1;
	}
	config c;
	c.hfov = (float)atof(argv[2]);
	c.video_delay = 0.18f;
	c.noise = 0.0f;
	c.follower = true;
	c.looks_too = false;
	c.frame_rate = 26.0f;
	c.spike_len = 0.3f;
	x70::law_settings set;
	if (!strcmp(argv[3], "calm"))
		x70::feel_calm(set);
	else if (!strcmp(argv[3], "lively"))
		x70::feel_lively(set);
	else
		x70::feel_normal(set);
	set.comfort = 0.10f;
	set.lead = 0.0f;
	x70::shot_settings ps;
	double L = 1.0, clock_err = 0.0, drop = 0.0, gap_every = 0.0, gap_len = 0.5, cut_every = 0.0, wide = 1.0;
	int lostcall = 0, pseed = 7;
	int sure_mode = 0, sure_dir = 0;
	double sure_acc = 1.0, sure_lead = 0.0;
	// sure=2, as a detector would: "he goes" told for sure_hit of the goes and sure_false of the leans (those that
	// take him sure_min of the width or more), with sure_p as how sure; nothing said otherwise
	double sure_min = 0.03, sure_hit = 0.7, sure_false = 0.1, sure_p = 0.875;
	long told_right = 0, told_wrong = 0, goes_n = 0, leans_n = 0;
	bool use_tilt = false, use_live = false;
	double camlead = 1e9, stale_every = 0.0, stale_len = 0.1, camgap_every = 0.0, camgap_len = 0.5;
	for (int a = 5; a < argc; a++) {
		const char *eq = strchr(argv[a], '=');
		if (!eq)
			continue;
		const std::string k(argv[a], eq - argv[a]);
		const float val = (float)atof(eq + 1);
		if (k.rfind("p.", 0) == 0) { // the planner's settings: p.name=value (some names are the motor law's too)
			if (set_shot_param(ps, k.substr(2), val))
				continue;
			printf("unknown planner setting %s\n", argv[a]);
			return 2;
		}
#define OV(name) \
	if (k == #name) { \
		set.name = val; \
		continue; \
	}
		OV(kp) OV(v_max) OV(accel) OV(decel) OV(jerk) OV(comfort) OV(trim_dead) OV(cmd_tau) OV(t_off) OV(v_off)
		OV(far_off) OV(reframe_after) OV(reframe_speed) OV(walk_grace) OV(lookahead) OV(pace_stop) OV(v_on)
		OV(t_on) OV(disp) OV(horizon) OV(start_frac) OV(confirm) OV(heading_far) OV(drift_dist) OV(lead)
		OV(glide_v) OV(walk_v) OV(glide_dist) OV(walk_dist) OV(glide_far) OV(walk_far) OV(hand_k) OV(hand_ff)
		OV(hand_near) OV(hand_far) OV(hand_place) OV(hand_up) OV(hand_down) OV(hand_wait) OV(hand_min)
		OV(hand_rate)
#undef OV
		if (k == "delay") { c.video_delay = val; continue; }
		if (k == "seed") { c.seed = (unsigned)val; continue; }
		if (k == "wifi") { c.wifi = val; continue; }
		if (k == "delay_error") { c.delay_error = val; continue; }
		if (k == "spike") { c.spike_rate = val; continue; }
		if (k == "report_stale") { c.report_stale = val; continue; }
		if (k == "fps") { c.frame_rate = val; continue; }
		if (k == "looks_only") { c.follower = val == 0; continue; }
		if (k == "noise") { c.noise = val; continue; }
		if (k == "spike_len") { c.spike_len = val; continue; }
		if (k == "bad_every") { c.bad_every = val; continue; }
		if (k == "bad_gap") { c.bad_gap = val; continue; }
		if (k == "bad_off") { c.bad_off = val; continue; }
		if (k == "bad_n") { c.bad_n = (int)val; continue; }
		// the planner's side
		if (k == "L") { L = val; continue; }
		if (k == "clock") { clock_err = val; continue; }       // frame labels against the measurement clock, s
		if (k == "drop") { drop = val; continue; }             // share of his readings that never reach the planner
		if (k == "gap_every") { gap_every = val; continue; }   // every so many s the planner gets no reading ...
		if (k == "gap_len") { gap_len = val; continue; }       // ... for this long
		if (k == "lostcall") { lostcall = (int)val; continue; } // ... and is told so (lost())
		if (k == "cut_every") { cut_every = val; continue; }   // reset() every so many s
		if (k == "pseed") { pseed = (int)val; continue; }
		if (k == "wide") { wide = val; continue; } // the lens zoomed out by this factor (hfov given is the outgoing width)
		if (k == "liveset") { use_live = val != 0; continue; }
		if (k == "sure") { sure_mode = (int)val; continue; }      // 1: the planner is told, during each of his moves, whether he goes for good (from the truth)
		if (k == "sure_acc") { sure_acc = val; continue; }        // ... right this often (each move's word is wrong with 1 - this)
		if (k == "sure_dir") { sure_dir = (int)val; continue; }    // ... and the way he goes comes with the word
		if (k == "sure_lead") { sure_lead = val; continue; }
		if (k == "sure_hit") { sure_hit = val; continue; }
		if (k == "sure_false") { sure_false = val; continue; }
		if (k == "sure_p") { sure_p = val; continue; }
		if (k == "sure_min") { sure_min = val; continue; }      // ... and known this long before the place shows it
		if (k == "camlead") { camlead = val; continue; } // s the head's angle is known ahead of the frame's moment (default: as his news)
		if (k == "stale") { stale_every = val; continue; } // every so many s his news is stale_len older than usual
		if (k == "stale_len") { stale_len = val; continue; }
		if (k == "camgap_every") { camgap_every = val; continue; } // every so many s the head's reports are missing ...
		if (k == "camgap_len") { camgap_len = val; continue; }     // ... for this long
		if (k == "tiltset") { use_tilt = val != 0; continue; }
		if (set_shot_param(ps, k, val))
			continue;
		printf("unknown override %s\n", argv[a]);
		return 2;
	}
	if (use_tilt || use_live) { // presets first, then the single settings given on the command line again
		const float m = ps.margin;
		ps = use_tilt ? x70::shot_settings::tilt() :
				x70::shot_settings::live();
		ps.margin = m;
		for (int a = 5; a < argc; a++) {
			const char *eq = strchr(argv[a], '=');
			if (eq && !strncmp(argv[a], "p.", 2))
				set_shot_param(ps, std::string(argv[a] + 2, eq - argv[a] - 2), (float)atof(eq + 1));
		}
	}
	const float W_out = c.hfov; // the outgoing picture's width, degrees
	c.hfov = (float)(c.hfov * wide);
	FILE *fo = fopen(argv[4], "wb");
	if (!fo)
		return 3;
	double ns = 0, worst_ns = 0;
	long frames = 0, calls = 0;
	double max_over = -1.0, max_d2 = 0.0;
	std::mt19937 prng((unsigned)pseed);
	std::uniform_real_distribution<float> ud(0.0f, 1.0f);
	int shot = 0;
	for (const auto &p : shots) {
		std::vector<frame_tap> tap;
		tap_law law;
		law.set = set;
		law.tap = &tap;
		const trace tr = run_law(p, c, law);
		const double dt = tr.dt;
		const size_t n = tr.t.size();
		const float f_px = 0.5f * 1920.0f / std::tan(0.5f * c.hfov * 3.14159265f / 180.0f);
		auto cam_at = [&](double t) -> float {
			// the head's reports, 40 a second, joined by straight lines (as the plugin's history does)
			const double u = t / 0.025;
			long i = (long)std::floor(u);
			const double fr = u - (double)i;
			auto rep = [&](long k) {
				long j = (long)std::lround((double)k * 0.025 / dt);
				j = std::max(0L, std::min((long)n - 1, j));
				return (double)tr.cam[(size_t)j];
			};
			return (float)(rep(i) * (1 - fr) + rep(i + 1) * fr);
		};
		// his place as the plugin has it: per analysed picture, stamped with the time it believes the picture was taken
		struct him_s
		{
			double t_arr, t;
			float deg;
			bool gap;
		};
		std::vector<him_s> hs;
		const double lat = c.video_delay + c.follower_ms * 1e-3;
		for (const auto &f : tap) {
			const double t_cap = std::floor((f.t_proc - lat) / dt + 0.5) * dt;
			const double t_lbl = t_cap - c.delay_error;
			const float ang = std::atan((f.x - 0.5f) * 1920.0f / f_px) * 180.0f / 3.14159265f;
			bool gap = false;
			if (gap_every > 0 && std::fmod(t_cap, gap_every) < gap_len && t_cap > gap_every)
				gap = true;
			if (drop > 0 && ud(prng) < drop)
				continue;
			hs.push_back({f.t_proc, t_lbl, cam_at(t_lbl) + ang, gap});
		}
		// "he goes": his moves from the truth (stretches faster than 3 % of the width a second); one that takes him 6 % or
		// more and does not bring him back within 1.5 s is a setting-off (1), any other a lean (0); -1: he stands
		std::vector<signed char> go(n, -1);
		std::vector<signed char> gd(n, 0); // which way
		if (sure_mode) {
			const int hw = (int)std::lround(0.125 / dt), after = (int)std::lround(1.5 / dt);
			auto sp = [&](size_t i) { const size_t a = i >= (size_t)hw ? i - hw : 0, b = std::min(n - 1, i + hw); return (tr.subj[b] - tr.subj[a]) / ((b - a) * dt) / W_out; };
			size_t i = 0;
			while (i < n) {
				while (i < n && std::fabs(sp(i)) <= 0.03) i++;
				const size_t a = i;
				while (i < n && std::fabs(sp(i)) > 0.03) i++;
				const size_t b = i;
				if (b <= a) break;
				const double d = (tr.subj[std::min(n - 1, b)] - tr.subj[a]) / W_out, later = (tr.subj[std::min(n - 1, b + after)] - tr.subj[a]) / W_out;
				bool goes = std::fabs(d) >= 0.06 && later * d > 0 && std::fabs(later) >= 0.5 * std::fabs(d);
				if (sure_mode == 2) {
					double peak = 0.0;
					for (size_t j = a; j < b; j++) peak = std::max(peak, (double)(std::fabs(tr.subj[j] - tr.subj[a]) / W_out));
					if (!goes && peak < sure_min) continue;
					(goes ? goes_n : leans_n)++;
					const bool says = ud(prng) < (goes ? sure_hit : sure_false);
					(goes ? told_right : told_wrong) += says;
					for (size_t j = a; j < b; j++) { go[j] = says ? 2 : -1; gd[j] = d > 0 ? 1 : -1; }
					continue;
				}
				if (ud(prng) > sure_acc) goes = !goes;
				for (size_t j = a; j < b; j++) { go[j] = goes ? 1 : 0; gd[j] = d > 0 ? 1 : -1; }
			}
		}
		x70::shot_planner pl(ps);
		pl.reset(0.0);
		const double D = L + lat;
		size_t ih = 0;
		long ic = 0;
		const double T = tr.t.back() - L - 0.3;
		double prev = 0, prev2 = 0;
		double next_cut = cut_every > 0 ? cut_every : 1e18;
		for (long f = 0;; f++) {
			const double tf = (double)f / 60.0;
			if (tf > T)
				break;
			const double w = tf + D;
			// the head's angle is known this far ahead of the frame's moment, his place up to L ahead (L < 0: news that old)
			const double w_cam = camlead < 1e8 ? tf + camlead : w;
			const double late = stale_every > 0 && std::fmod(tf, stale_every) < 1.0 ? stale_len : 0.0;
			const auto t0 = std::chrono::steady_clock::now();
			if (tf >= next_cut) {
				pl.reset(tf - c.delay_error - clock_err);
				next_cut += cut_every;
			}
			// feed what has arrived by now, in the order it arrived
			for (;;) {
				const double tc = (double)ic * 0.025;
				const bool hc = tc <= w_cam, hh = ih < hs.size() && hs[ih].t_arr <= w - late;
				if (!hc && !hh)
					break;
				if (hc && (!hh || tc <= hs[ih].t_arr)) {
					long j = (long)std::lround(tc / dt);
					j = std::min((long)n - 1, j);
					if (!(camgap_every > 0 && tc > camgap_every && std::fmod(tc, camgap_every) < camgap_len))
						pl.camera(tc, tr.cam[(size_t)j]);
					ic++;
				} else {
					if (!hs[ih].gap)
						pl.him(hs[ih].t, hs[ih].deg, 1.0f);
					if (sure_mode) { // the word on his move comes with the same news, and knows sure_lead ahead
						const long j = std::min((long)n - 1, std::max(0L, std::lround((hs[ih].t + c.delay_error + sure_lead) / dt)));
						if (go[(size_t)j] >= 0)
							pl.sure(hs[ih].t, go[(size_t)j] == 2 ? (float)sure_p : (float)(go[(size_t)j] ? sure_acc : 1.0 - sure_acc), sure_dir ? gd[(size_t)j] : 0);
					}
					else if (lostcall)
						pl.lost(hs[ih].t);
					ih++;
				}
				calls++;
			}
			const float off = pl.at(tf - c.delay_error - clock_err, W_out);
			const auto t1 = std::chrono::steady_clock::now();
			const double d = (double)std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
			ns += d;
			if (f > 600)
				worst_ns = std::max(worst_ns, d);
			frames++;
			size_t j = (size_t)std::lround(tf / dt);
			j = std::min(n - 1, j);
			const float pic = tr.cam[j] + off;
			max_over = std::max(max_over, (double)std::fabs(off) / W_out - ps.margin);
			if (f >= 2)
				max_d2 = std::max(max_d2, std::fabs((double)pic - 2 * prev + prev2) * 3600.0 / W_out);
			prev2 = prev;
			prev = pic;
			const float q[6] = {(float)shot, (float)tf, tr.subj[j], tr.cam[j], pic, off};
			fwrite(q, 4, 6, fo);
		}
		shot++;
	}
	fclose(fo);
	printf("frames %ld ns_per_frame %.0f worst_ns %.0f over_margin %.5f max_accel60 %.3f goes %ld leans %ld told_right %ld told_wrong %ld\n", frames,
	       ns / (double)std::max(1L, frames), worst_ns, max_over, max_d2, goes_n, leans_n, told_right, told_wrong);
	return 0;
}
