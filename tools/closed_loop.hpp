#pragma once
// A camera on an X70 head that turns over a still, wide recording: a window of the wide picture, moved by the plugin's own
// commands. The plugin's own glue (src/x70-v2.cpp: calibration, stage estimate, operator law) reads the presenter tracker
// and drives the head; the head runs its motion profile, with the gears' play; the next picture is what the lens then
// shows. So a detection error turns the camera, and the turning camera makes the next detection harder: what a test on
// recorded pictures alone cannot show. The numbers of the head and the link are those of tests/test-x70-v2.cpp.
// Beyond the left, right and top edge of the recording the window shows its last column or row drawn out: only background,
// since the presenter is inside. At the bottom (the banner) the camera is stopped.
// The window is moved sideways and up and down, not turned: over 13 degrees that is 0.4 % off at the picture's edge.
#include "presenter-tracker.hpp"
#include "x70-v2.hpp"
#include "x70-motion-profile.hpp"
#include <cmath>
#include <deque>
#include <string>
#include <vector>

static const float LOOP_HFOV = 13.0f;                             // degrees across the plugin's picture
static const float LOOP_BACK_PAN = 0.30f, LOOP_BACK_TILT = 0.20f; // the gears' play, degrees
static const double LOOP_LINK = 0.008, LOOP_REPORT = 0.025;       // s: a command's way to the head; between two reports

class loop_camera : public ptz_backend {
	struct command {
		double at;
		float vp, vt;
		x70::profile_limits lim;
	};
	struct lens_s {
		double t;
		float p, y;
	};
	std::deque<command> link;
	std::deque<lens_s> lens;
	std::vector<head_report> reports;
	x70::profile_limits asked{8.0f, 14.0f, 60.0f}, lim = asked;
	x70::profile_state sp, st;
	double now = 0.0, next_report = 0.0, last_cmd = -10.0;
	float want_p = 0, want_t = 0, motor_p = 0, motor_t = 0, cam_p = 0, cam_t = 0;
	float W, H, wide_h, ww, wh, ppd; // the wide picture, the window, pixels of the wide picture a degree
	float prev_x = 0, prev_y = 0;
	bool have_prev = false;

	static void play(float motor, float &cam, float b)
	{
		cam = std::max(motor - 0.5f * b, std::min(motor + 0.5f * b, cam));
	}
	float px(float pan) const { return 0.5f * (W - ww) + pan * ppd; }
	float py(float tilt) const { return 0.5f * (wide_h - wh) - tilt * ppd; }
	float lowest() const { return -0.5f * (wide_h - wh) / ppd; } // tilt with the window at the banner

public:
	x70v2_state v2;
	double delay = 0.12; // s, lens to plugin

