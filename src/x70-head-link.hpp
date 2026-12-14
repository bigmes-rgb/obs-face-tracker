#pragma once
// The X70 head's own settings, from inside OBS: the same small web interface the head's phone page uses (GET /s for
// everything it knows, /set, /p, /lim, /zero, /j, /go, /en, /trk, /stop, /fw, /fwgo, /boxflip, /log, /diag, and
// POST /wifisave), spoken from a background thread so OBS never waits for the head. One link per head address,
// shared by the dock and the X70 Head window. No OBS or Qt here: tests/test-x70-head-link.cpp drives it against
// tests/mock-head.py.
//
// Nothing is stored: the head keeps its own settings, and this only asks for them and changes them, exactly as the
// head's page does. The head answers every request with its full status, so each change shows at once.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace x70head {

// Everything the head reports in /s (x70_head.ino sendStatus), named as there.
struct status
{
	bool valid = false;     // the head has answered at least once
	bool online = false;    // ... and recently (within 4 s)
	bool answering = false; // the latest request was answered (false at once while it restarts)
	double age = -1.0;      // s since its last answer, -1 never
	std::string error;      // why the last request failed, empty when it worked
	// the latest STOP: 0 none yet, 1 on its way (tried again for 5 s while the head does not answer), 2 the head
	// took it, -1 it did not reach the head; stop_n counts STOPs asked for, so a window can tell which one it was
	int stop = 0;
	uint64_t stop_n = 0;

	int on = 0, trk = 0,
	    src = 0; // motors powered; OBS allowed to move it; who drives (0 still, 1 page, 2 OBS/preset, 3 blocked)
	double pd = 0, td = 0;               // pan / tilt in degrees (0 when the gears are not known)
	double pt = 0, tt = 0;               // pan / tilt in motor turns from centre, as the user sees them
	double gp = 0, gt = 0;               // motor turns per camera turn (0 not known)
	int pl = 0, tl = 0;                  // both pan / tilt limits set
	int dp = 0, dt = 0;                  // pan / tilt motor driver answering
	int max = 0;                         // top speed, motor RPM
	double ramp = 0, tsc = 0, tramp = 0; // smoothness (s); older tracker's scale and ramp
	int rssi = 0;                        // Wi-Fi signal, dBm
	int ps[6] = {0, 0, 0, 0, 0, 0};      // preset saved
	int fw = 0, autoupd = 0, lat = -1; // head build; update automatically; newest build on GitHub (-1 not checked)
	int jfw = 0, jon = 0;              // joystick box build; seen in the last 6 s
	std::string ip, jip;               // head and joystick box addresses
	int ust = 0, upc = 0,
	    utry = 0;                // updating: stage (1 asking, 2 downloading, 3 installed, 4 failed), percent, try
	int chk = 0;                 // asking GitHub for the newest build
	int obs = 0;                 // OBS has talked to it in the last 3 s
	double jsc = 0;              // joystick speed: full stick = jsc x 2 picture widths a second (gears known)
	int heap = 0, blk = 0;       // free memory, largest free piece (KB)
	std::string msg;             // the head's note (update result, "Stop the head first")
	int sd = 0;                  // guided setup steps done: 1 directions, 2 centre, 4 movement feel
	int inv[2] = {0, 0};         // pan / tilt direction flipped
	int lm[4] = {0, 0, 0, 0};    // left, right, down, up end set
	double lv[4] = {0, 0, 0, 0}; // ... where, in motor turns
	double pp[6][2] = {};        // preset aims, motor turns
	std::string pn[6];           // preset names
	long up = 0;                 // running for, s
	int why[2] = {0, 0};         // what each axis does about the stick (0 nothing .. 7 starting)
	double sk[4] = {0, 0, 0, 0}; // sticks as the head has them: page pan, tilt, box pan, tilt
	double vn[2] = {0, 0};       // speed now, motor turns/s
	int dpw = 0;                 // the device password is still the published default
	int v2 = 0;                  // OBS drives it with the new protocol
	double tpro[3] = {0, 0, 0};  // tracker's motion profile
	long ts[11] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1}; // the tracker's status, as the phone pages show it
	double jw = 0; // picture width the sticks work in, degrees (0: not sent, older head or gears not known)
	int jws = 0;   // ... from: 2 OBS now, 1 the last one OBS sent, 0 assumed (9 degrees)
	int mv = 0;    // the motors were off for a while: if the camera moved, presets and limits are off (/set?mvok=1)
	// the motor test switches (build 53; not stored on the head): hold at full current, strong drive (-1: an older
	// head, it has none), and the head's answer when it did not take one ("Stop the head first, then switch.")
	int mt[2] = {-1, -1};
	std::string mtm;

	// derived, the same as the head's page
	bool gears_known() const { return gp > 0 && gt > 0; }
	double deg(int axis, double turns) const;      // motor turns to degrees (NAN when the gears are not known)
	double dps(int axis, double rpm) const;        // motor RPM to degrees/s (NAN when not known)
	std::string pos(int axis, double turns) const; // "12.5°", or "0.42 turns" without the gears
	int setup_done() const;                        // of the 6 guided steps
	int feel_now() const;                          // 0 Calm, 1 Balanced, 2 Lively, -1 custom or not known
	bool feel_values(int i, int &max_rpm, double &ramp_s) const; // false: needs the gears
	const char *wifi_words() const;                              // strong / good / weak / very weak
	bool update_available() const { return lat > fw && fw > 0; }
	// The joystick's full speed for joystick speed x, as the head works it out: with the pan gear known, x x 2
	// picture widths a second, never past the top speed; else a share of the top speed. "1 picture width a
	// second · 9°/s", "43°/s (top speed)" or "50% of top speed".
	std::string joy_words(double x) const;
	double joy_full_in(double ramp_s) const; // seconds the stick takes to reach full speed
};

