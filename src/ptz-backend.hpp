#pragma once

#include <obs.h>
#include <util/threading.h>
#include <cstdint>
#include <vector>

class ptz_backend {
	volatile long ref;

public:
	ptz_backend();
	virtual ~ptz_backend();
	void add_ref() { os_atomic_inc_long(&ref); }
	void release();
	inline long get_ref() { return os_atomic_load_long(&ref); }

	virtual void set_config(struct obs_data *data) = 0;

	virtual bool can_send() { return true; }
	virtual void tick() {}
	virtual void set_pantilt_speed(int pan, int tilt) = 0;
	virtual void set_zoom_speed(int zoom) = 0;
	virtual void recall_preset(int preset) = 0;
	virtual float get_zoom() = 0;

	// True when the device has its own, fixed idea of left/right and up/down (an X70 head).
	virtual bool directions_fixed() { return false; }

	// What an X70 head says it does with the tracker's commands, per axis (0 = pan, 1 = tilt):
	// 0 obeys, 1 tracking blocked on the head or joystick box, 2 joystick in hand, 3 at a limit,
	// 4 motors off, 5 going to a preset. -1 = not known (another camera, or no recent answer).
	virtual int head_state(int axis)
	{
		(void)axis;
		return -1;
	}

	// True while the camera answers (a configured camera that does not answer: false).
	virtual bool link_up() { return true; }

	// ---- X70 head, protocol 2 (degrees per second, S-curve profile on the head, angle reports with a timestamp).
	// 0 = not an X70 head; 1 = an X70 head with the older exact-speed command only; 2 = protocol 2.
	virtual int protocol() { return 0; }
	// Wanted head speeds, degrees per second of the camera (+ = right / up).
	virtual void set_speed_deg(float pan, float tilt)
	{
		(void)pan;
		(void)tilt;
	}
	// The head's profile limits for tracking moves: acceleration, braking (deg/s^2), jerk (deg/s^3).
	virtual void set_profile(float accel, float decel, float jerk)
	{
		(void)accel;
		(void)decel;
		(void)jerk;
	}
	struct head_report
	{
		double t;            // when the head measured it, plugin clock (s)
		float pan, tilt;     // camera angle, degrees (+ = right / up)
		float vpan, vtilt;   // degrees per second
		int st_pan, st_tilt; // as head_state()
		int flags;           // 1 pan gears known, 2 tilt gears known, 4 tracking allowed, 8 motors on
	};
	// What the tracker is doing (x70-status.hpp), for the head's phone pages: sent to a protocol-2 head when it changes
	// and once a second.
	struct tracker_status
	{
		uint8_t id = 0, level = 0;
		uint8_t dir = 0;         // 0 none, 1 left, 2 right
		uint8_t countdown = 255; // s, 255 none
		uint8_t progress = 255;  // %, 255 none
		uint8_t flags = 0; // 1 calibrated, 2 delay known, 4 gear play known, 8 automatic, (16 tilt moving),
				   // 32 Manual, 64 a LOCK just took, 128 a LOCK found nobody
		uint8_t people = 0;
		uint16_t width10 = 0;  // picture width, tenths of a degree
		uint16_t delay_ms = 0; // video delay
		uint8_t play100 = 0;   // pan gear play, hundredths of a degree
		bool operator==(const tracker_status &o) const
		{
			return id == o.id && level == o.level && dir == o.dir && countdown == o.countdown &&
			       progress == o.progress && flags == o.flags && people == o.people &&
			       width10 == o.width10 && delay_ms == o.delay_ms && play100 == o.play100;
		}
	};
	virtual void set_tracker_status(const tracker_status &st) { (void)st; }
	// Angle reports received since the last call, oldest first.
	virtual void take_reports(std::vector<head_report> &out) { out.clear(); }
	// The link's health since the last call (telemetry): exchanges, failed ones, reconnects, round trip times.
	struct link_stats
	{
		int exchanges = 0, failures = 0, reconnects = 0;
		float rtt_median_ms = 0.0f, rtt_p95_ms = 0.0f, rtt_max_ms = 0.0f;
	};
	virtual bool take_link_stats(link_stats &out)
	{
		out = link_stats();
		return false;
	}

	virtual void set_pantiltzoom_speed(float pan, float tilt, float zoom)
	{
		(void)pan;
		(void)tilt;
		(void)zoom;
	}

	inline static bool check_data(obs_data_t *) { return true; }
	inline static bool ptz_type_modified(obs_properties_t *group_output, obs_data_t *settings)
	{
		(void)group_output;
		(void)settings;
		return false;
	}
};
