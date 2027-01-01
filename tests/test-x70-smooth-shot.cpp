// The smooth shot filter (src/x70-smooth-shot.cpp) in a real OBS core, without its window: two made-up cameras (the
// X70's own feed, and the switcher's program with sound), the filter on the program, and what comes out looked at frame
// by frame and sample by sample. Needs libobs (Ubuntu: libobs-dev, obs-studio for its data) and an X display (xvfb-run).
//   g++ -O2 -std=c++17 -I/usr/include/obs -I<dir with plugin-macros.generated.h> tests/test-x70-smooth-shot.cpp
//       src/x70-smooth-shot.cpp src/x70-feed-match.cpp -lobs -lX11 -lpthread -o test-x70-smooth-shot
//
// It must pass in each of these ways (environment), because OBS times sound differently in each:
//   (nothing)                     the camera stamps its frames and sound with the computer's clock; a sound offset of
//                                 25 ms was set by hand before
//   X70_TEST_LOOK_TENTHS=8        the tracker takes 0.8 ms to look for him in a picture at once: too long, so it is
//                                 not asked to for long (X70_TEST_AT_ONCE=0: never)
//   X70_TEST_HAND_MS=0            no offset set by hand
//   X70_TEST_STAMPS=card          the camera stamps with a clock of its own, as a capture card under DirectShow does
//                                 (the church's Cam Link): OBS then times its sound by its pictures' stamps
//   X70_TEST_SOUND_LATE_MS=40     ... and hands its sound over that long after it was taken, in pieces that come
//   X70_TEST_SOUND_JITTER_MS=4    unevenly
// The filter must change nothing about time in any of them: not the picture's, not the sound's.
// Once with X70_TEST_MINUTE=1: for a minute, until the filter writes its line to the log.
// The program's pictures are handed to the tracker too, if this computer can take it. Once with X70_TEST_PROGRAM_PLACES=0:
// it is forbidden (a hidden setting).
#include <obs-module.h>
#include <obs-nix-platform.h>
#include <util/platform.h>
#include <X11/Xlib.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "../src/x70-smooth-shot.hpp"

#undef Bool
#undef None

extern "C" void register_x70_smooth_shot();
OBS_DECLARE_MODULE()
const char *obs_module_text(const char *s)
{
	return s;
}
bool obs_module_load(void)
{
	return true;
}

static int env_ms(const char *name, int otherwise)
{
	const char *v = getenv(name);
	return v && *v ? atoi(v) : otherwise;
}
static const bool CARD_STAMPS = getenv("X70_TEST_STAMPS") && strcmp(getenv("X70_TEST_STAMPS"), "card") == 0;
static const int64_t HAND_NS = (int64_t)env_ms("X70_TEST_HAND_MS", 25) * 1000000;
static const double SOUND_LATE = env_ms("X70_TEST_SOUND_LATE_MS", 0) * 1e-3;
static const int SOUND_JITTER_MS = env_ms("X70_TEST_SOUND_JITTER_MS", 0);

static int failures = 0;
static void check(bool ok, const char *what, double value, const char *cond)
{
	printf("  [%s] %-78s %9.3f   (pass: %s)\n", ok ? " ok " : "FAIL", what, value, cond);
	failures += !ok;
}

static constexpr int W = 640, H = 360;
static constexpr double PROG_LATE =
	-0.055;         // the program shows a moment this much later than the X70's own feed (before it)
static double t0 = 0.0; // when the cameras start (os time, s)

static double now_s()
{
	return (double)os_gettime_ns() * 1e-9;
}

// where the made-up presenter is off the middle of the X70's picture (share of its width), at stage time t
static double off_at(double t)
{
	return 0.045 * std::sin(1.7 * t) + 0.012 * std::sin(4.1 * t);
}
static bool on_air_at(double t)
{
	return t < 14.0 || t >= 19.0;
}

// The flash and the beep: a tenth of a second long, at uneven times, so that sound a whole second off is not taken for
// sound in step.
static bool beat(double t)
{
	const double q = std::fmod(t, 5.0);
	for (double b : {0.0, 0.7, 1.8, 3.1})
		if (q >= b && q < b + 0.1)
			return true;
	return false;
}

