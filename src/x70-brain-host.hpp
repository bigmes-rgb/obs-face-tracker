#pragma once
// The plugin's side of the tracking core (x70-brain.hpp): which brain is in use, and the two handles the filters hold
// instead of the tracking classes themselves. The handles have the same member names as presenter_tracker and
// x70v2_state, so the filter code reads as before.
//
// Switching brains while OBS runs:
//  - load_library() checks a brain library (its interface number, its build) and makes it current;
//  - each filter switches at the start of its next video tick (handle::maybe_swap), on OBS's video thread, which is
//    also where the detector results, the follower and the X70 tick come in. Calls from other threads (the dock, the
//    LOCK button and hotkey, the filter's settings) take the handle's lock, and so does the switch;
//  - what the new brain needs is handed over: the settings and the calibration in use, the session folder, and a LOCK
//    on wherever the presenter was, so it locks on the same person at its first look. Tracking pauses for about one
//    detector look;
//  - a brain that was switched away from stays loaded until OBS quits: nothing can be left pointing into code that is
//    gone (the hazard of unloading, see Microsoft's DLL best practices). A few MB per update.

#include <mutex>
#include <string>
#include "x70-brain.hpp"
#include "x70-framing-law.hpp"
#include "x70-stage-estimator.hpp"

namespace x70brain {

// ---- which brain is in use
const module *current();
int generation(); // changes each time another brain becomes current
// Load a brain library and make it current if it fits (same X70_BRAIN_ABI, a newer build than the one in use, or
// 'force'). False with the reason in 'message' otherwise.
bool load_library(const std::string &path, std::string &message, bool force = false);
// Once, at start: the newest brain already downloaded, if it is newer than the plugin's own, and if OBS closed
// cleanly the last time it ran with it (see load_build()). Otherwise the plugin's own brain, and start_note() says why.
void load_newest_installed();
// Load a downloaded build (library_dir()/library_name(build)) as load_library() does, with a guard against a build
// that brings OBS down: a file 'running-<build>' in library_dir() is written before the build is loaded, and removed
// when the plugin unloads cleanly (clean_exit()). One still there at the next start means that OBS crashed, or was
// ended from Task Manager, while that build ran: load_newest_installed() then does not use it.
bool load_build(int build, std::string &message);
// That build's 'running-<build>' file is there from an earlier OBS run (not written by this one).
bool left_running(int build);
// Why a downloaded build was not used at start ("" when nothing was left out).
std::string start_note();
// The plugin unloads cleanly (obs_module_unload): the 'running-<build>' files this run wrote go.
void clean_exit();
// Where downloaded brains are kept, and how they are named: x70-brain-<build>-<platform>-abi<N><suffix>.
std::string library_dir();
const char *platform_name();  // windows-x64, macos-universal, linux-x86_64
const char *library_suffix(); // .dll, .dylib, .so
std::string library_name(int build);

// ---- the presenter (the face tracker manager holds one)
class handle {
public:
	handle();
	~handle();
	handle(const handle &) = delete;
	handle &operator=(const handle &) = delete;

	// settings the manager writes before each update (as presenter_tracker's fields)
	bool manual = false;
	float lock_hold = 10.0f;
	void set_cam_shift(const cam_shift_fn &f);

	void reset();
	void update(const std::vector<pt_det> &dets, double t);
	void request_lock(float x, float y);
	bool predict(double t, float &x0, float &y0, float &x1, float &y1) const;
	void velocity(float &vx, float &vy) const;
	bool head_point(double t, float &x, float &y) const;
	bool torso_x(double t, float &x) const;
	bool pose(double t, float kp[PT_KP][3]) const;
	float facing(double t) const;
	bool arms_up(double t) const;
	bool follow_wanted(float &x0, float &y0, float &x1, float &y1) const;
	void follow_started();
	bool follow_update(double t, float x0, float y0, float x1, float y1, float score);
	void follow_reset();
	bool following() const;
	bool follow_stop_wanted();
	int follow_starts() const;
	int state() const;
	int people() const;
	std::string take_event();

	// Video thread, at the start of each tick: switch to the current brain if it changed. 'now' is OBS's clock (s).
	// True when it switched (the X70 handle then hands its part over).
	bool maybe_swap(double now);
	const module *brain() const { return mod; }

