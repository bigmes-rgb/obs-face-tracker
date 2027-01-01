// The tracking core behind the fixed interface of x70-brain.hpp. Compiled twice from the same sources: into the plugin
// (its built-in brain), and on its own into a brain library that a running plugin can switch to
// (X70_BRAIN_LIBRARY defined; it then exports X70_BRAIN_ENTRY and nothing else).

#include "x70-brain.hpp"
#include "presenter-tracker.hpp"
#include "x70-v2.hpp"
#include <cstdlib>
#include <cstring>

#ifndef X70_BUILD
#define X70_BUILD 0
#endif
#define X70_STR2(x) #x
#define X70_STR(x) X70_STR2(x)

namespace {

class core final : public x70brain::instance {
public:
	presenter_tracker pt;
	x70v2_state v2;

	// ---- presenter
	void pt_options(bool manual, float lock_hold) override
	{
		pt.manual = manual;
		pt.lock_hold = lock_hold;
	}
	void pt_cam_shift(const x70brain::cam_shift_fn &f) override { pt.cam_shift = f; }
	void pt_reset() override { pt.reset(); }
	void pt_update(const std::vector<pt_det> &dets, double t) override
	{
		// the picture's size, so that boxes its edges cut are known for what they are (the plugin gives the X70
		// state every change of it; other cameras: not known)
		float w = 0.0f, h = 0.0f;
		if (!v2.picture_size(w, h))
			w = h = 0.0f;
		pt.pic_w = w;
		pt.pic_h = h;
		pt.update(dets, t);
	}
	void pt_request_lock(float x, float y) override { pt.request_lock(x, y); }
	bool pt_predict(double t, float &x0, float &y0, float &x1, float &y1) const override
	{
		return pt.predict(t, x0, y0, x1, y1);
	}
	void pt_velocity(float &vx, float &vy) const override { pt.velocity(vx, vy); }
	bool pt_head_point(double t, float &x, float &y) const override { return pt.head_point(t, x, y); }
	bool pt_torso_x(double t, float &x) const override { return pt.torso_x(t, x); }
	bool pt_pose(double t, float kp[PT_KP][3]) const override { return pt.pose(t, kp); }
	float pt_facing(double t) const override { return pt.facing(t); }
	bool pt_arms_up(double t) const override { return pt.arms_up(t); }
	bool pt_follow_wanted(float &x0, float &y0, float &x1, float &y1) const override
	{
		return pt.follow_wanted(x0, y0, x1, y1);
	}
	void pt_follow_started() override { pt.follow_started(); }
	bool pt_follow_update(double t, float x0, float y0, float x1, float y1, float score) override
	{
		return pt.follow_update(t, x0, y0, x1, y1, score);
	}
	void pt_follow_reset() override { pt.follow_reset(); }
	bool pt_following() const override { return pt.following(); }
	bool pt_follow_stop_wanted() override { return pt.follow_stop_wanted(); }
	int pt_follow_starts() const override { return pt.follow_starts(); }
	int pt_state() const override { return (int)pt.state(); }
	int pt_people() const override { return pt.people(); }
	void pt_take_event(std::string &out) override
	{
		out = pt.take_event();
		v2.presenter_event(out); // (the plugin logs it too)
	}