// One picture: a hall that slides with the camera, a bright bar for the presenter, the frame's number in stripes at
// the lower left, a flash block at the top right with every beat.
static void draw(uint8_t *y, double t, int number, bool x70, bool code)
{
	const double off = off_at(t), slide = x70 ? 0.4 * std::sin(0.5 * t) : 0.0;
	static thread_local std::vector<float> cx(W);
	for (int x = 0; x < W; x++) {
		const double q = (double)x / W + slide;
		cx[(size_t)x] =
			x70 ? (float)(26 * std::sin(17 * q) + 20 * std::sin(31 * q + 1) + 14 * std::sin(7 * q + 2))
			    : (float)(40 * std::sin(11 * q + 2) + 22 * std::sin(43 * q));
	}
	for (int j = 0; j < H; j++) {
		const float v = (float)(x70 ? std::cos(5.0 * j / H) + 0.4 : std::sin(8.0 * j / H + 1));
		for (int x = 0; x < W; x++)
			y[j * W + x] = (uint8_t)(90 + 0.8f * v * cx[(size_t)x]);
	}
	if (x70) {
		// (edges drawn to a part of a pixel)
		const double c = (0.5 + off) * W, w = 14;
		for (int j = 150; j < 210; j++)
			for (int x = (int)(c - w - 3); x <= (int)(c + w + 3); x++) {
				const double k = std::min(1.0, std::max(0.0, w + 0.5 - std::fabs(x + 0.5 - c)));
				uint8_t &p = y[j * W + x];
				p = (uint8_t)(p + (235 - p) * k);
			}
		// a dark surround, so the bar is found without doubt
		for (int j = 146; j < 214; j++)
			for (int x = 0; x < W; x++)
				if (j < 150 || j >= 210 || std::fabs(x + 0.5 - c) > w + 0.5)
					y[j * W + x] = std::min<uint8_t>(y[j * W + x], 60);
	}
	if (code) {
		// (wide: they are read wherever the crop is)
		for (int b = 0; b < 12; b++)
			for (int j = 212 + b * 10; j < 222 + b * 10; j++)
				memset(y + j * W + 60, (number >> b) & 1 ? 220 : 20, 200);
		for (int j = 40; j < 90; j++)
			memset(y + j * W + 460, beat(t) ? 235 : 20, 160);
	}
}

// ---- the two cameras
struct camera
{
	obs_source_t *source;
	bool program;
	std::thread th;
	std::atomic<bool> stop{false};
};

static void run(camera *c)
{
	std::vector<uint8_t> y((size_t)W * H), uv((size_t)W * H / 2, 128);
	const int fps = c->program ? 60 : 30;
	const double late = 0.10 + (c->program ? PROG_LATE : 0.0);
	std::vector<float> snd(800);
	for (int n = 0; !c->stop; n++) {
		const double t = (double)n / fps; // the moment the picture shows
		draw(y.data(), t, n, !c->program || on_air_at(t), c->program);
		const double due = t0 + t + late;
		const double w = due - now_s();
		if (w > 0)
			os_sleepto_ns((uint64_t)(due * 1e9));
		struct obs_source_frame f = {};
		f.data[0] = y.data();
		f.data[1] = uv.data();
		f.linesize[0] = f.linesize[1] = W;
		f.width = W;
		f.height = H;
		f.format = VIDEO_FORMAT_NV12;
		// (the card's own clock started when the card did; the computer's has run since it was switched on)
		f.timestamp = CARD_STAMPS ? (uint64_t)((t + 0.05) * 1e9) : (uint64_t)(due * 1e9);
		video_format_get_parameters(VIDEO_CS_709, VIDEO_RANGE_FULL, f.color_matrix, f.color_range_min,
					    f.color_range_max);
		f.full_range = true;
		obs_source_output_video(c->source, &f);
		if (c->program) {
			// 1 kHz with the flash; in between a quiet low tone, in which a break in the sound shows. A real card
			// hands a piece of sound over once it is full: SOUND_LATE after its first sample.
			for (size_t i = 0; i < snd.size(); i++) {
				const double ts = t - SOUND_LATE + (double)i / 48000;
				snd[i] = beat(ts) ? 0.5f * (float)std::sin(2.0 * M_PI * 1000.0 * ts)
						  : 0.05f * (float)std::sin(2.0 * M_PI * 250.0 * ts);
			}
			struct obs_source_audio a = {};
			a.data[0] = (const uint8_t *)snd.data();
			a.frames = (uint32_t)snd.size();
			a.speakers = SPEAKERS_MONO;
			a.format = AUDIO_FORMAT_FLOAT;
			a.samples_per_sec = 48000;
			a.timestamp = f.timestamp - (uint64_t)(SOUND_LATE * 1e9);
			if (SOUND_JITTER_MS > 0)
				os_sleep_ms((uint32_t)(rand() % (SOUND_JITTER_MS + 1)));
			obs_source_output_audio(c->source, &a);
		}
	}
}

