#pragma once
// Takes the analysis work off OBS's video thread. The filter's video callback only copies the frame (a plain memory
// copy) and hands it here; this thread scales and converts it to the analysis picture (about 960 pixels wide, BGRX),
// measures how far the background slid since the previous picture (camera calibration, and the check that the picture
// follows the head), and offers the result back. The newest frame always wins: if the thread is still busy, the
// frame waiting before it is dropped.
//
// Before this, the scaling ran inside OBS's video thread; OBS reported 2.8 % of frames lagged in the 28 Nov stream.

#include <memory>
#include <vector>
#include <obs-module.h>
#include <util/threading.h>
#include <media-io/video-scaler.h>
#include "x70-global-motion.hpp"

class texture_object;

class frame_worker {
public:
	struct result
	{
		std::shared_ptr<texture_object> tex;
		double t = 0.0;             // arrival time of the frame, s
		bool gm_ok = false;         // background shift measured
		float dx = 0.0f, dy = 0.0f; // background shift since the previous picture, pixels of the full picture
		float conf = 0.0f;
		uint32_t width = 0, height = 0; // full picture
	};

	frame_worker();
	~frame_worker();
	// OBS's video thread: copy the frame and wake the worker. 'scale' = full width / analysis width.
	void submit(const struct obs_source_frame *frame, double t, float scale);
	// Main thread: the newest finished picture, if there is one since the last call.
	bool take(result &out);
	// Areas of the full picture to leave out of the background measurement (the presenter, the seats).
	void set_ignore(const std::vector<x70::gm_rect> &full_px_rects);
	float last_ms() const { return work_ms; }

private:
	static void *thread_main(void *);
	void loop();
	bool convert(const struct obs_source_frame *src, float scale, std::shared_ptr<texture_object> &tex);

	pthread_t thread;
	pthread_mutex_t mutex;
	pthread_cond_t cond;
	bool quit = false;
	// waiting frame (copied in OBS's thread)
	struct obs_source_frame *pending = nullptr;
	bool pending_new = false;
	double pending_t = 0.0;
	float pending_scale = 1.0f;
	struct obs_source_frame *work = nullptr; // the frame being worked on (swapped with 'pending')
	// output
	result out;
	bool out_new = false;
	std::vector<x70::gm_rect> ignore_full;
	// worker-only state
	video_scaler_t *scaler = nullptr;
	struct video_scale_info scaler_src = {}, scaler_dst = {};
	std::vector<uint8_t> scaled;
	x70::global_motion gm;
	int gm_w = 0, gm_h = 0;
	volatile float work_ms = 0.0f;
};
