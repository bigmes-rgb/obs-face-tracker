#include <obs-module.h>
#include <util/platform.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <vector>
#include "plugin-macros.generated.h"
#include "x70-smooth-shot.hpp"
#include "x70-feed-match.hpp"
#include "grey-shrink.hpp"
#include "help-tip.hpp"

#define SHOT_ID "x70_smooth_shot"
#define MAX_SPEED 0.6f                // of the crop, widths a second
#define HAND_MS 1.0f                  // the tracker gets every program picture while that takes less than this
#define DELAY_KEY "x70_shot_delay_ns" // in a sound source's private settings: how much of its sync offset is ours

namespace {

// The crop, resampled sharply (Catmull-Rom without its corners, five reads: the picture is only 16 % larger): 'mid' the
// middle of the crop in the full picture, 'part' how much of the full picture goes out.
const char *EFFECT = R"(
uniform float4x4 ViewProj;
uniform texture2d image;
uniform float2 mid;
uniform float part;
uniform float2 size;

sampler_state smp {
	Filter   = Linear;
	AddressU = Clamp;
	AddressV = Clamp;
};

struct VertData {
	float4 pos : POSITION;
	float2 uv  : TEXCOORD0;
};

VertData VS(VertData v)
{
	VertData o;
	o.pos = mul(float4(v.pos.xyz, 1.0), ViewProj);
	o.uv = mid + (v.uv - float2(0.5, 0.5)) * part;
	return o;
}

float4 PS(VertData v) : TARGET
{
	float2 p = v.uv * size;
	float2 c = floor(p - 0.5) + 0.5;
	float2 f = p - c;
	float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
	float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
	float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
	float2 w3 = f * f * (-0.5 + 0.5 * f);
	float2 w12 = w1 + w2;
	float2 t0 = (c - 1.0) / size;
	float2 t3 = (c + 2.0) / size;
	float2 t12 = (c + w2 / w12) / size;
	float a = w12.x * w0.y;
	float b = w0.x * w12.y;
	float m = w12.x * w12.y;
	float d = w3.x * w12.y;
	float e = w12.x * w3.y;
	float4 r = image.Sample(smp, float2(t12.x, t0.y)) * a;
	r += image.Sample(smp, float2(t0.x, t12.y)) * b;
	r += image.Sample(smp, float2(t12.x, t12.y)) * m;
	r += image.Sample(smp, float2(t3.x, t12.y)) * d;
	r += image.Sample(smp, float2(t12.x, t3.y)) * e;
	r /= a + b + m + d + e;
	return saturate(r);
}

technique Draw
{
	pass
	{
		vertex_shader = VS(v);
		pixel_shader  = PS(v);
	}
}
)";

struct held_s
{
	struct obs_source_frame *f;
	double t;    // when it came in, s
	uint64_t ns; // the same, as OBS counts it
};

struct smooth_shot
{
	obs_source_t *context = nullptr;
	gs_effect_t *effect = nullptr;
	gs_eparam_t *p_mid = nullptr, *p_part = nullptr, *p_size = nullptr;
	// settings
	std::atomic<int> delay_ms{2000};
	std::atomic<float> room{0.08f}; // each side, share of the outgoing width
	std::atomic<bool> crop{true};
	// video thread
	std::deque<held_s> held;
	bool filled = false;
	double shown = -1.0, last_in = -1.0;
	uint64_t drawn_ns = 0;
	float room_now = 0.0f, x = 0.0f, y = 0.0f; // the crop: the room (eased when switched), the offset
	float use = 0.0f;                          // how much of it is used: 1 the X70 is on air, 0 another camera
	double room_t = -1.0;
	// for the dock, and once a minute for the log
	std::atomic<bool> s_on_air{false}, s_steering{false}, s_filling{true};
	float hand_ms = 0.0f; // what handing a picture to the tracker takes, averaged
	unsigned hand_n = 0;
	double minute_t = -1.0;
	int m_frames = 0, m_air = 0, m_steer = 0, m_skipped = 0, m_waited = 0, m_handed = 0;
	double m_abs = 0.0;
	float m_max = 0.0f;
	std::atomic<bool> gone{false};
};

