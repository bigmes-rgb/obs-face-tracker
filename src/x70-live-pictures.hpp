// Small pictures of the whole service, about one a second, for the owner's server: what the numbers in the session log
// looked like, on air or not, while the service is still running (x70-uplink.hpp sends the file as it grows).
//
//   x70-live-<date>-<time>.mjpg   JPEG pictures one after another (any player or ffmpeg reads it). Each carries its own
//                                 time, the session log's clock, in a JPEG comment: "x70 t=12345.678 pic=960x540"
//
// Independent of OBS. frame() is called on the detector's thread, want() too; go() from any thread.
#pragma once
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

class live_pictures {
public:
	static constexpr double EVERY_S = 1.0;
	static constexpr int64_t FILE_MAX = 300ll << 20; // one service; then no more until the next
	~live_pictures() { go(false, ""); }

	// on: OBS is live and the logs are being sent. dir: where the recordings are. A new file begins with each service.
	void go(bool on, const std::string &dir);
	bool want(double t) const { return active && (t >= next || t < next - 2.0 * EVERY_S); }
	// one analysed picture: rgb, w x h, with the given row stride; t: when it was taken
	void frame(const unsigned char *rgb, int w, int h, int stride, double t);

private:
	std::mutex mtx;
	std::atomic<bool> active{false};
	std::atomic<double> next{0.0};
	std::string dir;
	FILE *f = nullptr;
	int64_t written = 0;
	std::vector<unsigned char> small, jpg;
};
