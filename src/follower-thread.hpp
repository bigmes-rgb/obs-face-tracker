#pragma once
// Runs the body follower (NanoTrack) on its own thread, on the newest picture each time it is free, so the video
// and the detector never wait for it. Pictures and boxes are in full-size picture pixels.
// With the pose model (set_pose), the boxes are put where the body is (pose-anchor.hpp), and pictures are taken 15 times
// a second instead of 30: measured on service footage, that is far steadier than 30 bare boxes a second. Fewer on
// a PC on which they take long (work-pace.hpp).

#include <memory>
#include <string>
#include <vector>
#include <util/threading.h>
#include "work-pace.hpp"

class texture_object;
class body_follower;

class follower_thread {
public:
	struct result_s
	{
		double t; // when the picture was taken, s
		float x0, y0, x1, y1;
		float score;
		int ms; // how long the follower took
	};

	follower_thread();
	~follower_thread();

	void set_models(const std::string &bp, const std::string &bb, const std::string &hp, const std::string &hb);
	// The body pose model as well; empty names: without it. Takes effect at the next start on a box.
	void set_pose(const std::string &param, const std::string &bin);
	bool model_error();

	// Hand over a new picture if the follower is free (returns false if it is still busy with the last one).
	bool offer(const std::shared_ptr<texture_object> &tex, double t);
	// Start (again) on this box in this picture. Done before the next picture is followed.
	void anchor(const std::shared_ptr<texture_object> &tex, double t, float x0, float y0, float x1, float y1);
	void stop_following();
	bool following();
	// Results since the last call, oldest first.
	void take(std::vector<result_s> &out);

private:
	static void *thread_main(void *);
	void loop();

	pthread_t thread;
	pthread_mutex_t mutex;
	pthread_cond_t cond;
	bool quit = false;
	body_follower *bf;
	std::string model[4], pose_model[2];
	bool model_changed = false, model_bad = false, pose_changed = false, pose_ok = false;
	double taken_t = 0.0; // the last picture taken
	float run_ms = 0.0f;  // what a picture takes, averaged
	paced pictures;       // when the next picture is due
	std::shared_ptr<texture_object> frame;
	double frame_t = 0.0;
	bool frame_new = false;
	std::shared_ptr<texture_object> anchor_tex;
	double anchor_t = 0.0;
	float anchor_box[4] = {0, 0, 0, 0};
	bool anchor_new = false, stop_req = false, busy = false, is_following = false;
	std::vector<result_s> results;
};
