// Replay of the 6 Dec 2026 sermon through the closed-loop simulator (the plugin's real estimator, law and motion
// profile; see x70-sim.hpp), with pass conditions on how steadily the camera follows a real walk.
//
// The data: two flight recordings of 5 minutes each, the presenter's measured stage angle (the head's angle when the
// picture was taken + the angle of the follower's body-core point), 30 a second, in a picture about 9.3 degrees wide.
// The measured angle is what the plugin is given (with its real jitter and the rhythm of his steps); his true place
// is taken as that angle averaged over half a second.
//
// What it guards: on the day, the camera surged one or two times a second while he walked (it followed the speed of
// each step) and made many small corrections and turn-rounds. Exit code = number of failed checks.
//
// Build and run (from the repository root):
//   g++ -O2 -std=c++17 tests/test-x70-sermon.cpp src/x70-framing-law.cpp src/x70-stage-estimator.cpp -o test-x70-sermon
//   gunzip -k tests/data/sermon-2026-12-06-stage.csv.gz
//   ./test-x70-sermon tests/data/sermon-2026-12-06-stage.csv
//   ./test-x70-sermon tests/data/sermon-2026-12-06-stage.csv glitches
// The second form: glitches in the follower's readings (pressure test, 10 Dec 2026) the camera must not swing on.
#include "x70-sim.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

using namespace x70sim;

static int failures = 0;
static void check(bool ok, const char *what, double value, const char *cond)
{
	printf("  [%s] %-62s %8.3f   (pass: %s)\n", ok ? " ok " : "FAIL", what, value, cond);
	if (!ok)
		failures++;
}

// rec,t,pan,body: one shot per recording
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
		// his true place: the measured angle averaged over 0.5 s (centred); what the plugin sees: the raw angle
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

struct steadiness
{
	double minutes = 0, samples = 0;
	int moves = 0, tiny = 0, turns = 0, long_moves = 0, surges = 0;
	double wobble = 0, moving = 0, off_p99 = 0, off_mean = 0, out = 0, off20 = 0;
	int judged = 0, past10 = 0; // moves of 0.3 degrees or more, and those that ended more than 10 % of the width past him
};

// The head's speed, 30 a second. A move: the head turning faster than 0.02 degrees/s.
static void add_steadiness(const trace &tr, steadiness &s)
{
	const int step = (int)std::lround(1.0 / 30.0 / tr.dt);
	std::vector<double> tt;
	std::vector<float> v, err;
	for (size_t i = 0; i < tr.t.size(); i += (size_t)step) {
		tt.push_back(tr.t[i]);
		v.push_back(tr.vcam[i]);
		err.push_back(tr.err[i]);
	}
	const size_t n = v.size();
	std::vector<char> mv(n);
	for (size_t i = 0; i < n; i++) {
		mv[i] = std::fabs(v[i]) > 0.02f;
		s.moving += mv[i];
	}
	struct span
	{
		size_t a, b;
		double travel;
	};
	std::vector<span> moves;
	for (size_t i = 0; i < n;) {
		if (!mv[i]) {
			i++;
			continue;
		}
		size_t j = i;
		double travel = 0;
		while (j < n && mv[j]) {
			travel += v[j] / 30.0;
			j++;
		}
		moves.push_back({i, j, travel});
		i = j;
	}
	for (size_t k = 0; k < moves.size(); k++) {
		const size_t a = moves[k].a, b = moves[k].b;
		s.moves++;
		// where he is in the picture 0.1-0.8 s after the move ends (the middle of those), against the move's direction:
		// below -10 % of the width, the camera ran past him
		if (std::fabs(moves[k].travel) >= 0.3) {
			std::vector<float> after;
			for (size_t i = b + 3; i < n && i <= b + 24; i++)
				after.push_back(err[i] * (moves[k].travel > 0 ? 1.0f : -1.0f) / tr.true_width_deg);
			if (!after.empty()) {
				std::nth_element(after.begin(), after.begin() + (long)(after.size() / 2), after.end());
				s.judged++;
				s.past10 += after[after.size() / 2] < -0.10f;
			}
		}
		if (std::fabs(moves[k].travel) < 0.3) // a tiny correction: under 0.3 degrees
			s.tiny++;
		// a turn-round: a move the other way within 2 s of the last one
		if (k > 0 && (moves[k].travel > 0) != (moves[k - 1].travel > 0) && tt[a] - tt[moves[k - 1].b - 1] < 2.0)
			s.turns++;
		// surges: within one move, the speed turns from rising to falling (or back) by more than 0.3 degrees/s,
		// beyond the one peak of a clean move
		int ext = 0, d = 0;
		float ref = std::fabs(v[a]);
		for (size_t i = a; i < b; i++) {
			const float x = std::fabs(v[i]);
			if (d >= 0) {
				if (x > ref) {
					ref = x;
				} else if (ref - x > 0.3f) {
					if (d > 0)
						ext++;
					d = -1;
					ref = x;
				}
				if (d == 0 && x - std::fabs(v[a]) > 0.3f)
					d = 1;
			} else {
				if (x < ref) {
					ref = x;
				} else if (x - ref > 0.3f) {
					ext++;
					d = 1;
					ref = x;
				}
			}
		}
		s.surges += std::max(0, ext - 1);
		// wobble: rms of the speed around its 1 s moving average, inside moves of 1.5 s or more
		if (b - a >= 45) {
			double s2 = 0;
			int c = 0;
			for (size_t i = a + 15; i + 15 < b; i++) {
				double m = 0;
				for (size_t j = i - 15; j <= i + 15; j++)
					m += v[j];
				m /= 31;
				s2 += (v[i] - m) * (v[i] - m);
				c++;
			}
			if (c > 5) {
				s.wobble += std::sqrt(s2 / c);
				s.long_moves++;
			}
		}
	}
	std::vector<float> ae;
	for (float e : err)
		ae.push_back(std::fabs(e) / tr.true_width_deg);
	std::sort(ae.begin(), ae.end());
	s.off_p99 = std::max(s.off_p99, (double)ae[(size_t)(0.99 * (double)(ae.size() - 1))]);
	for (float e : ae) {
		s.off_mean += e;
		s.out += e > 0.5f; // he is outside the picture
		s.off20 += e > 0.2f;
	}
	s.samples += (double)n;
	s.minutes += (tt.back() - tt.front()) / 60.0;
}