// Everything both filters touch. The PTZ filter's pictures and the crop are on OBS's video thread; filters come and go
// on others.
std::mutex mutex;
struct tracker_s
{
	void *who;
	x70shot::ask_fn ask;
	x70shot::see_fn see;
};
std::vector<tracker_s> trackers; // the newest is asked
smooth_shot *the_shot = nullptr; // the newest one: there is one stream
x70::feed_match match;

double now_s()
{
	return (double)obs_get_video_frame_time() * 1e-9;
}

// one picture of OBS's, s
double tick_s()
{
	const double t = (double)obs_get_frame_interval_ns() * 1e-9;
	return t > 0.001 && t < 0.1 ? t : 1.0 / 60.0;
}

// the brightness plane of a frame
const uint8_t *luma_of(const struct obs_source_frame *f, int &step)
{
	switch (f->format) {
	case VIDEO_FORMAT_I420:
	case VIDEO_FORMAT_NV12:
	case VIDEO_FORMAT_I444:
	case VIDEO_FORMAT_I422:
	case VIDEO_FORMAT_I40A:
	case VIDEO_FORMAT_I42A:
	case VIDEO_FORMAT_YUVA:
	case VIDEO_FORMAT_Y800:
		step = 1;
		return f->data[0];
	case VIDEO_FORMAT_YUY2:
	case VIDEO_FORMAT_YVYU:
		step = 2;
		return f->data[0];
	case VIDEO_FORMAT_UYVY:
		step = 2;
		return f->data[0] ? f->data[0] + 1 : nullptr;
	case VIDEO_FORMAT_RGBA:
	case VIDEO_FORMAT_BGRA:
	case VIDEO_FORMAT_BGRX:
		step = 4; // green stands in for the brightness
		return f->data[0] ? f->data[0] + 1 : nullptr;
	case VIDEO_FORMAT_BGR3:
		step = 3;
		return f->data[0] ? f->data[0] + 1 : nullptr;
	case VIDEO_FORMAT_P010:
		step = 2; // the high byte
		return f->data[0] ? f->data[0] + 1 : nullptr;
	default:
		return nullptr;
	}
}

bool shrink(const struct obs_source_frame *f, double t, x70::feed_thumb &out)
{
	int step = 1;
	const uint8_t *l = luma_of(f, step);
	if (!l)
		return false;
	out.t = t;
	// (a frame stored bottom row first, as some capture cards give RGB: read from its last row upwards, or the X70
	// would never be found on air)
	const int stride = (int)f->linesize[0];
	if (f->flip)
		x70::feed_shrink(l + (ptrdiff_t)(f->height - 1) * stride, step, -stride, (int)f->width, (int)f->height,
				 out);
	else
		x70::feed_shrink(l, step, stride, (int)f->width, (int)f->height, out);
	return true;
}

// The newest program picture is the X70's: the tracker gets it, small and grey.
void hand_on(smooth_shot *s, const struct obs_source_frame *f, double now)
{
	// (only where it is known by how much it comes sooner, and where that is worth it)
	if (!match.live() || !match.offset_known() || match.offset() > -0.015 || trackers.empty() ||
	    !trackers.back().see)
		return;
	if (s->hand_ms > HAND_MS && (s->hand_n++ & 1)) // a slow PC: every second one, OBS comes first
		return;
	const tracker_s &tr = trackers.back();
	int step = 1;
	const uint8_t *l = luma_of(f, step);
	if (!l || f->width < 640 || !tr.see(tr.who, nullptr))
		return;
	const uint64_t t0 = os_gettime_ns();
	const ptrdiff_t stride = (ptrdiff_t)f->linesize[0];
	x70shot::picture_s p;
	x70::grey_shrink4(f->flip ? l + (ptrdiff_t)(f->height - 1) * stride : l, step, f->flip ? -stride : stride,
			  (int)f->width, (int)f->height, p.grey, p.w, p.h);
	p.t = now - match.offset();
	p.since = match.live_since();
	tr.see(tr.who, &p);
	const float ms = (float)(os_gettime_ns() - t0) * 1e-6f;
	s->hand_ms = s->hand_ms <= 0.0f ? ms : s->hand_ms + 0.05f * (std::min(ms, 10.0f) - s->hand_ms);
	s->m_handed++;
}

