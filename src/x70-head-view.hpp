#pragma once
// What the X70 Head window shows, worked out from the head's status (x70-head-link.hpp) the same way the head's own
// page does (x70-head pages.h: show, health, steps, trkWords, upDraw). No Qt and no OBS, so
// tests/test-x70-head-link.cpp checks it against tests/mock-head.py; ui/x70-head-window.cpp only lays it out.

#include "x70-head-link.hpp"

#include <string>
#include <vector>

namespace x70head {

// 0 neutral, 1 good (green), 2 attention (amber), 3 problem (red)
enum level { lv_neutral = 0, lv_good = 1, lv_attention = 2, lv_problem = 3 };

// The window's pages, for links from alerts and health lines.
enum page {
	pg_none = -1,
	pg_overview,
	pg_drive,
	pg_movement,
	pg_setup,
	pg_calibration,
	pg_software,
	pg_network,
	pg_diagnostics,
	pg_motors, // (the motors switch, on the System page)
	pg_count
};

// The big line at the top: the tracker's own words while it talks to the head (the plugin sends them, the head
// passes them on in /s "ts"), otherwise what the head itself is doing.
struct headline
{
	std::string text, detail, calibration;
	int lvl = lv_neutral;
	int countdown = -1, progress = -1;
	bool moving = false; // following someone: the dot pulses
	std::string who;     // "LOCKED", "Automatic", ... (empty when the tracker is not following)
	int who_lvl = lv_neutral;
	std::string where; // "Pan 12.5° · Tilt −3.0°"
};
headline headline_of(const status &s);

// One line of the health check, or an alert at the top of the overview.
struct check
{
	int lvl = lv_good;
	std::string text, hint;
	int go = pg_none; // the page that fixes it
};
std::vector<check> health(const status &s); // the head page's nine lines, in its order
std::vector<check> alerts(const status &s); // only what needs someone now: default password, drivers, update

// The guided setup's six steps.
struct step
{
	std::string name, detail;
	bool done = false;
};
std::vector<step> steps(const status &s);

// What the stick is doing on each axis, for the line under the stick (the head page's trace()).
std::string stick_trace(const status &s, float x, float y, int &lvl);

// Wi-Fi strength words, uptime, preset names.
std::string uptime_words(long seconds);
std::string preset_name(const status &s, int i);
bool preset_here(const status &s, int i); // the camera is at that preset now

// The update of the head and the joystick box (/fwgo), followed from the head's status as its page does: six steps,
// each waiting, now, done or failed. feed() with every new status (or with answering=false while the head restarts).
struct update_watch
{
	enum state { waiting = 0, now = 1, done = 2, failed = 3 };
	bool active = false;
	int from = 0, target = 0; // head build before, newest build
	bool box = false;         // the joystick box was switched on when it started
	double t0 = 0.0;          // started (s, caller's clock)
	int stage = 1;            // 1 asking, 2 GitHub answered, 3 downloading, 4 installing, 5 head done
	int pct = 0, tries = 0;
	int end = 0; // 0 running, 1 head finished, 2 failed
	int head_build = 0;
	std::string why; // why it failed
	int box_state = waiting;
	std::string box_words;

	// The head installs only when still (/fwgo answers "Stop the head first" while a motor turns, and STOP lets the
	// axes ease out): after /stop, go_now() says when to send /fwgo, once the head reports itself still, at most 8 s.
	bool go_pending = false;
	double go_by = 0.0;
	void ask_when_still(double now)
	{
		go_pending = true;
		go_by = now + 8.0;
	}
	bool go_now(const status &s, double now);

	void start(const status &s, double now);
	void feed(const status &s, double now);
	bool finished() const { return end != 0 && box_state != now; }
	int step_state(int i) const; // i 1..5 (the head's five steps); 6 is box_state
	std::string title() const;
	std::string message(const status &s, double now) const;
	int percent() const; // the bar, 0..100
};

// The update button: what it says, and whether both are already on the newest build.
bool everything_current(const status &s);

} // namespace x70head
