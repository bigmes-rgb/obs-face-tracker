#pragma once
// The settings and the per-tick extras the plugin hands to the X70 tracking. Part of the tracking core's fixed interface
// (x70-brain.hpp): a change here needs a new X70_BRAIN_ABI.

#include <string>

struct x70v2_settings
{
	std::string feel = "normal"; // calm / normal / lively
	float comfort = 0.10f;       // comfort box half-width, share of the picture width
	float frame_x = 0.5f;        // body core's place, share of the width from the left
	float head_y = 0.25f;        // middle of the face, share of the height from the top
	float lead = 0.05f;          // lead room while walking, share of the width
	bool pan_only = false;
	bool tilt_locked = false;
	float pursuit = 2.0f;
	bool session_log = true; // write the session log
	// camera calibration (kept in the filter's settings)
	float f_per_width = 0.0f; // focal length / picture width; 0 = not calibrated
	float delay = 0.10f;      // s
	float back_pan = 0.0f, back_tilt = 0.0f;
	std::string cal_source; // "button" or "automatic"
};

// What the filter knows each tick that the telemetry reports (all optional).
struct x70v2_extra
{
	float look_age_ms = 0.0f;
	int det_ms = 0, pose_ms = 0;
	int follow_results = 0, follow_ms_sum = 0; // running totals
	float frame_worker_ms = 0.0f;
	int people = 0;
	int follow_starts = 0; // running total
};