// ---- the sound: every live input (the source itself, microphones, capture cards) runs as late as the picture. Media
// files, browsers and the computer's own sound are not of the hall and stay as they are.
bool of_the_hall(obs_source_t *src)
{
	const char *id = obs_source_get_unversioned_id(src);
	static const char *live[] = {"dshow_input",
				     "wasapi_input_capture",
				     "asio_input_capture",
				     "decklink-input",
				     "coreaudio_input_capture",
				     "av_capture_input",
				     "macos-avcapture",
				     "pulse_input_capture",
				     "alsa_input_capture",
				     "v4l2_input",
				     "ndi_source",
				     "x70_test_camera"};
	for (const char *l : live)
		if (id && strcmp(id, l) == 0)
			return true;
	return false;
}

std::atomic<bool> sound_again{false}; // a source's offset is on its way in two steps: come back soon

void sound_set(obs_source_t *src, int64_t want)
{
	obs_data_t *p = obs_source_get_private_settings(src);
	const int64_t ours = obs_data_get_int(p, DELAY_KEY);
	if (ours != want) {
		const int64_t now = obs_source_get_sync_offset(src);
		if (now == 0 && want != 0) {
			// From exactly nothing OBS does not move sound that is running: it goes on appending it where the
			// last piece ended, and the sound stayed two seconds ahead of the picture until OBS was started
			// again. From any other offset it does. So a billionth of a second first, the rest a moment later.
			obs_source_set_sync_offset(src, 1);
			obs_data_set_int(p, DELAY_KEY, 1);
			sound_again = true;
		} else {
			// what somebody set by hand stays: only our part of the offset is taken out and put in
			obs_source_set_sync_offset(src, now - ours + want);
			obs_data_set_int(p, DELAY_KEY, want);
			blog(LOG_INFO, "smooth shot: sound of '%s' %+lld ms", obs_source_get_name(src),
			     (long long)((want - ours) / 1000000));
		}
	}
	obs_data_release(p);
}

std::atomic<int64_t> sound_want{0};

void sound_task(void *)
{
	obs_enum_sources(
		[](void *, obs_source_t *src) {
			if (of_the_hall(src) && (obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO))
				sound_set(src, sound_want);
			return true;
		},
		nullptr);
}

// The sound follows the state of the filter: checked a few times a second from the video thread, done on the UI's.
void sound_follow(bool delayed, int ms)
{
	static uint64_t next = 0;
	const int64_t w = delayed ? (int64_t)ms * 1000000 : 0;
	const uint64_t now = os_gettime_ns();
	if (w == sound_want && now < next)
		return;
	// (every two seconds: a microphone added later is found too; sooner while an offset is on its way in two steps,
	// with time for a piece of sound to pass in between)
	next = now + (w != sound_want || sound_again.exchange(false) ? 200000000ULL : 2000000000ULL);
	sound_want = w;
	obs_queue_task(OBS_TASK_UI, sound_task, nullptr, false);
}

// ---- the filter

const char *shot_name(void *)
{
	return obs_module_text("X70 Smooth Shot (holds the stream back two seconds)");
}

void drop_held(smooth_shot *s)
{
	obs_source_t *parent = obs_filter_get_parent(s->context);
	for (const held_s &h : s->held)
		obs_source_release_frame(parent, h.f);
	s->held.clear();
	s->filled = false;
}

void shot_update(void *data, obs_data_t *settings)
{
	auto *s = (smooth_shot *)data;
	// (under three quarters of a second: not held back at all)
	const long long ms = (long long)obs_data_get_int(settings, "delay_ms");
	s->delay_ms = ms < 750 ? 0 : (int)std::min(2500LL, std::max(1500LL, ms));
	s->room = (float)std::min(12.0, std::max(2.0, obs_data_get_double(settings, "room"))) * 0.01f;
	s->crop = obs_data_get_bool(settings, "crop");
}