static void *cam_create(obs_data_t *settings, obs_source_t *source)
{
	auto *c = new camera;
	c->source = source;
	c->program = obs_data_get_bool(settings, "program");
	obs_source_set_async_unbuffered(source, true);
	c->th = std::thread(run, c);
	return c;
}
static void cam_destroy(void *data)
{
	auto *c = (camera *)data;
	c->stop = true;
	c->th.join();
	delete c;
}

// The stand-in for the PTZ filter on the own feed: passes frames on, and knows where he is.
static const char *cam_name(void *)
{
	return "test";
}
static struct obs_source_frame *own_video(void *data, struct obs_source_frame *f)
{
	x70shot::own_frame(data, f);
	return f;
}
// The program's pictures, the part around the presenter: first which part, then that part.
static std::atomic<int> handed{0}, handed_wrong{0}, handed_other{0}, part_wrong{0};
static std::atomic<double> first_handed{-1.0};
// ... and asked to look for him in it at once: it takes that long, and says where the bar is (x70shot::spot_s)
static const double LOOK_MS = env_ms("X70_TEST_LOOK_TENTHS", 0) * 0.1;
static std::atomic<int> looked{0}, spots{0}, spot_wrong{0};
static bool newer(void *, x70shot::picture_s *p)
{
	const double at = (0.5 + off_at(p->t - 0.10 - t0)) * W / 4; // the bar's middle at that moment, small pixels
	if (p->grey.empty()) {
		part_wrong += p->at.full_w != W / 4 || p->at.full_h != H / 4;
		p->at.x0 = (int)at - 20;
		p->at.y0 = 36;
		p->at.w = 40;
		p->at.h = 18;
		return true;
	}
	handed++;
	if (first_handed < 0.0)
		first_handed = now_s();
	// (of a moment the own feed will show only in a few hundredths of a second)
	const double ahead = p->t - (double)obs_get_video_frame_time() * 1e-9;
	if (p->grey.size() != 40 * 18 || ahead < 0.02 || ahead > 0.1) {
		handed_wrong++;
		return true;
	}
	// the bar has to be in it, where it is at that moment; the other camera shows none
	double sum = 0.0, m = 0.0;
	for (int x = 0; x < 40; x++) {
		const double v = std::max(0, p->grey[(size_t)(8 * 40 + x)] - 90);
		sum += v;
		m += v * (p->at.x0 + x + 0.5);
	}
	if (sum < 600.0)
		handed_other++;
	else if (std::fabs(m / sum - at) > 1.0)
		handed_wrong++;
	if (!p->at_once)
		return true;
	looked++;
	const uint64_t t1 = os_gettime_ns();
	while ((double)(os_gettime_ns() - t1) < LOOK_MS * 1e6)
		;
	p->found = sum >= 600.0;
	p->spot = {p->t - 0.03, sum > 0.0 ? (float)(m / sum) : 0.0f, 0.0f};
	return true;
}
static std::atomic<int> asked{0};
static bool ask(void *, double t, float margin, float weight, const x70shot::spot_s *spot, float &x, float &y)
{
	asked++;
	if (spot) { // found in the very picture this is asked for, and in no other
		spots++;
		const double at = (0.5 + off_at(t - 0.10 - t0)) * W / 4;
		spot_wrong += std::fabs(spot->dx - at) > 1.0 || std::fabs(t - 0.03 - spot->from) > 1e-4 ||
			      weight < 0.5f;
	}
	// t: when the own feed showed it; the moment itself is a tenth of a second (its cable) before
	const double off = off_at(t - 0.10 - t0);
	x = (float)std::min((double)margin, std::max(-(double)margin, off * (1 + 2 * margin)));
	y = 0.0f;
	return true;
}

// ---- what comes out
struct out_s
{
	double t;
	int number;
	double bar; // where the bar is, share of the width off the middle; NAN: none
	bool flash;
	double grey;
	int whole = 0;    // the frame's number read as if there were no crop
	int cropped = -1; // 1 the crop is in use, 0 not, -1 reads the same either way
};
static int last_number = 0;
static std::mutex mx;
static std::vector<out_s> outs;
static std::vector<std::pair<double, bool>> beeps; // time, on
static std::vector<double> breaks;                 // when the quiet tone jumped: the sound was cut or pieced together

