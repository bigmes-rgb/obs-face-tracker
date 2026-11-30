// Replays a presenter's real walk, taken from a service clip, through the plugin's tracking (stage estimator,
// framing law, motion profile) and a model of the head, with the calibration and settings of the day, and compares
// the simulated camera with the camera in the clip.
//
// The walk comes from the clip itself: where he is in the picture (the plugin's own detector and body pose, run over
// every frame by tools/footage_extract) plus how far the camera had turned (the background's shift, frame to frame).
// So it is where he really walked, whatever the camera did.
//
// Build: g++ -O2 -std=c++17 -Isrc tools/clip_sim.cpp src/x70-framing-law.cpp src/x70-stage-estimator.cpp -o clip_sim
// Use:   clip_sim tests/data/clip-2026-11-29-stage.csv tests/data/clip-2026-11-29-camera.csv [hfov]
//        (or the 29 Nov sermon, 54 min: gunzip -k tests/data/sermon-2026-11-29-*.csv.gz)
//        CLIP_EVENTS=1 clip_sim ...     the moves that end past him, and the quick turn-backs
//        CLIP_OPERATOR=1 clip_sim ...   how far the camera trails him: start delay, off-centre while walking / after
//                                       he stops / standing (CLIP_DAY=1: the church's setup of 29 Nov; CLIP_DELAY=s:
//                                       another video delay; CLIP_SET="accel=1.5,t_on=0.05": law settings to try;
//                                       CLIP_FORESIGHT=s: the detector sees him s seconds ahead; CLIP_CAM_HFOV=deg:
//                                       the camera's own picture width (4.8 = waist level); CLIP_BODY=0.55: the share
//                                       of him the box covers; CLIP_MPC="tau=0.4,start=0.006,centre=0.3": the
//                                       predictive planner instead of the law for pan)
//        CLIP_GRID=1 clip_sim ...       every combination of feel, tolerance box and lead room, build 59
//        CLIP_DUMP=48,62 clip_sim ...   one run second by second (CLIP_BOX=1: the detector box's middle)
//   stage file: t,x_body,x_box,x_fallback,top,h (640x360 picture pixels, stage coordinates)
//   camera file: t,aim (the clip's camera aim, same pixels)
#include "../tests/x70-sim.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

using namespace x70sim;

struct clip
{
	std::vector<double> t;
	std::vector<float> body, box, top, h;
	std::vector<double> ct;
	std::vector<float> aim;
};

static bool load(const char *stage, const char *cam, clip &c)
{
	std::ifstream f(stage);
	if (!f)
		return false;
	std::string line;
	while (std::getline(f, line)) {
		if (line.empty() || line[0] == '#' || line[0] == 't')
			continue;
		std::stringstream ss(line);
		std::string v[6];
		for (auto &x : v)
			std::getline(ss, x, ',');
		c.t.push_back(atof(v[0].c_str()));
		c.body.push_back((float)atof(v[1].c_str()));
		c.box.push_back((float)atof(v[2].c_str()));
		c.top.push_back((float)atof(v[4].c_str()));
		c.h.push_back((float)atof(v[5].c_str()));
	}
	std::ifstream g(cam);
	while (std::getline(g, line)) {
		if (line.empty() || line[0] == '#' || line[0] == 't')
			continue;
		std::stringstream ss(line);
		std::string a, b;
		std::getline(ss, a, ',');
		std::getline(ss, b, ',');
		c.ct.push_back(atof(a.c_str()));
		c.aim.push_back((float)atof(b.c_str()));
	}
	return c.t.size() > 100 && c.ct.size() > 100;
}

// share of his body the detector's box covers (CLIP_BODY: 0.55 for a waist-level shot, head to waist)
static float body_scale()
{
	const char *b = getenv("CLIP_BODY");
	return b ? (float)atof(b) : 1.0f;
}