void *shot_create(obs_data_t *settings, obs_source_t *context)
{
	auto *s = new smooth_shot;
	s->context = context;
	shot_update(s, settings);
	obs_enter_graphics();
	char *err = nullptr;
	s->effect = gs_effect_create(EFFECT, "x70-smooth-shot.effect", &err);
	if (!s->effect)
		blog(LOG_ERROR, "smooth shot: the crop's shader does not compile: %s", err ? err : "?");
	bfree(err);
	if (s->effect) {
		s->p_mid = gs_effect_get_param_by_name(s->effect, "mid");
		s->p_part = gs_effect_get_param_by_name(s->effect, "part");
		s->p_size = gs_effect_get_param_by_name(s->effect, "size");
	}
	obs_leave_graphics();
	std::lock_guard<std::mutex> l(mutex);
	the_shot = s;
	match.reset();
	return s;
}

void shot_destroy(void *data)
{
	auto *s = (smooth_shot *)data;
	{
		std::lock_guard<std::mutex> l(mutex);
		if (the_shot == s)
			the_shot = nullptr;
	}
	obs_enter_graphics();
	gs_effect_destroy(s->effect);
	obs_leave_graphics();
	delete s;
}

void shot_remove(void *data, obs_source_t *parent)
{
	auto *s = (smooth_shot *)data;
	for (const held_s &h : s->held)
		obs_source_release_frame(parent, h.f);
	s->held.clear();
	s->gone = true;
	sound_want = 0;
	obs_queue_task(OBS_TASK_UI, sound_task, nullptr, false);
}

void shot_defaults(obs_data_t *settings)
{
	obs_data_set_default_int(settings, "delay_ms", 2000);
	obs_data_set_default_double(settings, "room", 8.0);
	obs_data_set_default_bool(settings, "crop", true);
}

obs_properties_t *shot_properties(void *)
{
	obs_properties_t *pp = obs_properties_create();
	obs_properties_add_text(
		pp, "about",
		obs_module_text(
			"The stream runs two seconds late, picture and sound together. In that time the plugin already "
			"sees where the presenter goes, and places the picture the way a good camera operator would. "
			"Switch it on before you go live."),
		OBS_TEXT_INFO);
	obs_property_t *p =
		obs_properties_add_float_slider(pp, "room", obs_module_text("Room to move, each side"), 2.0, 12.0, 0.5);
	obs_property_float_set_suffix(p, " %");
	set_help(p,
		 obs_module_text("While the X70 is on air its picture is shown this much closer; the other cameras are "
				 "not touched. Zoom the X70 out a little to get the framing you had."));
	p = obs_properties_add_int_slider(pp, "delay_ms", obs_module_text("Hold the stream back"), 0, 2500, 100);
	obs_property_int_set_suffix(p, " ms");
	return pp;
}

struct obs_source_frame *shot_video(void *data, struct obs_source_frame *frame)
{
	auto *s = (smooth_shot *)data;
	const double now = now_s(), delay = s->delay_ms * 0.001;
	obs_source_t *parent = obs_filter_get_parent(s->context);

	x70::feed_thumb th;
	if (shrink(frame, now, th)) {
		std::lock_guard<std::mutex> l(mutex);
		if (the_shot == s) {
			match.program(std::move(th));
			match.work(now);
			s->s_on_air = delay > 0.0 ? match.on_air() : match.live();
			hand_on(s, frame, now);
		}
	}
	if (delay <= 0.0) { // the stream is not held back: the picture goes straight on
		if (!s->held.empty())
			drop_held(s);
		s->filled = true;
		s->last_in = s->shown = now;
		return frame;
	}

	const uint64_t now_ns = obs_get_video_frame_time();
	// Nothing came in for longer than the delay (the source restarted, the filter was off for a while): all that is
	// held is too old, start afresh. A shorter gap is left to the skipping below: the picture stands for as long as
	// the gap was and goes on at the right moment. (Starting afresh after half a second made 2.6 s of still picture
	// out of a hiccup of 0.6 s.)
	if (s->last_in >= 0.0 && (now < s->last_in || now - s->last_in > delay))
		drop_held(s);
	s->last_in = now;
	s->held.push_back({frame, now, now_ns});