// returns the share of moves that ended more than 10 % of the width past him; checks=false: only that
static double replay(const std::vector<stage_path> &shots, const config &c, const x70::law_settings &set,
		     const char *label, bool strict, bool checks = true)
{
	steadiness s;
	double lag = 0, travel = 0, w = 0;
	for (const auto &p : shots) {
		const trace tr = run(p, c, set);
		add_steadiness(tr, s);
		float body = 0;
		for (float b : p.body)
			body += b;
		body /= (float)p.body.size();
		const measures m = measure(tr, body);
		lag += m.lag * p.t.back();
		travel += m.travel_while_moving * p.t.back();
		w += p.t.back();
	}
	lag /= w;
	travel /= w;
	const double surges = s.surges / s.minutes, moves = s.moves / s.minutes, turns = s.turns / s.minutes;
	const double tiny = s.moves ? (double)s.tiny / s.moves : 0.0,
		     wobble = s.long_moves ? s.wobble / s.long_moves : 0.0;
	const double past10 = s.judged ? (double)s.past10 / s.judged : 0.0;
	if (!checks)
		return past10;
	printf("\n== Sermon 6 Dec (%.1f min of his real walk, picture 9.3 degrees): %s\n", s.minutes, label);
	printf("   surges %.1f/min, moves %.1f/min (tiny %.0f%%), turn-rounds %.1f/min, speed wobble %.2f deg/s, moving "
	       "%.0f%% of the time | off-centre mean %.1f%%, p99 %.1f%%, outside the picture %.1f s | travel while he "
	       "moves %.0f%%, lag %.2f s | moves ending more than 10%% past him %.1f%%\n",
	       surges, moves, 100 * tiny, turns, wobble, 100 * s.moving / s.samples, 100 * s.off_mean / s.samples,
	       100 * s.off_p99, s.out / 30.0, 100 * travel, lag, 100 * past10);
	// Before the steadier following (release 74): surges 16.5/min, moves 16.7/min, tiny 22 %, turn-rounds 6.4/min,
	// wobble 0.52 deg/s, p99 29 %, never outside the picture, lag 0.70 s. (The recordings hold a few glitches of the
	// measured place, a degree or two in a frame, when the head's angle reports stalled on the Wi-Fi; the worst
	// off-centre figures come from those.)
	check(surges <= (strict ? 12.0 : 13.0), "surges in the speed while following, per minute", surges,
	      strict ? "<= 12" : "<= 13");
	check(moves <= (strict ? 14.0 : 16.0), "moves per minute", moves, strict ? "<= 14" : "<= 16");
	check(tiny <= (strict ? 0.16 : 0.20), "tiny corrections (under 0.3 degrees), share of moves", tiny,
	      strict ? "<= 0.16" : "<= 0.20");
	check(turns <= (strict ? 5.5 : 6.5), "turn-rounds (the other way within 2 s), per minute", turns,
	      strict ? "<= 5.5" : "<= 6.5");
	check(wobble <= 0.35, "speed wobble around the 1 s average (deg/s)", wobble, "<= 0.35");
	check(s.off_p99 <= (strict ? 0.36 : 0.40), "worst off-centre, 99th percentile (share of width)", s.off_p99,
	      strict ? "<= 0.36" : "<= 0.40");
	check(s.out / 30.0 <= (strict ? 0.3 : 1.5), "time he is outside the picture (s)", s.out / 30.0,
	      strict ? "<= 0.3" : "<= 1.5");
	check(travel >= 0.65, "travel while he moves (share)", travel, ">= 0.65");
	check(lag <= 0.90, "lag his movement -> camera (s)", lag, "<= 0.90");
	return past10;
}

