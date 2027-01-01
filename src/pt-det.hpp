#pragma once
// One person found by the detector, as the plugin hands it to the tracking core. Part of the tracking core's fixed
// interface (x70-brain.hpp): a change here needs a new X70_BRAIN_ABI.

#define PT_SIG 64    // clothing colours (pd_clothing_signature; 60 are used)
#define PT_GALLERY 4 // views of a person's clothing that are remembered
#define PT_KP 17 // body points from the pose model: nose, eyes, ears, shoulders, elbows, wrists, hips, knees, ankles

struct pt_det
{
	float x0, y0, x1, y1;
	float score;
	float sig[PT_SIG];
	bool has_sig;
	float kp[PT_KP][3]; // x, y, confidence of each body point (only for the person the pose model was run on)
	bool has_kp;
};
