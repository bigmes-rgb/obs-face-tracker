// Tests of the background-shift measurement and the camera calibration on rendered pictures with known values.
// Exit code = number of failed checks.
//   g++ -O2 -std=c++17 tests/test-x70-calibration.cpp src/x70-calibration.cpp src/x70-global-motion.cpp -o t
#include "../src/x70-calibration.hpp"
#include "../src/x70-global-motion.hpp"
#include "../src/x70-motion-profile.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

static int failures = 0;
static void check(bool ok, const char *what, double v, const char *cond)
{
	printf("  [%s] %-58s %9.4f   (pass: %s)\n", ok ? " ok " : "FAIL", what, v, cond);
	if (!ok)
		failures++;
}

// A stage-like texture: smooth random blobs of several sizes, values 0..255.
struct texture
{
	int w, h;
	std::vector<float> v;
	texture(int w_, int h_, unsigned seed, float contrast) : w(w_), h(h_), v((size_t)w_ * h_, 128.0f)
	{
		std::mt19937 rng(seed);
		std::uniform_real_distribution<float> u(0, 1);
		for (int k = 0; k < 2500; k++) {
			const float cx = u(rng) * w, cy = u(rng) * h, r = 3 + 40 * u(rng) * u(rng),
				    a = (u(rng) - 0.5f) * 160 * contrast;
			const int x0 = std::max(0, (int)(cx - 3 * r)), x1 = std::min(w, (int)(cx + 3 * r));
			const int y0 = std::max(0, (int)(cy - 3 * r)), y1 = std::min(h, (int)(cy + 3 * r));
			for (int y = y0; y < y1; y++)
				for (int x = x0; x < x1; x++) {
					const float d2 = ((x - cx) * (x - cx) + (y - cy) * (y - cy)) / (r * r);
					v[(size_t)y * w + x] += a * std::exp(-d2);
				}
		}
		for (auto &p : v)
			p = std::max(0.0f, std::min(255.0f, p));
	}
	float at(float x, float y) const
	{
		const int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
		if (x0 < 0 || y0 < 0 || x0 + 1 >= w || y0 + 1 >= h)
			return 128.0f;
		const float fx = x - x0, fy = y - y0;
		const float *p = &v[(size_t)y0 * w + x0];
		return (p[0] * (1 - fx) + p[1] * fx) * (1 - fy) + (p[w] * (1 - fx) + p[w + 1] * fx) * fy;
	}
};

struct truth_s
{
	float hfov = 13.0f, delay = 0.12f, back_pan = 0.30f, back_tilt = 0.20f;
	bool live = true;      // false: another camera's picture (does not move with the head)
	float contrast = 1.0f; // 0 = a plain wall
	unsigned seed = 7;
	// 0: the button's scripted moves. Ordinary movement, 12 s, for the automatic calibration:
	// 1: joystick, back and forth with rests; 2: tracking, one way with stops; 3: a steady pan already under way.
	int motion = 0;
	float known_delay = -1.0f; // the delay the automatic calibration already knows (s; < 0 none)
	float head_late = 0.0f;    // s: the head's angles stamped this late (a camera link out of step, 29 Nov)
	// A Wi-Fi spell: no report from the head between these times (13 Dec 2026: 37 such spells of 1-2.4 s in 20
	// minutes); with gap_every, a report every so often through it (the link's late replies, each with its true time)
	double gap0 = -1.0, gap1 = -1.0, gap_every = 0.0;
};

// Wanted head speeds (degrees / s) of the ordinary movements.
static void ordinary_motion(int motion, double t, float &vp, float &vt)
{
	struct seg
	{
		double t0, t1;
		float vp, vt;
	};
	static const seg joystick[] = {
		{1.0, 3.5, 1.5f, 0.0f}, {5.0, 7.0, -1.0f, 0.0f}, {8.0, 9.5, 2.0f, 0.3f}, {10.2, 11.0, -0.8f, -0.4f}};
	static const seg tracking[] = {{1.0, 4.0, 0.8f, 0.0f}, {6.0, 8.0, 1.2f, 0.0f}, {9.5, 10.5, 0.6f, 0.0f}};
	vp = vt = 0.0f;
	if (motion == 3) {
		vp = 1.0f;
		return;
	}
	const seg *s = motion == 1 ? joystick : tracking;
	const int n = motion == 1 ? 4 : 3;
	for (int i = 0; i < n; i++)
		if (t >= s[i].t0 && t < s[i].t1) {
			vp = s[i].vp;
			vt = s[i].vt;
		}
}

