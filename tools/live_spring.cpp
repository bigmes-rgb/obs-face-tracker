// A live crop without any holding back, as a soft spring: it always goes towards the person, on readings 'age' seconds
// old, 30 a second, softer while they stand, and stays within 'room' of the motor's picture. A yardstick for
// src/x70-shot-planner.cpp, which does better.
//   g++ -O2 -std=c++17 tools/live_spring.cpp -o live_spring
//   ./live_spring motor.csv <still 1/s> <moving 1/s> <still zone> <zone opens over> <guess s> <room> <age s> <alpha> <beta>
// motor.csv is what tools/motor_sim.cpp writes, 240 rows a second; the place is filtered with alpha and beta at each
// reading. Zone and room are shares of the picture's width. Score with tools/motor_sim_score.py.
// (The first version of this file took a reading at every second row, four times as many as there are: its numbers were
// too good.)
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
	       room = atof(v[7]), age = atof(v[8]), al = atof(v[9]), be = atof(v[10]);
	std::mt19937 r(1);
	std::normal_distribution<double> N(0, 1);
	for (auto &q : A) {
		S &s = q.second;
		double W = s.W, x = s.P[0], V = 0, y = x, u = 0, g = 0, tr = s.t[0], next = s.t[0] + age;
		size_t j = 0;
		for (size_t i = 0; i < s.t.size(); i++) {
			double dt = i ? s.t[i] - s.t[i - 1] : 0, now = s.t[i];
			while (now + 1e-9 >= next) {
				double tm = next - age;
				while (j + 1 < s.t.size() && s.t[j + 1] <= tm + 1e-9)
					j++;
				double m = s.P[j] + N(r) * .0018 * W;
				x += V * (tm - tr);
				double e = m - x;
				x += al * e;
				V += be * e * 30;
				tr = tm;
				next += 1 / 30.;
			}
			double go = std::min(1., std::max(0., (std::abs(V) / W - .03) / open));
			g += (go - g) * dt / (go > g ? .10 : .6);
			double z = zone * W * (1 - g) + 1e-9, o = os + (om - os) * g, d = x + V * lead * g - y;
			d -= z * std::tanh(d / z);
			for (int h = 0; h < 4; h++) {
				double a = o * o * d - 2 * o * u;
				u += a * dt / 4;
				y += u * dt / 4;
				d -= u * dt / 4;
			}
			double lo = s.C[i] - room * W, hi = s.C[i] + room * W;
			y = std::min(hi, std::max(lo, y));
			printf("%d,%.3f,%.4f,%.4f,%.2f\n", q.first, s.t[i], s.P[i], y, W);
		}
	}
}
