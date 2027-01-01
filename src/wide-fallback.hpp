#pragma once
// The wide shot while the person followed is out of the picture. A camera that has lost its presenter holds a shot of
// an empty corner of the stage; broadcast auto-trackers and the operators who run them cut to a wide shot instead, and
// back to the tracking camera once it has found the person again and caught up with them. Here the wide shot is any
// OBS scene the operator chooses ("1. Who to follow" in the filter's window): another camera, the room, a slide.
//
// This class only decides; the filter does the switching on OBS's UI thread (face-tracker-ptz.cpp), where it also
// checks what this class cannot see: the X70 camera must be on air to switch away from it, and on the way back OBS must
// still be showing the wide scene, so a scene the operator chose meanwhile is never taken away from them.
//
// While the wide scene is on air the tracker keeps watching the X70's picture: OBS hands a hidden source's frames to
// its filters. A source set to stop when it is not shown ("Deactivate when not showing") sends none, the tracker could
// never find the person again, so after 3 s without a look it comes back to the camera and does not switch again.
//
// It also keeps the length of every loss and the most people seen meanwhile, for the event log: whether the person was
// out of the picture, or in it among others and not recognised (which better re-identification would fix).
// No dependency on OBS: tests/test-wide-fallback.cpp.

#include <algorithm>

namespace x70 {

class wide_fallback {
public:
	enum action { none = 0, go_wide, go_back, go_back_blind };

	double wait = 5.0;   // s out of the picture before the wide shot
	double settle = 1.5; // s back in the picture before the camera is shown again (it catches up meanwhile)
	double noted = 2.0;  // s: shorter losses are not noted (the detector missing one look is not a loss)
	double blind = 3.0;  // s without a look while the wide scene is on air: the camera's source has stopped

	// One tick. enabled: a wide scene is chosen. following: somebody is followed (the person locked on, or Automatic's
	// pick). seen: that person is in the picture now (not coasting on a prediction, not lost). paused: the operator
	// holds the camera. people: how many the detector sees now. last_look: when the detector last looked (s).
	action tick(double now, bool enabled, bool following, bool seen, bool paused, int people, double last_look)
	{
		if (!enabled && st != on_camera && st != gave_up) // the setting was cleared: OBS is left as it is
			st = on_camera;
		if (st == wide && now - last_look > blind) {
			st = gave_up;
			end_loss(now);
			return go_back_blind;
		}
		if (following && seen) {
			end_loss(now);
			if (seen_since < 0.0)
				seen_since = now;
			if (st == skipped)
				st = on_camera;
			if (st == wide && now - seen_since >= settle) {
				st = on_camera;
				return go_back;
			}
			return none;
		}
		seen_since = -1.0;
		if (!following) { // nobody followed (released, or Automatic gave up on them): the loss ends here
			end_loss(now);
			return none;
		}
		if (away_since < 0.0) {
			away_since = now;
			max_people = people;
		}
		max_people = std::max(max_people, people);
		if (enabled && !paused && st == on_camera && now - away_since >= wait) {
			st = asking;
			return go_wide;
		}
		return none;
	}

	// The UI's answer to go_wide: switched, or not (the camera was not on air, the scene is gone, or OBS showed it
	// already). Not switched: not asked again until the person has been seen.
	void result(bool switched)
	{
		if (st == asking)
			st = switched ? wide : skipped;
	}

	// The settings changed: try again (after the operator turned "Deactivate when not showing" off, say).
	void settings_changed()
	{
		if (st == gave_up)
			st = on_camera;
	}

	bool wide_shown() const { return st == wide || st == asking; }
	bool gave_up_blind() const { return st == gave_up; }

	// A loss that has ended: how long it lasted and the most people the detector saw meanwhile. Once.
	bool take_loss(double &secs, int &people)
	{
		if (!loss_new)
			return false;
		loss_new = false;
		secs = loss_secs;
		people = loss_people;
		return true;
	}

private:
	enum state_e { on_camera, asking, wide, skipped, gave_up };
	state_e st = on_camera;
	double away_since = -1.0, seen_since = -1.0;
	int max_people = 0;
	double loss_secs = 0.0;
	int loss_people = 0;
	bool loss_new = false;

	void end_loss(double now)
	{
		if (away_since < 0.0)
			return;
		if (now - away_since >= noted) {
			loss_secs = now - away_since;
			loss_people = max_people;
			loss_new = true;
		}
		away_since = -1.0;
	}
};

} // namespace x70
