#include "x70-live-pictures.hpp"
#include "flight-recorder.hpp"
#include <cstring>
#include <ctime>

static const int LIVE_W = 640; // what the detector works on, so it can be run on them again
static const int LIVE_QUALITY = 45;

void live_pictures::go(bool on, const std::string &where)
{
	if (on == active)
		return;
	std::lock_guard<std::mutex> lock(mtx);
	active = on;
	dir = where;
	next = 0.0;
	written = 0;
	if (f)
		fclose(f);
	f = nullptr; // opened with the first picture
}

void live_pictures::frame(const unsigned char *rgb, int w, int h, int stride, double t)
{
	std::lock_guard<std::mutex> lock(mtx);
	if (!active || w < 16 || h < 16)
		return;
	next = t + EVERY_S;
	if (!f) {
		char name[64];
		const time_t tt = time(nullptr);
		strftime(name, sizeof(name), "/x70-live-%Y%m%d-%H%M%S", localtime(&tt));
		flight_recorder::make_dir(dir);
		std::string path = dir + name + ".mjpg";
		for (int n = 2; n < 20; n++) { // never over an earlier one
			FILE *old = fopen(path.c_str(), "rb");
			if (!old)
				break;
			fclose(old);
			path = dir + name + "-" + std::to_string(n) + ".mjpg";
		}
		f = fopen(path.c_str(), "wb");
		if (!f) { // no place to write: not again in this service
			active = false;
			return;
		}
	}
	int ow = 0, oh = 0;
	if (!flight_recorder::small_jpeg(rgb, w, h, stride, LIVE_W, LIVE_QUALITY, small, jpg, ow, oh))
		return;
	char note[64];
	const int n = snprintf(note, sizeof(note), "x70 t=%.3f pic=%dx%d", t, w, h);
	const unsigned char head[6] = {0xFF, 0xD8, 0xFF, 0xFE, 0, (unsigned char)(n + 2)};
	bool ok = fwrite(head, 1, 6, f) == 6 && fwrite(note, 1, (size_t)n, f) == (size_t)n &&
		  fwrite(jpg.data() + 2, 1, jpg.size() - 2, f) == jpg.size() - 2;
	ok = fflush(f) == 0 && ok;
	written += (int64_t)jpg.size() + 4 + n;
	if (!ok || written > FILE_MAX) { // the disk is full, or enough for one service
		fclose(f);
		f = nullptr;
		active = false;
	}
}
