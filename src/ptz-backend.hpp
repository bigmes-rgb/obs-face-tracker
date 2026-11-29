#pragma once

#include <util/threading.h>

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
