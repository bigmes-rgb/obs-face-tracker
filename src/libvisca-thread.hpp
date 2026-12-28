#pragma once

#include <util/threading.h>
#include <util/platform.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>
// #include "libvisca.h"
#include "ptz-backend.hpp"

class libvisca_thread : public ptz_backend {
	pthread_mutex_t mutex;
	struct _VISCA_interface *iface;
	struct _VISCA_camera *camera;
	struct obs_data *data;
	volatile bool data_changed;
	long config_gen = 0; // changes with every new address (under mutex)
	volatile bool preset_changed;
	volatile long pan_rsvd, tilt_rsvd, zoom_rsvd;
	volatile int preset_rsvd;
	volatile long zoom_got;
	volatile long fine_pan,
		fine_tilt;        // wanted speed in hundredths of the speed-table unit, for a head that takes it
	volatile long ptz_set_ms; // when the older law last set pan/tilt speeds, ms (wraps; compared as a difference)
	bool fine_ok;             // the device at the other end is an X70 head with fine speeds
	volatile long head_st;    // the head's last answer to "do you obey?": pan | tilt << 4; -1 = none
	volatile long head_st_ms; // when that answer came (milliseconds, wraps; compared as a difference)
	uint64_t head_ask_ns;
	std::string x70_at; // address:port where an X70 head answered
	std::string v2_at;  // address:port where a head said it speaks protocol 2
	void ask_head_state();

