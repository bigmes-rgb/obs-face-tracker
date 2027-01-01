// ncnn has to come before the OBS and dlib headers on Windows: it needs the complete Windows threading API, which a
// later include would otherwise narrow down (as in face-detector-person.cpp).
#ifdef _WIN32
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif
#include "follow-body.hpp"
#include "body-follower.hpp"

#include <obs-module.h>
#include <util/platform.h>
#include <dlib/matrix.h>
#include <dlib/pixel.h>
#include "plugin-macros.generated.h"
#include "follower-thread.hpp"
#include "texture-object.h"
#include "x70-global-motion.hpp"
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/resource.h>
#endif

// s between two pictures taken with the pose model on, at least: every second one of 30 a second
static const double PICTURE_EVERY = 0.055;
static const work_pace SHARES;
static const int CARRY_WIDTH = 480; // the width of the small grey picture the place is carried in, about

follower_thread::follower_thread()
{
	bf = new body_follower();
	pthread_mutex_init(&mutex, NULL);
	pthread_cond_init(&cond, NULL);
	pthread_cond_init(&seen_cond, NULL);
	pthread_mutex_init(&carry_mutex, NULL);
	pthread_create(&thread, NULL, thread_main, this);
	pthread_create(&carry_thread, NULL, carry_main, this);
}

follower_thread::~follower_thread()
{
	pthread_mutex_lock(&mutex);
	quit = true;
	pthread_cond_signal(&cond);
	pthread_cond_signal(&seen_cond);
	pthread_mutex_unlock(&mutex);
	pthread_join(thread, NULL);
	pthread_join(carry_thread, NULL);
	pthread_mutex_destroy(&carry_mutex);
	pthread_cond_destroy(&seen_cond);
	pthread_cond_destroy(&cond);
	pthread_mutex_destroy(&mutex);
	delete bf;
}

void follower_thread::set_models(const std::string &bp, const std::string &bb, const std::string &hp,
				 const std::string &hb)
{
	pthread_mutex_lock(&mutex);
	if (model[0] != bp || model[1] != bb || model[2] != hp || model[3] != hb) {
		model[0] = bp;
		model[1] = bb;
		model[2] = hp;
		model[3] = hb;
		model_changed = true;
		pthread_cond_signal(&cond);
	}
	pthread_mutex_unlock(&mutex);
}

void follower_thread::set_pose(const std::string &param, const std::string &bin)
{
	pthread_mutex_lock(&mutex);
	if (pose_model[0] != param || pose_model[1] != bin) {
		pose_model[0] = param;
		pose_model[1] = bin;
		pose_changed = true;
		pthread_cond_signal(&cond);
	}
	pthread_mutex_unlock(&mutex);
}

bool follower_thread::model_error()
{
	pthread_mutex_lock(&mutex);
	const bool r = model_bad;
	pthread_mutex_unlock(&mutex);
	return r;
}

bool follower_thread::offer(const std::shared_ptr<texture_object> &tex, double t)
{
	pthread_mutex_lock(&mutex);
	const bool take = !busy && !frame_new && !(pose_ok && t >= taken_t && t - taken_t < PICTURE_EVERY) &&
			  pictures.due(SHARES, t, run_ms);
	if (take) {
		taken_t = t;
		pictures.ran(SHARES, t, run_ms);
		frame = tex;
		frame_t = t;
		frame_new = true;
		pthread_cond_signal(&cond);
	}
	pthread_mutex_unlock(&mutex);
	return take;
}

void follower_thread::see(const std::shared_ptr<texture_object> &tex, double t, int width)
{
	pthread_mutex_lock(&mutex);
	if (is_following && pose_ok && tex && t > seen_t) {
		seen_t = t;
		seen.push_back({tex, t, width});
		if (seen.size() > 4)
			seen.pop_front();
		pthread_cond_signal(&seen_cond);
	}
	pthread_mutex_unlock(&mutex);
}

void follower_thread::anchor(const std::shared_ptr<texture_object> &tex, double t, float x0, float y0, float x1,
			     float y1)
{
	pthread_mutex_lock(&mutex);
	anchor_tex = tex;
	anchor_t = t;
	anchor_box[0] = x0;
	anchor_box[1] = y0;
	anchor_box[2] = x1;
	anchor_box[3] = y1;
	anchor_new = true;
	stop_req = false;
	run++;
	pthread_cond_signal(&cond);
	pthread_mutex_unlock(&mutex);
}

void follower_thread::stop_following()
{
	pthread_mutex_lock(&mutex);
	stop_req = true;
	anchor_new = false;
	is_following = false;
	results.clear();
	run++;
	pthread_cond_signal(&cond);
	pthread_mutex_unlock(&mutex);
}