// how much of the full picture comes out (the crop's room is known here); the blocks are wide enough to be read
// wherever the crop is
static std::atomic<double> shown_part{1.0};

static void raw_video(void *, struct video_data *f)
{
	out_s o;
	o.t = (double)f->timestamp * 1e-9;
	o.number = 0;
	o.bar = NAN;
	o.flash = false;
	o.grey = 0;
	const uint8_t *y = f->data[0];
	const int s = (int)f->linesize[0];
	double part = 1.0;
	const auto at = [&](double px, double py) { // a place of the full picture, in what comes out
		const double x = ((px / W - 0.5) / part + 0.5) * W, yy = ((py / H - 0.5) / part + 0.5) * H;
		const int xi = std::min(W - 1, std::max(0, (int)x)), yi = std::min(H - 1, std::max(0, (int)yy));
		return (int)y[yi * s + xi];
	};
	for (int b = 0; b < 12; b++)
		o.whole |= (at(160, 217 + b * 10) > 120) << b;
	part = shown_part; // where the crop is in use, everything is a little closer
	for (int b = 0; b < 12; b++)
		o.number |= (at(160, 217 + b * 10) > 120) << b;
	// which of the two it is: the one that goes on from the frame before
	const int next = last_number + 1;
	o.cropped = std::abs(o.number - next) < std::abs(o.whole - next);
	if (o.number == o.whole)
		o.cropped = -1; // (reads the same either way)
	if (o.cropped == 0) {
		o.number = o.whole;
		part = 1.0;
	}
	last_number = o.number;
	o.flash = at(540, 65) > 130;
	double sum = 0, m = 0;
	const uint8_t *row = y + 180 * s;
	for (int x = 0; x < W; x++) {
		const double v = std::max(0, row[x] - 90);
		sum += v;
		m += v * (x + 0.5);
	}
	if (sum > 2000)
		o.bar = m / sum / W - 0.5;
	std::lock_guard<std::mutex> lk(mx);
	outs.push_back(o);
}

static void raw_audio(void *, size_t, struct audio_data *a)
{
	const float *v = (const float *)a->data[0];
	std::lock_guard<std::mutex> lk(mx);
	// the quiet tone (250 Hz at 0.05) steps by 0.0016 a sample at most; the beep is left out
	static float before = 0.0f;
	for (uint32_t i = 0; i < a->frames; i++) {
		if (std::fabs(v[i]) < 0.06f && std::fabs(before) < 0.06f && std::fabs(v[i] - before) > 0.01f)
			breaks.push_back((double)a->timestamp * 1e-9 + i / 48000.0);
		before = v[i];
	}
	for (uint32_t i = 0; i + 48 <= a->frames; i += 48) {
		float p = 0;
		for (int k = 0; k < 48; k++)
			p = std::max(p, std::fabs(v[i + (uint32_t)k]));
		beeps.push_back({(double)a->timestamp * 1e-9 + i / 48000.0, p > 0.1f});
	}
}

static std::mutex ui_mx;
static std::vector<std::pair<obs_task_t, void *>> ui_q;
static void ui_task(obs_task_t task, void *param, bool)
{
	std::lock_guard<std::mutex> lk(ui_mx);
	ui_q.push_back({task, param});
}
static void ui_run(double secs)
{
	const double end = now_s() + secs;
	while (now_s() < end) {
		std::vector<std::pair<obs_task_t, void *>> q;
		{
			std::lock_guard<std::mutex> lk(ui_mx);
			q.swap(ui_q);
		}
		for (auto &t : q)
			t.first(t.second);
		os_sleep_ms(5);
	}
}

static double median(std::vector<double> v)
{
	if (v.empty())
		return NAN;
	std::sort(v.begin(), v.end());
	return v[v.size() / 2];
}

// picture and sound: at each beat, when does the flash come out and when the beep?
static void in_sync(double a, double b, double &apart, int &n)
{
	std::vector<double> fl, be, d;
	bool was = true;
	for (const out_s &o : outs) {
		if (o.t < a || o.t > b)
			continue;
		if (o.flash && !was)
			fl.push_back(o.t);
		was = o.flash;
	}
	was = true;
	for (const auto &o : beeps) {
		if (o.first < a || o.first > b)
			continue;
		if (o.second && !was)
			be.push_back(o.first);
		was = o.second;
	}
	for (double f : fl)
		for (double q : be)
			if (std::fabs(f - q) < 0.45)
				d.push_back(q - f);
	apart = median(d);
	n = (int)d.size();
}

