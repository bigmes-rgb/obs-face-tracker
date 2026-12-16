#pragma once
// Who the camera follows, and what the operator's LOCK and Release just did: one answer for every place that shows it.
// The Face Tracker dock lights its LOCK button and greys Release, the filter's window says it on the "Now:" line of
// "1. Who to follow", the preview pulses the corners around him when a LOCK takes, and a press anywhere (dock, filter
// window, hotkey, phone page) gets an answer on the status line. The head's phone pages get the same from the
// tracker's status (x70-v2.cpp: flags 32 Manual, 64 a LOCK just took, 128 a LOCK found nobody).
//
// LOCK: follow the person nearest the yellow cross, and only that person ("Choosing the person" becomes Manual).
// Double-clicking a person in the dock's preview is the same LOCK, on the person under the pointer instead of the cross.
// Release: follow nobody until LOCK is pressed (also Manual, or Automatic would take the biggest person again at once).
// Pause is different: it keeps the person and only holds the camera.
// No dependency on OBS: tests/test-follow-state.cpp.

#include <string>
#include <vector>

namespace x70 {

// The person under a double-click in the dock's preview. boxes: everyone the detector sees, in picture pixels. The
// person whose box the point is in; in two boxes (people overlapping), the one whose upper body is nearer, the point
// the tracker's LOCK measures from (a quarter of the way down the box). Just outside a box counts too, a fifth of its
// width at the sides or a twentieth of its height above and below, as a person's outline is thinner than their box
// in places. -1: nobody there, and nobody is taken (the yellow cross's LOCK takes the nearest person however far).
struct person_box
{
	float x0, y0, x1, y1;
};
inline int person_at(const std::vector<person_box> &boxes, float x, float y)
{
	for (int pass = 0; pass < 2; pass++) {
		int best = -1;
		float best_d = 1e30f;
		for (size_t i = 0; i < boxes.size(); i++) {
			const person_box &b = boxes[i];
			const float w = b.x1 - b.x0, h = b.y1 - b.y0;
			if (w <= 0.0f || h <= 0.0f)
				continue;
			const float mx = pass ? 0.2f * w : 0.0f, my = pass ? 0.05f * h : 0.0f;
			if (x < b.x0 - mx || x > b.x1 + mx || y < b.y0 - my || y > b.y1 + my)
				continue;
			const float dx = x - 0.5f * (b.x0 + b.x1), dy = y - (b.y0 + 0.25f * h);
			const float d = dx * dx + dy * dy;
			if (d < best_d) {
				best_d = d;
				best = (int)i;
			}
		}
		if (best >= 0)
			return best;
	}
	return -1;
}

enum follow_who : int {
	who_auto_none = 0, // Automatic: nobody yet (the biggest person seen is taken)
	who_auto = 1,      // Automatic: following the person it took
	who_locked = 2,    // Manual: following the person locked on
	who_released = 3,  // Manual: following nobody (released, or never locked)
};

class follow_state {
public:
	static constexpr double answer_wait = 3.0; // s: a LOCK that has not taken by then gets told so

	// The operator pressed LOCK or Release (anywhere). The filter does the press itself; this is only its answer.
	// clicked: the LOCK is a double-click on a person in the dock's preview, not the yellow cross.
	void lock_pressed(double now, bool clicked = false)
	{
		pending_since = now;
		clicked_ = clicked;
		changed = true;
	}
	// A double-click in the preview that was on nobody: nothing was asked of the tracker, only this answer.
	void lock_missed(double now)
	{
		answer(now, "Nobody there: double-click on a person in the picture to LOCK on them.", 2, 6.0);
	}
	void release_pressed(double now)
	{
		pending_since = -1.0;
		answer(now, "Released: the camera follows nobody until LOCK is pressed.", 2, 6.0);
		released_at = now;
		changed = true;
	}

	// Each tick: manual = "Choosing the person" is Manual; presenter = the presenter tracker's state (0 nobody,
	// 1 locked, 2 coasting, 3 lost); event = what it said after its latest look (empty: nothing new).
	void tick(double now, bool manual, int presenter, const std::string &event)
	{
		follow_who w;
		if (manual)
			w = presenter > 0 ? who_locked : who_released;
		else
			w = presenter > 0 ? who_auto : who_auto_none;
		const bool l = presenter == 3;
		if (pending_since >= 0.0) {
			if (event.find("locked by the operator") != std::string::npos) {
				pending_since = -1.0;
				locked_at_ = now;
				answer(now, locked_words(), 1, 5.0);
			} else if (event.find("nobody is in view") != std::string::npos) {
				pending_since = -1.0;
				answer(now,
				       "LOCK found nobody in the picture. Turn the camera so the person is in it, then press LOCK "
				       "again.",
				       3, 10.0);
			} else if (now - pending_since > answer_wait) {
				pending_since = -1.0;
				if (w == who_locked) {
					locked_at_ = now;
					answer(now, locked_words(), 1, 5.0);
				} else {
					answer(now,
					       "LOCK did not take: the tracker has not looked at the picture since. Is this "
					       "camera showing in OBS? Press LOCK again.",
					       3, 10.0);
				}
			}
		}
		if (w != who_ || l != lost_) {
			who_ = w;
			lost_ = l;
			changed = true;
		}
		if (warn_until >= 0.0 && now >= warn_until) { // its time is up: the window goes back to the "Now:" line
			warn_until = -1.0;
			changed = true;
		}
	}