static x70::calib_result run_calibration(const truth_s &tr, float &gm_ratio)
{
	const int GW = 240, GH = 135, SCALE = 8; // small picture; the full picture is 1920 x 1080
	const float f_full = 960.0f / std::tan(0.5f * tr.hfov * 3.14159265f / 180.0f);
	const float f_small = f_full / SCALE;
	texture tex(1400, 700, tr.seed, tr.contrast);
	std::mt19937 rng(tr.seed + 1);
	std::normal_distribution<float> nd(0, 1);
	std::uniform_real_distribution<float> ud(0, 1);

	x70::camera_calibrator cal;
	x70::global_motion gm;
	x70::profile_limits lim{10.0f, 15.0f, 60.0f};
	x70::profile_state sp, st;
	if (tr.motion == 3)
		sp.v = 1.0f;                                // already panning when the window starts
	float head_p = 0, head_t = 0, cam_p = 0, cam_t = 0; // head (motor side) and camera (after the gears' play)
	const double dt = 1.0 / 1000.0;
	cal.known_delay = tr.known_delay;
	cal.begin(0.0);
	double next_report = 0.0, next_frame = 0.0;
	struct pending
	{
		double arrive;
		std::vector<uint8_t> img;
		std::vector<x70::gm_rect> ignore;
	};
	std::vector<pending> queue;
	double sum_true = 0, sum_meas = 0; // sums of |shift| per picture
	std::vector<float> per_true;       // true shift of each rendered picture (small pixels), in order
	std::vector<float> per_meas;
	float last_cam_p_frame = 0;
	bool have_last = false;
	const double T = tr.motion ? 12.0 : cal.duration() + 0.8;
	for (double t = 0; t <= T; t += dt) {
		float vp = 0, vt = 0;
		if (tr.motion)
			ordinary_motion(tr.motion, t, vp, vt);
		else
			cal.script(t, vp, vt);
		x70::profile_step(sp, vp, lim, (float)dt);
		x70::profile_step(st, vt, lim, (float)dt);
		head_p += sp.v * (float)dt;
		head_t += st.v * (float)dt;
		// the camera follows the motor through the gears' play
		if (head_p - cam_p > 0.5f * tr.back_pan)
			cam_p = head_p - 0.5f * tr.back_pan;
		else if (head_p - cam_p < -0.5f * tr.back_pan)
			cam_p = head_p + 0.5f * tr.back_pan;
		if (head_t - cam_t > 0.5f * tr.back_tilt)
			cam_t = head_t - 0.5f * tr.back_tilt;
		else if (head_t - cam_t < -0.5f * tr.back_tilt)
			cam_t = head_t + 0.5f * tr.back_tilt;
		if (t >= next_report && t >= tr.gap0 && t < tr.gap1) {
			next_report += tr.gap_every > 0.0 ? tr.gap_every : 0.025;
			if (tr.gap_every > 0.0)
				cal.add_head(t + (ud(rng) - 0.5) * 0.002, head_p, head_t);
		} else if (t >= next_report) {
			next_report += 0.025;
			cal.add_head(t + tr.head_late + (ud(rng) - 0.5) * 0.002, head_p,
				     head_t); // the head reports its motor angle
		}
		if (t >= next_frame) {
			next_frame += 1.0 / 30.0;
			// render the small picture: the camera at (cam_p, cam_t); a pan right slides the background left
			const float ox = tr.live ? cam_p * f_small * 3.14159265f / 180.0f : 0.0f;
			const float oy = tr.live ? -cam_t * f_small * 3.14159265f / 180.0f : 0.0f;
			pending pf;
			pf.arrive = t + tr.delay;
			pf.img.resize((size_t)GW * GH);
			// a person walking across the picture (dark box), left out of the measurement like the plugin does
			const int px0 = (int)(60 + 40 * std::sin(t)), py0 = 30;
			for (int y = 0; y < GH; y++)
				for (int x = 0; x < GW; x++) {
					float g = tex.at(300.0f + x + ox, 250.0f + y + oy) + nd(rng) * 2.0f;
					if (x >= px0 && x < px0 + 30 && y >= py0 && y < py0 + 90)
						g = 40.0f;
					pf.img[(size_t)y * GW + x] = (uint8_t)std::max(0.0f, std::min(255.0f, g));
				}
			pf.ignore.push_back({px0 - 3, py0 - 3, px0 + 33, py0 + 93});
			if (have_last) {
				const float d = tr.live ? -(cam_p - last_cam_p_frame) * f_small * 3.14159265f / 180.0f
							: 0.0f;
				sum_true += std::fabs(d);
				per_true.push_back(d);
			}
			last_cam_p_frame = cam_p;
			have_last = true;
			queue.push_back(pf);
		}
		while (!queue.empty() && queue.front().arrive <= t) {
			const auto r = gm.update(queue.front().img, GW, GH, queue.front().ignore);
			if (r.ok) {
				cal.add_picture(queue.front().arrive, r.dx * SCALE, r.dy * SCALE,
						std::min(r.conf_x, r.conf_y));
				sum_meas += std::fabs(r.dx);
				per_meas.push_back(r.dx);
			} else {
				cal.add_picture(queue.front().arrive, 0, 0, 0);
				per_meas.push_back(0);
			}
			queue.erase(queue.begin());
		}
	}
	// measured against true on the pictures where the camera moved (pictures arrive in order, one behind: the first
	// picture gives no shift)
	{
		double st = 0, sm = 0;
		for (size_t i = 0; i < per_true.size() && i + 1 < per_meas.size(); i++) {
			if (std::fabs(per_true[i]) < 0.3f)
				continue;
			st += std::fabs(per_true[i]);
			sm += per_meas[i + 1] * (per_true[i] > 0 ? 1.0 : -1.0);
		}
		gm_ratio = st > 0 ? (float)(sm / st) : 0.0f;
	}
	(void)sum_meas;
	if (getenv("X70_CAL_DEBUG")) {
		for (size_t i = 0; i < per_true.size() && i < per_meas.size(); i++)
			fprintf(stderr, "%zu %.3f %.3f\n", i, per_true[i], per_meas[i]);
	}
	return cal.solve();
}