	// One frame out for each one in, so the delay adds no unevenness of its own; it is put right only when the time
	// is off by more than a frame and a half (OBS skipped, the camera stalled, the setting changed).
	const double tick = tick_s(), slack = 1.5 * tick;
	// The picture is held one frame less than the sound's offset: by how frames fall on OBS's pictures the hold wanders
	// by a frame, and so the sound comes with the picture or up to two frames after it, never before it (sound that is
	// early is noticed much sooner than sound that is late).
	const double hold = delay - tick;
	const double age = now - s->held.front().t;
	if (!s->filled && age < hold - 0.5 * tick)
		return nullptr; // the picture stands while the delay fills
	if (s->filled && age < hold - slack) {
		s->m_waited++;
		return nullptr;
	}
	s->filled = true;
	while (s->held.size() > 1 && now - s->held.front().t > hold + slack) {
		obs_source_release_frame(parent, s->held.front().f);
		s->held.pop_front();
		s->m_skipped++;
	}
	const held_s out = s->held.front();
	s->held.pop_front();
	s->shown = out.t;
	// The frame goes on with its time moved by as long as it was held. OBS times a capture card's own sound by its
	// pictures' time stamps: with the old stamp it delayed that sound by itself (and on top of the offset set here
	// the sound came two seconds after the picture, or crackled, because two seconds is exactly where OBS decides
	// whether the stamps have jumped). With the stamp moved, OBS sees a camera that is simply on time, and the sound
	// of every source is delayed in one way, by its offset.
	out.f->timestamp += now_ns - out.ns;
	return out.f;
}

// where to look for the frame being shown (once a frame)
void place(smooth_shot *s, double now)
{
	const float dt = s->room_t < 0.0 ? 1.0f : (float)std::min(0.1, std::max(0.0, now - s->room_t));
	s->room_t = now;
	// the room itself comes and goes softly when switched
	const float want = s->crop && s->filled ? s->room.load() : 0.0f;
	const float step = dt * 0.05f;
	s->room_now += std::max(-step, std::min(step, want - s->room_now));
	float x = 0.0f, y = 0.0f, w = 0.0f;
	bool ok = false;
	if (s->room_now > 0.0f && s->shown > 0.0) {
		std::lock_guard<std::mutex> l(mutex);
		if (!trackers.empty() && the_shot == s) {
			w = s->delay_ms > 0 ? match.weight(s->shown) : match.live_weight();
			ok = (s->delay_ms > 0 || match.offset_known()) &&
			     trackers.back().ask(trackers.back().who, s->shown - match.offset(), s->room_now, w, x, y);
		}
	}
	// (whatever happens behind the answer, a tracking update while it runs say, the picture never jumps)
	const float most = MAX_SPEED * dt;
	const auto go = [&](float &v, float to) {
		to = ok && std::isfinite(to) ? std::max(-s->room_now, std::min(s->room_now, to)) : 0.0f;
		v += std::max(-most, std::min(most, to - v));
	};
	go(s->x, x);
	go(s->y, y);
	// Only the X70's own shots are cropped: from the very frame it is cut to until the one before the next camera.
	s->use = w;
	s->s_steering = ok && w > 0.5f;
	s->s_filling = !s->filled;
	// once a minute, for the log
	if (s->minute_t < 0.0)
		s->minute_t = now;
	s->m_frames++;
	s->m_air += w > 0.5f;
	if (ok && w > 0.5f) {
		s->m_steer++;
		s->m_abs += std::fabs(s->x);
		s->m_max = std::max(s->m_max, std::fabs(s->x));
	}
	if (now - s->minute_t >= 60.0) {
		blog(LOG_INFO,
		     "smooth shot: %d ms late, X70 on air %d%%, placed %d%% of the time, off the camera's middle %.1f%% "
		     "(most %.1f%% of %.1f%%), the program shows the X70 %+.0f ms%s against its own feed, alike %.3f, "
		     "frames skipped %d, waited %d, %d handed to the tracker (%.2f ms each)",
		     (int)s->delay_ms, 100 * s->m_air / s->m_frames, 100 * s->m_steer / s->m_frames,
		     s->m_steer ? 100 * s->m_abs / s->m_steer : 0.0, 100 * s->m_max, 100 * s->room_now,
		     1000 * match.offset(), match.offset_known() ? "" : " (not known yet)", match.score(), s->m_skipped,
		     s->m_waited, s->m_handed, s->hand_ms);
		s->minute_t = now;
		s->m_frames = s->m_air = s->m_steer = s->m_skipped = s->m_waited = s->m_handed = 0;
		s->m_abs = 0.0;
		s->m_max = 0.0f;
	}
}

