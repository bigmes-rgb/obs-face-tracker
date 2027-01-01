// The flight recorder (src/flight-recorder.cpp), as the Record button uses it: a recording is started, gets pictures
// and lines from two threads, and ends by itself when its time is up or when the button is pressed again. Checks that
// the three files are there and complete: the video is a valid AVI (sizes, picture count, index, every picture a whole
// JPEG) and the two tables have their header and every line written.
//   g++ -O2 -std=c++17 -pthread tests/test-flight-recorder.cpp src/flight-recorder.cpp src/x70-live-pictures.cpp -o test-flight-recorder
//   ./test-flight-recorder
#include "../src/flight-recorder.hpp"
#include "../src/x70-live-pictures.hpp"
#include <filesystem>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include <sys/stat.h>

static int failures = 0;
#define CHECK(c, ...)                                               \
	do {                                                        \
		if (!(c)) {                                         \
			printf("FAIL %s:%d: ", __FILE__, __LINE__); \
			printf(__VA_ARGS__);                        \
			printf("\n");                               \
			failures++;                                 \
		}                                                   \
	} while (0)

static std::vector<unsigned char> slurp(const std::string &fn)
{
	std::vector<unsigned char> v;
	FILE *f = fopen(fn.c_str(), "rb");
	if (!f)
		return v;
	unsigned char b[65536];
	size_t n;
	while ((n = fread(b, 1, sizeof(b), f)) > 0)
		v.insert(v.end(), b, b + n);
	fclose(f);
	return v;
}

static uint32_t u32(const std::vector<unsigned char> &v, size_t at)
{
	return at + 4 <= v.size() ? (uint32_t)v[at] | (uint32_t)v[at + 1] << 8 | (uint32_t)v[at + 2] << 16 |
					    (uint32_t)v[at + 3] << 24
				  : 0xFFFFFFFFu;
}

static bool tag(const std::vector<unsigned char> &v, size_t at, const char *t)
{
	return at + 4 <= v.size() && memcmp(&v[at], t, 4) == 0;
}

static int count_lines(const std::string &fn, std::string &first)
{
	const auto v = slurp(fn);
	int n = 0;
	first.clear();
	bool in_first = true;
	for (unsigned char c : v) {
		if (c == '\n') {
			n++;
			in_first = false;
		} else if (in_first) {
			first += (char)c;
		}
	}
	return n;
}

// Checks an AVI written by the recorder: returns the number of pictures it holds (-1: broken).
static int check_avi(const std::string &fn, int want_w, int want_h)
{
	const auto v = slurp(fn);
	CHECK(v.size() > 300, "%s: missing or too small (%zu bytes)", fn.c_str(), v.size());
	if (v.size() <= 300)
		return -1;
	CHECK(tag(v, 0, "RIFF") && tag(v, 8, "AVI "), "%s: not a RIFF AVI", fn.c_str());
	CHECK(u32(v, 4) == v.size() - 8, "%s: RIFF size %u, file %zu", fn.c_str(), u32(v, 4), v.size());
	const uint32_t frames = u32(v, 48), length = u32(v, 140);
	CHECK(frames == length, "%s: %u pictures in the header, %u in the stream", fn.c_str(), frames, length);
	CHECK((int)u32(v, 64) == want_w && (int)u32(v, 68) == want_h, "%s: %ux%u, want %dx%d", fn.c_str(), u32(v, 64),
	      u32(v, 68), want_w, want_h);
	// the movi list, then the index right after it
	size_t movi = 0;
	for (size_t i = 12; i + 12 < v.size(); i++)
		if (tag(v, i, "LIST") && tag(v, i + 8, "movi")) {
			movi = i + 8;
			break;
		}
	CHECK(movi > 0, "%s: no movi list", fn.c_str());
	if (!movi)
		return -1;
	const size_t idx = movi + u32(v, movi - 4);
	CHECK(tag(v, idx, "idx1"), "%s: no index after the pictures", fn.c_str());
	if (!tag(v, idx, "idx1"))
		return -1;
	const uint32_t entries = u32(v, idx + 4) / 16;
	CHECK(entries == frames, "%s: %u index entries for %u pictures", fn.c_str(), entries, frames);
	CHECK(idx + 8 + entries * 16 == v.size(), "%s: the index does not end the file", fn.c_str());
	for (uint32_t e = 0; e < entries; e++) {
		const size_t at = idx + 8 + e * 16;
		const uint32_t off = u32(v, at + 8), size = u32(v, at + 12);
		const size_t chunk = movi + off;
		const bool ok = tag(v, at, "00dc") && tag(v, chunk, "00dc") && u32(v, chunk + 4) == size &&
				chunk + 8 + size <= v.size() && v[chunk + 8] == 0xFF && v[chunk + 9] == 0xD8 &&
				v[chunk + 8 + size - 2] == 0xFF && v[chunk + 8 + size - 1] == 0xD9;
		CHECK(ok, "%s: picture %u is not a whole JPEG where the index says", fn.c_str(), e);
		if (!ok)
			return -1;
	}
	return (int)frames;
}

