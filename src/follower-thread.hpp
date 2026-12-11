#pragma once
// Runs the body follower (NanoTrack) on its own thread, on the newest picture each time it is free, so the video
// and the detector never wait for it. Pictures and boxes are in full-size picture pixels.

#include <memory>
#include <string>
#include <vector>
#include <util/threading.h>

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
	std::string model[4];
	bool model_changed = false, model_bad = false;
	std::shared_ptr<texture_object> frame;
	double frame_t = 0.0;
	bool frame_new = false;
	std::shared_ptr<texture_object> anchor_tex;
	double anchor_t = 0.0;
	float anchor_box[4] = {0, 0, 0, 0};
	bool anchor_new = false, stop_req = false, busy = false, is_following = false;
	std::vector<result_s> results;
};