// Part of one recording, its clock starting at 0. His true place: the middle (median) of his readings over a second,
// which readings that run away for half a second and snap back do not move as an average does.
static stage_path cut(const stage_path &p, double t0, double t1)
{
	stage_path q;
	for (size_t i = 0; i < p.t.size(); i++)
		if (p.t[i] >= t0 && p.t[i] <= t1) {
			std::vector<float> w;
			for (size_t j = i >= 15 ? i - 15 : 0; j <= std::min(p.t.size() - 1, i + 15); j++)
				w.push_back(p.meas[j]);
			std::nth_element(w.begin(), w.begin() + (long)(w.size() / 2), w.end());
			q.t.push_back(p.t[i] - t0);
			q.pan.push_back(w[w.size() / 2]);
			q.meas.push_back(p.meas[i]);
			q.head.push_back(p.head[i]);
			q.body.push_back(p.body[i]);
		}
	return q;
}

// Glitches in the follower's readings (pressure test, 10 Dec 2026): the camera must not swing away from him on them.
// ./test-x70-sermon tests/data/sermon-2026-12-06-stage.csv glitches
static int glitches(const std::vector<stage_path> &shots, const config &day, const x70::law_settings &set)
{
	// 1. The second recording at 276-278 s: he had stopped, and his readings ran away at 5-7 degrees/s for half a
	// second and snapped back, twice (most likely the head's angle reports standing still while it turned). The
	// estimate took a run up as a walk within three pictures, and the camera swung away from him and back: here
	// 41-47 % of the width off centre at worst and 5-5.8 degrees of camera travel in 4 s, where he stepped about
	// 1.3 degrees (with the fix of 10 Dec: 18 % and 0.8 degrees).
	if (shots.size() < 2) {
		printf("the sermon file has no second recording\n");
		return 1;
	}
	const stage_path p = cut(shots[1], 250.0, 300.0);
	for (int link = 0; link < 2; link++) {
		config c = day;
		c.spike_rate = link ? day.spike_rate : 0.0f;
		const trace tr = run(p, c, set);
		double worst = 0, cam = 0, lo = 1e9, hi = -1e9;
		for (size_t i = 1; i < tr.t.size(); i++)
			if (tr.t[i] >= 26.0 && tr.t[i] < 30.0) {
				worst = std::max(worst, (double)std::fabs(tr.err[i]) / tr.true_width_deg);
				cam += std::fabs(tr.cam[i] - tr.cam[i - 1]);
				lo = std::min(lo, (double)tr.subj[i]);
				hi = std::max(hi, (double)tr.subj[i]);
			}
		printf("\n== 6 Dec, second recording, 276-280 s (his readings run away and snap back, twice): %s\n",
		       link ? "as on the day" : "a clean Wi-Fi link");
		printf("   worst off-centre %.0f%%, camera travel %.2f degrees (his place within %.2f degrees)\n", 100 * worst,
		       cam, hi - lo);
		check(worst <= 0.30, "worst off-centre (share of width)", worst, "<= 0.30");
		check(cam <= 2.0, "camera travel (degrees)", cam, "<= 2.0");
	}
	// 2. Every 7 s, 0.2 s without a reading and then one or two boxes 10 % of the width to one side (a box on
	// someone else for a picture or two), over the whole 10 minutes. The first reading after the gap set his speed on
	// its own (6.8 degrees/s), and the camera started after it each time and came back: here p99 off-centre 35-36 %,
	// 10 % of the time more than 20 % off, 17-19 moves a minute (with the fix: 21 %, 0.9 %, 13).
	for (int n = 1; n <= 2; n++) {
		config c = day;
		c.bad_every = 7.0f;
		c.bad_gap = 0.2f;
		c.bad_off = 0.10f;
		c.bad_n = n;
		steadiness s;
		for (const auto &q : shots)
			add_steadiness(run(q, c, set), s);
		const double moves = s.moves / s.minutes, off20 = s.off20 / s.samples;
		printf("\n== 6 Dec, both recordings, as on the day, every 7 s a 0.2 s gap then %d box%s 10%% to one side\n",
		       n, n > 1 ? "es" : "");
		printf("   moves %.1f/min, off-centre p99 %.1f%%, more than 20%% off %.1f%% of the time\n", moves,
		       100 * s.off_p99, 100 * off20);
		check(s.off_p99 <= 0.28, "worst off-centre, 99th percentile (share of width)", s.off_p99, "<= 0.28");
		check(off20 <= 0.04, "time more than 20 % of the width off centre (share)", off20, "<= 0.04");
		check(moves <= 15.5, "moves per minute", moves, "<= 15.5");
	}
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}

