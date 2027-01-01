#include <obs-module.h>
#include <util/platform.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#include "plugin-macros.generated.h"
#include "x70-smooth-shot.hpp"
#include "x70-feed-match.hpp"
#include "x70-places-gate.hpp"
#include "x70-late-pictures.hpp"
#include "help-tip.hpp"

#define SHOT_ID "x70_smooth_shot"
#define MAX_SPEED 0.6f                // of the crop, widths a second
#define DELAY_KEY "x70_shot_delay_ns" // in a sound source's private settings: what an older version added to its offset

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

struct smooth_shot
{
	obs_source_t *context = nullptr;
	gs_effect_t *effect = nullptr;
	gs_eparam_t *p_mid = nullptr, *p_part = nullptr, *p_size = nullptr;
	// settings
	std::atomic<float> room{0.08f}; // each side, share of the outgoing width
	std::atomic<bool> crop{true};
	std::atomic<bool> program_places{true}; // the tracker may have the program's pictures (x70-smooth-shot.hpp)
	std::atomic<bool> at_once{true};        // ... and look for the presenter in them on the spot
	// how much later the program shows a moment than the X70's own feed, s (may be negative): as it was measured last,
	// kept for the next start, because it takes a while on air to be measured again
	std::atomic<float> off{0.0f};
	// video thread
	double shown = -1.0; // when the picture shown now came in, s
	float weight = 0.0f; // ... and whether it is the X70's (0 to 1)
	bool idle = true;    // it was switched off until now
	uint64_t drawn_ns = 0;
	float room_now = 0.0f, x = 0.0f, y = 0.0f; // the crop: the room (eased when switched), the offset
	float use = 0.0f;                          // how much of it is used: 1 the X70 is on air, 0 another camera
	double room_t = -1.0;
	int ticks = 0;
	// for the dock, and once a minute for the log
	std::atomic<bool> s_on_air{false}, s_steering{false};
	double minute_t = -1.0;
	int m_frames = 0, m_air = 0, m_steer = 0, m_cuts = 0, m_handed = 0, m_found = 0;
	x70::places_gate gate; // whether the tracker gets the program's pictures on this computer
	// ... and whether the presenter is looked for in them at once
	x70::places_gate spot_gate{"the presenter is looked for in the very picture that goes out",
				   "the presenter is not looked for in the very picture that goes out"};
	x70shot::spot_s spot = {}; // there they are in the picture shown now
	bool spotted = false;
	x70::late_pictures late;
	// what it takes here, for the log: this filter's work for a picture; making one small for the tracker
	struct took_s
	{
		float sum = 0.0f, most = 0.0f;
		int n = 0;
		void add(uint64_t ns)
		{
			const float ms = (float)ns * 1e-6f;
			sum += ms;
			most = std::max(most, ms);
			n++;
		}
		float mean() const { return n ? sum / (float)n : 0.0f; }
	} m_work, m_small, m_spot;
	double m_abs = 0.0;
	float m_max = 0.0f;
	bool was_air = false;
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
std::atomic<bool> used{false}; // the one in charge is switched on

double now_s()
{
	return (double)obs_get_video_frame_time() * 1e-9;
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

// What OBS needs for a picture, ms, and what it has for one.
void frame_times(float &needs, float &has)
{
	struct obs_video_info ovi;
	has = obs_get_video_info(&ovi) && ovi.fps_num ? 1000.0f * (float)ovi.fps_den / (float)ovi.fps_num : 16.7f;
	needs = (float)obs_get_average_frame_time_ns() * 1e-6f;
}

// The newest program picture is the X70's: the tracker gets the part around the presenter, small and grey, if this
// computer can take it.
void hand_on(smooth_shot *s, const struct obs_source_frame *f, double now)
{
	s->late.add(now, obs_get_lagged_frames(), obs_get_total_frames());
	if (!s->program_places || !s->crop)
		return;
	float needs, has;
	frame_times(needs, has);
	const auto may = [&](x70::places_gate &g) {
		if (g.step(now, needs / has, s->late.show(), s->late.share_of_many()))
			blog(LOG_INFO, "smooth shot: %s", g.why());
		return g.hand_on();
	};
	// (first that the tracker gets them, then that it looks at once)
	const bool may_spot = may(s->gate) && s->at_once && (may(s->spot_gate), s->spot_gate.make(now));
	// (only where it is known by how much it comes sooner, and where that is worth it)
	if (!s->gate.make(now) || !match.live() || !match.offset_known() || match.offset() > -0.015 ||
	    trackers.empty() || !trackers.back().see || f->width < 640)
		return;
	int step = 1;
	const uint8_t *l = luma_of(f, step);
	if (!l)
		return;
	const uint64_t t0 = os_gettime_ns();
	const tracker_s &tr = trackers.back();
	x70shot::picture_s p;
	p.at.full_w = (int)f->width / 4;
	p.at.full_h = (int)f->height / 4;
	p.t = now - match.offset();
	p.since = match.live_since();
	if (!tr.see(tr.who, &p))
		return;
	const ptrdiff_t stride = (ptrdiff_t)f->linesize[0];
	if (!x70::grey_part4(f->flip ? l + (ptrdiff_t)(f->height - 1) * stride : l, step, f->flip ? -stride : stride,
			     (int)f->width, (int)f->height, p.at, p.grey))
		return;
	const uint64_t small = os_gettime_ns() - t0;
	p.at_once = may_spot;
	if (s->gate.hand_on()) {
		tr.see(tr.who, &p);
		s->m_handed++;
	}
	const uint64_t all = os_gettime_ns() - t0;
	// (what it takes to look for them is the second gate's matter: when that is too much, the small thread does it)
	s->gate.made((float)(may_spot ? small : all) * 1e-6f);
	s->m_small.add(may_spot ? small : all);
	if (!may_spot)
		return;
	s->spot_gate.made((float)all * 1e-6f);
	s->m_spot.add(all);
	if (p.found && s->spot_gate.hand_on()) {
		s->spot = p.spot;
		s->spotted = true;
		s->m_found++;
	}
}

// Every live input: the picture that is streamed is looked for among these, and an older version had delayed their sound.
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

// Until January 2027 the smooth shot held the stream back two seconds and added as much to the sync offset of every
// live input. OBS saves that offset; without this the sound would stay two seconds late for good. Only what was added
// is taken out: an offset set by hand stays. (UI thread)
void sound_back(void *)
{
	obs_enum_sources(
		[](void *, obs_source_t *src) {
			if (!(obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO))
				return true;
			obs_data_t *p = obs_source_get_private_settings(src);
			const int64_t ours = obs_data_get_int(p, DELAY_KEY);
			if (ours != 0) {
				obs_source_set_sync_offset(src, obs_source_get_sync_offset(src) - ours);
				obs_data_set_int(p, DELAY_KEY, 0);
				blog(LOG_INFO, "smooth shot: the sound of '%s' is no longer held back (%+lld ms)",
				     obs_source_get_name(src), (long long)(-ours / 1000000));
			}
			obs_data_release(p);
			return true;
		},
		nullptr);
}

// ---- the filter

const char *shot_name(void *)
{
	return obs_module_text("X70 Smooth Shot");
}

void shot_update(void *data, obs_data_t *settings)
{
	auto *s = (smooth_shot *)data;
	s->room = (float)std::min(12.0, std::max(2.0, obs_data_get_double(settings, "room"))) * 0.01f;
	s->crop = obs_data_get_bool(settings, "crop");
	s->program_places = obs_data_get_bool(settings, "program_places");
	s->at_once = obs_data_get_bool(settings, "program_places_at_once");
}

// (what was measured goes with the settings when OBS saves them)
void shot_save(void *data, obs_data_t *settings)
{
	obs_data_set_double(settings, "program_later_ms", 1000.0 * ((smooth_shot *)data)->off);
}

void *shot_create(obs_data_t *settings, obs_source_t *context)
{
	auto *s = new smooth_shot;
	s->context = context;
	shot_update(s, settings);
	s->off = (float)std::min(0.3, std::max(-0.3, 0.001 * obs_data_get_double(settings, "program_later_ms")));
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
		if (the_shot == s) {
			the_shot = nullptr;
			used = false;
		}
	}
	obs_enter_graphics();
	gs_effect_destroy(s->effect);
	obs_leave_graphics();
	delete s;
}

void shot_remove(void *data, obs_source_t *)
{
	((smooth_shot *)data)->gone = true;
}

void shot_defaults(obs_data_t *settings)
{
	obs_data_set_default_double(settings, "room", 8.0);
	obs_data_set_default_bool(settings, "crop", true);
	obs_data_set_default_bool(settings, "program_places", true);         // (not shown: false forbids it)
	obs_data_set_default_bool(settings, "program_places_at_once", true); // (the same)
}

obs_properties_t *shot_properties(void *)
{
	obs_properties_t *pp = obs_properties_create();
	obs_properties_add_text(
		pp, "about",
		obs_module_text(
			"While the X70 is on air, a small live crop goes with the presenter at once and softly, and the "
			"motor follows underneath. Nothing is delayed. Put it on the picture you stream."),
		OBS_TEXT_INFO);
	obs_property_t *p =
		obs_properties_add_float_slider(pp, "room", obs_module_text("Room to move, each side"), 2.0, 12.0, 0.5);
	obs_property_float_set_suffix(p, " %");
	set_help(p,
		 obs_module_text("While the X70 is on air its picture is shown this much closer; the other cameras are "
				 "not touched. Zoom the X70 out a little to get the framing you had."));
	return pp;
}

// Every picture of the program, as OBS is about to show it: whose is it? It goes on at once, untouched.
struct obs_source_frame *shot_video(void *data, struct obs_source_frame *frame)
{
	auto *s = (smooth_shot *)data;
	const double now = now_s();
	s->shown = now;
	s->spotted = false;
	if (!s->crop && s->room_now <= 0.0f) { // switched off: no work at all
		s->idle = true;
		return frame;
	}
	const uint64_t t0 = os_gettime_ns();
	x70::feed_thumb th;
	if (shrink(frame, now, th)) {
		std::lock_guard<std::mutex> l(mutex);
		if (the_shot == s) {
			if (s->idle) { // (what it knew is from before it was switched off)
				match.reset();
				s->gate.start();
				s->spot_gate.start();
			}
			s->idle = false;
			match.program(std::move(th));
			match.work(now);
			s->weight = match.live_weight();
			s->s_on_air = match.live();
			hand_on(s, frame, now);
			if (match.offset_known())
				s->off = (float)match.offset();
		}
	}
	s->m_work.add(os_gettime_ns() - t0);
	return frame;
}

// where to look for the frame being shown (once a frame)
void place(smooth_shot *s, double now)
{
	const float dt = s->room_t < 0.0 ? 1.0f : (float)std::min(0.1, std::max(0.0, now - s->room_t));
	s->room_t = now;
	// the room itself comes and goes softly when switched
	const float want = s->crop ? s->room.load() : 0.0f;
	const float step = dt * 0.05f;
	s->room_now += std::max(-step, std::min(step, want - s->room_now));
	float x = 0.0f, y = 0.0f, w = 0.0f;
	bool ok = false;
	if (s->room_now > 0.0f && s->shown > 0.0) {
		std::lock_guard<std::mutex> l(mutex);
		if (!trackers.empty() && the_shot == s) {
			w = s->weight;
			ok = trackers.back().ask(trackers.back().who, s->shown - (double)s->off, s->room_now, w,
						 s->spotted ? &s->spot : nullptr, x, y);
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
	// Only the X70's own shots are cropped: from the very picture it is cut to until the one before the next camera.
	s->use = w;
	s->s_steering = ok && w > 0.5f;
	// once a minute, for the log
	if (s->minute_t < 0.0)
		s->minute_t = now;
	s->m_frames++;
	s->m_air += w > 0.5f;
	s->m_cuts += (w > 0.5f) != s->was_air;
	s->was_air = w > 0.5f;
	if (ok && w > 0.5f) {
		s->m_steer++;
		s->m_abs += std::fabs(s->x);
		s->m_max = std::max(s->m_max, std::fabs(s->x));
	}
	if (now - s->minute_t >= 60.0) {
		if (s->room_now > 0.0f) {
			float needs, has;
			frame_times(needs, has);
			blog(LOG_INFO,
			     "smooth shot: X70 on air %d%%, changes %d, placed %d%% of the time, off the camera's middle "
			     "%.1f%% (most %.1f%% of %.1f%%), the program shows the X70 %+.0f ms%s against its own feed, "
			     "alike %.3f; the program's pictures for the tracker: %s, %d handed on, %.3f ms each (most %.2f "
			     "of %d); %.2f ms of work a picture (most %.2f); OBS needs %.1f ms of %.1f for one; "
			     "looked for in the very picture that goes out: %s, found in %d of %d, %.3f ms each (most %.2f)",
			     100 * s->m_air / s->m_frames, s->m_cuts, 100 * s->m_steer / s->m_frames,
			     s->m_steer ? 100 * s->m_abs / s->m_steer : 0.0, 100 * s->m_max, 100 * s->room_now,
			     1000.0 * s->off, match.offset_known() ? "" : " (as measured before)", match.score(),
			     s->program_places ? s->gate.now(now) : "forbidden", s->m_handed, s->m_small.mean(),
			     s->m_small.most, s->m_small.n, s->m_work.mean(), s->m_work.most, needs, has,
			     !s->program_places || !s->at_once ? "forbidden" : s->spot_gate.now(now), s->m_found,
			     s->m_spot.n, s->m_spot.mean(), s->m_spot.most);
		}
		s->minute_t = now;
		s->m_work = s->m_small = s->m_spot = {};
		s->m_frames = s->m_air = s->m_steer = s->m_cuts = s->m_handed = s->m_found = 0;
		s->m_abs = 0.0;
		s->m_max = 0.0f;
	}
}

void shot_tick(void *data, float)
{
	auto *s = (smooth_shot *)data;
	if (s->gone || !obs_filter_get_parent(s->context))
		return;
	{
		// (the one that was in charge has gone, a copy of the filter say: this one takes over)
		std::lock_guard<std::mutex> l(mutex);
		if (!the_shot) {
			the_shot = s;
			match.reset();
		}
		if (the_shot == s)
			used = s->crop && obs_source_enabled(s->context);
	}
	// (twice: when a scene collection is loaded, the filter may be there before the microphones)
	if (s->ticks < 1000 && (++s->ticks == 60 || s->ticks == 600))
		obs_queue_task(OBS_TASK_UI, sound_back, nullptr, false);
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

bool in_use()
{
	return used;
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
		if (!the_shot->crop && the_shot->room_now <= 0.0f)
			return; // switched off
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
	obs_data_t *d = obs_source_get_settings(the_shot->context); // (as asked for: the filter has it a frame later)
	o.on = obs_source_enabled(the_shot->context) && obs_data_get_bool(d, "crop");
	obs_data_release(d);
	o.on_air = the_shot->s_on_air;
	o.steering = the_shot->s_steering;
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

void switch_off()
{
	const state_s s = state();
	obs_source_t *src = s.there ? obs_get_source_by_name(s.source) : nullptr;
	if (!src)
		return;
	if (obs_source_t *f = shot_on(src)) {
		set_crop(f, false); // (the picture eases back to the camera's own; the filter does nothing after that)
		blog(LOG_INFO, "smooth shot: switched off");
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
	info.save = shot_save;
	info.get_defaults = shot_defaults;
	info.get_properties = shot_properties;
	info.video_tick = shot_tick;
	info.filter_video = shot_video;
	info.filter_remove = shot_remove;
	info.video_render = shot_render;
	obs_register_source(&info);
}
