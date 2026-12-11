// Replays detections from service footage (rows written by footage_extract) through the presenter tracker at a
// chosen look rate and delay, and prints per video frame the torso point, its speed and the raw pose torso.
// Build: g++ -O2 -std=c++17 -Isrc tools/core_replay.cpp src/presenter-tracker.cpp -o core_replay
// Use:   core_replay rows.txt 0.25 0.25 > new_250.csv   (then tools/core_compare.py rows.txt 250)
#include "presenter-tracker.hpp"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <fstream>
#include <sstream>
#include <vector>
#include <string>
int main(int argc, char **argv)
{
	std::ifstream f(argv[1]);
	const double look = atof(argv[2]), lat = atof(argv[3]);
	presenter_tracker pt;
	std::string line;
	struct row { double t; std::vector<pt_det> d; };
	std::vector<row> rows;
	while (std::getline(f, line)) {
		std::istringstream s(line);
		row r; int n; s >> r.t >> n;
		for (int i = 0; i < n; i++) {
			pt_det d{}; int ok;
			s >> d.x0 >> d.y0 >> d.x1 >> d.y1 >> d.score >> ok;
			for (int k = 0; k < PT_KP; k++) s >> d.kp[k][0] >> d.kp[k][1] >> d.kp[k][2];
			d.has_kp = ok; d.has_sig = false;
			r.d.push_back(d);
		}
		rows.push_back(r);
	}
	printf("t,torso_x,vx,box_cx,raw_torso,raw_hips,arm_out,looked\n");
	double next = 0; size_t pending = (size_t)-1; double ready = 1e9;
	for (size_t i = 0; i < rows.size(); i++) {
		const double t = rows[i].t;
		int looked = 0;
		// a look takes the picture at time t and its answer arrives lat seconds later
		if (pending == (size_t)-1 && t >= next) { pending = i; ready = t + lat; next = t + look; }
		if (pending != (size_t)-1 && t >= ready) {
			// the plugin only runs the pose on the person it follows: keep keypoints on the best match only
			std::vector<pt_det> d = rows[pending].d;
			pt.update(d, rows[pending].t); pending = (size_t)-1; looked = 1;
		}
		float x0, y0, x1, y1, tx = NAN, vx = 0, vy = 0;
		bool have = pt.predict(t, x0, y0, x1, y1);
		if (have && !pt.torso_x(t, tx)) tx = NAN;
		pt.velocity(vx, vy);
		// raw torso of the biggest person in this very frame (what is really there, noise and all)
		float rt = NAN, rh = NAN; int arm = 0; float bcx = NAN;
		float best = 0;
		for (auto &d : rows[i].d) {
			float h = d.y1 - d.y0;
			if (h <= best || !d.has_kp) continue;
			best = h; bcx = (d.x0 + d.x1) / 2;
			auto &k = d.kp;
			if (k[5][2] >= .35f && k[6][2] >= .35f) {
				float sx = (k[5][0] + k[6][0]) / 2; rt = sx;
				if (k[11][2] >= .35f && k[12][2] >= .35f) { rh = (k[11][0] + k[12][0]) / 2; rt = (sx + rh) / 2; }
				for (int w = 9; w <= 10; w++)
					if (k[w][2] >= .35f && fabsf(k[w][0] - sx) > 0.22f * h) arm = 1;
			}
		}
		printf("%.4f,%.2f,%.2f,%.2f,%.2f,%.2f,%d,%d\n", t, have ? tx : NAN, vx, have ? (x0 + x1) / 2 : NAN, rt, rh, arm, looked);
	}
}