	instance *inst = nullptr;
	mutable std::mutex mtx; // calls from other threads than OBS's video thread, and the switch

private:
	const module *mod = nullptr;
	int gen = -1;
	cam_shift_fn shift;
	int follow_starts_before = 0; // the follower restarts counted by earlier brains (the count keeps running)
	friend class v2_handle;
};

// ---- the X70 head, protocol 2 (the PTZ filter holds one, next to its manager's presenter handle)
class v2_handle {
public:
	explicit v2_handle(handle &presenter);

	// copies of what the brain has, refreshed after each call that changes them
	x70v2_settings set;
	x70::camera_geometry geom;
	struct out_s
	{
		bool active = false, found = false, calibrating = false, held = false;
		int held_reason = 0;
		float subj_pan = 0, subj_vpan = 0, subj_vq = 0, subj_head = 0, body_deg = 0;
		float cam_pan = 0, cam_tilt = 0, cam_vpan = 0, cam_vtilt = 0;
		float gm_dx = 0, gm_conf = 0;
		struct
		{
			x70::pan_mode pmode = x70::pan_mode::rest;
			x70::tilt_mode tmode = x70::tilt_mode::rest;
			float vpan = 0, vtilt = 0, err_pan = 0, err_tilt = 0;
		} law;
	} out;

	// set by the filter (handed to the brain at its next tick)
	bool want_calibration = false;
	bool source_on_air = true;
	std::string session_dir;

	void apply(const x70v2_settings &s, uint32_t width, uint32_t height);
	void frame(double t_arrival, bool ok, float dx, float dy, float conf);
	bool tick(double now, float second, ptz_backend *dev, handle &pt, bool head_cut, bool following, bool paused,
		  const x70v2_extra &extra, bool &save_calibration);
	bool camera_shift(double t_from, double t_to, float &dx, float &dy) const;
	void get_status(x70::status &st, std::string &headline, std::string &detail, std::string &calibration) const;
	std::string status_text() const;
	std::string calibration_text() const;
	// the smooth shot: where the picture that came in at t should look (x70-shot-desk.hpp); false: not known, or a
	// tracking core from before it
	// spot: him found in that very picture, as {from, dx, dy} (x70-shot-desk.hpp), or nullptr; an older core does not
	// read it
	bool shot(double t, float margin, float weight, float &x, float &y, const double *spot = nullptr);
	// where the middle of the presenter's face belongs in the camera's picture, shares from the top left
	bool belongs(float &x, float &y);
	// The answer to the last Calibrate press: n counts the answers (to tell a new one), ok whether it measured, why in
	// plain words. False from a tracking core that does not give it (an older build).
	bool calibration_answer(int &n, bool &ok, std::string &why) const;
	// Someone says an axis (0 pan, 1 tilt) turns the right way: its reversed warning goes. quiet: from the stored
	// settings, not a press. False from an older tracking core.
	bool direction_fine(int axis, bool quiet);
	bool calibrated() const { return geom.valid(); }
	bool solving() const { return h.inst->v2_solving(); }
	// Telemetry: what a person, OBS or the plugin did (x70-brain.hpp note()). Any thread, but never while holding the
	// presenter handle's lock.
	void note(double t, int who, const char *what, const std::string &detail);
	// Whether the filter is switched on in OBS: the tracking holds while it is off and says "Tracking is off" to every
	// place (the dock, the X70 Head window, the phone pages). Call on every tick (a newer brain starts as "on").
	void set_filter_on(bool on);
	// OBS's recording (what: "recording-start", "-file", "-stop", "-pause", "-resume"; path: the video file): noted,
	// and kept, so that a newer tracking carries the recording's subtitles on. Any thread (as note()).
	void recording_note(double t, const char *what, const std::string &path);

	// The presenter handle just switched brains: give the new one this filter's part.
	void handed_over();

private:
	handle &h;
	const instance *seen = nullptr; // the brain this filter's part was last handed to
	bool applied = false;
	uint32_t width = 1920, height = 1080;
	std::string dir_sent;
	struct recording_s
	{
		bool on = false;
		double t0 = 0.0, paused = 0.0, paused_at = -1.0;
		std::string path;
	} recording;
	std::mutex rec_mtx;
	double last_now = 0.0; // the last tick's time
	void sync();           // the presenter handle switched brains since: hand over first
	void refresh();
};

} // namespace x70brain