void shot_tick(void *data, float)
{
	auto *s = (smooth_shot *)data;
	if (s->gone || !obs_filter_get_parent(s->context))
		return;
	const bool enabled = obs_source_enabled(s->context);
	// switched off: no frame comes by any more, so what is held (half a gigabyte at 1080p60) is given back here
	if (!enabled && !s->held.empty())
		drop_held(s);
	{
		// (the one that was in charge has gone, a copy of the filter say: this one takes over)
		std::lock_guard<std::mutex> l(mutex);
		if (!the_shot) {
			the_shot = s;
			match.reset();
		}
	}
	if (the_shot == s)
		sound_follow(enabled && s->delay_ms > 0, s->delay_ms);
}

void shot_render(void *data, gs_effect_t *)
{
	auto *s = (smooth_shot *)data;
	const uint64_t frame = obs_get_video_frame_time();
	if (frame != s->drawn_ns) {
		s->drawn_ns = frame;
		place(s, now_s());
	}
	obs_source_t *target = obs_filter_get_target(s->context);
	const uint32_t cx = obs_source_get_base_width(target), cy = obs_source_get_base_height(target);
	const float room = s->room_now * s->use;
	if (!s->effect || room <= 0.0f || !cx || !cy) {
		obs_source_skip_video_filter(s->context);
		return;
	}
	if (!obs_source_process_filter_begin(s->context, GS_RGBA, OBS_ALLOW_DIRECT_RENDERING))
		return;
	const float part = 1.0f / (1.0f + 2.0f * room);
	struct vec2 mid, size;
	vec2_set(&mid, 0.5f + s->use * s->x * part, 0.5f - s->use * s->y * part);
	vec2_set(&size, (float)cx, (float)cy);
	gs_effect_set_vec2(s->p_mid, &mid);
	gs_effect_set_float(s->p_part, part);
	gs_effect_set_vec2(s->p_size, &size);
	obs_source_process_filter_end(s->context, s->effect, cx, cy);
}

} // namespace