	// ---- protocol 2 (X70 head firmware of Dec 2026 on): degrees per second, S-curve on the head, timestamped angle reports
	volatile long proto;                  // 0 not an X70 head, 1 older X70 head, 2 protocol 2
	volatile long v2_pan, v2_tilt;        // wanted speeds, hundredths of a degree per second
	volatile long prof_a, prof_d, prof_j; // profile: tenths of deg/s^2 (accel, braking), deg/s^3 (jerk)
	volatile bool prof_changed;
	pthread_mutex_t rep_mutex;
	std::vector<head_report> reports; // received, not yet taken (under rep_mutex)
	head_report last_rep;             // newest (under rep_mutex)
	bool have_rep;
	// The head's millisecond clock against the plugin's: the smallest (arrival - head time) over the last seconds is
	// the clock offset plus the shortest one-way trip, which is as close to the truth as can be measured.
	std::deque<std::pair<double, double>> clock_offsets;
	volatile long v2_set_ns_ms; // when the protocol-2 path last set speeds, ms (it drives while this is recent)
	bool v2_exchange(bool with_speeds); // speeds out (or not), angle report back
	// telemetry since the last take_link_stats() (under rep_mutex)
	int st_exchanges = 0, st_failures = 0, st_reconnects = 0;
	bool connected_once = false;     // the link thread's: the first connection is not a reconnect
	unsigned st_rtt_hist[256] = {0}; // round trip, 2 ms bins
	float st_rtt_max = 0.0f;
	bool v2_send_profile();
	// the camera answers (link_up): set when a connection is made, and again when the connection in use answers
	volatile long link_state = 0;
	void link_answers(); // a request on the connection in use was answered
	// the tracker's status for the head's phone pages (under rep_mutex)
	tracker_status trk_st;
	bool trk_changed = false;
	uint64_t trk_sent_ns = 0;
	void v2_send_status_if_due();
	void log_stale_drops(); // a line in the OBS log when late replies were thrown away (see drain_socket)
	int ask_protocol();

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
		os_atomic_set_long(&ptz_set_ms, (long)(os_gettime_ns() / 1000000ULL));
		os_atomic_set_long(&pan_rsvd, pan);
		os_atomic_set_long(&tilt_rsvd, tilt);
	}
	void set_pantiltzoom_speed(float pan, float tilt, float zoom) override
	{
		(void)zoom;
		os_atomic_set_long(&ptz_set_ms, (long)(os_gettime_ns() / 1000000ULL));
		os_atomic_set_long(&fine_pan, (long)(pan < 0 ? pan * 100.0f - 0.5f : pan * 100.0f + 0.5f));
		os_atomic_set_long(&fine_tilt, (long)(tilt < 0 ? tilt * 100.0f - 0.5f : tilt * 100.0f + 0.5f));
	}
	bool directions_fixed() override { return fine_ok; }
	int protocol() override { return fine_ok ? (int)os_atomic_load_long(&proto) : 0; }
	bool link_up() override { return os_atomic_load_long(&link_state) != 0; }
	void set_tracker_status(const tracker_status &st) override
	{
		pthread_mutex_lock(&rep_mutex);
		if (!(st == trk_st)) {
			trk_st = st;
			trk_changed = true;
		}
		pthread_mutex_unlock(&rep_mutex);
	}
	void set_speed_deg(float pan, float tilt) override
	{
		os_atomic_set_long(&v2_set_ns_ms, (long)(os_gettime_ns() / 1000000ULL));
		// (a speed that is not a number became full speed to the right in the limit below)
		if (!std::isfinite(pan))
			pan = 0.0f;
		if (!std::isfinite(tilt))
			tilt = 0.0f;
		os_atomic_set_long(&v2_pan, (long)lroundf((std::max)(-320.0f, (std::min)(320.0f, pan)) * 100.0f));
		os_atomic_set_long(&v2_tilt, (long)lroundf((std::max)(-320.0f, (std::min)(320.0f, tilt)) * 100.0f));
	}
	void set_profile(float accel, float decel, float jerk) override
	{
		const long a = lroundf((std::max)(0.5f, (std::min)(200.0f, accel)) * 10.0f);
		const long d = lroundf((std::max)(0.5f, (std::min)(300.0f, decel)) * 10.0f);
		const long j = lroundf((std::max)(5.0f, (std::min)(3000.0f, jerk)));
		if (a != os_atomic_load_long(&prof_a) || d != os_atomic_load_long(&prof_d) ||
		    j != os_atomic_load_long(&prof_j)) {
			os_atomic_set_long(&prof_a, a);
			os_atomic_set_long(&prof_d, d);
			os_atomic_set_long(&prof_j, j);
			os_atomic_set_bool(&prof_changed, true);
		}
	}
	void take_reports(std::vector<head_report> &out) override
	{
		pthread_mutex_lock(&rep_mutex);
		out.swap(reports);
		reports.clear();
		pthread_mutex_unlock(&rep_mutex);
	}
	bool take_link_stats(link_stats &out) override
	{
		log_stale_drops();
		pthread_mutex_lock(&rep_mutex);
		out = link_stats();
		out.exchanges = st_exchanges;
		out.failures = st_failures;
		out.reconnects = st_reconnects;
		out.rtt_max_ms = st_rtt_max;
		unsigned n = 0;
		for (unsigned c : st_rtt_hist)
			n += c;
		unsigned acc = 0;
		bool med = false;
		for (int i = 0; i < 256 && n > 0; i++) {
			acc += st_rtt_hist[i];
			if (!med && acc * 2 >= n) {
				out.rtt_median_ms = (std::min)(2.0f * i + 1.0f, st_rtt_max); // 2 ms bins: the middle
				med = true;
			}
			if (acc * 100 >= n * 95) {
				out.rtt_p95_ms = (std::min)(2.0f * i + 1.0f, st_rtt_max);
				break;
			}
		}
		st_exchanges = st_failures = st_reconnects = 0;
		for (unsigned &c : st_rtt_hist)
			c = 0;
		st_rtt_max = 0.0f;
		pthread_mutex_unlock(&rep_mutex);
		return true;
	}
	int head_state(int axis) override
	{
		if (protocol() >= 2) {
			pthread_mutex_lock(&rep_mutex);
			const bool ok = have_rep && os_gettime_ns() * 1e-9 - last_rep.t < 1.0;
			const int st = ok ? (axis ? last_rep.st_tilt : last_rep.st_pan) : -1;
			pthread_mutex_unlock(&rep_mutex);
			return st;
		}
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
