#pragma once
// Where the presenter is on the stage, in the camera head's own angles (degrees), not in picture pixels.
//
//   presenter angle = head angle when the picture was taken + angle of his position from the middle of the picture
//
// The head reports its angle (it counts its own steps); the picture says where he is relative to where the camera
// pointed. Their sum does not change when the camera turns, so the camera's own movement never appears in his
// estimated speed. This is what broadcast trackers do, and what replaces the background-speed measurement, the
// camera-rate model and the gain learning of the earlier law.
//
// Times are the plugin's clock in seconds. A picture's capture time is its arrival time less the video delay
// (camera -> switcher -> capture -> OBS), measured by the camera calibration.
// No dependency on OBS, so it can be tested and simulated on its own.

#include <cmath>
#include <cstddef>
#include <vector>

namespace x70 {

// The camera's geometry in the analysed picture, from the camera calibration.
struct camera_geometry
{
	float width = 1920.0f, height = 1080.0f; // full-size picture, pixels
	float f_px = 0.0f;                       // focal length in pixels of that picture; 0 = not calibrated
	// Tilt's pixels per degree against pan's (1: the same). The head's degrees come from its gear numbers, and one set
	// wrong makes its axes disagree (20 Dec 2026: 1.77 times); measured from the picture (x70-scale.hpp).
	float tilt_k = 1.0f;
	float video_delay = 0.10f; // s, lens to plugin
	bool valid() const { return f_px > 1.0f; }
	// angle of a picture position, seen from the middle of the picture (degrees; + = right / + = up)
	float pan_of(float x_px) const;
	float tilt_of(float y_px) const;
	// picture position of an angle from the middle of the picture
	float x_of(float pan_deg) const;
	float y_of(float tilt_deg) const;
	float width_deg() const;  // the whole picture width, degrees
	float height_deg() const; // the whole picture height, degrees (of tilt)
	float deg_per_px() const; // at the middle of the picture
};

// The head's reported angles over the last few seconds, to look up where it pointed when a picture was taken.
class head_history {
public:
	struct sample
	{
		double t;          // plugin clock, s
		float pan, tilt;   // degrees
		float vpan, vtilt; // degrees per second
		// not reported: the head's path across a spell without reports, worked out from the speeds sent to it and put
		// right at the report after the spell
		bool worked_out = false;
	};
	void add(const sample &s);
	void clear()
	{
		buf.clear();
		ahead.clear();
	}
	bool empty() const { return buf.empty(); }
	// Angles at time t (interpolated; past the newest report along the path set with set_ahead, else extrapolated by
	// at most 0.25 s with the newest report's speed).
	bool at(double t, float &pan, float &tilt) const;
	// The angle was reported all the way from t_from to t_to: no spell without reports (GAP_S and more between two of
	// them) in between. (The path past the newest report is not a report.)
	bool known(double t_from, double t_to) const;
	static constexpr double GAP_S = 0.25;
	bool latest(sample &s) const;
	// t lies in a spell without reports that nothing bridged: at() draws a straight line across it, which is not where
	// the head went
	bool spanned(double t) const;
	// Where the head went after its newest report, worked out from the speeds sent to it (x70-head-path.hpp): the
	// first sample is at the newest report's time. A report added after it ends it.
	void set_ahead(const std::vector<sample> &a)
	{
		ahead.clear();
		if (!buf.empty() && !a.empty() && std::fabs(a.front().t - buf.back().t) < 1e-6)
			ahead = a;
	}
	// t is past the newest report, on that path
	bool modelled(double t) const
	{
		return !buf.empty() && !ahead.empty() && t > buf.back().t && t <= ahead.back().t + 1e-6;
	}
	// the path's end (where the head is now, as far as the speeds sent say); false without one
	bool ahead_end(sample &s) const
	{
		if (ahead.empty())
			return false;
		s = ahead.back();
		return true;
	}

private:
	std::vector<sample> buf;   // oldest first, about 4 s
	std::vector<sample> ahead; // past the newest report (set_ahead)
};

class stage_estimator {
public:
	struct axis
	{
		float p = 0.0f, v = 0.0f;              // angle, speed
		float pp = 1.0f, pv = 0.0f, vv = 0.0f; // covariance
	};
	struct state
	{
		bool valid = false;
		double t = 0.0;            // capture time the estimate refers to
		axis pan, tilt;            // aim point (body core) left-right; head top up-down
		float body_deg = 0.0f;     // body box height, degrees
		float head_top_deg = 0.0f; // head top angle (same as tilt.p, kept for clarity)
		float eye_deg = 0.0f;      // eye line angle when known
		bool eye_known = false;
		double t_last_meas = 0.0; // capture time of the newest measurement
		float vpan_quick = 0.0f;  // his speed over the last quarter second only (quick to see a stop), deg/s
		float vpan_pace = 0.0f; // his pace: his speed over the last second (a walk's steps averaged out), deg/s
	};
	// One measurement of the presenter in one picture. x: aim point (body core), y: head top; pixels of the full
	// picture. body_h: body box height in pixels. precise: from the per-frame follower (less noisy) or not.
	struct measurement
	{
		double t_arrival = 0.0;
		float x = 0.0f, y_head_top = 0.0f, body_h = 0.0f;
		float y_eyes = 0.0f;
		bool eyes_known = false;
		bool precise = true;
	};