bool follower_thread::following()
{
	pthread_mutex_lock(&mutex);
	const bool r = is_following;
	pthread_mutex_unlock(&mutex);
	return r;
}

void follower_thread::take(std::vector<result_s> &out)
{
	pthread_mutex_lock(&mutex);
	out.swap(results);
	results.clear();
	pthread_mutex_unlock(&mutex);
}

void *follower_thread::thread_main(void *p)
{
#ifdef _WIN32
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#else
	setpriority(PRIO_PROCESS, 0, 10);
#endif
	os_set_thread_name("face-follow");
	static_cast<follower_thread *>(p)->loop();
	return NULL;
}

void *follower_thread::carry_main(void *p)
{
	os_set_thread_name("face-carry");
	static_cast<follower_thread *>(p)->carry_loop();
	return NULL;
}

// A new picture: the place is looked for in it, which takes well under a millisecond.
void follower_thread::carry_loop()
{
	pthread_mutex_lock(&mutex);
	while (!quit) {
		if (seen.empty()) {
			pthread_cond_wait(&seen_cond, &mutex);
			continue;
		}
		const seen_s s = seen.front();
		seen.pop_front();
		const int at_run = run;
		pthread_mutex_unlock(&mutex);

		std::vector<uint8_t> grey;
		int w = 0, h = 0, factor = 1;
		result_s r = {s.t, 0, 0, 0, 0, 0.0f, 0, true};
		bool ok = false;
		if (s.tex->get_grey(grey, w, h, factor, CARRY_WIDTH)) {
			pthread_mutex_lock(&carry_mutex);
			if (carry_run != at_run) {
				carry.start();
				carry_run = at_run;
			}
			ok = carry.picture(s.t, std::move(grey), w, h, (float)s.width / (float)w) && carried_place(r);
			pthread_mutex_unlock(&carry_mutex);
		}

		pthread_mutex_lock(&mutex);
		if (ok)
			hand_over(r, at_run);
	}
	pthread_mutex_unlock(&mutex);
}

bool follower_thread::carried_place(result_s &r) const
{
	float x, y;
	if (!carry.place(r.t, x, y))
		return false;
	r.x0 = x - 0.5f * carry_w;
	r.x1 = x + 0.5f * carry_w;
	r.y0 = y;
	r.y1 = y + carry_h;
	r.score = carry_score;
	r.ms = 0;
	r.carried = true;
	return true;
}

bool follower_thread::carry_from(const result_s &r, const float kp[PT_KP][3], int at_run, result_s &newest)
{
	pthread_mutex_lock(&carry_mutex);
	if (carry_run != at_run) {
		carry.start();
		carry_run = at_run;
	}
	carry_w = r.x1 - r.x0;
	carry_h = r.y1 - r.y0;
	carry_score = r.score;
	const bool ok = carry.pose(r.t, kp, 0.5f * (r.x0 + r.x1), r.y0) && carried_place(newest);
	pthread_mutex_unlock(&carry_mutex);
	return ok;
}

void follower_thread::hand_over(const result_s &r, int at_run)
{
	if (at_run != run || !is_following || anchor_new || stop_req)
		return;
	if (!results.empty() && results.back().carried && results.back().t >= r.t - 1e-6) {
		// The other thread was a little faster. For the same picture the place from the newer pose counts (ms is set);
		// a newer picture's place stays.
		if (r.ms > 0 && results.back().t <= r.t + 1e-6)
			results.back() = r;
		else
			results.back().ms = std::max(results.back().ms, r.ms);
		return;
	}
	results.push_back(r);
	if (results.size() > 64)
		results.erase(results.begin());
}