	// ---- X70 protocol 2
	void v2_set_session_dir(const std::string &dir) override { v2.session_dir = dir; }
	void v2_apply(const x70v2_settings &s, uint32_t width, uint32_t height) override { v2.apply(s, width, height); }
	void v2_request_calibration() override { v2.want_calibration = true; }
	void v2_frame(double t_arrival, bool ok, float dx, float dy, float conf) override
	{
		v2.frame(t_arrival, ok, dx, dy, conf);
	}
	bool v2_tick(double now, float second, ptz_backend *dev, bool source_on_air, bool head_cut, bool following,
		     bool paused, const x70v2_extra &extra, bool &save_calibration) override
	{
		v2.source_on_air = source_on_air;
		return v2.tick(now, second, dev, pt, head_cut, following, paused, extra, save_calibration);
	}
	bool v2_camera_shift(double t_from, double t_to, float &dx, float &dy) const override
	{
		return v2.camera_shift(t_from, t_to, dx, dy);
	}
	void v2_get_status(x70::status &st, std::string &headline, std::string &detail,
			   std::string &calibration) const override
	{
		v2.get_status(st, headline, detail, calibration);
	}
	void v2_status_text(std::string &out) const override { out = v2.status_text(); }
	void v2_calibration_text(std::string &out) const override { out = v2.calibration_text(); }
	void v2_settings(x70v2_settings &out) const override { out = v2.set; }
	void v2_out(x70brain::out_s &o) const override
	{
		const auto &i = v2.out;
		o.active = i.active;
		o.found = i.found;
		o.calibrating = i.calibrating;
		o.held = i.held;
		o.held_reason = i.held_reason;
		o.subj_pan = i.subj_pan;
		o.subj_vpan = i.subj_vpan;
		o.subj_vq = i.subj_vq;
		o.subj_head = i.subj_head;
		o.body_deg = i.body_deg;
		o.cam_pan = i.cam_pan;
		o.cam_tilt = i.cam_tilt;
		o.cam_vpan = i.cam_vpan;
		o.cam_vtilt = i.cam_vtilt;
		o.gm_dx = i.gm_dx;
		o.gm_conf = i.gm_conf;
		o.pmode = (int)i.law.pmode;
		o.tmode = (int)i.law.tmode;
		o.vpan = i.law.vpan;
		o.vtilt = i.law.vtilt;
		o.err_pan = i.law.err_pan;
		o.err_tilt = i.law.err_tilt;
	}
	bool v2_solving() const override { return v2.solving && !v2.solved; }
	void note(double t, int who, const char *what, const char *detail) override { v2.note(t, who, what, detail); }
	bool ext(const char *what, const std::string &in, std::string &out) override
	{
		out.clear();
		// the filter is switched on or off in OBS ("1" / "0"): held, and "Tracking is off" for every place
		if (what && strcmp(what, "filter-enabled") == 0) {
			v2.filter_on = in == "1";
			return true;
		}
		// someone says an axis turns the right way ("0" pan, "1" tilt; "0 quiet" from stored settings)
		if (what && strcmp(what, "direction-fine") == 0) {
			v2.direction_fine(atoi(in.c_str()), in.find("quiet") == std::string::npos);
			return true;
		}
		// the answer to the last Calibrate press: "<count>\t<1 worked, 0 not>\t<why, in plain words>"
		if (what && strcmp(what, "calibration-answer") == 0) {
			out = std::to_string(v2.button_answers) + "\t" + (v2.button_ok ? "1" : "0") + "\t" +
			      v2.button_message;
			return true;
		}
		// where the middle of the presenter's face belongs in the camera's picture: "<x> <y>", shares from the top left
		if (what && strcmp(what, "belongs") == 0) {
			if (v2.belongs_x < 0.0f)
				return false;
			char b[64];
			snprintf(b, sizeof b, "%.5f %.5f", v2.belongs_x, v2.belongs_y);
			out = b;
			return true;
		}
		// The smooth shot: "<when the picture came in> <margin> <weight>" -> "<x> <y>", shares of the outgoing picture
		// (x70-shot-desk.hpp). From a plugin that found him in that very picture there is more: "... <from> <dx> <dy>"
		if (what && strcmp(what, "shot") == 0) {
			double t = 0.0;
			float margin = 0.0f, weight = 0.0f, x = 0.0f, y = 0.0f;
			x70::shot_desk::spot_s spot = {};
			const int n = sscanf(in.c_str(), "%lf %f %f %lf %f %f", &t, &margin, &weight, &spot.from,
					     &spot.dx, &spot.dy);
			if (n < 3 || !v2.shot_ask(t, margin, weight, x, y, n == 6 ? &spot : nullptr))
				return false;
			char b[64];
			snprintf(b, sizeof b, "%.6f %.6f", x, y);
			out = b;
			return true;
		}
		return false;
	}
	void v2_geom(x70brain::geom_s &g) const override
	{
		g.width = v2.geom.width;
		g.height = v2.geom.height;
		g.f_px = v2.geom.f_px;
		g.video_delay = v2.geom.video_delay;
	}
};

x70brain::instance *create_core()
{
	return new core();
}

void destroy_core(x70brain::instance *i)
{
	delete static_cast<core *>(i);
}

const x70brain::module the_module = {X70_BRAIN_ABI, X70_BUILD, "build " X70_STR(X70_BUILD), create_core, destroy_core};

} // namespace

#ifdef X70_BRAIN_LIBRARY
#ifdef _WIN32
#define X70_BRAIN_EXPORT extern "C" __declspec(dllexport)
#else
#define X70_BRAIN_EXPORT extern "C" __attribute__((visibility("default")))
#endif
X70_BRAIN_EXPORT const x70brain::module *x70_brain_module_v1()
{
	return &the_module;
}
#else
const x70brain::module *x70brain::builtin()
{
	return &the_module;
}
#endif
