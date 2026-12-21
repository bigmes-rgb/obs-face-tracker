#include "frame-worker.hpp"
#include <util/platform.h>
#include <cmath>
#include "plugin-macros.generated.h"
#include "texture-object.h"

static inline bool fw_is_rgb(enum video_format f)
{
	return f == VIDEO_FORMAT_BGRX || f == VIDEO_FORMAT_BGRA || f == VIDEO_FORMAT_BGR3 || f == VIDEO_FORMAT_RGBA;
}

frame_worker::frame_worker()
{
	pthread_mutex_init(&mutex, NULL);
	pthread_cond_init(&cond, NULL);
	pthread_create(&thread, NULL, thread_main, this);
}

frame_worker::~frame_worker()
{
	pthread_mutex_lock(&mutex);
	quit = true;
	pthread_cond_signal(&cond);
	pthread_mutex_unlock(&mutex);
	pthread_join(thread, NULL);
	obs_source_frame_destroy(pending);
	obs_source_frame_destroy(work);
	video_scaler_destroy(scaler);
	pthread_cond_destroy(&cond);
	pthread_mutex_destroy(&mutex);
}

void frame_worker::submit(const struct obs_source_frame *frame, double t, float scale)
{
	pthread_mutex_lock(&mutex);
	if (!pending || pending->format != frame->format || pending->width != frame->width ||
	    pending->height != frame->height) {
		obs_source_frame_destroy(pending);
		pending = obs_source_frame_create(frame->format, frame->width, frame->height);
	}
	obs_source_frame_copy(pending, frame);
	pending_t = t;
	pending_scale = scale;
	pending_new = true;
	pthread_cond_signal(&cond);
	pthread_mutex_unlock(&mutex);
}

bool frame_worker::take(result &r)
{
	pthread_mutex_lock(&mutex);
	const bool got = out_new;
	if (got) {
		r = out;
		out_new = false;
	}
	pthread_mutex_unlock(&mutex);
	return got;
}

void frame_worker::set_ignore(const std::vector<x70::gm_rect> &rects)
{
	pthread_mutex_lock(&mutex);
	ignore_full = rects;
	pthread_mutex_unlock(&mutex);
}

void *frame_worker::thread_main(void *p)
{
	os_set_thread_name("face-frames");
	static_cast<frame_worker *>(p)->loop();
	return NULL;
}

bool frame_worker::convert(const struct obs_source_frame *src, float scale, std::shared_ptr<texture_object> &tex)
{
	tex = std::make_shared<texture_object>();
	tex->scale = scale;
	if (fw_is_rgb(src->format)) {
		tex->set_texture_obsframe(src, (int)scale);
		return true;
	}
	const struct video_scale_info src_info = {
		src->format,      src->width, src->height, src->full_range ? VIDEO_RANGE_FULL : VIDEO_RANGE_PARTIAL,
		VIDEO_CS_DEFAULT,
	};
	const struct video_scale_info dst_info = {
		VIDEO_FORMAT_BGRX, (uint32_t)(src->width / scale), (uint32_t)(src->height / scale), src_info.range,
		VIDEO_CS_DEFAULT,
	};
	const uint32_t linesize = (dst_info.width * 4 + 31) / 32 * 32;
	const bool changed = !scaler || src_info.format != scaler_src.format || src_info.width != scaler_src.width ||
			     src_info.height != scaler_src.height || src_info.range != scaler_src.range ||
			     dst_info.width != scaler_dst.width || dst_info.height != scaler_dst.height;
	if (changed) {
		video_scaler_destroy(scaler);
		scaler = NULL;
		if (video_scaler_create(&scaler, &dst_info, &src_info, VIDEO_SCALE_FAST_BILINEAR) !=
		    VIDEO_SCALER_SUCCESS) {
			blog(LOG_ERROR, "frame worker: could not create the video scaler");
			scaler = NULL;
			return false;
		}
		scaler_src = src_info;
		scaler_dst = dst_info;
		scaled.resize((size_t)linesize * dst_info.height);
	}
	struct obs_source_frame f;
	memset(&f, 0, sizeof(f));
	f.data[0] = scaled.data();
	f.linesize[0] = linesize;
	f.width = dst_info.width;
	f.height = dst_info.height;
	f.format = VIDEO_FORMAT_BGRX;
	uint8_t *dst_planes[1] = {scaled.data()};
	const uint32_t dst_lines[1] = {linesize};
	if (!video_scaler_scale(scaler, dst_planes, dst_lines, src->data, src->linesize)) {
		blog(LOG_ERROR, "frame worker: video_scaler_scale failed");
		return false;
	}
	tex->set_texture_obsframe(&f, 1);
	tex->scale = scale;
	return true;
}

void frame_worker::loop()
{
	pthread_mutex_lock(&mutex);
	while (!quit) {
		if (!pending_new) {
			pthread_cond_wait(&cond, &mutex);
			continue;
		}
		// take the waiting frame; the video thread can fill the other buffer meanwhile
		struct obs_source_frame *tmp = work;
		work = pending;
		pending = tmp;
		pending_new = false;
		const double t = pending_t;
		const float scale = pending_scale;
		const std::vector<x70::gm_rect> ig_full = ignore_full;
		pthread_mutex_unlock(&mutex);

		const uint64_t t0 = os_gettime_ns();
		result r;
		r.t = t;
		r.width = work->width;
		r.height = work->height;
		if (convert(work, scale, r.tex)) {
			r.tex->t = t;
			std::vector<uint8_t> grey;
			int gw = 0, gh = 0, factor = 1;
			if (r.tex->get_grey(grey, gw, gh, factor, 240)) {
				// the grey picture's pixels in full-picture pixels: stored picture's scale times the shrink factor
				const float tex_scale = fw_is_rgb(work->format) ? 1.0f : scale;
				const float k = tex_scale * (float)factor;
				std::vector<x70::gm_rect> ig;
				for (const auto &q : ig_full)
					ig.push_back({(int)std::floor(q.x0 / k), (int)std::floor(q.y0 / k),
						      (int)std::ceil(q.x1 / k), (int)std::ceil(q.y1 / k)});
				if (gw != gm_w || gh != gm_h) {
					gm.reset();
					gm_w = gw;
					gm_h = gh;
				}
				const auto g = gm.update(grey, gw, gh, ig);
				r.gm_ok = g.ok;
				r.dx = g.dx * k;
				r.dy = g.dy * k;
				r.conf = g.conf_x < g.conf_y ? g.conf_x : g.conf_y;
			}
		}
		work_ms = (float)((os_gettime_ns() - t0) * 1e-6);

		pthread_mutex_lock(&mutex);
		if (r.tex) {
			out = r;
			out_new = true;
		}
	}
	pthread_mutex_unlock(&mutex);
}
