#pragma once
// The shake test: finds out by itself which of the head's two driver settings (head build 53: "Hold at full current",
// "Strong drive") changes the shake of the picture when a pan starts and stops. It drives the head through the same
// on-screen stick the X70 Head window has (so the motors ramp exactly as with a joystick), a fixed set of starts and
// stops under each setting, watches the background's shift in every picture, and compares.
//
// Why a test and not a fix: the head commands a soft S at both ends of every move, so the shake is how the motor,
// gears and mount answer it, and nothing recorded before could tell which (audit of 14 Dec 2026). The test measures;
// what it finds decides the fix.
//
// No OBS or Qt here: the filter feeds it (tick, picture) and does what it asks (the stick, one request to the head).
// tests/test-x70-shake.cpp runs it against a pretend head and picture.

#include <mutex>
#include <string>
#include <vector>

namespace x70 {

class shake_test {
public:
	// what the filter knows at this tick
	struct input
	{
		double now = 0.0;
		// the head, from its own status (x70head::status)
		bool head_online = false;
		bool has_switches = false; // the head reports its motor test switches (build 53 or newer)
		int hold_full = 0, strong = 0;
		std::string head_note; // the head's answer when it did not take a switch
		bool motors_on = false;
		bool other_stick = false; // someone is on the joystick box or the phone page's stick
		double full_dps = 0.0;    // the stick's full speed, degrees a second (0: not known)
		double ramp_s = 1.0;      // the head's Smoothness
		// the camera, from the head's angle reports
		bool cam_known = false;
		float cam_vpan = 0.0f;
		bool on_air = false;     // OBS is streaming or recording
		bool picture = true;     // the camera's picture reaches the tracker (the filter is on)
		float delay_s = -1.0f;   // video delay, if calibrated (< 0: not known)
		float px_per_deg = 0.0f; // of the picture as measured (0: not calibrated)
	};
	// what the filter is to do
	struct output
	{
		float stick = 0.0f; // -1..1, right is +
		std::string cmd;    // one request for the head ("/set?mth=1&mts=0"), or empty
	};
	// one start and stop, as measured
	struct move_result
	{
		int block =
			0; // which part of the test: 0 normal, 1 hold at full current, 2 strong drive, 3 normal again
		int setting = 0; // 0 normal, 1 hold at full current, 2 strong drive
		bool brisk = false, valid = false;
		float jolt = 0.0f;   // start: how far the picture's speed jumped away from a smooth course, px/s
		float swing = 0.0f;  // stop: how far the picture still swung after the head said it stood, px
		float ripple = 0.0f; // steady speed: spread of the picture's speed, share of that speed
	};
	struct summary
	{
		int n[3] = {0, 0, 0};
		// Per setting: lower quartile, median, upper. Slow and brisk moves are each compared with the normal moves
		// of their own kind, and the result is given on the scale of the normal median.
		float jolt[3][3] = {}, swing[3][3] = {}, ripple[3][3] = {};
		float still = 0.0f,
		      still_jolt = 0.0f; // the swing and the jolt measures with the head at rest (px, px/s)
		// False: the picture shook hardly more at starts and stops than it reads at rest, so no setting could have
		// shown as better.
		bool sensitive = true;
		int verdict[3][3] =
			{}; // [measure][setting]: -1 clearly smaller than normal, 0 no clear difference, +1 larger
		bool measured = false;
		// The normal run is done twice, first and last. False: the two differed, so something else changed while the
		// test ran and the comparison is not to be trusted.
		bool repeatable = true;
	};

	static const int SETTINGS = 3;
	static const int BLOCKS = 4; // normal, hold at full current, strong drive, normal again
	static const char *setting_name(int k);

	// Starts it. False with why when it cannot run now. csv: a file for every measurement (empty: none).
	bool start(const input &in, const std::string &csv, std::string &why);
	void cancel(const std::string &why);
	void picture(double t_arrival, bool ok, float dx, float conf);
	void tick(const input &in, output &out);

	// for the window (any thread)
	bool active() const;
	int progress() const;      // 0-100 while it runs
	std::string words() const; // what it is doing, or what it found ("" before the first run)

	const summary &result() const { return res; }
	const std::vector<move_result> &moves_measured() const { return measured; }

private:
	enum phase { ph_idle, ph_switch, ph_settle, ph_drive, ph_stopping, ph_rest, ph_restore, ph_done };
	struct pic
	{
		double t;
		float dx, conf;
		bool ok;
	};
	struct move
	{
		int block, setting;
		bool warm, brisk;
		int dir;
		double t_on = 0.0, t_off = 0.0, t_still = 0.0;
	};

	void say(const std::string &w, int pr);
	void fail(const std::string &why);
	void next_move(double now);
	void analyse();
	void write_csv() const;
	float stick_for(double dps) const;

	phase ph = ph_idle;
	int block = 0, setting = 0, move_i = 0;
	double t_phase = 0.0, t_start = 0.0, t_cmd = 0.0;
	bool cmd_sent = false, failed = false;
	std::string csv_path, fail_why;
	std::vector<pic> pics;
	std::vector<move> moves;
	std::vector<std::pair<double, float>> heads; // (time, reported pan speed), for the file
	input first;
	summary res;
	std::vector<move_result> measured;

	mutable std::mutex m; // the three below
	bool on = false;
	int pr = 0;
	std::string text;
};

} // namespace x70
