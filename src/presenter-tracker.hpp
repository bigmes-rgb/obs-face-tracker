#pragma once
// Presenter lock: follows ONE person through a stream of person detections.
//
// The detector reports every person it sees, several times per second, each with a box, a confidence and a small
// colour signature of their clothing. This class keeps a track of EVERY person (the way professional multi-person
// trackers do), and one of the tracks is the presenter:
//  - each track has its own motion model, so when somebody walks in front of the presenter the detection belongs to
//    that person's track and the presenter's track simply waits behind it;
//  - a detection continues the track it fits best: where that person could have moved to, about the same size, and
//    similar clothing. The presenter's clothing is remembered from several sides, so turning does not break the lock;
//  - a new person only counts after being seen several times in a row;
//  - if the presenter is lost, the camera holds. The same person is taken back when they reappear.
// The presenter is chosen automatically (the biggest person) or by the operator (request_lock).
// No dependency on OBS or on the detector, so it can be tested on its own.

#include <functional>
#include <string>
#include <vector>
#include "pt-det.hpp"

class presenter_tracker {
public:
	enum state_e {
		st_search = 0, // nobody locked
		st_locked,     // following, confirmed by the latest detection
		st_coast,      // following on prediction, not seen for a moment
		st_lost,       // not seen for too long: holding
	};

	// settings
	float conf_new = 0.45f; // confidence needed to start a track
	float conf_keep =
		0.30f; // confidence that is enough to continue a track (0.15 to 0.29 were furniture in the logs)
	float lock_hold = 10.0f; // s. Automatic mode: how long a lost presenter keeps the lock
	float coast_time = 1.0f; // s. How long to keep predicting without a detection
	int confirm_hits = 3;    // detections in a row before a person counts
	bool manual = false;     // true: only the operator chooses the presenter, and the lock is never given away
	// The analysed picture's size, pixels, so that a box the picture's edge cuts is known for one (0: not known; then
	// only the top and left edges are recognised)
	float pic_w = 0.0f, pic_h = 0.0f;
	// LOCKs answered so far, and whether the latest found somebody (for the head's pages: x70-v2.cpp)
	int lock_answers = 0;
	bool lock_found = false;

	presenter_tracker() { reset(); }
	void reset();

	// Feed one detector result. t = time the analysed picture was taken, in seconds.
	void update(const std::vector<pt_det> &dets, double t);

	// Operator: make the person nearest to this point of the picture the presenter (at the next update).
	void request_lock(float x, float y);

	// Where the presenter is at time t. Returns false when there is nobody to follow (camera should hold).
	bool predict(double t, float &x0, float &y0, float &x1, float &y1) const;
	// How fast the presenter is moving across the picture, pixels per second (0 when nobody is being followed).
	// Sideways, the speed of the body core (shoulders and hips) when it is known: arms do not count as moving.
	void velocity(float &vx, float &vy) const;

	// Where the presenter's head is at time t, from the body pose. False when the pose is not known (use the top of
	// the box instead).
	bool head_point(double t, float &x, float &y) const;
	// Where the middle of the presenter's torso (shoulders and hips) is, left to right, at time t. This is what the
	// camera follows sideways: measured on service footage, it moves the camera a third less often than the head,
	// because a lean or a gesture moves the head and arms but not the hips. False when not known.
	bool torso_x(double t, float &x) const;
	// The presenter's body points at time t (x, y, confidence), for drawing. False when not known.
	bool pose(double t, float kp[PT_KP][3]) const;
	// Which way the presenter faces: -1 = fully to the left of the picture, 0 = towards or away from the camera,
	// +1 = fully to the right. 0 when not known.
	float facing(double t) const;
	// True while a hand is held above the head (the box around the body is then taller than the person).
	bool arms_up(double t) const;

