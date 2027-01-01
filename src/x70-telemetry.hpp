#pragma once
// Telemetry that shows who did what, and why, next to the recording.
//
// Three files tell the story of a service (the recordings folder, "sessions"):
//  - the session log: one row up to 30 times a second with every number the tracking used (x70-v2.cpp);
//  - the event log: one line for everything that happened, each with who caused it: a person (LOCK, pause, a setting
//    changed, the joystick taken, tracking blocked on the head, Calibrate, Record), the tracker (it starts following
//    because he walks out of the comfort box at such a pace, it stops because he stopped, it reframes after he stood
//    outside the box so long, ...), the head, OBS (a recording or stream started, the scene on air changed), or the
//    camera link;
//  - subtitles for every OBS recording (an .srt next to the video, which VLC and most players show by themselves): a
//    line each second with what the camera was doing, and the events of the last few seconds, labelled by who caused
//    them. Watching the recording then shows what was intended and what was not.
//
// This file is the part without OBS: the event record, CSV quoting and the subtitle cues. Tested in
// tests/test-x70-telemetry.cpp.

#include <mutex>
#include <string>
#include <vector>

namespace x70 {

// Who caused an event.
enum actor : int {
	by_tracker = 0, // the tracking decided it
	by_person = 1,  // a person, on purpose (OBS: dock, hotkey, settings; the head: joystick, block switch, preset)
	by_head = 2,    // the head itself (at a limit, a fault)
	by_obs = 3,     // OBS (a recording or stream, the scene on air)
	by_link = 4,    // the camera link
	by_plugin = 5,  // the plugin's own housekeeping (calibration, an update of the tracking)
};
const char *actor_name(int who);  // "tracker", "person", ...
const char *actor_label(int who); // for the subtitles: "TRACKER", "OPERATOR", ...

struct tel_event
{
	double t = 0.0; // plugin clock, s
	int who = by_tracker;
	std::string what;   // a short word: "lock", "follow", "setting", ...
	std::string detail; // plain English
};

// Notes from other threads (the dock, hotkeys, OBS's own events) for the video thread to write.
class event_inbox {
public:
	void push(const tel_event &e);
	void take(std::vector<tel_event> &out);

private:
	std::mutex m;
	std::vector<tel_event> q;
};

// A CSV field, quoted when it needs to be.
std::string csv_field(const std::string &s);
// SRT time: "HH:MM:SS,mmm".
std::string srt_time(double s);

// The subtitle track of one recording file. One cue a second: what the camera was doing then (the state line), and
// the events of the last 'show_s' seconds (people's first, at most 'max_lines'). The cue of a second is finished when
// the next second begins: the caller appends what tick() returns to the .srt file, so a crash loses at most a second.
class subtitle_track {
public:
	float show_s = 3.0f;
	int max_lines = 3;

	bool on() const { return running; }
	// The file's timeline starts at t (plugin clock); 'paused' seconds of it have already been paused. A recording
	// carried on by a newer tracking ("recording-continue"): its cues go on from number first_no, from plugin time
	// from_t (what the earlier tracking wrote ends there).
	void start(double t, double paused = 0.0, long first_no = 1, double from_t = -1.0);
	void pause(double t);
	void resume(double t);
	void event(const tel_event &e);
	// Called every tick with the state line now. Returns the finished cues (SRT text) to append.
	std::string tick(double t, const std::string &state);
	// The recording ended (or this file did): the last, partial second. Returns the text to append.
	std::string stop(double t);
	// Seconds into the file at plugin time t (pauses taken out).
	double file_time(double t) const;

private:
	bool running = false, paused_now = false;
	double t0 = 0.0, paused_total = 0.0, paused_at = 0.0;
	long next_no = 1;              // the next cue's number
	double from_t = -1.0;          // carried on: the first cue starts here (plugin time)
	double sec_from = 0.0;         // where the cue of the second being filled starts (file time)
	long sec = -1;                 // the second being filled
	std::string sec_state;         // its state line (the last one seen in it)
	std::vector<tel_event> recent; // events of the last show_s seconds (file time in .t)
	std::string cue(double from, double to);
};

} // namespace x70