void follower_thread::loop()
{
	dlib::matrix<dlib::rgb_pixel> img;
	ncnn::Net pose;
	pose_anchor body;
	pthread_mutex_lock(&mutex);
	while (!quit) {
		if (!model_changed && !pose_changed && !anchor_new && !frame_new && !stop_req) {
			pthread_cond_wait(&cond, &mutex);
			continue;
		}
		if (model_changed) {
			const std::string m0 = model[0], m1 = model[1], m2 = model[2], m3 = model[3];
			model_changed = false;
			busy = true;
			pthread_mutex_unlock(&mutex);
			blog(LOG_INFO, "follower: loading '%s'", m0.c_str());
			const bool ok = bf->load(m0, m1, m2, m3);
			if (!ok)
				blog(LOG_ERROR,
				     "follower: could not load the model files; following with the detector only");
			pthread_mutex_lock(&mutex);
			model_bad = !ok;
			is_following = false;
			busy = false;
			continue;
		}
		if (pose_changed) {
			const std::string p0 = pose_model[0], p1 = pose_model[1];
			pose_changed = false;
			busy = true;
			pthread_mutex_unlock(&mutex);
			pose.clear();
			pose.opt.use_vulkan_compute = false;
			pose.opt.num_threads = 1;
			const bool ok = !p0.empty() && !p1.empty() && pose.load_param(p0.c_str()) == 0 &&
					pose.load_model(p1.c_str()) == 0;
			if (!ok && !p0.empty())
				blog(LOG_ERROR, "follower: could not load the pose model '%s'; following without it",
				     p0.c_str());
			body.start();
			pthread_mutex_lock(&mutex);
			pose_ok = ok;
			busy = false;
			continue;
		}
		if (stop_req) {
			stop_req = false;
			bf->stop();
			is_following = false;
			continue;
		}
		if (anchor_new) {
			std::shared_ptr<texture_object> tex = anchor_tex;
			anchor_tex.reset();
			float b[4] = {anchor_box[0], anchor_box[1], anchor_box[2], anchor_box[3]};
			anchor_new = false;
			busy = true;
			pthread_mutex_unlock(&mutex);
			bool ok = false;
			if (tex && bf->loaded() && tex->get_dlib_rgb_image(img) && img.size() > 0) {
				const float s = tex->scale > 0 ? tex->scale : 1.0f;
				bf->start((const unsigned char *)&img(0, 0), (int)img.nc(), (int)img.nr(),
					  (int)img.nc() * 3, b[0] / s, b[1] / s, b[2] / s, b[3] / s);
				ok = bf->started();
			}
			body.start();
			pthread_mutex_lock(&mutex);
			busy = false;
			// a stop asked for while starting wins
			is_following = ok && !stop_req;
			continue;
		}
		if (frame_new) {
			std::shared_ptr<texture_object> tex = frame;
			const double t = frame_t;
			const bool with_pose = pose_ok;
			const int at_run = run;
			frame.reset();
			frame_new = false;
			if (!is_following)
				continue;
			busy = true;
			pthread_mutex_unlock(&mutex);
			result_s r = {t, 0, 0, 0, 0, 0.0f, 0, false}, newest = r;
			float kp[PT_KP][3] = {};
			bool ok = false, placed = false, on = false;
			const uint64_t t0 = os_gettime_ns();
			if (tex && tex->get_dlib_rgb_image(img) && img.size() > 0) {
				const float s = tex->scale > 0 ? tex->scale : 1.0f;
				ok = bf->follow((const unsigned char *)&img(0, 0), (int)img.nc(), (int)img.nr(),
						(int)img.nc() * 3, r.x0, r.y0, r.x1, r.y1, r.score);
				float b[4] = {r.x0, r.y0, r.x1, r.y1};
				const float raw[4] = {r.x0, r.y0, r.x1, r.y1};
				placed = ok && with_pose && follow_body(pose, img, body, b, kp);
				if (placed && body.left(raw)) {
					body.fresh(raw, b);
					bf->start((const unsigned char *)&img(0, 0), (int)img.nc(), (int)img.nr(),
						  (int)img.nc() * 3, b[0], b[1], b[2], b[3]);
					body.start();
				}
				r.x0 = b[0] * s;
				r.y0 = b[1] * s;
				r.x1 = b[2] * s;
				r.y1 = b[3] * s;
				for (auto &k : kp) {
					k[0] *= s;
					k[1] *= s;
				}
			}
			if (placed) {
				on = carry_from(r, kp, at_run, newest);
			} else {
				pthread_mutex_lock(&carry_mutex);
				carry.start();
				pthread_mutex_unlock(&carry_mutex);
			}
			const float ms = (float)(os_gettime_ns() - t0) * 1e-6f;
			r.ms = std::max(1, (int)ms);
			pthread_mutex_lock(&mutex);
			run_ms = run_ms <= 0.0f ? ms : run_ms + 0.1f * (std::min(ms, 4.0f * run_ms) - run_ms);
			busy = false;
			// a new anchor or a stop arrived meanwhile: this result belongs to the old start
			if (ok && is_following && !anchor_new && !stop_req) {
				const float b[4] = {r.x0, r.y0, r.x1, r.y1};
				pictures.at(r.t, b);
				// (carried: the older picture's place would only be left out by who reads them)
				if (on) {
					newest.ms = r.ms;
					hand_over(newest, at_run);
				} else {
					results.push_back(r);
					if (results.size() > 64)
						results.erase(results.begin());
				}
			}
		}
	}
	pthread_mutex_unlock(&mutex);
}