	loop_camera(int w, int h, int wide_rows, float win_w)
		: W((float)w), H((float)h), wide_h((float)wide_rows), ww(win_w), wh(win_w * (float)h / (float)w),
		  ppd(win_w / LOOP_HFOV)
	{
		next_report = 0.0;
		x70v2_settings set;
		set.f_per_width = 0.5f / std::tan(0.5f * LOOP_HFOV * 3.14159265f / 180.0f);
		set.delay = (float)delay;
		set.back_pan = LOOP_BACK_PAN;
		set.back_tilt = LOOP_BACK_TILT;
		set.cal_source = "button";
		v2.source_on_air = false; // the camera's own feed, as at the church
		v2.apply(set, (uint32_t)w, (uint32_t)h);
	}
	// where the operator left the camera: this point of the wide picture at the law's place for it
	void point_at(float core_x, float face_y)
	{
		motor_p = cam_p = (core_x - v2.set.frame_x * ww - 0.5f * (W - ww)) / ppd;
		motor_t = cam_t = std::max(lowest(), (0.5f * (wide_h - wh) - (face_y - v2.set.head_y * wh)) / ppd);
	}
	void set_config(struct obs_data *) override {}
	void set_pantilt_speed(int, int) override {}
	void set_zoom_speed(int) override {}
	void recall_preset(int) override {}
	float get_zoom() override { return 1.0f; }
	int protocol() override { return 2; }
	int head_state(int) override { return 0; }
	void set_profile(float a, float d, float j) override { asked = {a, d, j}; }
	void set_speed_deg(float p, float t) override { link.push_back({now + LOOP_LINK, p, t, asked}); }
	void take_reports(std::vector<head_report> &out) override
	{
		out.swap(reports);
		reports.clear();
	}
	// the head's motors up to time t
	void run_to(double t)
	{
		const double dt = 0.001;
		for (; now < t - 0.5 * dt; now += dt) {
			while (!link.empty() && link.front().at <= now) {
				want_p = link.front().vp;
				want_t = link.front().vt;
				lim = link.front().lim;
				last_cmd = now;
				link.pop_front();
			}
			const bool alive = now - last_cmd < 0.6; // the head's deadman
			x70::profile_step(sp, alive ? want_p : 0.0f, lim, (float)dt);
			x70::profile_step(st, alive ? want_t : 0.0f, lim, (float)dt);
			motor_p += sp.v * (float)dt;
			motor_t += st.v * (float)dt;
			if (motor_t < lowest()) {
				motor_t = lowest();
				st = x70::profile_state();
			}
			play(motor_p, cam_p, LOOP_BACK_PAN);
			play(motor_t, cam_t, LOOP_BACK_TILT);
			lens.push_back({now, cam_p, cam_t});
			while (lens.size() > 1000)
				lens.pop_front();
			if (now >= next_report) {
				next_report += LOOP_REPORT;
				head_report r;
				r.t = now;
				r.pan = motor_p;
				r.tilt = motor_t;
				r.vpan = sp.v;
				r.vtilt = st.v;
				r.st_pan = r.st_tilt = 0;
				r.flags = 15;
				reports.push_back(r);
			}
		}
	}
	// The window the lens showed when the picture that arrives at t was taken; the plugin hears how the background
	// moved since the picture before.
	void picture(double t, float &x0, float &y0)
	{
		lens_s l{0.0, cam_p, cam_t};
		for (auto it = lens.rbegin(); it != lens.rend(); ++it) {
			l = *it;
			if (it->t <= t - delay)
				break;
		}
		x0 = px(l.p);
		y0 = std::min(wide_h - wh, py(l.y));
		const float k = W / ww;
		v2.frame(t, true, have_prev ? (prev_x - x0) * k : 0.0f, have_prev ? (prev_y - y0) * k : 0.0f, 0.9f);
		prev_x = x0;
		prev_y = y0;
		have_prev = true;
	}
	void tick(double t, float dt, presenter_tracker &pt, bool head_cut)
	{
		x70v2_extra extra;
		extra.look_age_ms = 150.0f;
		extra.people = pt.people();
		extra.follow_starts = pt.follow_starts();
		bool save = false;
		v2.tick(t, dt, this, pt, head_cut, pt.following(), false, extra, save);
	}
	float pan() const { return cam_p; }
	float tilt() const { return cam_t; }
	float vpan() const { return sp.v; }
	float vtilt() const { return st.v; }
};

// Perfect eyes: the reference's body as the detector and the follower would give it, to tell what detection costs the
// camera from what the camera does anyway.
static inline bool loop_perfect(const std::vector<std::vector<float>> &truth, long i, float x0, float y0, float k, float W,
				float H, float body, pt_det &d)
{
	if (i < 0 || i >= (long)truth.size() || truth[i].size() < 2 || std::isnan(truth[i][0]) || std::isnan(truth[i][1]))
		return false;
	const float cx = (truth[i][0] - x0) * k, fy = (truth[i][1] - y0) * k, h = body * k;
	if (cx < 0 || cx > W || fy < 0 || fy > H)
		return false;
	memset(&d, 0, sizeof d);
	d.x0 = cx - 0.17f * h, d.x1 = cx + 0.17f * h, d.y0 = fy - 0.08f * h, d.y1 = d.y0 + h;
	d.score = 0.9f;
	d.has_kp = true;
	for (int q = 0; q < 5; q++)
		d.kp[q][0] = cx + (float)(q - 2) * 0.01f * h, d.kp[q][1] = fy, d.kp[q][2] = 0.9f;
	for (int s = 0; s < 2; s++) {
		const float side = s ? -1.0f : 1.0f;
		d.kp[5 + s][0] = cx + side * 0.10f * h, d.kp[5 + s][1] = fy + 0.11f * h, d.kp[5 + s][2] = 0.9f;
		d.kp[11 + s][0] = cx + side * 0.06f * h, d.kp[11 + s][1] = fy + 0.42f * h, d.kp[11 + s][2] = 0.9f;
	}
	return true;
}
