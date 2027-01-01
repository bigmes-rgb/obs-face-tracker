// A live crop without any holding back, as a soft spring: it always goes towards the person, on news 'age' seconds old,
// softer while they stand, and stays within 'room' of the motor's picture. A yardstick for src/x70-shot-planner.cpp.
//   g++ -O2 -std=c++17 tools/live_spring.cpp -o live_spring
//   ./live_spring motor.csv <still 1/s> <moving 1/s> <still zone> <zone opens over> <guess s> <room> [news age s] > out.csv
// motor.csv is what tools/motor_sim.cpp writes; zone and room are shares of the picture's width. Score both files with
// tools/motor_sim_score.py. 4 4 .02 .1 0 .08 0 is the best balance found so far (looked at on both services, so it
// still has to be judged on others).
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <vector>
#include <map>
#include <random>
#include <algorithm>
struct S
{
	std::vector<double> t, P, C;
	double W;
};
int main(int c, char **v)
{
	std::map<int, S> A;
	FILE *f = fopen(v[1], "r");
	int n;
	double t, p, k, w;
	while (fscanf(f, "%d,%lf,%lf,%lf,%lf", &n, &t, &p, &k, &w) == 5) {
		auto &s = A[n];
		s.t.push_back(t);
		s.P.push_back(p);
		s.C.push_back(k);
		s.W = w;
	}
	double os = atof(v[2]), om = atof(v[3]), zone = atof(v[4]), open = atof(v[5]), lead = atof(v[6]),
	       room = atof(v[7]), age = c > 8 ? atof(v[8]) : .12;
	std::mt19937 r(1);
	std::normal_distribution<double> N(0, 1);
	for (auto &q : A) {
		S &s = q.second;
		double W = s.W, dt = s.t[1] - s.t[0];
		int K = lround(age / dt);
		double x = s.P[0], V = 0, y = x, u = 0, g = 0, vs = 0, no = 0;
		for (size_t i = 0; i < s.t.size(); i++) {
			if (i % 2 == 0)
				no = N(r) * .0018 * W;
			double m = s.P[i < (size_t)K ? 0 : i - K] + no;
			x += V * dt;
			double e = m - x;
			x += .18 * e;
			V += .012 * e / dt;
			vs += (V - vs) * dt / .10;
			double go = std::min(1., std::max(0., (std::abs(vs) / W - .03) / open));
			g += (go - g) * dt / (go > g ? .10 : .6); // sure that they move: quickly yes, slowly no
			double z = zone * W * (1 - g) + 1e-9, o = os + (om - os) * g, d = x + vs * lead * g - y;
			d -= z * std::tanh(d / z);
			double a = o * o * d - 2 * o * u;
			u += a * dt;
			y += u * dt;
			double lo = s.C[i] - room * W, hi = s.C[i] + room * W;
			double yy = std::min(hi, std::max(lo, y));
			if (yy != y) {
				y = yy;
			}
			printf("%d,%.3f,%.4f,%.4f,%.2f\n", q.first, s.t[i], s.P[i], y, W);
		}
	}
}