	// ---- The follower (a small tracker run on every frame between detector looks).
	// After a look: should the follower be (re)started, and on which box (the presenter as found in that look's
	// picture)? False when it is following well, or when there is nobody to follow.
	bool follow_wanted(float &x0, float &y0, float &x1, float &y1) const;
	// The follower was started on the box follow_wanted gave, in the picture of the last look.
	void follow_started();
	// One follower result: the presenter's box in the picture taken at time t. Returns false when it does not fit
	// what is known (a jump), which makes follow_wanted ask for a restart at the next look.
	bool follow_update(double t, float x0, float y0, float x1, float y1, float score);
	// Stop using the follower (the presenter is driven by the detector alone again).
	void follow_reset();
	// True while the follower moves the presenter between looks.
	bool following() const;
	// Should the follower be stopped (nobody to follow, or it is on someone else)? Cleared when read.
	bool follow_stop_wanted();
	int follow_starts() const { return n_follow_starts; }
	// How many times the follower slipped off the person for a moment and was not followed (for the logs).
	int follow_slips() const { return n_follow_slips; }

	// ---- Measurements for the stage estimator (X70 protocol 2): each time a picture gave the presenter's place, the
	// raw numbers from that picture (not filtered here: the stage estimator filters them in the head's angles).
	struct measurement
	{
		double t;     // when that picture arrived
		float x;      // the visible middle of the body (body core + mid_off), or the box middle without a pose
		float y_head; // middle of the face (from the pose), or a head's height below the box top
		float body_h; // box height
		bool precise; // from the per-frame follower
		float crown = 0.0f; // from the top of the body box (the crown of the head) down to y_head
	};
	// Measurements since the last call, oldest first.
	void take_measurements(std::vector<measurement> &out);
	// Optional: how far the picture content moved because the camera turned between two times (pixels, + = right /
	// down). With it, every track is moved along as the camera turns, so that following people across a pan matches
	// detections to the right person (the tracks then hold stage positions in the newest picture's pixels).
	std::function<bool(double t_from, double t_to, float &dx, float &dy)> cam_shift;

	state_e state() const;
	int people() const; // confirmed people in view
	// One line for the log each time something worth knowing happened; empty otherwise.
	std::string take_event();

private:
	struct axis_s
	{
		float p, v;       // position, speed
		float pp, pv, vv; // covariance
	};
	struct track_s
	{
		int id;
		axis_s cx, top; // centre x and top edge of the box
		float w, h;
		double t_state; // time the filter state refers to
		double t_seen;  // time of the last detection
		int hits;       // detections in a row at the start
		bool confirmed;
		float sig[PT_GALLERY][PT_SIG];
		int n_sig;
		int next_sig;
		// body pose, stored relative to the box so that it moves with the prediction
		float kp[PT_KP]
			[3]; // x as a share of the box width from its centre, y as a share of the height from its top
		double t_kp; // when the pose was last seen (0 = never)
		float head_x, head_y;
		bool has_head;
		float face_dir;
		float tor_x; // torso middle, as a share of the box width from its centre
		bool has_tor;
		// The body core: middle of the shoulders and hips, in picture pixels, with its own speed. The box
		// stretches when an arm goes out, which moved the box centre and gave it a speed the person did not
		// have; the core does not move with the arms. Aim, speed and look-ahead come from it when known.
		axis_s core;
		bool has_core;
		double t_core; // when the core was last measured
		float hip_off; // hips' middle minus shoulders' middle, px (smoothed)
		bool has_hip_off;
		// Where people see him in the picture, less the body core, px: the middle between his head and his hips,
		// averaged over MID_TAU. He stands turned to one side for most of a sermon, and the model's shoulders are
		// then off to the side of what one sees. (27 Dec 2026: the core was 3 % of the width beside the middle of
		// his box for the whole message, 99 % of the time to the same side, and he stood that much off the middle.)
		float mid_off;
		bool has_mid_off;
		double t_mid; // when it was last measured
		// follower
		bool fol;     // positions between looks come from the follower
		double t_fol; // its last result
		struct fh_s
		{
			double t;
			float cx, top;
		};
		std::vector<fh_s> fh; // its recent boxes (centre and top), to compare with looks of older pictures
		float off_cx, off_top, off_core; // detector box centre / top and body core, less the follower's box
		float core_err = 0.0f;           // ... what was left of the last look's disagreement with off_core
		bool off_ok, core_off_ok;
		int disagree; // looks in a row that put the presenter elsewhere than the follower
		bool hands_up;
		// Manual: whether this person may be taken for a lost presenter (update, step 3)
		int with_pr;   // the presenter this person was seen together with (then it is not him), 0 = none
		int with_n;    // ... in how many looks
		int with_sure; // ... and in how many of them beside him for certain (SURE_LOOKS)
		float with_sig[PT_SIG]; // ... and what this person wore then
		bool has_with_sig;
		double t_met; // when this person was last where the presenter is followed, or was last seen for certain
		float own_cx, own_top; // the presenter: that place
		double t_own;          // ... and when that was
		// ... somebody has been there since, or a look has missed them: perhaps it is not the presenter who is
		// followed, and their clothing is not learned until a look is sure of them (SIM_SURE) with nobody there, or
		// CROSS_S have passed since (t_doubt) with nobody in view who could be them instead
		bool doubt;
		double t_doubt;
		float changed; // looks in a row: how much more this track shows the presenter's clothing than that
		float swapped; // ... and how much more than who is followed as the presenter does
		// Born on this person's body (0: on nobody's): perhaps only their second box, until APART_LOOKS looks have found
		// the two as two bodies
		int part_of, apart;
		int pr_like;  // looks in a row in which this person's clothing matched the presenter's (SIM_STRONG)
		float pr_sim; // ... how well it did in the last of them
		float seen_cx, seen_top; // box centre and top where a look last saw this person
		float born_cx, born_top; // ... and where this person was first seen
		double t_born;
	};
	static void ax_init(axis_s &a, float p, float r);
	static void ax_predict(axis_s &a, float dt, float q);
	static void ax_update(axis_s &a, float z, float r);
	static float similarity(const float *a, const float *b);
	static float track_similarity(const track_s &tr, const pt_det &d);

