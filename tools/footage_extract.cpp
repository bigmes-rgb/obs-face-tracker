// Runs the plugin's own person detector and pose code over raw video frames (rgb24 on stdin).
// clipx W H fps yolox.param yolox.bin pose.param pose.bin crop_bottom_px > rows.txt
#include "person-detect-core.hpp"
#include <cstdio>
#include <chrono>
#include <cmath>
int main(int argc, char **argv) {
	if (argc < 9) return 1;
	int w = atoi(argv[1]), h = atoi(argv[2]); double fps = atof(argv[3]); int crop_b = atoi(argv[8]);
	ncnn::Net net, pose; net.opt.num_threads = 1; pose.opt.num_threads = 1;
	if (net.load_param(argv[4]) || net.load_model(argv[5]) || pose.load_param(argv[6]) || pose.load_model(argv[7])) return 2;
	dlib::matrix<dlib::rgb_pixel> img(h, w);
	float prev = -1; long i = 0; double ms_det = 0, ms_pose = 0; long n = 0;
	while (fread(&img(0, 0), 3, (size_t)w * h, stdin) == (size_t)w * h) {
		std::vector<pt_det> r;
		auto t0 = std::chrono::steady_clock::now();
		person_detect_core(net, img, 0, 0, w, h - crop_b, 1.0f, r);
		auto t1 = std::chrono::steady_clock::now();
		int b = -1; float best = 1e9f;
		for (size_t k = 0; k < r.size(); k++) {
			if (r[k].score < 0.3f || r[k].y1 - r[k].y0 < 0.25f * h) continue;
			float cx = (r[k].x0 + r[k].x1) * 0.5f, c = prev < 0 ? -(r[k].y1 - r[k].y0) : fabsf(cx - prev);
			if (c < best) { best = c; b = (int)k; }
		}
		printf("%.4f %d", i / fps, (int)r.size());
		if (b >= 0) {
			pt_det &d = r[b]; prev = (d.x0 + d.x1) * 0.5f;
			bool ok = pd_pose(pose, img, d.x0, d.y0, d.x1, d.y1, d.kp);
			auto t2 = std::chrono::steady_clock::now();
			ms_pose += std::chrono::duration<double, std::milli>(t2 - t1).count();
			printf(" %.1f %.1f %.1f %.1f %.3f %d", d.x0, d.y0, d.x1, d.y1, d.score, (int)ok);
			for (int k = 0; k < PT_KP; k++) printf(" %.1f %.1f %.2f", ok ? d.kp[k][0] : 0.f, ok ? d.kp[k][1] : 0.f, ok ? d.kp[k][2] : 0.f);
		}
		printf("\n");
		ms_det += std::chrono::duration<double, std::milli>(t1 - t0).count(); n++; i++;
	}
	fprintf(stderr, "%ld frames, detector %.1f ms, pose %.1f ms a frame on average\n", n, ms_det / n, ms_pose / n);
}