// stage path in degrees; 'meas' = where the detector puts him: his body (pose) or the box centre
static stage_path path_of(const clip &c, float hfov, bool box)
{
	const float ppd = 640.0f / hfov;
	stage_path p;
	const size_t n = c.t.size();
	for (size_t i = 0; i < n; i++) {
		float sx = 0, sm = 0, st = 0, sh = 0;
		int k = 0;
		for (size_t j = (i >= 2 ? i - 2 : 0); j <= std::min(n - 1, i + 2); j++, k++) {
			sx += c.body[j];
			sm += box ? c.box[j] : c.body[j];
			st += c.top[j];
			sh += c.h[j];
		}
		p.t.push_back(c.t[i] - c.t[0]);
		p.pan.push_back((sx / k - 320.0f) / ppd);
		p.meas.push_back((sm / k - 320.0f) / ppd);
		p.head.push_back(-(st / k - 180.0f) / ppd);
		p.body.push_back((sh / k) / ppd * body_scale());
	}
	// foresight: the detector sees him this many seconds ahead (what reading a step before it is taken would give)
	if (const char *f = getenv("CLIP_FORESIGHT")) {
		const size_t ahead = (size_t)(atof(f) * 30.0 + 0.5);
		for (size_t i = 0; i < n; i++)
			p.meas[i] = p.pan[std::min(n - 1, i + ahead)];
	}
	return p;
}

struct move_s
{
	double t0, t1;
	float amount; // degrees
};

static std::vector<move_s> moves_of(const std::vector<double> &t, const std::vector<float> &cam, float thr)
{
	std::vector<move_s> m;
	// camera speed over 0.2 s
	size_t i = 0;
	const size_t n = t.size();
	auto speed = [&](size_t k) {
		size_t a = k, b = k;
		while (a > 0 && t[k] - t[a] < 0.1)
			a--;
		while (b + 1 < n && t[b] - t[k] < 0.1)
			b++;
		return (cam[b] - cam[a]) / (float)std::max(1e-6, t[b] - t[a]);
	};
	while (i < n) {
		const float v = speed(i);
		if (std::fabs(v) > thr) {
			size_t j = i;
			while (j < n && std::fabs(speed(j)) > thr && (speed(j) > 0) == (v > 0))
				j++;
			const float a = cam[std::min(j, n - 1)] - cam[i];
			if (std::fabs(a) > 0.25f)
				m.push_back({t[i], t[std::min(j, n - 1)], a});
			i = j + 1;
		} else {
			i++;
		}
	}
	return m;
}

static float interp(const std::vector<double> &t, const std::vector<float> &v, double x)
{
	if (x <= t.front())
		return v.front();
	if (x >= t.back())
		return v.back();
	size_t a = 0, b = t.size() - 1;
	while (b - a > 1) {
		const size_t m = (a + b) / 2;
		(t[m] <= x ? a : b) = m;
	}
	const double u = (x - t[a]) / (t[b] - t[a]);
	return (float)(v[a] + u * (v[b] - v[a]));
}

// A predictive planner for pan (model predictive control), as a prototype beside the plugin's law: every frame it
// tries a range of head speeds, rolls the head's own motion profile forward over the next horizon seconds, and keeps
// the speed whose path keeps him best framed. Where he will be comes from his speed, fading out over tau seconds (his
// walks are short), so the camera plans to arrive where he will stop. Inside the tolerance zone his offset costs
// little; outside it costs a lot; starting to move and changing speed cost a little, so a sway is not worth a move.
// Tilt, the head limits and the not-found cases stay with the plugin's law.
struct mpc_law
{
	x70::law_settings set;
	x70::framing_law base;
	float tau = 0.4f, horizon = 1.2f, k_centre = 0.03f, k_start = 0.02f, k_change = 0.5f, k_effort = 0.002f;
	float last_u = 0.0f;
	bool init = false;
	x70::law_output step(const x70::law_input &in, float dt)
	{
		if (!init) {
			base.set = set;
			init = true;
		}
		x70::law_output o = base.step(in, dt);
		if (!in.obeyed || !in.found) {
			last_u = o.vpan;
			return o;
		}
		const float W = std::max(0.5f, in.width_deg);
		const float v = in.subj_vpan, vq = in.subj_vpan_quick;
		// the cautious speed (as the law): the quick estimate when he slows, nothing when the two disagree
		const float vdec = (v * vq <= 0.0f) ? 0.0f : (std::fabs(vq) < std::fabs(v) ? vq : v);
		const float p0 = in.subj_pan - in.frame_x_deg; // where the camera should point for him now
		const float z = set.comfort * W;
		const float vmax = set.v_max * W;
		const int N = 24;
		const float hstep = 0.05f;
		float best = 1e30f, bu = 0.0f;
		for (int k = -N; k <= N; k++) {
			const float u = vmax * (float)k / (float)N;
			x70::profile_state hs;
			hs.v = in.cam_vpan;
			hs.a = 0.0f;
			float c = in.cam_pan, cost = 0.0f;
			// the command reaches the head after the link and the head's reaction (lookahead): until then it keeps
			// its present speed
			float t = 0.0f;
			for (; t < set.lookahead; t += hstep)
				c += hs.v * hstep;
			for (; t <= horizon; t += hstep) {
				x70::profile_step(hs, u, o.pan_lim, hstep);
				c += hs.v * hstep;
				const float p = p0 + vdec * tau * (1.0f - std::exp(-t / tau));
				const float e = (p - c) / W;
				const float out = std::max(0.0f, std::fabs(e) - z / W);
				cost += (out * out + k_centre * e * e) * hstep;
			}
			const float un = u / W, lu = last_u / W;
			cost += k_effort * un * un + k_change * (un - lu) * (un - lu) * dt;
			if (std::fabs(u) > 1e-4f && std::fabs(last_u) < 1e-4f)
				cost += k_start;
			if (cost < best) {
				best = cost;
				bu = u;
			}
		}
		o.vpan = bu;
		last_u = bu;
		o.pmode = bu != 0.0f ? x70::pan_mode::follow : x70::pan_mode::rest;
		return o;
	}
};