int main()
{
	char tmpl[] = "/tmp/x70-rec-test-XXXXXX";
	const char *root = mkdtemp(tmpl);
	if (!root) {
		printf("FAIL: no temporary folder\n");
		return 1;
	}
	const std::string dir = std::string(root) + "/X70 tracking recordings"; // made by start(), with a space

	std::string full_base;
	// 1. A recording that runs its full time: 1280x720 pictures from the detector's thread, lines from the video
	//    thread, poll() ends it.
	{
		flight_recorder rec;
		CHECK(!rec.on(), "on before start");
		const double t0 = 1000.0, max_s = 3.0;
		CHECK(rec.start(dir, "plugin test settings {}", t0, max_s), "start failed in %s", dir.c_str());
		CHECK(rec.on(), "not on after start");
		const std::string base = rec.path();
		full_base = base;
		const int W = 1280, H = 720, N = 24;
		std::thread pictures([&]() {
			std::vector<unsigned char> rgb((size_t)W * H * 3);
			for (int i = 0; i < N; i++) {
				for (int y = 0; y < H; y++)
					for (int x = 0; x < W; x++) {
						unsigned char *p = &rgb[((size_t)y * W + x) * 3];
						p[0] = (unsigned char)(x + i * 10);
						p[1] = (unsigned char)(y * 2);
						p[2] = (unsigned char)(i * 9);
					}
				CHECK(rec.frame(rgb.data(), W, H, W * 3, t0 + i * 0.125) == i, "picture %d not taken",
				      i);
				char l[96];
				snprintf(l, sizeof(l), "%d,%.3f,0,0,1,0,0,100,50,200,400,0.9,0", i, t0 + i * 0.125);
				rec.det_line(l);
			}
		});
		int ticks = 0;
		for (double t = t0; t < t0 + max_s + 1.0; t += 1.0 / 30.0) {
			rec.poll(t);
			if (!rec.on())
				break;
			char l[64];
			snprintf(l, sizeof(l), "%.4f,0.0333,640,360", t);
			rec.tick_line(l);
			ticks++;
			if (ticks == 30)
				pictures.join(); // all pictures in before the time is up
		}
		if (pictures.joinable())
			pictures.join();
		CHECK(!rec.on(), "still on after its time");
		CHECK(rec.elapsed(t0 + 10) == 0.0, "elapsed not 0 once stopped");
		CHECK(check_avi(base + ".avi", 640, 360) == N, "video does not hold the %d pictures", N);
		std::string first;
		const int csv_lines = count_lines(base + ".csv", first);
		CHECK(first.rfind("# plugin test settings", 0) == 0, ".csv first line: %s", first.c_str());
		CHECK(csv_lines == 2 + ticks, ".csv has %d lines, want %d", csv_lines, 2 + ticks);
		const int det_lines = count_lines(base + ".det.csv", first);
		CHECK(det_lines == 2 + N, ".det.csv has %d lines, want %d", det_lines, 2 + N);
		printf("full-time recording: %s.avi (%d pictures 640x360), .csv (%d lines), .det.csv (%d lines)\n",
		       base.c_str(), N, csv_lines, det_lines);
	}

	// 2. Stopped early with the button (stop()), then pictures and lines after the stop are ignored, and a new
	//    recording can start straight away. Started within the same second as the first: must not write over it.
	std::string first_base;
	{
		flight_recorder rec;
		CHECK(rec.start(dir, "probe", 0.0, 300.0), "probe start failed");
		first_base = rec.path();
		rec.stop();
	}
	{
		flight_recorder rec;
		CHECK(rec.start(dir, "second", 0.0, 300.0), "second start failed");
		const std::string base = rec.path();
		CHECK(base != first_base, "second recording has the name of the one before: %s", base.c_str());
		std::vector<unsigned char> rgb(640 * 360 * 3, 128);
		for (int i = 0; i < 5; i++)
			rec.frame(rgb.data(), 640, 360, 640 * 3, i * 0.1);
		rec.tick_line("1,2,3");
		CHECK(rec.elapsed(2.5) > 2.4 && rec.elapsed(2.5) < 2.6, "elapsed %.2f, want 2.5", rec.elapsed(2.5));
		rec.stop();
		CHECK(!rec.on(), "on after stop");
		CHECK(rec.frame(rgb.data(), 640, 360, 640 * 3, 1.0) == -1, "picture taken after stop");
		rec.tick_line("after the stop");
		CHECK(check_avi(base + ".avi", 640, 360) == 5, "stopped video does not hold 5 pictures");
		std::string first;
		CHECK(count_lines(base + ".csv", first) == 3, "stopped .csv lines");
		rec.stop(); // twice: harmless
		// a picture of another size is left out rather than breaking the video
		CHECK(rec.start(dir + "/again", "third", 0.0, 300.0), "restart failed");
		CHECK(rec.frame(rgb.data(), 640, 360, 640 * 3, 0.0) == 0, "first picture of the restart");
		CHECK(rec.frame(rgb.data(), 320, 180, 320 * 3, 0.1) == -1, "a picture of another size was taken");
		const std::string base3 = rec.path();
		rec.stop();
		CHECK(check_avi(base3 + ".avi", 640, 360) == 1, "restarted video");
	}
	// the first recording is still whole
	CHECK(check_avi(full_base + ".avi", 640, 360) == 24, "the first recording was written over");

	// 3. A folder that cannot be made: start() says so (the button then tells the operator) and nothing is on.
	{
		flight_recorder rec;
		CHECK(!rec.start(std::string(root) + "/no/such/deep/folder", "x", 0.0, 300.0),
		      "start in a missing folder");
		CHECK(!rec.on(), "on after a failed start");
	}

	// 4. The live pictures: about one a second while a service is on, each a whole JPEG with its own time, the file
	//    growing as they come; a new file for the next service; nothing while off.
	{
		const std::string dir = std::string(root) + "/live";
		auto files = [&]() {
			std::vector<std::string> v;
			if (std::filesystem::exists(dir))
				for (const auto &e : std::filesystem::directory_iterator(dir))
					v.push_back(e.path().string());
			return v;
		};
		std::vector<unsigned char> pic(640 * 360 * 3);
		for (size_t i = 0; i < pic.size(); i++)
			pic[i] = (unsigned char)(i * 7 + i / 1920);
		live_pictures live;
		CHECK(!live.want(100.0), "wants a picture while off");
		live.frame(pic.data(), 640, 360, 1920, 100.0);
		CHECK(files().empty(), "a file while off");
		live.go(true, dir);
		int n = 0;
		size_t last = 0;
		for (double t = 1000.0; t < 1010.0; t += 0.12) {
			if (!live.want(t))
				continue;
			live.frame(pic.data(), 640, 360, 1920, t);
			n++;
			const auto f = files();
			CHECK(f.size() == 1, "%d files", (int)f.size());
			const size_t now = f.empty() ? 0 : slurp(f[0]).size();
			CHECK(now > last, "the file did not grow with picture %d", n);
			last = now;
		}
		CHECK(n >= 9 && n <= 10, "%d pictures in 10 s", n);
		live.go(false, "");
		CHECK(!live.want(1011.0), "wants a picture after the service");
		const auto v = files().empty() ? std::vector<unsigned char>() : slurp(files()[0]);
		int whole = 0;
		double before = 0.0;
		for (size_t at = 0; at + 8 < v.size();) {
			CHECK(v[at] == 0xFF && v[at + 1] == 0xD8 && v[at + 2] == 0xFF && v[at + 3] == 0xFE,
			      "picture %d does not begin right", whole);
			const std::string note(v.begin() + (long)at + 6, v.begin() + (long)at + 4 + v[at + 5]);
			double t = 0.0;
			int w = 0, h = 0;
			CHECK(sscanf(note.c_str(), "x70 t=%lf pic=%dx%d", &t, &w, &h) == 3 && w == 640 && h == 360,
			      "note '%s'", note.c_str());
			CHECK(t > before && t >= 1000.0 && t < 1010.0, "time %.3f", t);
			before = t;
			size_t end = at + 2; // FF D9 only ever ends a JPEG
			while (end + 1 < v.size() && !(v[end] == 0xFF && v[end + 1] == 0xD9))
				end++;
			at = end + 2;
			whole++;
			if (failures > 5)
				break;
		}
		CHECK(whole == n, "%d whole pictures of %d", whole, n);
		live.go(true, dir); // the next service, within the same second: its own file
		live.frame(pic.data(), 640, 360, 1920, 2000.0);
		CHECK(files().size() == 2, "the next service wrote over the last one");
		std::thread a([&]() { // go() comes from OBS's video thread, frame() from the detector's
			for (int i = 0; i < 40; i++)
				live.frame(pic.data(), 640, 360, 1920, 3000.0 + i);
		});
		for (int i = 0; i < 40; i++)
			live.go(i & 1, dir);
		a.join();
		live.go(false, "");
		live.go(true, std::string(root) + "/no/such/deep/folder"); // no place to write: quietly none
		live.frame(pic.data(), 640, 360, 1920, 4000.0);
		CHECK(!live.want(4005.0), "goes on trying where it cannot write");
	}

	if (failures) {
		printf("%d failure(s)\n", failures);
		return 1;
	}
	printf("flight recorder: all checks passed\n");
	return 0;
}