namespace x70shot {

void tracker(void *who, ask_fn ask)
{
	std::lock_guard<std::mutex> l(mutex);
	trackers.push_back({who, ask, nullptr});
	match.reset();
}

void newer_pictures(void *who, see_fn see)
{
	std::lock_guard<std::mutex> l(mutex);
	for (tracker_s &t : trackers)
		if (t.who == who)
			t.see = see;
}

void gone(void *who)
{
	std::lock_guard<std::mutex> l(mutex);
	for (size_t i = 0; i < trackers.size(); i++)
		if (trackers[i].who == who) {
			if (i + 1 == trackers.size())
				match.reset();
			trackers.erase(trackers.begin() + (ptrdiff_t)i);
			break;
		}
}

void own_frame(void *who, const struct obs_source_frame *frame)
{
	{
		std::lock_guard<std::mutex> l(mutex);
		if (!the_shot || trackers.empty() || who != trackers.back().who)
			return;
	}
	x70::feed_thumb th;
	// (on the tracker's clock, the moment it has the frame: what it is asked about is meant there)
	if (!shrink(frame, (double)os_gettime_ns() * 1e-9, th))
		return;
	std::lock_guard<std::mutex> l(mutex);
	match.own(std::move(th));
}

state_s state()
{
	state_s o;
	std::lock_guard<std::mutex> l(mutex);
	if (!the_shot)
		return o;
	o.there = !the_shot->gone;
	o.enabled = obs_source_enabled(the_shot->context);
	obs_data_t *d = obs_source_get_settings(the_shot->context); // (as asked for: the filter has it a frame later)
	o.crop = obs_data_get_bool(d, "crop");
	obs_data_release(d);
	o.on_air = the_shot->s_on_air;
	o.steering = the_shot->s_steering;
	o.filling = the_shot->s_filling;
	o.delay_ms = the_shot->delay_ms;
	if (obs_source_t *p = obs_filter_get_parent(the_shot->context))
		snprintf(o.source, sizeof o.source, "%s", obs_source_get_name(p));
	return o;
}

// ---- switching it on and off (UI thread)

struct look_s
{
	std::vector<std::string> *names;
	obs_source_t *own;
	bool own_too;
};

static bool find_live(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	auto *l = (look_s *)param;
	if (!obs_sceneitem_visible(item))
		return true;
	obs_source_t *src = obs_sceneitem_get_source(item);
	if (obs_sceneitem_is_group(item)) {
		obs_sceneitem_group_enum_items(item, find_live, param);
	} else if (obs_scene_t *inner = obs_scene_from_source(src)) {
		obs_scene_enum_items(inner, find_live, param);
	} else if ((obs_source_get_output_flags(src) & OBS_SOURCE_ASYNC_VIDEO) == OBS_SOURCE_ASYNC_VIDEO &&
		   of_the_hall(src)) {
		const std::string name = obs_source_get_name(src);
		if (src == l->own)
			l->own_too = true;
		else if (std::find(l->names->begin(), l->names->end(), name) == l->names->end())
			l->names->push_back(name);
	}
	return true;
}

std::vector<std::string> choices(obs_source_t *scene, obs_source_t *own)
{
	std::vector<std::string> names;
	look_s l = {&names, own, false};
	if (obs_scene_t *sc = scene ? obs_scene_from_source(scene) : nullptr)
		obs_scene_enum_items(sc, find_live, &l);
	if (names.empty() && l.own_too) // the stream shows the X70's own feed, there is no switcher
		names.push_back(obs_source_get_name(own));
	return names;
}

static void find_shot(obs_source_t *, obs_source_t *filter, void *param)
{
	if (strcmp(obs_source_get_unversioned_id(filter), SHOT_ID) == 0)
		*(obs_source_t **)param = filter;
}

static obs_source_t *shot_on(obs_source_t *src)
{
	obs_source_t *f = nullptr;
	obs_source_enum_filters(src, find_shot, &f);
	return f;
}

static void set_crop(obs_source_t *filter, bool on)
{
	obs_data_t *d = obs_data_create();
	obs_data_set_bool(d, "crop", on);
	obs_source_update(filter, d);
	obs_data_release(d);
}

bool switch_on(const char *name)
{
	obs_source_t *src = obs_get_source_by_name(name);
	if (!src)
		return false;
	// there is one stream: on another source it is taken away
	obs_enum_sources(
		[](void *keep, obs_source_t *other) {
			obs_source_t *f = other != keep ? shot_on(other) : nullptr;
			if (f)
				obs_source_filter_remove(other, f);
			return true;
		},
		src);
	obs_source_t *f = shot_on(src);
	if (f) {
		set_crop(f, true);
		obs_source_set_enabled(f, true);
	} else if ((f = obs_source_create(SHOT_ID, obs_module_text("Smooth shot"), nullptr, nullptr))) {
		obs_source_filter_add(src, f);
		obs_source_release(f);
	}
	obs_source_release(src);
	blog(LOG_INFO, "smooth shot: switched on, on '%s'", name);
	return f != nullptr;
}

void switch_off(bool live)
{
	const state_s s = state();
	obs_source_t *src = s.there ? obs_get_source_by_name(s.source) : nullptr;
	if (!src)
		return;
	if (obs_source_t *f = shot_on(src)) {
		set_crop(f, false);
		if (!live)
			obs_source_set_enabled(f, false);
		blog(LOG_INFO, "smooth shot: switched off%s", live ? " (the delay stays until the stream ends)" : "");
	}
	obs_source_release(src);
}

} // namespace x70shot

extern "C" void register_x70_smooth_shot()
{
	struct obs_source_info info = {};
	info.id = SHOT_ID;
	info.type = OBS_SOURCE_TYPE_FILTER;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_ASYNC;
	info.get_name = shot_name;
	info.create = shot_create;
	info.destroy = shot_destroy;
	info.update = shot_update;
	info.get_defaults = shot_defaults;
	info.get_properties = shot_properties;
	info.video_tick = shot_tick;
	info.filter_video = shot_video;
	info.filter_remove = shot_remove;
	info.video_render = shot_render;
	obs_register_source(&info);
}
