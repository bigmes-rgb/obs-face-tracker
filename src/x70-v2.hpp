#pragma once
// The X70 head's protocol-2 tracking, as the OBS filter runs it: head angle reports -> stage estimator -> operator law
// -> speeds in degrees per second, plus the one-button camera calibration, the check that the picture follows the head
// (another camera on air), a check for a changed zoom, and a statistics line for the OBS log each minute.
// The tested core (estimator, law, calibration, background shift) lives in the x70-*.cpp files; this is the glue.

#include <atomic>
#include <string>
#include <thread>
#include <vector>
#include <obs-module.h>
#include "ptz-backend.hpp"
#include "presenter-tracker.hpp"
#include "x70-calibration.hpp"
#include "x70-framing-law.hpp"
#include "x70-stage-estimator.hpp"

struct x70v2_settings
{
	std::string feel = "normal"; // calm / normal / lively
	float comfort = 0.10f;       // comfort box half-width, share of the picture width
	float frame_x = 0.5f;        // body core's place, share of the width from the left
	float head_y = 0.25f;        // middle of the face, share of the height from the top
	float lead = 0.05f;          // lead room while walking, share of the width
	bool pan_only = false;
	bool tilt_locked = false;
	bool program_feed = true; // the tracker sees the switcher's program: hold while the X70 is off air
	float pursuit = 2.0f;
	// camera calibration (kept in the filter's settings)
	float f_per_width = 0.0f; // focal length / picture width; 0 = not calibrated
	float delay = 0.10f;      // s
	float back_pan = 0.0f, back_tilt = 0.0f;
};

struct x70v2_state
{
	x70v2_settings set;
	x70::head_history hist;
	x70::stage_estimator est;
	x70::framing_law law;
	x70::camera_geometry geom;
	x70::camera_calibrator cal;
	float zoom_factor =
		1.0f; // focal length now / calibrated (a zoom since the calibration, measured while panning)

	// calibration: asked for, running (the head follows the script), solving (on its own thread), done
	bool want_calibration = false;
	std::thread solver;
	std::atomic<bool> solving{false}, solved{false};
	x70::calib_result result;

	// what happened on the last tick (flight recorder)
	struct out_s
	{
		bool active = false, found = false, calibrating = false, held = false;
		float subj_pan = 0, subj_vpan = 0, subj_head = 0, body_deg = 0;
		float cam_pan = 0, cam_tilt = 0, cam_vpan = 0, cam_vtilt = 0;
		x70::law_output law;
	} out;

	// the picture against the head: background shift of each analysed picture
	struct gm_s
	{
		double t;
		float dx, dy, conf;
	};
	std::vector<gm_s> gm_recent;
	float notlive_t = 0.0f, notlive_left = 0.0f, notlive_next = 0.0f;
	double check_t = 0.0;

	// one minute of samples for the statistics line
	struct sample_s
	{
		float vs, vc, off,
			vct; // his stage speed, camera speed (deg/s), off-centre (share of width), tilt speed
	};
	std::vector<sample_s> minute;
	float minute_t = 0.0f, minute_body = 0.0f;
	int minute_reports = 0, minute_meas = 0, minute_notlive = 0;
	float minute_mode_t[5] = {0, 0, 0, 0, 0};

	~x70v2_state();
	// width, height: the full picture. Returns true when the geometry changed.
	void apply(const x70v2_settings &s, uint32_t width, uint32_t height);
	// Background shift of one analysed picture (from the frame worker).
	void frame(double t_arrival, bool ok, float dx, float dy, float conf);
	// One OBS tick. True when this path drives the head (protocol 2, and calibrated or calibrating); false = leave the
	// head to the older law. save_calibration: a new calibration is ready in 'result' and set.* to be stored.
	bool tick(double now, float second, ptz_backend *dev, presenter_tracker &pt, bool head_cut, bool following,
		  bool paused, bool &save_calibration);
	// For the presenter tracker: how far the picture content moved because the camera turned between two arrival times.
	bool camera_shift(double t_from, double t_to, float &dx, float &dy) const;
	bool calibrated() const { return geom.valid(); }

private:
	uint32_t width = 1920, height = 1080;
	void stats(float second, const x70::law_input &in, bool found);
	void check_picture_follows(double now, float second);
};