	follow_who who() const { return who_; }
	bool lost() const { return lost_; }                   // the person followed is not in the picture right now
	bool pending() const { return pending_since >= 0.0; } // LOCK pressed, not taken yet
	double locked_at() const { return locked_at_; }       // when a LOCK last took (s), -1 never

	// A press's answer, once: text, level (1 good, 2 attention, 3 problem) and how long to show it (s).
	bool take_answer(std::string &text, int &level, double &seconds)
	{
		if (ans.empty())
			return false;
		text = ans;
		level = ans_level;
		seconds = ans_secs;
		ans.clear();
		return true;
	}

	// A problem answer (LOCK found nobody, LOCK did not take) while it is being shown, else empty. The filter's window
	// puts it in place of the "Now:" line, in red, for as long as the dock shows it.
	std::string warning(double now) const
	{
		return warn_until >= 0.0 && now < warn_until ? ans_warn : std::string();
	}

	// True when the filter's window should be drawn again (who, lost or pending changed), at most once a second
	// so a person flickering in and out of view does not keep redrawing it under the operator's mouse.
	bool refresh_due(double now)
	{
		if (!changed || now - refreshed_at < 1.0)
			return false;
		changed = false;
		refreshed_at = now;
		return true;
	}

	// All of it in one int, for the dock and the filter's window (read on OBS's UI thread): bits 0-3 who, 4 lost,
	// 5 pending, 6 a LOCK took in the last 1.5 s, 7 the LOCK pending is a double-click in the preview.
	int packed(double now) const
	{
		return (int)who_ | (lost_ ? 16 : 0) | (pending() ? 32 : 0) |
		       (locked_at_ >= 0.0 && now - locked_at_ < 1.5 ? 64 : 0) | (pending() && clicked_ ? 128 : 0);
	}

	// The "Now:" line of "1. Who to follow" in the filter's window, from packed(). level: 0 plain, 2 attention.
	static std::string now_words(int packed, int &level)
	{
		const int w = packed & 15;
		const bool l = (packed & 16) != 0;
		level = 2;
		if (packed & 32)
			return packed & 128 ? "Now: LOCK, taking the person you double-clicked..."
					    : "Now: LOCK pressed, taking the person nearest the yellow cross...";
		switch (w) {
		case who_locked:
			level = l ? 2 : 0;
			return l ? "Now: LOCKED on the person you chose, who is out of the picture. The camera waits for "
				   "them; it never picks somebody else."
				 : "Now: LOCKED on the person you chose (green corners). Only LOCK or Release changes "
				   "that.";
		case who_released:
			return "Now: following nobody. Put the yellow cross on the person and press LOCK.";
		case who_auto:
			level = l ? 2 : 0;
			return l ? "Now: Automatic, lost the person. After the wait above it follows the biggest person."
				 : "Now: Automatic, following the biggest person on stage. LOCK to choose someone.";
		default:
			return "Now: Automatic, nobody on stage yet. The biggest person seen is followed.";
		}
	}

private:
	follow_who who_ = who_auto_none;
	bool lost_ = false;
	double pending_since = -1.0, locked_at_ = -1.0, released_at = -1.0, refreshed_at = -100.0;
	bool changed = true;
	bool clicked_ = false;
	std::string ans;
	int ans_level = 2;
	double ans_secs = 0.0;
	std::string ans_warn;
	double warn_until = -1.0;

	const char *locked_words() const
	{
		return clicked_ ? "LOCKED on the person you double-clicked."
				: "LOCKED on the person at the yellow cross.";
	}

	void answer(double now, const char *text, int level, double seconds)
	{
		ans = text;
		ans_level = level;
		ans_secs = seconds;
		if (level >= 3) {
			ans_warn = text;
			warn_until = now + seconds;
		} else {
			warn_until = -1.0; // a newer, better answer replaces the problem at once
		}
		changed = true;
	}
};

} // namespace x70
