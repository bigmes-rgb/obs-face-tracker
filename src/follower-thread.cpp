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
static const size_t SEEN_MAX = 6;   // pictures that wait for the carrying at most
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

// What OBS's video thread calls at each tick does not wait for the lock: the two threads here run below it, and on a busy
// PC one of them may be put aside for some milliseconds while it holds it. Then it is the next tick's turn.

bool follower_thread::offer(const std::shared_ptr<texture_object> &tex, double t)
{
	if (pthread_mutex_trylock(&mutex) != 0)
		return false;
	const bool take = !busy && !frame_new && !(pose_ok && t >= taken_t && t - taken_t < PICTURE_EVERY) &&
			  pictures.due(SHARES, t, run_ms);
	if (take) {
		taken_t = t;
		pictures.ran(SHARES, t, run_ms);
		frame = tex;
		frame_t = t;
		frame_new = true;
	}
	pthread_mutex_unlock(&mutex);
	if (take)
		pthread_cond_signal(&cond);
	return take;
}

void follower_thread::see(const std::shared_ptr<texture_object> &tex, double t, int width)
{
	if (pthread_mutex_trylock(&mutex) != 0)
		return;
	const bool take = is_following && pose_ok && tex && t > seen_t;
	if (take) {
		seen_t = t;
		seen.push_back({tex, {}, {}, t, 0.0, width});
		not_too_many();
	}
	pthread_mutex_unlock(&mutex);
	if (take)
		pthread_cond_signal(&seen_cond);
}

void follower_thread::see_programme(std::vector<uint8_t> &&grey, const x70::small_part &at, double t, double since,
				    int width)
{
	if (pthread_mutex_trylock(&mutex) != 0)
		return;
	const bool take = is_following && pose_ok && t > seen_prog_t;
	if (take) {
		seen_prog_t = t;
		wait_in_line(std::move(grey), at, t, since, width);
	}
	pthread_mutex_unlock(&mutex);
	if (take)
		pthread_cond_signal(&seen_cond);
}

void follower_thread::wait_in_line(std::vector<uint8_t> &&grey, const x70::small_part &at, double t, double since,
				   int width)
{
	seen.push_back({nullptr, std::move(grey), at, t, since, width});
	prog_waiting++;
	not_too_many();
}

void follower_thread::not_too_many()
{
	if (seen.size() <= SEEN_MAX)
		return;
	prog_waiting -= !seen.front().tex;
	seen.pop_front();
}

bool follower_thread::find_in_programme(std::vector<uint8_t> &&grey, const x70::small_part &at, double t, double since,
					int width, result_s &r)
{
	if (pthread_mutex_trylock(&mutex) != 0)
		return false;
	const bool take = is_following && pose_ok && t > seen_prog_t;
	const bool now = take && prog_waiting == 0; // (one after the other: an older one is still to be done)
	const int at_run = run;
	if (take)
		seen_prog_t = t;
	if (take && !now)
		wait_in_line(std::move(grey), at, t, since, width);
	pthread_mutex_unlock(&mutex);
	if (!now) {
		if (take)
			pthread_cond_signal(&seen_cond);
		return false;
	}
	if (pthread_mutex_trylock(&carry_mutex) != 0) {
		// a new pose, or a picture of the camera's own, is just being worked on
		if (pthread_mutex_trylock(&mutex) != 0)
			return false;
		wait_in_line(std::move(grey), at, t, since, width);
		pthread_mutex_unlock(&mutex);
		pthread_cond_signal(&seen_cond);
		return false;
	}
	body_carry::area_s area;
	const bool ok = in_programme(std::move(grey), at, t, since, width, at_run, r, area);
	pthread_mutex_unlock(&carry_mutex);
	if (ok && pthread_mutex_trylock(&mutex) == 0) {
		hand_over(r, at_run);
		was_at(area, at_run);
		pthread_mutex_unlock(&mutex);
	}
	return ok;
}

bool follower_thread::programme_part(double t, int width, x70::small_part &at)
{
	if (at.full_w <= 0 || pthread_mutex_trylock(&mutex) != 0)
		return false;
	const bool on = is_following && pose_ok && t > seen_prog_t;
	const body_carry::area_s a = where;
	pthread_mutex_unlock(&mutex);
	return on && body_carry::part_for(a, t, at.full_w, at.full_h, (float)width / (float)at.full_w, at);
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
	where = {};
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
	where = {};
	pthread_cond_signal(&cond);
	pthread_mutex_unlock(&mutex);
}

