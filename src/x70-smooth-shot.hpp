#pragma once
// The smooth shot: while the X70 is on air, a small crop of its picture goes with the presenter at once and softly, the
// way a cameraman's hand does; the motor follows underneath as before, later, and the crop gives back what the motor has
// caught up with. Nothing is delayed: every picture goes out as it came in.
//
// It is a filter on the source the stream shows (the switcher's program picture): it finds out with every picture
// whether the X70 is the camera on air (x70-feed-match.hpp), and crops. Where to look comes from the tracking core
// (x70-shot-planner.hpp) through the PTZ filter on the X70's own feed, which registers here.

#include <obs-module.h>
#include <string>
#include <vector>

namespace x70shot {

// Asks the tracking core: where should the picture that showed what the X70's own feed showed at t (its arrival, s)
// look, off the camera's middle, in shares of the outgoing picture (right and up positive)? margin: how far it may go;
// weight: how much of the answer is used (0 while another camera is on air), for the session log. The program shows a
// moment before the X70's own feed does, so t is usually a little ahead of now.
// false: not known (not tracking the X70, not calibrated).
typedef bool (*ask_fn)(void *who, double t, float margin, float weight, float &x, float &y);

// The PTZ filter: there is an X70 being tracked (any thread; a second one takes over). gone() before it is freed.
void tracker(void *who, ask_fn ask);
void gone(void *who);
// ... and each frame of its own feed (OBS's video thread; cheap, nothing when no smooth shot is in use)
void own_frame(void *who, const struct obs_source_frame *frame);

// The smooth shot is switched on. The tracker then carries the presenter's place to every new picture (body-carry.hpp),
// because the crop is only as quick as what it is told. Switched off, the tracking is what it was without all this.
bool in_use();

// The tracker may also have the program's pictures themselves while they show the X70: they come sooner than its own
// feed (a capture card against USB: 50 to 70 ms), so where the presenter is can be told that much sooner. Called once
// with null: is one wanted now? Then with the picture. (OBS's video thread.)
// Off unless the filter's setting "program_places" is on. It is not shown: making the pictures small costs OBS's video
// thread 1.4 to 2.8 ms on the church's PC by estimate, and that has to be measured there first.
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
	bool on = false;       // ... and switched on
	bool on_air = false;   // the X70 is the camera on air
	bool steering = false; // the crop follows the presenter now
	char source[128] = ""; // the source it is on
};
state_s state();
// The live inputs seen in a scene, for the one that is streamed: not the X70's own feed (the source the PTZ filter is
// on) when there is another.
std::vector<std::string> choices(obs_source_t *scene, obs_source_t *own);
// Both may be done while live: the picture eases closer, or back, over a second or two.
bool switch_on(const char *source);
void switch_off();

} // namespace x70shot
