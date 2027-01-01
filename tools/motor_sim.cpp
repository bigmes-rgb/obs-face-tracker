// The plugin's real estimator and law turn a simulated head (tests/x70-sim.hpp) after a recorded place on the stage.
//   g++ -O2 -std=c++17 tools/motor_sim.cpp src/x70-framing-law.cpp src/x70-stage-estimator.cpp -o motor_sim
//   ./motor_sim path.csv <comfort> <1 Lively, 0 Normal> [k|ff|up|near|far|rate|place|min <value>]... > out.csv
// path.csv: piece, t, place (deg), head (deg), body height (deg), picture width (deg). On the service of 31 Dec 2026 it
// gives what the real camera did: 3.5 % off the middle on average both ways.
// his recorded place as the truth, the plugin's real estimator and law, a simulated head: what the tolerance box changes
#include "../tests/x70-sim.hpp"
#include <cstdio>
#include <cstdlib>
#include <map>
using namespace x70sim;
int main(int c, char **v)
{
	std::map<int, stage_path> P;
	std::map<int, float> W;
	FILE *f = fopen(v[1], "r");
	int n;
	double t;
	float a, b, d, w;
	while (fscanf(f, "%d,%lf,%f,%f,%f,%f", &n, &t, &a, &b, &d, &w) == 6) {
		auto &p = P[n];
		p.t.push_back(t);
		p.pan.push_back(a);
		p.head.push_back(b);
		p.body.push_back(d);
		W[n] = w;
	}
	fclose(f);
	x70::law_settings s;
	atoi(v[3]) ? x70::feel_lively(s) : x70::feel_normal(s);
	s.comfort = atof(v[2]);
	for (int i = 4; i + 1 < c; i += 2) {
		std::string k = v[i];
		float x = atof(v[i + 1]);
		if (k == "k")
			s.hand_k = x;
		if (k == "near")
			s.hand_near = x;
		if (k == "far")
			s.hand_far = x;
		if (k == "up")
			s.hand_up = x;
		if (k == "rate")
			s.hand_rate = x;
		if (k == "ff")
			s.hand_ff = x;
		if (k == "place")
			s.hand_place = x;
		if (k == "min")
			s.hand_min = x;
	}
	for (auto &q : P) {
		config g;
		g.hfov = W[q.first];
		g.video_delay = .184f;
		g.follower_ms = 30;
		g.wifi = .02f;
		g.tick = 1 / 60.f;
		g.noise = .003f;
		g.seed = q.first + 1;
		trace r = run(q.second, g, s);
		for (size_t i = 0; i < r.t.size(); i++)
			printf("%d,%.3f,%.4f,%.4f,%.2f\n", q.first, r.t[i], r.subj[i], r.cam[i], r.true_width_deg);
	}
}
