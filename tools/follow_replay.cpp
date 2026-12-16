// Footage replay of the presenter tracker with and without the follower (NanoTrack on every frame).
// Build: g++ -O2 -std=c++17 -Isrc -I<ncnn include dirs> tools/follow_replay.cpp src/presenter-tracker.cpp
//        src/body-follower.cpp libncnn.a -lpthread -o follow_replay
// Use:   ffmpeg -ss 0 -t 120 -i service.mp4 -f rawvideo -pix_fmt rgb24 - | follow_replay 640 360 rows.txt
//        data/follow_model 0.25 1 > with.csv   (rows.txt from footage_extract; last argument 0 = detector only)
#include "presenter-tracker.hpp"
#include "body-follower.hpp"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <deque>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
int main(int argc, char **argv)
{
	const int W = atoi(argv[1]), H = atoi(argv[2]);
	const std::string m = argv[4];
	const double look = atof(argv[5]);
	const bool use = atoi(argv[6]) != 0;
	body_follower f;
	f.load(m + "/nanotrack_backbone.param", m + "/nanotrack_backbone.bin", m + "/nanotrack_head.param", m + "/nanotrack_head.bin");
	std::ifstream rows(argv[3]);
	presenter_tracker pt;
	const double fps = 30.0;
	std::deque<std::vector<unsigned char>> frames; // recent frames, for starting the follower on a look's picture
	std::deque<long> frame_idx;
	struct look_s { long i; double t; std::vector<pt_det> d; };
	std::vector<std::vector<pt_det>> all;
	std::string line;
	while (std::getline(rows, line)) {
		std::istringstream s(line); double t; int n; s >> t >> n;
		std::vector<pt_det> v;
		if (line.size() > 40) {
			pt_det d{}; int ok; s >> d.x0 >> d.y0 >> d.x1 >> d.y1 >> d.score >> ok;
			for (int k = 0; k < PT_KP; k++) s >> d.kp[k][0] >> d.kp[k][1] >> d.kp[k][2];
			d.has_kp = ok; d.has_sig = false; v.push_back(d);
		}
		all.push_back(v);
	}
	printf("t,torso_x,raw_torso,following,starts\n");
	std::vector<unsigned char> buf((size_t)W * H * 3);
	long pend = -1; double next = 0, ready = 0; long pend_f = -1;
	for (long i = 0; i < (long)all.size(); i++) {
		if (fread(buf.data(), 1, buf.size(), stdin) != buf.size()) break;
		const double t = i / fps;
		frames.push_back(buf); frame_idx.push_back(i);
		while (frames.size() > 40) { frames.pop_front(); frame_idx.pop_front(); }
		// detector look: picture at t, answer `look` s later
		if (pend < 0 && t >= next) { pend = i; ready = t + look; next = t + look; }
		if (pend >= 0 && t >= ready - 1e-9) {
			pt.update(all[pend], pend / fps);
			if (use) {
				if (pt.follow_stop_wanted()) f.stop();
				float x0, y0, x1, y1;
				if (pt.follow_wanted(x0, y0, x1, y1)) {
					for (size_t k = 0; k < frames.size(); k++) if (frame_idx[k] == pend) {
						f.start(frames[k].data(), W, H, W * 3, x0, y0, x1, y1);
						pt.follow_started();
						pend_f = -1;
						// catch up: follow the frames since that picture, as the thread would over the next ones
						for (size_t q = k + 1; q < frames.size(); q++) {
							float a, b, c, d, sc;
							if (f.follow(frames[q].data(), W, H, W * 3, a, b, c, d, sc)) pt.follow_update(frame_idx[q] / fps, a, b, c, d, sc);
						}
						break;
					}
				}
			}
			pend = -1;
		}
		// the follower: this frame's result is ready at the next frame (about one frame of delay)
		if (use && f.started() && pt.following()) {
			if (pend_f >= 0) {
				float a, b, c, d, sc;
				for (size_t k = 0; k < frames.size(); k++) if (frame_idx[k] == pend_f) {
					if (f.follow(frames[k].data(), W, H, W * 3, a, b, c, d, sc)) pt.follow_update(pend_f / fps, a, b, c, d, sc);
					break;
				}
			}
			pend_f = i;
		}
		float tx = NAN;
		if (!pt.torso_x(t, tx)) tx = NAN;
		float rt = NAN;
		if (!all[i].empty() && all[i][0].has_kp) {
			auto &k = all[i][0].kp;
			if (k[5][2] >= .35f && k[6][2] >= .35f) {
				float sx = (k[5][0] + k[6][0]) / 2; rt = sx;
				if (k[11][2] >= .35f && k[12][2] >= .35f) rt = (sx + (k[11][0] + k[12][0]) / 2) / 2;
			}
		}
		printf("%.4f,%.2f,%.2f,%d,%d\n", t, tx, rt, (int)pt.following(), pt.follow_starts());
	}
}