// The head's recommended movement feels, as its page has them: name, top speed (deg/s), smoothness (s).
struct feel_def
{
	const char *name;
	double top_dps;
	double ramp_s;
	const char *words;
};
extern const feel_def FEELS[3];

std::string url_encode(const std::string &s);

// One HTTP request, blocking (the link's thread uses it; the tests too). address: "name" or "name:port".
// Returns the HTTP status (200), or -1 with err set.
int http(const std::string &address, const std::string &method, const std::string &path, const std::string &form,
	 std::string &body, std::string &err, int timeout_ms);

// Parses the head's /s answer into st (fields not present are left as they were). False if it is not that JSON.
bool parse_status(const std::string &json, status &st);

class link {
public:
	explicit link(const std::string &address);
	~link();
	link(const link &) = delete;
	link &operator=(const link &) = delete;

	const std::string &address() const { return addr; }
	status get() const;
	uint64_t generation() const { return gen.load(); } // changes with every new answer (or loss of the head)

	// Someone is looking: 0 a glance (every 5 s, for the dock's line), 1 live (twice a second, for the head's
	// window). Without a call for 20 s the link goes quiet.
	void watch(int live);

	// A request whose answer is the head's status, e.g. "/set?max=60". Queued, sent in order.
	void cmd(const std::string &path);
	// The on-screen stick, -1..1 each way (right, up). Sent ten times a second while it is off centre, then once at
	// rest, as the head's page does; the head stops by itself if they stop coming.
	void stick(float x, float y);
	// A form to POST (the Wi-Fi details); the head restarts after it.
	void post(const std::string &path, const std::map<std::string, std::string> &fields);
	// Text pages (/log, /diag): asked for in the background; text() has the newest copy and its generation.
	void fetch_text(const std::string &path);
	std::string text(const std::string &path, uint64_t *text_gen = nullptr) const;
	// Ends its thread as soon as the request under way ends (the link is being let go).
	void stop();

private:
	void run();
	void got(const std::string &body, double now);
	void failed(const std::string &err, double now);

	std::string addr;
	mutable std::mutex m;
	std::condition_variable cv;
	status st;
	double last_ok = -1.0;
	double stop_since = -1.0; // when the STOP still on its way was asked for (-1: none)
	std::deque<std::string> cmds;
	std::deque<std::pair<std::string, std::string>> posts; // path, form body
	std::vector<std::string> text_want;
	std::map<std::string, std::pair<std::string, uint64_t>> texts;
	float sx = 0.0f, sy = 0.0f;
	bool stick_was_moving = false;
	double watched_until = 0.0;
	double live_until = 0.0; // someone looks live until then (the window)
	double next_poll = 0.0;
	std::atomic<uint64_t> gen{1};
	std::atomic<bool> quit{false};
	std::thread th;
};

// The link for a head address (one per address, shared). Empty address: nullptr.
std::shared_ptr<link> get(const std::string &address);
// OBS is closing: waits for the links let go to end (they end on a thread of their own, see get()).
void shutdown();

} // namespace x70head
