#pragma once
// The smooth shot's desk in the tracking core: collects where he was and where the lens pointed, as both become known,
// and answers for each picture that goes out (about a second old by then) where it should look (x70-shot-planner.hpp).
// The crop itself is drawn by the OBS filter (x70-smooth-shot.cpp), which asks through the core's ext("shot").
// Nothing here knows OBS: tests/test-x70-v2.cpp runs it in the loop.

#include <deque>
#include "x70-shot-planner.hpp"
#include "x70-stage-estimator.hpp"

namespace x70 {

class shot_desk {
public:
	shot_desk();
	void reset();
	// a report of the head: where the lens pointed (degrees)
	void lens(double t, float pan, float tilt);
	// a place of his in the picture that came in at t_arrival (pixels of the full picture: aim point, face)
	void look(double t_arrival, float x, float y);
	// Every tick. ours: he is followed, and by the tracker (not the joystick, not paused); else the crop goes back to
	// the middle. frame_x_deg, head_y_deg: where he belongs, from the middle of the picture (+ right, + up).
	void tick(double now, const head_history &h, const camera_geometry &g, bool ours, bool with_tilt,
		  float frame_x_deg, float head_y_deg);
	// The picture that came in at t_arrival goes out now: the crop's place off the middle, shares of the outgoing
	// picture's width (+ right) and height (+ up), at most margin. false: nothing is known (not calibrated).
	bool ask(double now, double t_arrival, float margin, const head_history &h, const camera_geometry &g, float &x,
		 float &y);
	// How much closer the outgoing picture shows him than the camera's (1: nobody asks, the camera's picture goes
	// out), eased. Where he belongs is meant in the outgoing picture.
	float closer() const { return scale; }

	// what was answered last, for the session log
	double said_t = 0.0; // the lens time of that picture; 0: never asked
	float said_x = 0.0f, said_y = 0.0f;

private:
	struct look_s
	{
		double t;
		float x, y;
	};
	std::deque<look_s> waiting; // until the head's reports cover them
	shot_planner pan, tilt;
	double asked = -1e18, tick_t = -1.0, ask_t = -1.0, away_t = -1e18;
	float margin_in_use = 0.0f, scale = 1.0f;
	float sure = 0.0f; // 1 while the lens's angle is known for the picture going out; back up over a second
	float stay[2] = {0.0f, 0.0f}, stay_v[2] = {0.0f, 0.0f}; // where the crop stays while it is not known
	bool tilt_too = true;
};

} // namespace x70