int main(int argc, char **argv)
{
	std::vector<stage_path> shots;
	const char *fn = argc > 1 ? argv[1] : "tests/data/sermon-2026-12-06-stage.csv";
	if (!load(fn, shots)) {
		printf("sermon file %s not found (gunzip -k %s.gz)\n", fn, fn);
		return 1;
	}
	// as on the day: Normal feel, comfort box 10 %, no lead, follower at about 26 a second, video about 180 ms
	config c;
	c.hfov = 9.3f;
	c.video_delay = 0.18f;
	c.noise = 0.0f; // the measured angles carry their real jitter already
	c.follower = true;
	c.looks_too = false;
	c.frame_rate = 26.0f;
	c.spike_rate = 0.3f; // Wi-Fi to the head was marginal
	c.spike_len = 0.3f;
	x70::law_settings set;
	x70::feel_normal(set);
	set.comfort = 0.10f;
	set.lead = 0.0f;
	if (argc > 2 && !strcmp(argv[2], "glitches"))
		return glitches(shots, c, set);
	replay(shots, c, set, "as on the day (Normal feel, Wi-Fi spikes 300 ms, 1 every 3 s)", true);
	config c2 = c;
	c2.spike_rate = 0.0f;
	replay(shots, c2, set, "a clean Wi-Fi link", true);
	c2 = c;
	c2.spike_rate = 0.6f;
	replay(shots, c2, set, "stress: Wi-Fi spikes 300 ms, 1 every 2 s", false);
	c2 = c;
	c2.video_delay = 0.24f;
	c2.delay_error = 0.04f;
	replay(shots, c2, set, "stress: video 240 ms, delay calibration off by 40 ms", false);
	// The church's head on 20 Dec 2026 took about 0.11 s more than the head the law was tuned with to act on a speed
	// (the Wi-Fi link, measured from its reports). The plugin measures that as it runs (x70-head-lag.hpp) and the law
	// allows for it. Told nothing, the camera ran past him more often: on this walk 11 % of the moves ended more than a
	// tenth of the picture past him, against 5 % with a quick link, and 5 % again with the law allowing for it.
	c2 = c;
	c2.wifi = 0.11f;
	c2.spike_len = 0.2f;
	const double allowed = replay(shots, c2, set, "a slow head: 0.11 s each way (20 Dec), the law allowing for it", false);
	c2.lag_meter = false;
	const double told_nothing = replay(shots, c2, set, "", false, false);
	printf("   (the law told nothing of the slow head: %.1f%% of the moves ended more than 10%% past him)\n",
	       100 * told_nothing);
	check(allowed <= 0.08, "moves ending more than 10 % of the width past him (share)", allowed, "<= 0.08");
	check(allowed <= 0.6 * told_nothing, "...fewer than with the law told nothing of the slow head", allowed,
	      "<= 0.6 x without");
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}