	void reset()
	{
		st = state();
		jumps = 0;
		recent.clear();
		pace_pts.clear();
		cautious_until = -1e18;
		body_hold = 0.0f;
		fol_dt = 0.0f;
		t_last_fol = -1e18;
		pend.clear();
	}
	// Returns false when the measurement was not used (no geometry or head angle yet, older than the estimate, or a
	// jump that needs confirming). A picture taken after the head's newest report is placed with the head's path
	// worked out from the speeds sent (head_history::set_ahead), and placed again once reports cover it (refresh).
	bool update(const measurement &m, const camera_geometry &g, const head_history &h);
	// Reports have come: the pictures placed with the worked-out path are placed again, with the angles now known (the
	// estimate goes back to before the first of them and takes them again, in order).
	void refresh(const head_history &h);
	// pictures waiting for the head's reports
	size_t pending() const { return pend.size(); }
	// The estimate moved forward to time t (no new information): angle and speed.
	bool predict(double t, float &pan, float &vpan, float &tilt, float &vtilt) const;
	const state &get() const { return st; }
	int restarts() const { return resets; }
	// Lost for longer than this: the estimate is no longer valid.
	void expire(double t_now, double max_age);

private:
	state st;
	int jumps = 0;                 // measurements in a row that jumped away from the estimate
	double jump_t0 = 0.0;          // capture time of the first of them
	float jump_p = 0.0f;           // where they put him
	int resets = 0;                // times the estimate started again on a confirmed jump
	double cautious_until = -1e18; // follower readings before this capture time move the estimate cautiously
	float body_hold = 0.0f;        // the body box height, held up for a while when the box shrinks (degrees)
	float fol_dt = 0.0f;           // the follower's usual interval between pictures, s (0: not known yet)
	double t_last_fol = -1e18;     // capture time of its last picture
	struct recent_s
	{
		double t;
		float p;
	};
	std::vector<recent_s> recent;   // last measurements of the pan angle, for the quick speed
	std::vector<recent_s> pace_pts; // ... over the last second, for his pace

	bool place(const measurement &m, const camera_geometry &g, const head_history &h);
	// all of the estimate above, to go back to (keep it complete when adding to it)
	struct saved_s
	{
		state st;
		int jumps;
		double jump_t0;
		float jump_p;
		int resets;
		double cautious_until;
		float body_hold, fol_dt;
		double t_last_fol;
		std::vector<recent_s> recent, pace_pts;
	};
	saved_s save() const
	{
		return {st,        jumps,  jump_t0,    jump_p, resets,  cautious_until,
			body_hold, fol_dt, t_last_fol, recent, pace_pts};
	}
	void load(const saved_s &s)
	{
		st = s.st;
		jumps = s.jumps;
		jump_t0 = s.jump_t0;
		jump_p = s.jump_p;
		resets = s.resets;
		cautious_until = s.cautious_until;
		body_hold = s.body_hold;
		fol_dt = s.fol_dt;
		t_last_fol = s.t_last_fol;
		recent = s.recent;
		pace_pts = s.pace_pts;
	}
	struct pending_s
	{
		measurement m;
		camera_geometry g;
	};
	std::vector<pending_s> pend; // placed with the head's worked-out path, waiting for its reports
	static constexpr size_t PEND_MAX = 120;
	saved_s base{}; // the estimate before the first of them
};

} // namespace x70
