#pragma once
// A second line to the X70 head for what must not wait: the speeds out and the angle report back.
//
// The plugin's own connection (libvisca-thread.cpp) is VISCA over TCP. TCP hands everything over in order, so one
// message lost on a crowded Wi-Fi holds up all that come after it, and it is sent again after 0.3 s, then 0.6, 1.2,
// 2.4 s: in the service of 27 Dec 2026 the head went without a speed for 0.4 to 6.3 s at a time, 200 times in an hour,
// with a strong signal. The head answers the same messages on a second port without that order (Sony's VISCA over IP,
// UDP 52381, each message with a number that comes back in its answer). A message lost there is simply lost; the next
// one, a few hundredths of a second later, carries the newest speeds anyway.
//
// The first line stays exactly as it is and keeps carrying the same speeds. This one is only added: its reports are used
// where the first line has none, so with a healthy Wi-Fi nothing changes, and without an answer on it nothing does either.
//
// No thread and no waiting: everything happens in the tracker's tick (OBS's video thread) with calls that return at once,
// so the tracking core can be switched while OBS runs.
#include "ptz-backend.hpp"
#include <cstdint>
#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace x70 {

class fast_line {
public:
	fast_line() = default;
	~fast_line();
	fast_line(const fast_line &) = delete;
	fast_line &operator=(const fast_line &) = delete;

	// Takes what has come (at the start of a tick).
	void receive(double now);
	// Sends the speeds (or, without speeds, only asks for the report) when it is time to (at the end of a tick).
	void send(double now, bool with_speeds, float pan, float tilt);
	// Opens the line to the head the plugin is connected to. Called while the head speaks protocol 2; looks for the
	// address at most every LOOK_S.
	void open_if_due(double now);
	void close_line();

	bool open() const { return sock != NO_SOCK; }
	// the head answered on this line within the last second
	bool answers(double now) const { return last_rx >= 0.0 && now - last_rx < 1.0; }
	std::vector<ptz_backend::head_report> got; // reports since the last take, oldest first

	// since the last take_counts (telemetry)
	struct counts
	{
		int sent = 0, answered = 0;
		float silence = 0.0f;       // longest time without an answer, s
		float first_silence = 0.0f; // the same on the plugin's own connection (age of its newest report)
		int used = 0;               // reports of this line the tracker used, the first one having none
	};
	counts take_counts();
	counts cnt;

	// kept from tick to tick for head_dev
	double first_t = -1.0; // time of the newest report from the plugin's own connection
	double given_t = -1.0; // and of the newest one handed to the tracker
	ptz_backend::head_report line_rep{};
	bool have_line_rep = false;

	// For the tests (and any system without a way to find the plugin's own connection): where the head is.
	static std::string test_address;
	static int test_port;

	static constexpr double SEND_S = 0.024;     // at most about 40 a second (every other tick at 60 a second)
	static constexpr double LOOK_S = 5.0;       // looking for the head's address
	static constexpr double LOOK_NONE_S = 60.0; // the same while it has never answered here
	static constexpr double CLOCK_S = 10.0;

private:
	static constexpr intptr_t NO_SOCK = -1;
	intptr_t sock = NO_SOCK;
	double looked = -1e9, opened = 0.0, last_tx = -1e9, last_rx = -1.0;
	bool answered_ever = false;
	uint32_t seq = 0;
	double tx_at[256] = {0}; // when the message with this number (its last byte) went out
	uint32_t tx_seq[256] = {0};
	// The head's clock against ours: (sent - head's time) is largest for the message that reached the head fastest,
	// and then only that short trip off. (The arrival of an answer is seen a tick late, so it says less.)
	std::deque<std::pair<double, double>> clock;
	bool started = false; // the system's sockets (Windows)

	void answer(const uint8_t *b, int n, double now);
	static bool find_head(uint32_t &addr_be);
};

// What the tracker drives: the plugin's connection to the camera with the second line beside it.
class head_dev {
public:
	head_dev(ptz_backend *d, fast_line &l) : dev(d), line(l) {}
	explicit operator bool() const { return dev != nullptr; }

	void begin(double now);
	void end();

	int protocol() { return dev->protocol(); }
	bool link_up() { return dev->link_up() || (dev->protocol() >= 2 && line.answers(t)); }
	int head_state(int axis);
	void set_tracker_status(const ptz_backend::tracker_status &st) { dev->set_tracker_status(st); }
	void set_profile(float a, float d, float j) { dev->set_profile(a, d, j); }
	void set_speed_deg(float pan, float tilt)
	{
		dev->set_speed_deg(pan, tilt);
		speeds = true;
		sp = pan;
		st = tilt;
	}
	void take_reports(std::vector<ptz_backend::head_report> &out);
	bool take_link_stats(ptz_backend::link_stats &s) { return dev->take_link_stats(s); }

	// a report of the second line is used when the first line's newest is older than this
	static constexpr double FILL_S = 0.06;

private:
	ptz_backend *dev;
	fast_line &line;
	double t = 0.0;
	bool speeds = false;
	float sp = 0.0f, st = 0.0f;
};

} // namespace x70