// the filter's line in the log, once a minute: what its work takes, and what handing a picture on would
static float took[4] = {};
static int made = 0, given = 0, minutes = 0;
static float obs_needs = 0.0f;

int main()
{
	const long before = bnum_allocs();

	Display *dpy = XOpenDisplay(nullptr);
	if (!dpy) {
		printf("no X display (run with xvfb-run)\n");
		return 2;
	}
	base_set_log_handler(
		[](int, const char *f, va_list a, void *) {
			char b[1000];
			vsnprintf(b, sizeof b, f, a);
			if (strstr(b, "smooth shot") || strstr(b, "rror"))
				printf("   log: %s\n", b);
			const char *w = strstr(b, " handed on, ");
			while (w && w > b && w[-1] >= '0' && w[-1] <= '9')
				w--;
			if (w &&
			    sscanf(w,
				   "%d handed on, %f ms each (most %f of %d); %f ms of work a picture (most %f); OBS "
				   "needs %f ms",
				   &given, took + 2, took + 3, &made, took, took + 1, &obs_needs) == 7)
				minutes++;
		},
		nullptr);
	obs_set_nix_platform(OBS_NIX_PLATFORM_X11_EGL);
	obs_set_nix_platform_display(dpy);
	obs_add_data_path("/usr/share/obs/libobs/");
	if (!obs_startup("en-US", nullptr, nullptr))
		return 2;
	struct obs_audio_info ai = {48000, SPEAKERS_STEREO};
	obs_reset_audio(&ai);
	struct obs_video_info vi = {};
	vi.graphics_module = "libobs-opengl";
	vi.fps_num = 60;
	vi.fps_den = 1;
	vi.base_width = vi.output_width = W;
	vi.base_height = vi.output_height = H;
	vi.output_format = VIDEO_FORMAT_I444;
	vi.colorspace = VIDEO_CS_709;
	vi.range = VIDEO_RANGE_FULL;
	vi.scale_type = OBS_SCALE_BILINEAR;
	vi.gpu_conversion = true;
	const int r = obs_reset_video(&vi);
	if (r != OBS_VIDEO_SUCCESS) {
		printf("obs_reset_video: %d\n", r);
		return 2;
	}
	obs_set_ui_task_handler(ui_task);

	struct obs_source_info ci = {};
	ci.id = "x70_test_camera";
	ci.type = OBS_SOURCE_TYPE_INPUT;
	ci.output_flags = OBS_SOURCE_ASYNC_VIDEO | OBS_SOURCE_AUDIO;
	ci.get_name = cam_name;
	ci.create = cam_create;
	ci.destroy = cam_destroy;
	obs_register_source(&ci);
	struct obs_source_info oi = {};
	static int me;
	oi.id = "x70_test_own";
	oi.type = OBS_SOURCE_TYPE_FILTER;
	oi.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_ASYNC;
	oi.get_name = cam_name;
	oi.create = [](obs_data_t *, obs_source_t *) -> void * { return &me; };
	oi.destroy = [](void *) {};
	oi.filter_video = own_video;
	obs_register_source(&oi);
	register_x70_smooth_shot();

	t0 = now_s() + 0.2;
	obs_data_t *sp = obs_data_create();
	obs_data_set_bool(sp, "program", true);
	obs_source_t *own = obs_source_create("x70_test_camera", "own feed", nullptr, nullptr);
	obs_source_t *prog = obs_source_create("x70_test_camera", "program", sp, nullptr);
	obs_data_release(sp);
	obs_source_t *own_f = obs_source_create("x70_test_own", "tracker", nullptr, nullptr);
	obs_source_filter_add(own, own_f);
	x70shot::tracker(&me, ask);
	x70shot::newer_pictures(&me, newer);
	obs_source_inc_showing(own);               // (hidden in the scene, but its filter runs)
	obs_source_set_sync_offset(prog, HAND_NS); // set by hand before: must survive
	obs_set_output_source(0, prog);
	obs_source_set_audio_mixers(own, 0);
	obs_add_raw_video_callback(nullptr, raw_video, nullptr);
	obs_add_raw_audio_callback(0, nullptr, raw_audio, nullptr);

	printf("== without the filter\n");
	ui_run(4.0);
	double apart0 = 0, apart = 0, late0 = 0;
	int n = 0;
	const auto late_by = [](double a, double b) { // the picture comes out this long after the moment it shows
		std::vector<double> l;
		for (const out_s &o : outs)
			if (o.t > a && o.t < b)
				l.push_back(o.t - t0 - o.number / 60.0);
		return median(l);
	};
	{
		std::lock_guard<std::mutex> lk(mx);
		in_sync(t0 + 1.0, t0 + 3.9, apart0, n);
		late0 = late_by(t0 + 1.0, t0 + 3.9);
		check(n >= 2, "flashes with their beep", n, ">= 2");
		// (with a card's own stamps and its sound handed over late, OBS itself has the sound two frames late)
		check(std::fabs(apart0 - HAND_NS * 1e-9) < (CARD_STAMPS ? 0.04 : 0.025),
		      "beep after flash as set by hand (s)", apart0,
		      CARD_STAMPS ? "what was set, within 0.04" : "what was set, a frame either way");
		outs.clear();
		beeps.clear();
		breaks.clear();
	}

	check(!x70shot::in_use(), "the tracker is told that nobody needs fresher places", x70shot::in_use(), "0");

	printf("== switched on, while it runs\n");
	const bool forbidden = env_ms("X70_TEST_PROGRAM_PLACES", 1) == 0,
		   places = !forbidden && !getenv("X70_TEST_CONTROL"),
		   at_once = places && env_ms("X70_TEST_AT_ONCE", 1) != 0;
	obs_data_t *fs = obs_data_create();
	obs_data_set_double(fs, "room", 8.0);
	if (getenv("X70_TEST_CONTROL")) // the same with the filter doing nothing: what OBS does by itself
		obs_data_set_bool(fs, "crop", false);
	if (forbidden)
		obs_data_set_bool(fs, "program_places", false);
	if (!at_once)
		obs_data_set_bool(fs, "program_places_at_once", false);
	obs_source_t *shot = obs_source_create("x70_smooth_shot", "smooth shot", fs, nullptr);
	obs_data_release(fs);
	shown_part = 1.0 / 1.16;
	const double t_on = now_s();
	obs_source_filter_add(prog, shot);
	const bool minute = getenv("X70_TEST_MINUTE") != nullptr;
	ui_run(minute ? 62.0 : 22.0);
	const double t_end = now_s();
	if (minute) {
		check(minutes == 1 && took[0] > 0.0f && took[1] >= took[0], "the log's line: its work a picture (ms)",
		      took[0], "> 0, once");
		check(places ? given > 1000 && made >= given + 60 && took[2] > 0.0f && took[3] >= took[2] : made == 0,
		      "...making one small for the tracker, and handing it on (ms)", took[2],
		      places ? "> 0, 60 more than were handed on" : "none");
		check(obs_needs > 0.0f, "...what OBS needs for a picture (ms)", obs_needs, "> 0");
	}
	const x70shot::state_s st = x70shot::state();
	{
		std::lock_guard<std::mutex> lk(mx);
		std::vector<double> bar;
		int repeated = 0, skipped = 0, frames = 0, last = -1, wrong = 0, cuts = 0;
		double worst = 0;
		for (const out_s &o : outs) {
			const double stage = o.number / 60.0;
			if (o.t < t_on + 4.0 || o.t > t_end - 0.1)
				continue;
			const bool air = on_air_at(stage);
			// the crop is there in every one of the X70's pictures, and in none of the other camera's: from the
			// very first after a cut
			if (o.cropped >= 0)
				wrong += (o.cropped == 1) != air;
			cuts += last >= 0 && on_air_at(last / 60.0) != air;
			if (last >= 0) {
				frames++;
				repeated += o.number == last;
				skipped += std::max(0, o.number - last - 1);
			}
			last = o.number;
			if (air && on_air_at(stage - 1.0) && on_air_at(stage + 0.6) && !std::isnan(o.bar)) {
				bar.push_back(o.bar);
				worst = std::max(worst, std::fabs(o.bar));
			}
		}
		const double l = late_by(t_on + 2.0, t_end - 0.1) - late0;
		check(std::fabs(l) < 0.009, "the picture comes out later than without the filter by (s)", l,
		      "0, half a frame either way");
		check(repeated + skipped <= frames / 50, "frames shown twice or left out (of about 1000)",
		      repeated + skipped, "<= 2 %");
		check(cuts >= 2, "cuts of the switcher in that time", cuts, ">= 2");
		check(wrong == 0, "frames of the X70 without the crop, or of the other camera with it", wrong, "0");
		double rms = 0;
		for (double b : bar)
			rms += b * b;
		rms = std::sqrt(rms / std::max<size_t>(1, bar.size()));
		check(bar.size() > 300, "frames with the presenter's bar", (double)bar.size(), "> 300");
		check(100 * rms < 0.15, "he moves 5 % of the width; what is left of it, rms (%)", 100 * rms, "< 0.15");
		check(100 * worst < 0.6, "...at most (%)", 100 * worst, "< 0.6");
		in_sync(t_on, t_end, apart, n);
		check(n >= 10, "flashes with their beep", n, ">= 10");
		printf("  (before the filter: %+.3f s; with it: %+.3f s)\n", apart0, apart);
		check(std::fabs(apart - apart0) < 0.017, "sound against picture, changed by the filter (s)",
		      apart - apart0, "0, a frame either way");
		int cut = 0;
		for (double b : breaks)
			if (b > t_on && b < t_end - 0.1) {
				cut++;
				printf("  (a break %.2f s after it was switched on)\n", b - t_on);
			}
		check(cut == 0, "breaks in the sound, also while it is switched on", cut, "0");
	}
	check(obs_source_get_sync_offset(prog) == HAND_NS, "the sound's offset is the one set by hand (ms)",
	      (double)obs_source_get_sync_offset(prog) * 1e-6, "as by hand");
	check(st.there && st.on && !strcmp(st.source, "program"), "the dock is told which source it is on", st.there,
	      "1");
	check(st.on_air && st.steering, "...and that the X70 is on air and the picture is placed", st.steering, "1");
	{
		obs_source_save(shot);
		obs_data_t *d = obs_source_get_settings(shot);
		const double ms = obs_data_get_double(d, "program_later_ms");
		obs_data_release(d);
		check(std::fabs(ms - 1000 * PROG_LATE) < 12,
		      "how much later the program is, kept for the next start (ms)", ms, "-55, within 12");
	}
	if (failures || getenv("SHOT_DUMP")) {
		FILE *f = fopen("smooth-shot.csv", "w");
		if (f) {
			fprintf(f, "t,number,bar,flash,cropped\n");
			for (const out_s &o : outs)
				fprintf(f, "%.4f,%d,%.5f,%d,%d\n", o.t - t0, o.number, o.bar, o.flash, o.cropped);
			fclose(f);
		}
	}

	check(x70shot::in_use() == !getenv("X70_TEST_CONTROL"), "the tracker is told that fresher places are of use",
	      x70shot::in_use(), "1");
	check(places ? handed > 100 : handed == 0, "program pictures handed to the tracker", handed,
	      places ? "> 100" : "0");
	check(handed_other == 0, "...the other camera's", handed_other, "0");
	if (at_once && LOOK_MS < 0.5)
		check(spots > 100 && looked >= spots + 60,
		      "pictures cropped by where he was found in that very picture (first 60 only tried)", spots,
		      "> 100");
	else
		check(spots == 0 && looked <= (at_once ? 61 : 0), "looked for him at once: too slow here, or forbidden",
		      looked, at_once ? "60 tries" : "0");
	check(spot_wrong == 0, "...by another picture's place, or another camera's", spot_wrong, "0");
	check(handed_wrong == 0 && part_wrong == 0,
	      "...wrong ones (the moment, the part, or the bar not where it belongs)", handed_wrong + part_wrong, "0");

	printf("== an older version had held the sound back two seconds\n");
	{
		obs_data_t *pr = obs_source_get_private_settings(prog);
		obs_data_set_int(pr, "x70_shot_delay_ns", 2000000000);
		obs_data_release(pr);
		obs_source_set_sync_offset(prog, HAND_NS + 2000000000);
		obs_source_filter_remove(prog, shot);
		obs_source_release(shot);
		ui_run(0.3);
		check(!x70shot::state().there, "the filter taken away: the dock is told", x70shot::state().there, "0");
		check(obs_source_get_sync_offset(prog) == HAND_NS + 2000000000, "(made so: ms)",
		      (double)obs_source_get_sync_offset(prog) * 1e-6, "by hand + 2000");
		obs_data_t *old = obs_data_create(); // as the old version saved it, switched off
		obs_data_set_int(old, "delay_ms", 2000);
		obs_data_set_bool(old, "crop", false);
		shot = obs_source_create("x70_smooth_shot", "smooth shot", old, nullptr);
		obs_data_release(old);
		obs_source_set_enabled(shot, false);
		obs_source_filter_add(prog, shot);
		shown_part = 1.0;
		ui_run(1.6);
		check(obs_source_get_sync_offset(prog) == HAND_NS,
		      "after an update: only what was added is taken out (ms)",
		      (double)obs_source_get_sync_offset(prog) * 1e-6, "as by hand");
		check(x70shot::state().there && !x70shot::state().on, "...and it stays switched off",
		      x70shot::state().on, "0");
		check(!x70shot::in_use(), "...for the tracker too", x70shot::in_use(), "0");
		std::lock_guard<std::mutex> lk(mx);
		outs.clear();
	}
	ui_run(1.0);
	{
		std::lock_guard<std::mutex> lk(mx);
		int cropped = 0;
		for (const out_s &o : outs)
			cropped += o.cropped == 1;
		const double l = late_by(0, 1e18) - late0;
		check(std::fabs(l) < 0.009 && cropped == 0, "...the picture is the camera's own, and on time (s)", l,
		      "0");
	}
	obs_source_filter_remove(prog, shot);
	obs_source_release(shot);
	ui_run(0.3);

	printf("== the dock's switch\n");
	{
		obs_scene_t *inner = obs_scene_create("inner"), *scene = obs_scene_create("scene");
		obs_scene_add(inner, prog);
		obs_sceneitem_t *in = obs_scene_add(scene, obs_scene_get_source(inner));
		obs_sceneitem_t *it = obs_scene_add(scene, own);
		obs_source_t *sc = obs_scene_get_source(scene);
		std::vector<std::string> c = x70shot::choices(sc, own);
		check(c.size() == 1 && c[0] == "program", "the picture that is streamed is found (choices)",
		      (double)c.size(), "1");
		c = x70shot::choices(sc, nullptr);
		check(c.size() == 2, "which is the X70's own is not known: asked (choices)", (double)c.size(), "2");
		obs_sceneitem_set_visible(it, false);
		check(x70shot::choices(sc, nullptr).size() == 1, "one is hidden (choices)",
		      (double)x70shot::choices(sc, nullptr).size(), "1");
		obs_sceneitem_set_visible(it, true);
		obs_sceneitem_set_visible(in, false);
		c = x70shot::choices(sc, own);
		check(c.size() == 1 && c[0] == "own feed", "the X70 itself is streamed (choices)", (double)c.size(),
		      "1");
		check(x70shot::choices(nullptr, own).empty(), "no scene (choices)", 0, "0");
		obs_scene_release(scene);
		obs_scene_release(inner);

		check(x70shot::switch_on("program") && !x70shot::switch_on("nobody"), "switched on", 1, "1");
		ui_run(1.5);
		x70shot::state_s q = x70shot::state();
		check(q.there && q.on && !strcmp(q.source, "program"), "...it is on", q.there, "1");
		check(x70shot::in_use(), "...for the tracker too", x70shot::in_use(), "1");
		x70shot::switch_off();
		ui_run(0.4);
		q = x70shot::state();
		check(q.there && !q.on, "switched off: the dock says so", q.on, "0");
		check(!x70shot::in_use(), "...and the tracker knows", x70shot::in_use(), "0");
		x70shot::switch_on("program");
		check(x70shot::state().on && obs_source_filter_count(prog) == 1, "on again: still one filter",
		      (double)obs_source_filter_count(prog), "1");
		x70shot::switch_on("own feed"); // the other source
		ui_run(0.4);
		check(obs_source_filter_count(prog) == 0 && !strcmp(x70shot::state().source, "own feed"),
		      "on another source: it moves there", (double)obs_source_filter_count(prog), "0");
		x70shot::switch_off();
		ui_run(0.4);
		check(!x70shot::state().on && obs_source_get_sync_offset(prog) == HAND_NS,
		      "the sound's offset was never touched (ms)", (double)obs_source_get_sync_offset(prog) * 1e-6,
		      "as by hand");
	}

	x70shot::gone(&me);
	obs_remove_raw_video_callback(raw_video, nullptr);
	obs_remove_raw_audio_callback(0, raw_audio, nullptr);
	obs_set_output_source(0, nullptr);
	obs_source_dec_showing(own);
	obs_source_filter_remove(own, own_f);
	obs_source_release(own_f);
	obs_source_release(own);
	obs_source_release(prog);
	ui_run(0.3);
	obs_shutdown();
	check(bnum_allocs() - before <= 2, "nothing left in memory (allocations; OBS itself leaves 2)",
	      (double)(bnum_allocs() - before), "0");
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}
