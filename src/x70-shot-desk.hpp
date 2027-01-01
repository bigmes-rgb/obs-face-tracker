#pragma once
// The smooth shot's desk in the tracking core: collects where he was and where the lens pointed, as both become known,
// and answers for each picture that goes out (the moment it comes in) where it should look (x70-shot-planner.hpp).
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
	// The motor is to follow the picture (x70v2_state::shot_leads): the pan planner gets the settings for that
	// (shot_settings::live_led). Changing it starts the picture afresh.
	void leads(bool on);
	// For a motor that follows the picture: where the outgoing picture is planned to look at lens time t (degrees
	// of pan: where the lens should point then for the crop to sit in the middle) and its speed. false: there is
	// nothing to follow (nobody asks for the crop, the pictures are held back, nothing planned for that time).
	bool planned(double now, double t, float &pan_deg, float &vpan) const;

	// what was answered last, for the session log
	double said_t = 0.0; // the lens time of that picture; 0: never asked
	float said_x = 0.0f, said_y = 0.0f;

private:
	struct look_s
	{
		double t;
		float x, y;
	};
	std::deque<look_s> waiting;     // until the head's reports cover them
	void settings_for(double hold); // the planner's settings for pictures that go out this late

	shot_planner pan, tilt;
	bool held = false; // the pictures go out held back (the plugin's filter until January 2027: two seconds)
	bool led = false;  // the motor follows the picture
	double asked = -1e18, tick_t = -1.0, away_t = -1e18;
	float margin_in_use = 0.0f, scale = 1.0f;
	bool tilt_too = true;
};

} // namespace x70
