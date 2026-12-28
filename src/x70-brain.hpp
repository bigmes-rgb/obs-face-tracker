#pragma once
// The tracking core ("brain") behind a fixed interface, so that a newer build of it can be loaded while OBS runs.
//
// OBS cannot unload or reload a plugin while it runs. So the plugin itself is a fixed shell (detector, follower, OBS
// filter, dock), and everything that decides how the camera moves lives in the brain: the presenter tracker, the stage
// estimator, the operator law, the calibration, the status words and the telemetry. The shell has a brain built in; a
// newer one can be downloaded and switched to during a service (x70-brain-host.hpp, x70-update.hpp). This is what OBS
// does itself for Lua script sources: fixed callbacks, and the code behind them swapped.
//
// Everything that crosses between the shell and a brain is declared here or in the headers included below
// (pt-det.hpp, x70-v2-types.hpp, x70-status.hpp, ptz-backend.hpp). A change to any of them is a new interface: raise
// X70_BRAIN_ABI. tests/test-x70-brain.cpp checks the sizes, so a change cannot slip through unnoticed. A brain of
// another X70_BRAIN_ABI is refused (it needs the full installer and an OBS restart).

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include "pt-det.hpp"
#include "ptz-backend.hpp"
#include "x70-status.hpp"
#include "x70-v2-types.hpp"

// 2 (Dec 2026): note() and ext() for the telemetry (who did what, next to the recording)
// 3 (27 Dec 2026): what a pt_det means has changed, not its size: the body points were given in the wrong order until
// then, and the clothing colours are counted another way. The core of one with the shell of the other would aim beside
// the presenter and not know them again.
#define X70_BRAIN_ABI 3
// The one symbol a brain library exports. Its number is the version of struct module below (unchanged since ABI 1),
// so a plugin of any ABI can read a brain's ABI and refuse one that does not fit.
#define X70_BRAIN_ENTRY "x70_brain_module_v1"

namespace x70brain {

// What the last tick did: for the filter's overlay, the flight recorder and the status line.
struct out_s
{
	bool active, found, calibrating, held;
	int held_reason; // 0 ours, 1 blocked, 2 joystick, 4 motors off, 5 preset, 6 not on air, 7 paused
	float subj_pan, subj_vpan, subj_vq, subj_head, body_deg;
	float cam_pan, cam_tilt, cam_vpan, cam_vtilt;
	float gm_dx, gm_conf;
	int pmode, tmode;                     // the operator law's pan and tilt modes
	float vpan, vtilt, err_pan, err_tilt; // the law's wanted speeds and errors, degrees (per second)
};

// The camera's geometry in use (0 = not calibrated).
struct geom_s
{
	float width, height, f_px, video_delay;
};

typedef std::function<bool(double t_from, double t_to, float &dx, float &dy)> cam_shift_fn;

// One filter's tracking: a presenter tracker and the X70 protocol-2 tracking that uses it.
class instance {
public:
	// ---- the presenter (see presenter-tracker.hpp for what each does)
	virtual void pt_options(bool manual, float lock_hold) = 0;
	virtual void pt_cam_shift(const cam_shift_fn &f) = 0;
	virtual void pt_reset() = 0;
	virtual void pt_update(const std::vector<pt_det> &dets, double t) = 0;
	virtual void pt_request_lock(float x, float y) = 0;
	virtual bool pt_predict(double t, float &x0, float &y0, float &x1, float &y1) const = 0;
	virtual void pt_velocity(float &vx, float &vy) const = 0;
	virtual bool pt_head_point(double t, float &x, float &y) const = 0;
	virtual bool pt_torso_x(double t, float &x) const = 0;
	virtual bool pt_pose(double t, float kp[PT_KP][3]) const = 0;
	virtual float pt_facing(double t) const = 0;
	virtual bool pt_arms_up(double t) const = 0;
	virtual bool pt_follow_wanted(float &x0, float &y0, float &x1, float &y1) const = 0;
	virtual void pt_follow_started() = 0;
	virtual bool pt_follow_update(double t, float x0, float y0, float x1, float y1, float score) = 0;
	virtual void pt_follow_reset() = 0;
	virtual bool pt_following() const = 0;
	virtual bool pt_follow_stop_wanted() = 0;
	virtual int pt_follow_starts() const = 0;
	virtual int pt_state() const = 0; // 0 nobody, 1 locked, 2 coasting, 3 lost
	virtual int pt_people() const = 0;
	virtual void pt_take_event(std::string &out) = 0;

	// ---- the X70 head, protocol 2 (see x70-v2.hpp)
	virtual void v2_set_session_dir(const std::string &dir) = 0;
	virtual void v2_apply(const x70v2_settings &s, uint32_t width, uint32_t height) = 0;
	virtual void v2_request_calibration() = 0;
	virtual void v2_frame(double t_arrival, bool ok, float dx, float dy, float conf) = 0;
	virtual bool v2_tick(double now, float second, ptz_backend *dev, bool source_on_air, bool head_cut,
			     bool following, bool paused, const x70v2_extra &extra, bool &save_calibration) = 0;
	virtual bool v2_camera_shift(double t_from, double t_to, float &dx, float &dy) const = 0;
	virtual void v2_get_status(x70::status &st, std::string &headline, std::string &detail,
				   std::string &calibration) const = 0;
	virtual void v2_status_text(std::string &out) const = 0;
	virtual void v2_calibration_text(std::string &out) const = 0;
	virtual void v2_settings(x70v2_settings &out) const = 0; // with the calibration in use
	virtual void v2_out(out_s &out) const = 0;
	virtual void v2_geom(geom_s &out) const = 0;
	virtual bool v2_solving() const = 0; // a calibration is being worked out (on its own thread)

	// ---- telemetry (ABI 2, see x70-telemetry.hpp)
	// Something the plugin saw that the tracking cannot see itself: what a person did (LOCK, pause, a setting changed,
	// the dock's buttons), what OBS did (a recording or a stream started, the scene on air changed), the tracking
	// switched to a newer build. 'who' is an x70::actor, t the plugin clock. Any thread. The tracking writes it into
	// the session's event log next to its own decisions, and into the subtitles of an OBS recording:
	//   what "recording-start" / "recording-file": detail = the video file's path (a new file: a split);
	//        "recording-continue": detail = "<t0> <paused seconds> <path>" (handed to a newer tracking mid-recording);
	//        "recording-stop", "recording-pause", "recording-resume".
	virtual void note(double t, int who, const char *what, const char *detail) = 0;
	// Room for a later plugin and tracking to agree on more without a new interface: false when this brain does not
	// know 'what'.
	virtual bool ext(const char *what, const std::string &in, std::string &out) = 0;

protected:
	~instance() = default; // destroyed by its module (module::destroy), never by the shell
};

// What a brain library offers: made and destroyed on its own side, so memory never crosses.
struct module
{
	int abi;          // X70_BRAIN_ABI it was built with
	int build;        // the build number (the release's "x70-<build>"; 0 for a local build)
	const char *name; // "build <n>", for people
	instance *(*create)();
	void (*destroy)(instance *);
};

typedef const module *(*entry_fn)();

// The brain compiled into the plugin itself (x70-brain-core.cpp).
const module *builtin();

} // namespace x70brain
