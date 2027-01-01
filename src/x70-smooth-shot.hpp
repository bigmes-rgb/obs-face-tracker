#pragma once
// Not held back (delay 0), only what is known at once is used: whether the X70 is on air (feed_match::live()) and where the
// presenter is, which the tracker then sees in the program's own pictures (newer_pictures).
//
// The smooth shot: the stream runs about two seconds late, so for every picture that goes out it is already known where
// the presenter goes next, and a small crop puts the picture where a cameraman who knew that would have put it. The
// motor keeps following as before; the crop takes out what the motor cannot do in time.
//
// It is a filter on the source the stream shows (the switcher's program picture): it holds that picture back, delays
// the sound with it, finds out when the X70 is the camera on air (x70-feed-match.hpp), and crops. Where to look comes
// from the tracking core (x70-shot-planner.hpp) through the PTZ filter on the X70's own feed, which registers here.

#include <obs-module.h>
#include <string>
#include <vector>

namespace x70shot {

// Asks the tracking core: where should the picture that showed what the X70's own feed showed at t (its arrival, s)
// look, off the camera's middle, in shares of the outgoing picture (right and up positive)? margin: how far it may go;
// weight: how much of the answer is used (0 while another camera is on air), for the session log.
// false: not known (not tracking the X70, not calibrated).
typedef bool (*ask_fn)(void *who, double t, float margin, float weight, float &x, float &y);

// The PTZ filter: there is an X70 being tracked (any thread; a second one takes over). gone() before it is freed.
void tracker(void *who, ask_fn ask);
void gone(void *who);
// ... and each frame of its own feed (OBS's video thread; cheap, nothing when no smooth shot is in use)
void own_frame(void *who, const struct obs_source_frame *frame);

// The tracker may also have the program's pictures themselves while they show the X70: they come sooner than its own
// feed (a capture card against USB: 50 to 70 ms), so where the presenter is can be told that much sooner. Called once
// with null: is one wanted now? Then with the picture. (OBS's video thread.)
struct picture_s
{
	std::vector<uint8_t> grey; // small and grey, w x h
	int w, h;
	double t;     // the tracker's clock: when the X70's own feed shows this moment (that is still to come)
	double since; // names the shot: the same number until the next cut
};
typedef bool (*see_fn)(void *who, picture_s *p);
void newer_pictures(void *who, see_fn see); // after tracker()

// What the dock shows and does (UI thread).
struct state_s
{
	bool there = false;    // the filter is on some source
	bool enabled = false;  // ... and switched on
	bool crop = false;     // ... and places the picture (off: only the delay is left, see switch_off)
	bool on_air = false;   // the X70 is the camera on air
	bool steering = false; // the crop follows the presenter now
	bool filling = false;  // the first second: the picture stands until the delay is filled
	int delay_ms = 0;
	char source[128] = ""; // the source it is on
};
state_s state();
// The live inputs seen in a scene, for the one that is streamed: not the X70's own feed (the source the PTZ filter is
// on) when there is another.
std::vector<std::string> choices(obs_source_t *scene, obs_source_t *own);
bool switch_on(const char *source); // the stream runs two seconds late from now on: the picture stands for those
// live: only the crop goes; the delay stays until switch_off(false), else the stream would jump
void switch_off(bool live);

} // namespace x70shot
