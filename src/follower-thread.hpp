#pragma once
// Runs the body follower (NanoTrack) on its own thread, on the newest picture each time it is free, so the video
// and the detector never wait for it. Pictures and boxes are in full-size picture pixels.
// With the pose model (set_pose), the boxes are put where the body is (pose-anchor.hpp), and pictures are taken 15 times
// a second instead of 30: measured on service footage, that is far steadier than 30 bare boxes a second. Fewer on
// a PC on which they take long (work-pace.hpp).
// Between two of those, a second small thread carries the body's place to every new picture (body-carry.hpp), so that what
// the camera is steered by is as new as the picture, not as old as the last pose.
// The same scene may also come over another cable, earlier: the programme picture, while the camera followed on is on
// air (see_programme). Then the place is carried on to those pictures, which are newer than the camera's own newest.

#include <atomic>
#include <deque>
#include <memory>
#include <string>
#include <vector>
#include <util/threading.h>
#include "body-carry.hpp"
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
		int ms;       // how long the follower took
		bool carried; // from the last pose to this picture, not the follower's own
	};

	follower_thread();
	~follower_thread();

	void set_models(const std::string &bp, const std::string &bb, const std::string &hp, const std::string &hb);
	// The body pose model as well; empty names: without it. Takes effect at the next start on a box.
	void set_pose(const std::string &param, const std::string &bin);
	bool model_error() const { return model_bad; }

	// Hand over a new picture if the follower is free (returns false if it is still busy with the last one).
	bool offer(const std::shared_ptr<texture_object> &tex, double t);
	// The newest picture, whether the follower is free or not (the same one again does nothing): the body's place is
	// carried to it. Returns at once. width: the full picture's.
	void see(const std::shared_ptr<texture_object> &tex, double t, int width);
	// A programme picture that shows the camera's own shot, grey: the part 'at' of it. t: when the camera's own feed shows
	// this moment (most likely it has not yet); since: names the shot, another number after each cut; width: the full
	// width of the own feed's picture, in whose pixels the places are. Returns at once.
	void see_programme(std::vector<uint8_t> &&grey, const x70::small_part &at, double t, double since, int width);
	// The same, but the body is looked for in it at once, on the caller's thread: a tenth of a millisecond or two. True:
	// there it is. The very place the small thread would have found, only some hundredths of a second sooner; who takes
	// the results gets it as ever. False: not found, or one of the other threads is at it (then the small thread does it).
	bool find_in_programme(std::vector<uint8_t> &&grey, const x70::small_part &at, double t, double since,
			       int width, result_s &r);
	// Which part of one is wanted, at.full_w x at.full_h small pixels being the whole: around where the body was last. False:
	// none (nobody followed, or not known where). Returns at once.
	bool programme_part(double t, int width, x70::small_part &at);
	// Start (again) on this box in this picture. Done before the next picture is followed.
	void anchor(const std::shared_ptr<texture_object> &tex, double t, float x0, float y0, float x1, float y1);
	void stop_following();
	bool following() const { return is_following; }
	// Results since the last call, oldest first (none when they cannot be had without waiting: then at the next call).
	void take(std::vector<result_s> &out);

private:
	static void *thread_main(void *);
	static void *carry_main(void *);
	void loop();
	void carry_loop();
	// The follower's result with the pose kp of the same picture (pixels of the full picture): from now on that place is
	// carried to the newer pictures; 'newest' is where it is in the newest one. False when it cannot be.
	bool carry_from(const result_s &r, const float kp[PT_KP][3], int at_run, result_s &newest,
			body_carry::area_s &area);
	bool in_programme(std::vector<uint8_t> &&grey, const x70::small_part &at, double t, double since, int width,
			  int at_run, result_s &r, body_carry::area_s &area); // (with 'carry_mutex' held)
	bool carried_place(const body_carry &c, result_s &r) const;           // (the same)
	void carry_for(int at_run);                                           // (the same)
	// (with 'mutex' held: a programme picture for the small thread; the oldest goes when there are too many)
	void wait_in_line(std::vector<uint8_t> &&grey, const x70::small_part &at, double t, double since, int width);
	void not_too_many();
	void hand_over(const result_s &r, int at_run);        // (with 'mutex' held)
	void was_at(const body_carry::area_s &a, int at_run); // (the same)

	pthread_t thread, carry_thread;
	pthread_mutex_t mutex;
	pthread_cond_t cond;
	bool quit = false;
	body_follower *bf;
	std::string model[4], pose_model[2];
	std::atomic<bool> model_bad{false}, is_following{false};
	bool model_changed = false, pose_changed = false, pose_ok = false;
	double taken_t = 0.0; // the last picture taken
	float run_ms = 0.0f;  // what a picture takes, averaged
	follow_pace pictures; // when the next picture is due
	std::shared_ptr<texture_object> frame;
	double frame_t = 0.0;
	bool frame_new = false;
	std::shared_ptr<texture_object> anchor_tex;
	double anchor_t = 0.0;
	float anchor_box[4] = {0, 0, 0, 0};
	bool anchor_new = false, stop_req = false, busy = false;
	std::vector<result_s> results;
	struct seen_s
	{
		std::shared_ptr<texture_object> tex; // one of the camera's own, or
		std::vector<uint8_t> grey;           // one of the programme
		x70::small_part at;
		double t, since;
		int width;
	};
	std::deque<seen_s> seen; // pictures the carrying has not done yet
	double seen_t = 0.0, seen_prog_t = 0.0;
	int prog_waiting = 0; // programme pictures among them, and the one in hand
	pthread_cond_t seen_cond;
	int run = 0;              // counts the starts and stops: a place carried from before one is not handed over
	int handed_run = -1;      // (the newest place handed over,
	double handed_t = 0.0;    // and in which run)
	body_carry::area_s where; // the newest place, and how fast it goes: there the next programme picture is wanted

	// The carrying, under a lock of its own, which is never held together with 'mutex'.
	pthread_mutex_t carry_mutex;
	body_carry carry, carry_prog; // to the camera's own pictures, and to the programme's
	double prog_since = 0.0;
	int carry_run = 0;
	float carry_w = 0.0f, carry_h = 0.0f, carry_score = 0.0f; // the follower's box at the last pose
};
