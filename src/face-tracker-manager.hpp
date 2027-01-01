#pragma once

#include <deque>
#include <string>
#include "face-tracker-base.h"
#include "x70-brain-host.hpp"
#include "flight-recorder.hpp"
#include "x70-live-pictures.hpp"
#include "x70-late-pictures.hpp"
#include "follower-thread.hpp"

class face_tracker_manager {
public:
	enum detector_engine_e {
		engine_dlib_hog = 0,
		engine_dlib_cnn = 1,
		engine_person = 2, // whole-body detection with a presenter lock (needs WITH_NCNN)
		engine_uninitialized = -1,
	};

	struct tracker_rect_s
	{
		rect_s rect;
		rectf_s crop_rect;
		std::vector<pointf_s> landmark;
	};

	struct tracker_inst_s
	{
		class face_tracker_base *tracker;
		rect_s rect;
		rectf_s crop_tracker; // crop corresponding to current processing image
		rectf_s crop_rect;    // crop corresponding to rect
		std::vector<pointf_s> landmark;
		float att;
		float score_first;
		enum tracker_state_e {
			tracker_state_init = 0,
			tracker_state_reset_texture, // texture has been set, position is not set.
			tracker_state_constructing, // texture and positions have been set, starting to construct correlation_tracker.
			tracker_state_first_track, // correlation_tracker has been prepared, running 1st tracking
			tracker_state_available,   // 1st tracking was done, `rect` is available, can accept next frame.
			tracker_state_ending,
		} state;
		int tick_cnt;
	};

public: // properties
	float upsize_l, upsize_r, upsize_t, upsize_b;
	volatile float scale;
	volatile bool reset_requested;
	float tracking_threshold;
	enum detector_engine_e detector_engine = engine_uninitialized;
	std::string detector_dlib_hog_model;
	std::string detector_dlib_cnn_model;
	int detector_crop_l, detector_crop_r, detector_crop_t, detector_crop_b;
	bool detector_upsample = false;
	float detect_interval = 1.0f; // seconds between detector runs
	float lock_hold = 6.0f;       // seconds to stay on the current target while the detector cannot confirm it
	uint64_t target_confirmed_ns = 0;
	int diag_target_state = 0;
	// person engine
	std::string person_model;     // "tiny" (accurate) or "nano" (fast)
	float person_interval = 0.1f; // seconds between detector runs
	bool follow_manual = false;   // only the operator chooses who is followed
	// what the presenter tracker said after its latest look ("locked by the operator", ...), for the answer to LOCK
	// (follow-state.hpp); read and cleared on OBS's video thread, like the looks themselves
	std::string presenter_said;
	x70brain::handle presenter;      // the presenter tracker, in the tracking core in use (x70-brain-host.hpp)
	double presenter_det_time = 0.0; // when the picture now in the detector was taken
	float presenter_vx = 0.0f, presenter_vy = 0.0f; // presenter's speed across the picture, px/s
	flight_recorder rec;                            // writes down pictures and numbers while a recording is running
	live_pictures live;                             // one small picture a second for the owner's server
	int look_count = 0;                             // looks taken since the plugin started
	float look_latency = 0.0f; // how old the knowledge of where the person is, on average, s (0 = not measured)
	double look_last_s = 0.0;
	bool pose_on = true; // find the presenter's head, shoulders and limbs
	// The follower: NanoTrack on every frame between looks, so the camera knows where the presenter is now.
	bool follow_on = true;
	follower_thread *follow = nullptr;
	bool follow_pose = false;                // it has been given the pose model
	std::shared_ptr<texture_object> det_tex; // the picture now (or last) in the detector, to start the follower on
	double det_tex_t = 0.0;
	work_pace shares;           // how much of a processor thread the detector may take (work-pace.hpp)
	look_pace pace;             // ... and when it may take all of it
	double look_start_s = -1e9; // when the last look began
	const texture_object *follow_offered = nullptr;
	double follow_last_t = 0.0; // picture time of the follower's latest result
	x70::late_pictures late;    // OBS's own count of pictures shown late ...
	double taken_t =
		0.0; // the newest place the tracker took from the follower (0: none, or the last was refused) ...
	float taken_x = 0.0f, taken_y = 0.0f;                          // ... and where: the middle of the box, its top
	double carry_again = 0.0;                                      // ... and until when nothing is carried for that
	float follow_latency = 0.0f;                                   // how old its knowledge is on average, s
	float det_latency = 0.0f;                                      // the same for the detector's looks
	int follow_results = 0, follow_ms_sum = 0, follow_rejects = 0; // since the last minute line
	bool head_off_top = false; // the body runs off the top of the picture: the head is at the edge or out of sight
	bool pose_known = false;   // the framing point comes from the body pose right now
	float presenter_head = 0.0f;              // size of the presenter's head, px
	float presenter_facing = 0.0f;            // -1 = facing left, 0 = towards the camera, +1 = facing right
	bool camera_speed_known = false;          // the camera's own movement was measured from the background
	float camera_vx = 0.0f, camera_vy = 0.0f; // how fast the camera sweeps the picture, px/s (+ = right / down)
	static bool person_engine_available();
	char *landmark_detection_data;

public: // realtime status
	rectf_s crop_cur;
	int tick_cnt;

public: // results
	std::vector<rect_s> detect_rects;
	std::vector<tracker_rect_s> tracker_rects;

public: /* not sure they are necessary to be public */
	class face_detector_base *detect;
	int detect_tick;

	// TODO: Just have two pairs
	std::deque<struct tracker_inst_s> trackers;
	std::deque<struct tracker_inst_s> trackers_idlepool;

private:
	int next_tick_stage_to_detector;
	bool detector_in_progress;
	// diagnostics written to the OBS log
	int diag_last_faces = -1;
	int diag_last_tick = 0;
	uint64_t diag_detect_start_ns = 0;

public:
	face_tracker_manager();
	virtual ~face_tracker_manager();
	void tick(float second);
	void post_render();
	void update(obs_data_t *settings);
	// A picture of the programme while it shows this camera's own shot (follower_thread::see_programme), which comes
	// sooner than the camera's own feed. Is the one that shows moment t of use, and which part of it
	// (follower_thread::programme_part)? Then see_programme() with that part. (OBS's video thread.)
	bool wants_programme(double t, x70::small_part &at);
	void see_programme(std::vector<uint8_t> &&grey, const x70::small_part &at, double t, double since);
	// The same, and they are looked for in it at once (follower_thread::find_in_programme). True: found, and by how much
	// they have moved (pixels of the camera's own picture, + right, + down) since the picture of time 'from', the newest
	// place the tracker itself has taken: what it holds against a place, it holds against this one too.
	bool find_in_programme(std::vector<uint8_t> &&grey, const x70::small_part &at, double t, double since,
			       double &from, float &dx, float &dy);

	static void get_properties(obs_properties_t *);
	static void get_defaults(obs_data_t *settings);

protected:
	virtual std::shared_ptr<texture_object> get_cvtex() = 0;

private:
	inline void retire_tracker(int ix);
	inline bool is_low_confident(const tracker_inst_s &t, float th1);
	void remove_duplicated_tracker();
	void attenuate_tracker();
	void copy_detector_to_tracker();
	void stage_to_detector();
	void stage_to_follower();
	int stage_surface_to_tracker(struct tracker_inst_s &t);
	void stage_to_trackers();
};