int main()
{
	printf("== Calibration on rendered pictures with known values\n");
	for (unsigned seed : {7u, 11u, 23u}) {
		truth_s tr;
		tr.seed = seed;
		float ratio = 0;
		const auto r = run_calibration(tr, ratio);
		const float f_true = 960.0f / std::tan(0.5f * tr.hfov * 3.14159265f / 180.0f);
		printf(" texture %u: %s\n", seed, r.message.c_str());
		check(std::fabs(ratio - 1.0f) < 0.03f, "background shift measured / true (moving pictures)", ratio,
		      "1 +/- 0.03");
		check(r.ok, "calibration succeeded", r.ok, "1");
		check(std::fabs(r.f_px / f_true - 1.0f) < 0.02f, "focal length / true", r.f_px / f_true, "1 +/- 0.02");
		check(std::fabs(r.delay - tr.delay) < 0.012f, "video delay (s), true 0.120", r.delay, "+/- 0.012");
		check(std::fabs(r.backlash_pan - tr.back_pan) < 0.06f, "pan backlash (deg), true 0.30", r.backlash_pan,
		      "+/- 0.06");
		check(std::fabs(r.backlash_tilt - tr.back_tilt) < 0.08f, "tilt backlash (deg), true 0.20",
		      r.backlash_tilt, "+/- 0.08");
		check(std::fabs(r.f_px_tilt / f_true - 1.0f) < 0.10f, "tilt focal length / true (square pixels)",
		      r.f_px_tilt / f_true, "1 +/- 0.10");
		check(r.delay_measured && r.backlash_pan_measured, "the scripted moves tell delay and pan play apart",
		      r.delay_measured + r.backlash_pan_measured, "2 of 2");
		check(!r.backlash_tilt_measured || std::fabs(r.backlash_tilt - tr.back_tilt) < 0.08f,
		      "tilt play right or not claimed", r.backlash_tilt_measured, "right if 1");
	}
	{
		truth_s tr;
		tr.back_pan = 0.0f;
		tr.back_tilt = 0.0f;
		tr.delay = 0.07f;
		tr.hfov = 30.0f;
		float ratio;
		const auto r = run_calibration(tr, ratio);
		printf(" wide shot, no backlash, 70 ms: %s\n", r.message.c_str());
		const float f_true = 960.0f / std::tan(0.5f * tr.hfov * 3.14159265f / 180.0f);
		check(r.ok && std::fabs(r.f_px / f_true - 1.0f) < 0.02f, "wide shot: focal length / true",
		      r.f_px / f_true, "1 +/- 0.02");
		check(std::fabs(r.delay - tr.delay) < 0.012f, "wide shot: video delay (s), true 0.070", r.delay,
		      "+/- 0.012");
		check(r.backlash_pan < 0.06f, "wide shot: pan backlash (deg), true 0", r.backlash_pan, "< 0.06");
		check(r.backlash_pan_measured, "wide shot: no play is measured as such", r.backlash_pan_measured, "1");
	}
	// Automatic calibration from ordinary movement (12 s windows). What it needs: the fit accepted (as the plugin
	// does, 99 % or better); the focal length right; and each of delay and play either right or reported as not
	// measurable, never a wrong value reported as measured.
	printf("\n== Automatic calibration from ordinary movement (12 s of joystick, tracking or a steady pan)\n");
	const char *names[] = {"", "joystick, back and forth", "tracking, one way with stops", "steady pan under way"};
	for (int motion = 1; motion <= 3; motion++)
		for (unsigned seed : {7u, 11u}) {
			truth_s tr;
			tr.motion = motion;
			tr.seed = seed;
			float ratio = 0;
			const auto r = run_calibration(tr, ratio);
			const float f_true = 960.0f / std::tan(0.5f * tr.hfov * 3.14159265f / 180.0f);
			char what[120];
			printf(" %s, texture %u: %s [delay %s, pan play %s]\n", names[motion], seed, r.message.c_str(),
			       r.delay_measured ? "measured" : "not measurable",
			       r.backlash_pan_measured ? "measured" : "not measurable");
			snprintf(what, sizeof what, "%s: accepted (fit >= 99 %%)", names[motion]);
			check(r.ok && r.r2 >= 0.99f, what, r.r2, ">= 0.99");
			snprintf(what, sizeof what, "%s: focal length / true", names[motion]);
			check(std::fabs(r.f_px / f_true - 1.0f) < 0.03f, what, r.f_px / f_true, "1 +/- 0.03");
			snprintf(what, sizeof what, "%s: delay (s) right or not claimed", names[motion]);
			check(!r.delay_measured || std::fabs(r.delay - tr.delay) < 0.015f, what, r.delay,
			      "+/- 0.015 if measured");
			snprintf(what, sizeof what, "%s: pan play (deg) right or not claimed", names[motion]);
			check(!r.backlash_pan_measured || std::fabs(r.backlash_pan - tr.back_pan) < 0.08f, what,
			      r.backlash_pan, "+/- 0.08 if measured");
			snprintf(what, sizeof what, "%s: tilt play (deg) right or not claimed", names[motion]);
			check(!r.backlash_tilt_measured || std::fabs(r.backlash_tilt - tr.back_tilt) < 0.10f, what,
			      r.backlash_tilt, "+/- 0.10 if measured");
			if (motion == 1) {
				snprintf(what, sizeof what, "%s: delay and pan play measured", names[motion]);
				check(r.delay_measured && r.backlash_pan_measured, what,
				      r.delay_measured + r.backlash_pan_measured, "2 of 2");
			}
			if (motion == 2) {
				snprintf(what, sizeof what, "%s: delay measured (it starts and stops)", names[motion]);
				check(r.delay_measured, what, r.delay_measured, "1");
			}
			if (motion == 3) {
				snprintf(what, sizeof what, "%s: delay not claimed (no start or stop)", names[motion]);
				check(!r.delay_measured, what, r.delay_measured, "0");
			}
		}
	{
		// a steady pan cannot tell the delay; with the delay already known, the picture width is still measured
		// (at the church a zoom measured with a 99.97 % fit was thrown away because its delay wandered to the
		// edge of the range)
		for (float zoom : {1.0f, 0.5f}) {
			truth_s tr;
			tr.motion = 3;
			tr.hfov = 13.0f * zoom;
			tr.known_delay = tr.delay;
			float ratio = 0;
			const auto r = run_calibration(tr, ratio);
			const float f_true = 960.0f / std::tan(0.5f * tr.hfov * 3.14159265f / 180.0f);
			char what[120];
			snprintf(what, sizeof what, "steady pan, delay known, picture %.1f deg: accepted", tr.hfov);
			check(r.ok && r.r2 >= 0.99f, what, r.r2, ">= 0.99");
			snprintf(what, sizeof what, "steady pan, delay known, picture %.1f deg: focal length / true",
				 tr.hfov);
			check(std::fabs(r.f_px / f_true - 1.0f) < 0.03f, what, r.f_px / f_true, "1 +/- 0.03");
			snprintf(what, sizeof what, "steady pan, delay known: the delay used is the known one");
			check(!r.delay_measured && std::fabs(r.delay - tr.delay) < 0.001f, what, r.delay,
			      "0.120, not measured");
		}
	}
	{
		// the camera link out of step: the head's angles stamped 150 ms late, so the delay fits below anything a
		// picture can take (it came out at 0 ms on 29 Nov, and the camera overshot for hours): never taken
		printf("\n== The head's angles arriving late (camera link out of step)\n");
		for (int motion : {0, 1}) {
			truth_s tr;
			tr.motion = motion;
			tr.head_late = 0.15f;
			float ratio = 0;
			auto r = run_calibration(tr, ratio);
			const float f_true = 960.0f / std::tan(0.5f * tr.hfov * 3.14159265f / 180.0f);
			char what[120];
			snprintf(what, sizeof what, "%s: the delay below %.0f ms is not taken",
				 motion ? "joystick" : "button", 1000.0 * x70::VIDEO_DELAY_MIN);
			check(r.delay_impossible && !r.delay_measured, what, r.delay, "impossible, not measured");
			snprintf(what, sizeof what, "%s: the picture width is still right",
				 motion ? "joystick" : "button");
			check(!r.ok || std::fabs(r.f_px / f_true - 1.0f) < 0.05f, what, r.f_px / f_true, "1 +/- 0.05");
		}
	}
	{
		truth_s tr;
		tr.motion = 1;
		tr.live = false;
		float ratio;
		const auto r = run_calibration(tr, ratio);
		printf(" joystick with another camera on air: %s\n", r.message.c_str());
		check(!(r.ok && r.r2 >= 0.99f), "automatic: another camera's picture gives no answer", r.ok, "0");
	}
	{
		truth_s tr;
		tr.live = false;
		float ratio;
		const auto r = run_calibration(tr, ratio);
		printf(" another camera on air: %s\n", r.message.c_str());
		check(!r.ok, "another camera's picture is refused", r.ok, "0");
	}
	{
		truth_s tr;
		tr.contrast = 0.0f;
		float ratio;
		const auto r = run_calibration(tr, ratio);
		printf(" plain wall: %s\n", r.message.c_str());
		check(!r.ok, "a plain wall is refused", r.ok, "0");
	}
	// A spell without reports from the head inside the 12 s (Wi-Fi). The angle across it used to be a straight line
	// between the reports on either side: the fit was still accepted, and the X70's 0.10 degrees of gear play came
	// out as anything from 0.00 to 0.19 (the church, 13 Dec 2026: 0.13, 0.05, 0.10, 0.04 in four recordings). With
	// "reports through it": the link's late replies, five a second, each with the time the head measured it.
	printf("\n== Automatic calibration with 1.3 s without reports from the head (joystick, the X70's 0.10 deg play)\n");
	{
		const double gaps[][2] = {{3.2, 4.5}, {4.6, 5.9}, {6.6, 7.9}, {7.6, 8.9}, {0.6, 1.9}, {9.0, 10.3}};
		float play_lo = 9.0f, play_hi = 0.0f, f_worst = 0.0f, d_worst = 0.0f;
		int accepted = 0, measured = 0, n = 0;
		for (int through = 0; through < 2; through++)
			for (const auto &g : gaps) {
				truth_s tr;
				tr.motion = 1;
				tr.hfov = 9.0f;
				tr.delay = 0.175f;
				tr.back_pan = 0.10f;
				tr.gap0 = g[0];
				tr.gap1 = g[1];
				tr.gap_every = through ? 0.2 : 0.0;
				float ratio = 0;
				const auto r = run_calibration(tr, ratio);
				const float f_true = 960.0f / std::tan(0.5f * tr.hfov * 3.14159265f / 180.0f);
				printf(" no reports %.1f-%.1f s%s: picture %.3f of true, delay %.3f s%s, pan play %.2f deg%s\n",
				       g[0], g[1], through ? " (reports through it, late)" : "", r.f_px / f_true,
				       r.delay, r.delay_measured ? "" : " (not measurable)", r.backlash_pan,
				       r.backlash_pan_measured ? "" : " (not measurable)");
				n++;
				accepted += r.ok && r.r2 >= 0.99f;
				f_worst = std::max(f_worst, std::fabs(r.f_px / f_true - 1.0f));
				if (r.delay_measured)
					d_worst = std::max(d_worst, std::fabs(r.delay - tr.delay));
				if (r.backlash_pan_measured) {
					measured++;
					play_lo = std::min(play_lo, r.backlash_pan);
					play_hi = std::max(play_hi, r.backlash_pan);
				}
			}
		check(accepted == n, "every window still gives an answer", accepted, "all 12");
		check(f_worst < 0.02f, "picture width / true, worst (it was up to 5 % out)", 1.0f + f_worst,
		      "1 +/- 0.02");
		check(d_worst < 0.012f, "video delay where measured, worst (s off; it was up to 0.03)", d_worst,
		      "< 0.012");
		check(measured >= 10 && play_lo >= 0.07f && play_hi <= 0.13f,
		      "pan play where measured: lowest (deg; true 0.10, it was 0.00-0.19)", play_lo, "0.07 - 0.13");
		check(play_hi <= 0.13f, "...highest", play_hi, "<= 0.13");
	}
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}