static void mpc_env(mpc_law &m)
{
	const char *e = getenv("CLIP_MPC");
	if (!e)
		return;
	std::stringstream ss(e);
	std::string kv;
	while (std::getline(ss, kv, ',')) {
		const size_t q = kv.find('=');
		if (q == std::string::npos)
			continue;
		const std::string k = kv.substr(0, q);
		const float v = (float)atof(kv.c_str() + q + 1);
		if (k == "tau")
			m.tau = v;
		else if (k == "horizon")
			m.horizon = v;
		else if (k == "centre")
			m.k_centre = v;
		else if (k == "start")
			m.k_start = v;
		else if (k == "change")
			m.k_change = v;
		else if (k == "effort")
			m.k_effort = v;
	}
}

// law settings from the environment, for trying values: CLIP_SET="name=value,name=value"
static void apply_env(x70::law_settings &s)
{
	const char *e = getenv("CLIP_SET");
	if (!e)
		return;
	std::stringstream ss(e);
	std::string kv;
	while (std::getline(ss, kv, ',')) {
		const size_t q = kv.find('=');
		if (q == std::string::npos)
			continue;
		const std::string k = kv.substr(0, q);
		const float v = (float)atof(kv.c_str() + q + 1);
#define X70_SET(f)   \
	if (k == #f) \
		s.f = v;
		X70_SET(accel)
		X70_SET(decel)
		X70_SET(jerk)
		X70_SET(kp)
		X70_SET(v_on)
		X70_SET(t_on)
		X70_SET(disp)
		X70_SET(horizon)
		X70_SET(start_frac)
		X70_SET(confirm)
		X70_SET(heading_far)
		X70_SET(v_off)
		X70_SET(t_off)
		X70_SET(far_off)
		X70_SET(reframe_after)
		X70_SET(drift_dist) X70_SET(walk_grace) X70_SET(reframe_speed) X70_SET(v_max) X70_SET(lookahead)
			X70_SET(lead) X70_SET(comfort)
#undef X70_SET
	}
}

struct scores
{
	int moves = 0, past5 = 0, past10 = 0, turnbacks = 0;
	float past = 0, worst = 0, t_off20 = 0, minutes = 0, calm = 0, p99 = 0;
	// operator measures: while he walks, how far off the middle; after he starts walking, how long before the
	// camera moves; 1.5 s after he stops, how far off the middle he is left
	float walk_off = 0, walk_off90 = 0, start_delay = 0, after_off = 0, sway_moves = 0, stand_off = 0, all_off = 0,
	      t_out = 0;
	int walks = 0;
};

static scores score(const trace &tr, float hfov)
{
	scores s;
	std::vector<float> cam(tr.cam.size());
	for (size_t i = 0; i < cam.size(); i++)
		cam[i] = tr.cam[i] - tr.cam[0];
	const auto mv = moves_of(tr.t, cam, 0.35f);
	s.moves = (int)mv.size();
	for (size_t k = 0; k < mv.size(); k++) {
		const auto &m = mv[k];
		const float subj_end = interp(tr.t, tr.subj, m.t1 + 0.5) - tr.cam[0];
		const float past = (interp(tr.t, cam, m.t1) - subj_end) * (m.amount > 0 ? 1.0f : -1.0f) / hfov;
		s.past = std::max(s.past, past);
		s.past5 += past > 0.05f;
		s.past10 += past > 0.10f;
		if (k > 0 && (m.amount > 0) != (mv[k - 1].amount > 0) && m.t0 - mv[k - 1].t1 < 2.0)
			s.turnbacks++;
	}
	std::vector<float> offs;
	for (size_t i = 0; i < tr.t.size(); i += 8) {
		const float off = std::fabs(tr.subj[i] - tr.cam[i]) / hfov;
		offs.push_back(off);
		s.worst = std::max(s.worst, off);
		if (off > 0.20f)
			s.t_off20 += (float)(8 * tr.dt);
		if (off > 0.40f)
			s.t_out += (float)(8 * tr.dt);
	}
	std::sort(offs.begin(), offs.end());
	s.p99 = offs.empty() ? 0.0f : offs[(size_t)(0.99 * (double)(offs.size() - 1))];
	s.minutes = (float)((tr.t.back() - tr.t.front()) / 60.0);
	s.calm = measure(tr, tr.body_deg).calm;
	// walks: his speed (0.17 s smoothing, from the simulator) above a quarter body height a second for 0.5 s or more
	const float bh = tr.body_deg;
	std::vector<float> woff, delays, afters;
	const size_t n = tr.t.size();
	size_t i = 0;
	while (i < n) {
		if (std::fabs(tr.vsubj[i]) > 0.25f * bh) {
			size_t j = i;
			while (j < n && std::fabs(tr.vsubj[j]) > 0.25f * bh)
				j++;
			if (tr.t[std::min(j, n - 1)] - tr.t[i] >= 0.5) {
				s.walks++;
				for (size_t k = i; k < j; k += 8)
					woff.push_back(std::fabs(tr.subj[k] - tr.cam[k]) / hfov);
				// first moment the camera turns his way at more than 2 % of the width a second
				const int dir = tr.vsubj[i] > 0 ? 1 : -1;
				float d = 3.0f;
				for (size_t k = i; k < n && tr.t[k] - tr.t[i] < 3.0; k++)
					if (tr.vcam[k] * (float)dir > 0.02f * hfov) {
						d = (float)(tr.t[k] - tr.t[i]);
						break;
					}
				delays.push_back(d);
				const double ta = tr.t[std::min(j, n - 1)] + 1.5;
				if (ta < tr.t.back())
					afters.push_back(
						std::fabs(interp(tr.t, tr.subj, ta) - interp(tr.t, tr.cam, ta)) / hfov);
			}
			i = j + 1;
		} else {
			i++;
		}
	}
	auto mean = [](std::vector<float> v) {
		double a = 0;
		for (float x : v)
			a += x;
		return v.empty() ? 0.0f : (float)(a / v.size());
	};
	auto pct = [](std::vector<float> v, double q) {
		if (v.empty())
			return 0.0f;
		std::sort(v.begin(), v.end());
		return v[(size_t)(q * (double)(v.size() - 1))];
	};
	{
		std::vector<float> st, al;
		for (size_t k = 0; k < n; k += 8) {
			const float off = std::fabs(tr.subj[k] - tr.cam[k]) / hfov;
			al.push_back(off);
			if (std::fabs(tr.vsubj[k]) < 0.08f * bh)
				st.push_back(off);
		}
		s.stand_off = mean(st);
		s.all_off = mean(al);
	}
	s.walk_off = mean(woff);
	s.walk_off90 = pct(woff, 0.9);
	s.start_delay = pct(delays, 0.5);
	s.after_off = mean(afters);
	return s;
}

static void report(const char *label, const clip &c, const stage_path &p, const trace &tr, float hfov, bool compare)
{
	const float ppd = 640.0f / hfov;
	// camera aim relative to its start, degrees; his body relative to the same start
	std::vector<float> cam(tr.cam.size());
	for (size_t i = 0; i < cam.size(); i++)
		cam[i] = tr.cam[i] - tr.cam[0];
	const auto mv = moves_of(tr.t, cam, 0.35f);
	// off-centre: his body from the picture's middle, share of the width
	double t_off20 = 0, worst = 0, tsum = 0;
	for (size_t i = 0; i < tr.t.size(); i++) {
		const float off = std::fabs(tr.subj[i] - tr.cam[i]) / hfov;
		worst = std::max(worst, (double)off);
		if (off > 0.20f)
			t_off20 += tr.dt;
		tsum += tr.dt;
	}
	// overshoot: after each move, how far the camera went past him (degrees -> share of the width), and whether
	// it then came back
	printf("\n== %s\n", label);
	printf("   %zu camera moves:", mv.size());
	float worst_over = 0.0f;
	int reversals = 0;
	for (size_t k = 0; k < mv.size(); k++) {
		const auto &m = mv[k];
		const float subj_end = interp(tr.t, tr.subj, m.t1 + 0.5) - tr.cam[0];
		const float cam_end = interp(tr.t, cam, m.t1);
		const float past = (cam_end - subj_end) * (m.amount > 0 ? 1.0f : -1.0f); // > 0: beyond him
		worst_over = std::max(worst_over, past / hfov);
		if (k > 0 && (m.amount > 0) != (mv[k - 1].amount > 0) && m.t0 - mv[k - 1].t1 < 2.0)
			reversals++;
		printf(" [%.1f-%.1f s %+.0f%%%s]", m.t0, m.t1, 100.0f * m.amount / hfov,
		       past > 0.02f * hfov ? ", past him" : "");
	}
	printf("\n   went past him by up to %.0f%% of the width; quick turn-backs %d; he was more than 20%% off the "
	       "middle %.1f s of %.0f s (worst %.0f%%)\n",
	       100.0f * worst_over, reversals, t_off20, tsum, 100.0 * worst);
	if (compare) {
		// the clip's own camera, same start
		double se = 0;
		int n = 0;
		for (size_t i = 0; i < tr.t.size(); i += 24) {
			const float real = (interp(c.ct, c.aim, tr.t[i]) - c.aim.front()) / ppd;
			const float e = cam[i] - real;
			se += e * e;
			n++;
		}
		printf("   against the camera in the clip: %.2f degrees apart on average (%.0f%% of the width)\n",
		       std::sqrt(se / n), 100.0 * std::sqrt(se / n) / hfov);
	}
	(void)p;
}

static void dump(const trace &tr, float hfov, double t0, double t1)
{
	static const char *modes[] = {"rest", "follow", "hold", "reframe", "pursue", "catch", "6", "7"};
	printf("   t      him    camera  past-him  cmd deg/s  believed  mode   (shares of the width)\n");
	for (size_t i = 0; i < tr.t.size(); i += 24) {
		if (tr.t[i] < t0 || tr.t[i] > t1)
			continue;
		printf("   %5.1f  %+5.2f  %+5.2f  %+5.2f    %+5.2f      %+5.2f    %s\n", tr.t[i],
		       (tr.subj[i] - tr.cam[0]) / hfov, (tr.cam[i] - tr.cam[0]) / hfov, (tr.cam[i] - tr.subj[i]) / hfov,
		       tr.cmd[i], (tr.est_p[i] - tr.cam[0]) / hfov, modes[std::max(0, std::min(7, tr.mode[i]))]);
	}
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "use: clip_sim clip-stage.csv camera.csv [hfov]\n");
		return 1;
	}
	clip c;
	if (!load(argv[1], argv[2], c)) {
		fprintf(stderr, "could not read %s / %s\n", argv[1], argv[2]);
		return 1;
	}
	const float hfov = argc > 3 ? (float)atof(argv[3]) : 9.5f;
	const float ppd = 640.0f / hfov;
	{
		std::vector<float> aim(c.aim.size());
		for (size_t i = 0; i < aim.size(); i++)
			aim[i] = (c.aim[i] - c.aim.front()) / ppd;
		const auto mv = moves_of(c.ct, aim, 0.35f);
		printf("== The camera in the clip (picture %.1f degrees wide)\n   %zu camera moves:", hfov, mv.size());
		for (const auto &m : mv)
			printf(" [%.1f-%.1f s %+.0f%%]", m.t0, m.t1, 100.0f * m.amount / hfov);
		printf("\n");
	}

	// the church on 29 Nov from 14:13: Calm feel, box 68 % (comfort 0.34), the video delay in use 16 ms where it
	// is about 150 ms, and the camera link out of step (angles about 135 ms late); the follower on every frame
	x70::law_settings church;
	x70::feel_calm(church);
	church.comfort = 0.34f;
	x70::law_settings church59 = church;
	x70::law_settings normal;
	x70::feel_normal(normal);
	normal.comfort = 0.10f;
	x70::law_settings calm_medium;
	x70::feel_calm(calm_medium);
	calm_medium.comfort = 0.10f;

	if (const char *o = getenv("CLIP_LEAD")) // lead room while walking, share of the width
		church.lead = church59.lead = normal.lead = calm_medium.lead = (float)atof(o);
	config day;
	// the camera's own picture width (CLIP_CAM_HFOV: a tighter shot than the stream's scale, e.g. waist level)
	const float cam_hfov = getenv("CLIP_CAM_HFOV") ? (float)atof(getenv("CLIP_CAM_HFOV")) : hfov;
	day.hfov = cam_hfov;
	day.video_delay = 0.15f;
	day.delay_error = 0.016f - 0.15f;
	day.report_stale = 0.135f;
	config fixed = day; // build 59: link in step, delay measured
	fixed.delay_error = 0.0f;
	fixed.report_stale = 0.0f;
	if (const char *v = getenv("CLIP_DELAY")) // the video path's delay, for trying (s)
		fixed.video_delay = (float)atof(v);
	config fixed_120 = fixed; // build 59 before the delay is measured: 120 ms assumed
	fixed_120.delay_error = 0.12f - 0.15f;

	if (getenv("CLIP_OPERATOR")) { // the operator measures, for the feels and boxes (body pose, no lead room)
		printf("\n   feel    box   moves/min  start after he walks  off-centre while walking (mean, 90%%)  "
		       "left off-centre 1.5 s after he stops  turn-backs/min  moving while he stands\n");
		const char *feels[] = {"Calm", "Normal", "Lively"};
		for (int f = 0; f < 3; f++)
			for (float comfort : {0.06f, 0.10f, 0.16f, 0.34f}) {
				x70::law_settings s;
				if (f == 0)
					x70::feel_calm(s);
				else if (f == 1)
					x70::feel_normal(s);
				else
					x70::feel_lively(s);
				s.comfort = comfort;
				s.lead = 0.0f;
				apply_env(s);
				const stage_path p = path_of(c, hfov, false);
				const config &cf = getenv("CLIP_DAY") ? day : fixed;
				scores r;
				if (getenv("CLIP_MPC")) { // the predictive planner instead of the law (pan)
					mpc_law m;
					m.set = s;
					mpc_env(m);
					r = score(run_law(p, cf, m), cam_hfov);
				} else {
					r = score(run(p, cf, s), cam_hfov);
				}
				printf("   %-6s  %3.0f%%   %5.2f        %4.2f s                  %3.0f%%  %3.0f%%"
				       "                          %3.0f%%                    %5.2f          %4.1f%%      standing "
				       "%3.1f%%  overall %3.1f%%  out of the picture %4.2f%%\n",
				       feels[f], 200.0f * comfort, r.moves / r.minutes, r.start_delay,
				       100.0f * r.walk_off, 100.0f * r.walk_off90, 100.0f * r.after_off,
				       r.turnbacks / r.minutes, 100.0f * r.calm, 100.0f * r.stand_off,
				       100.0f * r.all_off, 100.0f * r.t_out / (60.0f * r.minutes));
			}
		return 0;
	}
	if (getenv("CLIP_GRID")) { // every combination of the service settings, build 59 (link in step, delay measured)
		printf("\n   sees  feel    box   lead  moves/min  past him >5%%  >10%%  turn-backs/min  off-centre 99%%  >20%% off  "
		       "moving while he stands\n");
		for (int box = 0; box < 2; box++)
			for (int feel = 0; feel < 2; feel++)
				for (float comfort : {0.10f, 0.16f, 0.34f})
					for (float lead : {0.0f, 0.05f}) {
						x70::law_settings s;
						if (feel)
							x70::feel_normal(s);
						else
							x70::feel_calm(s);
						s.comfort = comfort;
						s.lead = lead;
						const stage_path p = path_of(c, hfov, box == 1);
						const scores r = score(run(p, fixed, s), hfov);
						printf("   %-4s  %-6s  %3.0f%%  %3.0f%%   %5.2f      %3.0f%%  %3.0f%%      %5.2f          %3.0f%%"
						       "          %4.1f%%       %4.1f%%\n",
						       box ? "box" : "body", feel ? "Normal" : "Calm", 200.0f * comfort,
						       100.0f * lead, r.moves / r.minutes,
						       r.moves ? 100.0f * r.past5 / r.moves : 0.0f,
						       r.moves ? 100.0f * r.past10 / r.moves : 0.0f,
						       r.turnbacks / r.minutes, 100.0f * r.p99,
						       100.0f * r.t_off20 / (60.0f * r.minutes), 100.0f * r.calm);
					}
		return 0;
	}
	if (getenv("CLIP_EVENTS")) { // the moves that end past him, and the quick turn-backs (Calm, Large, no lead)
		x70::law_settings s;
		x70::feel_calm(s);
		s.comfort = 0.16f;
		s.lead = 0.0f;
		if (const char *f = getenv("CLIP_COMFORT"))
			s.comfort = (float)atof(f);
		if (getenv("CLIP_NORMAL"))
			x70::feel_normal(s),
				s.comfort = getenv("CLIP_COMFORT") ? (float)atof(getenv("CLIP_COMFORT")) : 0.16f,
				s.lead = 0.0f;
		const stage_path p = path_of(c, hfov, getenv("CLIP_BOX") != nullptr);
		const trace tr = run(p, fixed, s);
		std::vector<float> cam(tr.cam.size());
		for (size_t i = 0; i < cam.size(); i++)
			cam[i] = tr.cam[i] - tr.cam[0];
		const auto mv = moves_of(tr.t, cam, 0.35f);
		for (size_t k = 0; k < mv.size(); k++) {
			const auto &m = mv[k];
			const float subj_end = interp(tr.t, tr.subj, m.t1 + 0.5) - tr.cam[0];
			const float past = (interp(tr.t, cam, m.t1) - subj_end) * (m.amount > 0 ? 1.0f : -1.0f) / hfov;
			const bool tb = k > 0 && (m.amount > 0) != (mv[k - 1].amount > 0) && m.t0 - mv[k - 1].t1 < 2.0;
			if (past > 0.10f || tb) {
				const float sb = interp(tr.t, tr.subj, m.t0 - 1.0) - tr.cam[0];
				printf("   %7.1f s  move %+4.0f%%  past him %3.0f%%%s  (he went %+4.0f%% from 1 s before to 0.5 s after)\n",
				       m.t0, 100.0f * m.amount / hfov, 100.0f * past, tb ? "  TURN-BACK" : "",
				       100.0f * (subj_end - sb) / hfov);
			}
		}
		return 0;
	}
	if (const char *w = getenv("CLIP_DUMP")) { // CLIP_DUMP=from,to: one run in detail (body, Calm, Medium)
		double t0 = 0, t1 = 0;
		sscanf(w, "%lf,%lf", &t0, &t1);
		const stage_path p = path_of(c, hfov, getenv("CLIP_BOX") != nullptr);
		x70::law_settings s = calm_medium;
		if (const char *f = getenv("CLIP_COMFORT"))
			s.comfort = (float)atof(f);
		dump(run(p, getenv("CLIP_CHURCH") ? day : fixed, s), hfov, t0, t1);
		return 0;
	}
	for (int box = 0; box < 2; box++) {
		const stage_path p = path_of(c, hfov, box == 1);
		const char *what = box ? "the detector box's middle (no body pose: an arm held out moves it)"
				       : "his body (shoulders and hips, from the body pose)";
		printf("\n######## The plugin sees %s\n", what);
		char l[300];
		snprintf(l, sizeof l, "As at the church (link out of step, delay 16 ms, Calm, box 68%%)");
		report(l, c, p, run(p, day, church), hfov, true);
		snprintf(l, sizeof l, "Build 59, same settings (link in step, delay measured)");
		report(l, c, p, run(p, fixed, church59), hfov, false);
		snprintf(l, sizeof l, "Build 59, same settings, before the delay is measured (120 ms assumed)");
		report(l, c, p, run(p, fixed_120, church59), hfov, false);
		snprintf(l, sizeof l, "Build 59, Calm feel, box Medium (20%%)");
		report(l, c, p, run(p, fixed, calm_medium), hfov, false);
		snprintf(l, sizeof l, "Build 59, Normal feel, box Medium (20%%)");
		report(l, c, p, run(p, fixed, normal), hfov, false);
	}
	return 0;
}
