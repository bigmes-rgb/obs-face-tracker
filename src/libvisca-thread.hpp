#pragma once

#include <util/threading.h>
#include <util/platform.h>
#include <cstdint>
#include <string>
// #include "libvisca.h"
#include "ptz-backend.hpp"

class libvisca_thread : public ptz_backend {
	pthread_mutex_t mutex;
	struct _VISCA_interface *iface;
	struct _VISCA_camera *camera;
	struct obs_data *data;
	volatile bool data_changed;
	volatile bool preset_changed;
	volatile long pan_rsvd, tilt_rsvd, zoom_rsvd;
	volatile int preset_rsvd;
	volatile long zoom_got;
	volatile long fine_pan,
		fine_tilt;        // wanted speed in hundredths of the speed-table unit, for a head that takes it
	bool fine_ok;             // the device at the other end is an X70 head with fine speeds
	volatile long head_st;    // the head's last answer to "do you obey?": pan | tilt << 4; -1 = none
	volatile long head_st_ms; // when that answer came (milliseconds, wraps; compared as a difference)
	uint64_t head_ask_ns;
	std::string x70_at; // address:port where an X70 head answered
	void ask_head_state();

	static void *thread_main(void *);
	void thread_connect();
	void thread_loop();
	float raw2zoomfactor(int);

public:
	libvisca_thread();
	~libvisca_thread() override;

	void set_config(struct obs_data *data) override; // and attempt to connect

	void set_pantilt_speed(int pan, int tilt) override
	{
		os_atomic_set_long(&pan_rsvd, pan);
		os_atomic_set_long(&tilt_rsvd, tilt);
	}
	void set_pantiltzoom_speed(float pan, float tilt, float zoom) override
	{
		(void)zoom;
		os_atomic_set_long(&fine_pan, (long)(pan < 0 ? pan * 100.0f - 0.5f : pan * 100.0f + 0.5f));
		os_atomic_set_long(&fine_tilt, (long)(tilt < 0 ? tilt * 100.0f - 0.5f : tilt * 100.0f + 0.5f));
	}
	bool directions_fixed() override { return fine_ok; }
	int head_state(int axis) override
	{
		const long v = os_atomic_load_long(&head_st);
		const long t = os_atomic_load_long(&head_st_ms);
		const long now = (long)(os_gettime_ns() / 1000000ULL);
		if (!fine_ok || v < 0 || (int32_t)((uint32_t)now - (uint32_t)t) > 1000)
			return -1;
		return (int)((v >> (axis ? 4 : 0)) & 15);
	}
	void set_zoom_speed(int zoom) override { os_atomic_set_long(&zoom_rsvd, zoom); }
	void recall_preset(int preset) override
	{
		preset_rsvd = preset;
		os_atomic_set_bool(&preset_changed, true);
	}
	float get_zoom() override { return raw2zoomfactor(os_atomic_load_long(&zoom_got)); }

	inline static bool check_data(obs_data_t *data)
	{
		if (!obs_data_get_string(data, "address"))
			return false;
		if (obs_data_get_int(data, "port") <= 0)
			return false;
		return true;
	}
	static bool ptz_type_modified(obs_properties_t *group_output, obs_data_t *settings);
};