	std::vector<track_s> tracks;
	std::vector<measurement> meas_q;
	bool camera_moved(double t_from, double t_to, float &dx, float &dy) const; // 0, 0 and false when not known
	void shift_for_camera(track_s &tr, double t_from, double t_to);
	static float head_size(const track_s &tr);
	// the presenter as found in the last look's picture (to start the follower on)
	bool look_found = false;
	float look_box[4] = {0, 0, 0, 0};
	double look_t = 0.0;       // that picture's time
	bool look_core_ok = false; // the body core the pose model found in it (picture pixels)
	float look_core = 0.0f;
	bool fol_bad = false, fol_stop = false;
	// The follower slipped off the body for a moment (onto a waving arm): its results are left out from fol_slip_t
	// until it is back where the person is, and the track goes on from its prediction and the looks meanwhile.
	bool fol_slip = false;
	double fol_slip_t = 0.0;
	float fol_last_x = 0.0f; // the follower's previous box middle (taken or not) and its time (0: none yet)
	double fol_last_t = 0.0;
	int n_follow_slips = 0;
	int n_follow_starts = 0;
	static bool fol_at(const track_s &tr, double t, float &cx, float &top);
	int next_id;
	int presenter_id; // 0 = nobody
	bool lost_reported;
	bool have_request;
	float req_x, req_y;
	std::string event;

	track_s *presenter();
	const track_s *presenter() const;
	// The looks, not the clock, say whether he is seen (see state()).
	double t_look = 0.0;                        // picture time of the newest look
	int misses = 0;                             // looks in a row that did not find the presenter
	bool odd_clothes = false;                   // the last look's clothing on the presenter was clearly not theirs
	int misses_id = 0;                          // ... counted for this presenter
	static constexpr double LOOK_STALL_S = 2.0; // no look back for this long after coast_time: lost all the same
	bool lost_now(const track_s &pr) const;
	void start_track(const pt_det &d, double t);
	bool somebody_else(const track_s &o) const;
	void seen_with_him(track_s &o, float his_sim, bool sure, const pt_det &d);
	void wears_now(track_s &tr, const std::vector<pt_det> &dets);
	bool on_another(const pt_det &d, int skip) const;
	void say(const char *what, const track_s *tr);
};
