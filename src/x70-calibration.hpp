#pragma once
// Camera calibration for the X70 head: one button, about 9 seconds, the camera moves a few degrees and comes back.
//
// While the head makes a short scripted set of pans and tilts, the plugin records the head's own angle (from the head)
// and how far the background slides in the picture (x70-global-motion). Fitting one to the other gives:
//   - the focal length in pixels, i.e. degrees per pixel at the present zoom (replaces Kp in dB, OBS fps and the
//     head's speed scale in the old chain),
//   - the video delay from the lens to the plugin (camera -> switcher -> capture -> OBS), which the stage estimator
//     needs to know where the head pointed when a picture was taken,
//   - the gear backlash of pan and tilt (the head turns this far after a reversal before the picture moves).
// No dependency on OBS: tests/test-x70-calibration.cpp checks it on rendered pictures with known values.

#include <string>
#include <vector>

namespace x70 {

// The shortest video delay that can be real: the camera's own output, the capture card and OBS's decoding take at
// least two or three frames. A shorter one means the head's angles reached the plugin late (on 29 Nov the camera link
// was out of step for hours and the delay came out at 0 ms); it is never taken.
constexpr float VIDEO_DELAY_MIN = 0.05f;

struct calib_result
{
	bool ok = false;
	float f_px = 0.0f;          // focal length, pixels of the full-size picture
	float f_px_tilt = 0.0f;     // the same measured on tilt (a check: pixels should be square)
	float r2_tilt = 0.0f;       // ... the share of the picture's vertical movement that fit explains
	float moved_tilt = 0.0f;    // ... and how much it moved, pixels (rms): a tilt fit means something above ~10
	float delay = 0.0f;         // s, lens to plugin
	float backlash_pan = 0.0f;  // degrees
	float backlash_tilt = 0.0f; // degrees
	float rms_px = 0.0f;        // fit residual, pixels
	float r2 = 0.0f;            // share of the picture movement the fit explains
	float low_texture = 0.0f;   // share of pictures where the background could not be matched
	// Could each value be told apart from the others in this movement? The delay needs a start or a stop (at a
	// steady speed a delay looks like an offset); the gears' play needs a turn-round on that axis. The scripted
	// moves always have both; ordinary movement (automatic calibration) often has neither, and then the value found
	// means nothing and the one in use is kept.
	bool delay_measured = false;
	bool delay_impossible = false; // the fit put it below VIDEO_DELAY_MIN (see there): not measured
	bool backlash_pan_measured = false;
	bool backlash_tilt_measured = false;
	std::string message; // plain-language result or reason for failure
};

class camera_calibrator {
public:
	float pan_speed = 3.0f;  // degrees / s during the scripted moves
	float tilt_speed = 1.5f; // degrees / s
	float width = 1920.0f;   // full picture width, pixels (for the message)
	// The video delay already known (s; < 0: none). When the movement cannot tell the delay (no clear start or stop),
	// the picture width is fitted with this delay instead of failing on a delay that wandered to the edge of the
	// range. (At the church a zoom was measured with a 99.97 % fit and thrown away for that, and the camera ran
	// 50 minutes on a picture width twice too wide.)
	float known_delay = -1.0f;

	// The scripted moves: wanted head speeds 't' seconds after the start; false once finished.
	bool script(double t, float &vpan, float &vtilt) const;
	double duration() const;

	void begin(double t_now);
	bool active() const { return started; }
	double started_at() const { return t0; }
	void end() { started = false; }
	// Head angle at plugin time t (degrees).
	void add_head(double t, float pan, float tilt);
	// Background shift between the previous picture and this one, pixels of the full-size picture (+ = right / down),
	// with the picture's arrival time and the match quality.
	void add_picture(double t_arrival, float dx, float dy, float conf);
	calib_result solve() const;

private:
	struct head_s
	{
		double t;
		float pan, tilt;
	};
	struct pic_s
	{
		double t;
		float dx, dy, conf;
	};
	bool started = false;
	double t0 = 0.0;
	std::vector<head_s> head;
	std::vector<pic_s> pics;
};

} // namespace x70