void follower_thread::take(std::vector<result_s> &out)
{
	out.clear();
	if (pthread_mutex_trylock(&mutex) != 0)
		return;
	out.swap(results);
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
		seen_s s = std::move(seen.front());
		seen.pop_front();
		const int at_run = run;
		pthread_mutex_unlock(&mutex);

		result_s r = {s.t, 0, 0, 0, 0, 0.0f, 0, true};
		body_carry::area_s area;
		bool ok = false;
		int w = 0, h = 0, factor = 1;
		const bool prog = !s.tex;
		if (prog) {
			pthread_mutex_lock(&carry_mutex);
			ok = in_programme(std::move(s.grey), s.at, s.t, s.since, s.width, at_run, r, area);
			pthread_mutex_unlock(&carry_mutex);
		} else if (s.tex->get_grey(s.grey, w, h, factor, CARRY_WIDTH)) {
			pthread_mutex_lock(&carry_mutex);
			carry_for(at_run);
			ok = carry.picture(s.t, std::move(s.grey), w, h, (float)s.width / (float)w) &&
			     carried_place(carry, r) && carry.area(area);
			pthread_mutex_unlock(&carry_mutex);
		}
		s.tex.reset(); // (not under the lock: OBS's video thread may be waiting for it)

		pthread_mutex_lock(&mutex);
		prog_waiting -= prog;
		if (ok) {
			hand_over(r, at_run);
			was_at(area, at_run);
		}
	}
	pthread_mutex_unlock(&mutex);
}

bool follower_thread::in_programme(std::vector<uint8_t> &&grey, const x70::small_part &at, double t, double since,
				   int width, int at_run, result_s &r, body_carry::area_s &area)
{
	carry_for(at_run);
	if (since != prog_since) { // (after a cut: whatever was there before is another shot)
		carry_prog.clear();
		prog_since = since;
	}
	return carry_prog.picture(t, std::move(grey), at, (float)width / (float)at.full_w) &&
	       carried_place(carry_prog, r) && carry_prog.area(area);
}

void follower_thread::carry_for(int at_run)
{
	if (carry_run == at_run)
		return;
	carry.start();
	carry_prog.start();
	carry_run = at_run;
}

bool follower_thread::carried_place(const body_carry &c, result_s &r) const
{
	float x, y;
	if (!c.place(r.t, x, y))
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

bool follower_thread::carry_from(const result_s &r, const float kp[PT_KP][3], int at_run, result_s &newest,
				 body_carry::area_s &area)
{
	pthread_mutex_lock(&carry_mutex);
	carry_for(at_run);
	carry_w = r.x1 - r.x0;
	carry_h = r.y1 - r.y0;
	carry_score = r.score;
	// (both, so that the one goes on when the other ends; the programme's place is the newer one)
	const float x = 0.5f * (r.x0 + r.x1);
	// (whether it is the same person's has to be found out once: the own feed's pictures are whole)
	const bool known = carry.pose(r.t, kp, x, r.y0);
	bool ok = known && carried_place(carry, newest) && carry.area(area);
	result_s n = newest;
	if (carry_prog.pose(r.t, kp, x, r.y0, known) && carried_place(carry_prog, n) && (!ok || n.t > newest.t)) {
		newest = n;
		carry_prog.area(area);
		ok = true;
	}
	pthread_mutex_unlock(&carry_mutex);
	return ok;
}

void follower_thread::was_at(const body_carry::area_s &a, int at_run)
{
	if (at_run == run && a.t >= where.t)
		where = a;
}

void follower_thread::hand_over(const result_s &r, int at_run)
{
	if (at_run != run || !is_following || anchor_new || stop_req)
		return;
	if (handed_run != at_run) {
		handed_run = at_run;
		handed_t = r.t;
	} else if (r.carried && r.ms == 0 && r.t <= handed_t) {
		return; // the camera's own picture, and the programme's place is newer
	}
	handed_t = std::max(handed_t, r.t);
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
			body_carry::area_s area;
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
				on = carry_from(r, kp, at_run, newest, area);
			} else {
				pthread_mutex_lock(&carry_mutex);
				carry.stop();
				carry_prog.stop();
				pthread_mutex_unlock(&carry_mutex);
			}
			tex.reset();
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
					was_at(area, at_run);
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
