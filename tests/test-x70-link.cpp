// The plugin's camera link (src/libvisca-thread.cpp) against tests/pretend-head.py: protocol detection, the combined
// "speeds and angle report" exchange, the head's clock, the profile message, head states, and the older-head fallback.
// Run by tests/run-link-test.sh, which starts the pretend head. Exit code = number of failed checks.
#include <obs-module.h>
#include <util/platform.h>
#include "../src/libvisca-thread.hpp"
#include "../src/x70-motion-profile.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

static int failures = 0;
static void check(bool ok, const char *what, double v, const char *cond)
{
	printf("  [%s] %-60s %10.4f   (pass: %s)\n", ok ? " ok " : "FAIL", what, v, cond);
	if (!ok)
		failures++;
}
static double now_s()
{
	return (double)os_gettime_ns() * 1e-9;
}

// slow-connect: the camera's address has nothing that finishes a connection (a full listening queue: the connection
// hangs, as it does at home without the head, or when the head is off the Wi-Fi). Changing a filter setting must not
// wait for that (OBS calls the filter's update on its video thread: build 89 froze all video for the length of the
// try when "Choosing the person" was switched), and the link must give up on that address within its time limit and
// take the right one.
static int slow_connect_test(int head_port)
{
	printf("== a camera address where the connection hangs, then the right one\n");
	int lsock = socket(AF_INET, SOCK_STREAM, 0);
	int one = 1;
	setsockopt(lsock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	sa.sin_port = 0;
	if (bind(lsock, (struct sockaddr *)&sa, sizeof(sa)) || listen(lsock, 0)) {
		printf("cannot listen\n");
		return 1;
	}
	socklen_t sl = sizeof(sa);
	getsockname(lsock, (struct sockaddr *)&sa, &sl);
	const int hang_port = ntohs(sa.sin_port);
	std::vector<int> fill; // fill the queue: later connections get no answer at all
	for (int i = 0; i < 4; i++) {
		int c = socket(AF_INET, SOCK_STREAM, 0);
		fcntl(c, F_SETFL, O_NONBLOCK);
		connect(c, (struct sockaddr *)&sa, sizeof(sa));
		fill.push_back(c);
	}
	os_sleep_ms(200);

	obs_data_t *d = obs_data_create();
	obs_data_set_string(d, "address", "127.0.0.1");
	obs_data_set_int(d, "port", hang_port);
	auto *link = new libvisca_thread();
	link->set_config(d);
	obs_data_release(d);
	os_sleep_ms(500); // the link is inside its connection try now

	double worst = 0.0;
	for (int i = 0; i < 5; i++) { // settings changes while it tries (the same address: as for Manual / Automatic)
		obs_data_t *same = obs_data_create();
		obs_data_set_string(same, "address", "127.0.0.1");
		obs_data_set_int(same, "port", hang_port);
		const double t0 = now_s();
		link->set_config(same);
		worst = std::max(worst, now_s() - t0);
		obs_data_release(same);
		os_sleep_ms(100);
	}
	check(worst < 0.05, "a settings change while connecting waits (s, worst of 5)", worst, "< 0.05");

	obs_data_t *right = obs_data_create();
	obs_data_set_string(right, "address", "127.0.0.1");
	obs_data_set_int(right, "port", head_port);
	double t0 = now_s();
	link->set_config(right);
	const double waited = now_s() - t0;
	obs_data_release(right);
	check(waited < 0.05, "the new address is taken without waiting (s)", waited, "< 0.05");
	t0 = now_s();
	while (now_s() - t0 < 8.0 && link->protocol() < 2)
		os_sleep_ms(20);
	const double took = now_s() - t0;
	check(link->protocol() == 2, "then it connects to the head at the new address", link->protocol(), "2");
	check(took < 4.0, "... within (s: the hanging try gives up after 1.5 s)", took, "< 4");
	link->release();
	os_sleep_ms(200);
	for (int c : fill)
		close(c);
	close(lsock);
	return failures;
}

// legacy-stop: the older law drives (a head not calibrated yet, or an older head) and sets a speed on every picture.
// When the pictures stop (the filter switched off, the capture signal lost, OBS stalled) nothing sets a speed any
// more. The link used to repeat the last speed every 0.4 s on its own, so the head's 3 s stop timer never fired and
// the camera turned on to its limit. It must stop within about 1 s. Then the same after protocol 2 took over: when
// protocol 2 stops, the older law's last speed must not come back (it can be the other way).
static int legacy_stop_test(libvisca_thread *link)
{
	struct rep
	{
		double t;
		float pan, vpan;
	};
	std::vector<rep> all;
	// what = 0: nothing sets a speed, 1: the older law at `speed` (table units), 2: protocol 2 at `speed` (deg/s);
	// every 33 ms, as OBS's pictures at 30 a second
	auto run = [&](double secs, int what, float speed) {
		const double t0 = now_s();
		double last_set = -1.0;
		while (now_s() - t0 < secs) {
			if (what == 1)
				link->set_pantiltzoom_speed(speed, 0.0f, 0.0f);
			else if (what == 2)
				link->set_speed_deg(speed, 0.0f);
			if (what)
				last_set = now_s();
			std::vector<ptz_backend::head_report> r;
			link->take_reports(r);
			for (auto &x : r)
				all.push_back({x.t, x.pan, x.vpan});
			os_sleep_ms(33);
		}
		return last_set;
	};
	// after `from`: when the camera was still for good (s after `from`), its fastest speed the wrong way (deg/s, + =
	// the way `bad` points), and how far it went in the last `tail` seconds (deg)
	auto after = [&](double from, double to, float bad, double tail, double &still, float &wrong, float &drift) {
		still = -1.0;
		wrong = 0.0f;
		float p0 = NAN, p1 = NAN;
		for (auto &x : all) {
			if (x.t < from || x.t > to)
				continue;
			if (std::fabs(x.vpan) > 0.02f)
				still = -1.0;
			else if (still < 0.0)
				still = x.t - from;
			wrong = std::max(wrong, x.vpan * bad);
			if (x.t >= to - tail) {
				if (std::isnan(p0))
					p0 = x.pan;
				p1 = x.pan;
			}
		}
		drift = std::isnan(p0) ? 99.0f : std::fabs(p1 - p0);
	};
	// 1. the older law at 6 table units (1.2 deg/s on the head) for 3 s, then nothing for 5 s
	const double a_last = run(3.0, 1, 6.0f);
	float vmax = 0.0f;
	for (auto &x : all)
		vmax = std::max(vmax, x.vpan);
	check(vmax > 1.1f, "the older law drives the camera (deg/s)", vmax, "> 1.1");
	run(5.0, 0, 0.0f);
	double still;
	float wrong, drift;
	after(a_last, now_s(), -1.0f, 2.5, still, wrong, drift);
	// (stopped 0.5 s after the last speed, then about 0.3 s of braking from 1.2 deg/s; before, it never stopped)
	check(still >= 0.0 && still < 1.1, "speeds stop: the camera is still within (s)", still, "< 1.1");
	check(drift < 0.01f, "...and stays still (deg moved in the last 2.5 s)", drift, "< 0.01");
	// 2. the older law at +6 for 2 s, protocol 2 at -3 deg/s for 2 s, then nothing for 4 s (OBS stalls)
	run(2.0, 1, 6.0f);
	const double b_last = run(2.0, 2, -3.0f);
	run(4.0, 0, 0.0f);
	after(b_last, now_s(), 1.0f, 2.0, still, wrong, drift);
	check(wrong < 0.05f, "protocol 2 stops: the older law's last speed does not come back (deg/s)", wrong,
	      "< 0.05");
	// (from 3 deg/s: stopped 0.5 s after the last speed, then 0.4 s of braking)
	check(still >= 0.0 && still < 1.2, "...the camera is still within (s)", still, "< 1.2");
	check(drift < 0.01f, "...and stays still (deg moved in the last 2 s)", drift, "< 0.01");
	link->release();
	os_sleep_ms(200);
	printf("%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}

int main(int argc, char **argv)
{
	const int port = argc > 1 ? atoi(argv[1]) : 5678;
	const char *mode =
		argc > 2
			? argv[2]
			: "v2"; // v2 / legacy / blocked / late / outage / refuse / slow-connect / proto-lost / lag-reconnect / legacy-stop / held-reply
	if (strcmp(mode, "slow-connect") == 0)
		return slow_connect_test(port);
	obs_data_t *d = obs_data_create();
	obs_data_set_string(d, "address", "127.0.0.1");
	obs_data_set_int(d, "port", port);
	auto *link = new libvisca_thread();
	link->set_config(d);
	obs_data_release(d);
	const double t_start = now_s();
	while (now_s() - t_start < 4.0 && link->protocol() == 0)
		os_sleep_ms(20);
	printf("== camera link against the pretend head (%s)\n", mode);
	if (strcmp(mode, "proto-lost") == 0) {
		// The answers to the protocol question are lost on the first connection (pretend-head --no-proto-first; a
		// slow Wi-Fi spell). Before, the head was taken for an older one for the whole connection: the older law
		// drove, with its 3 s stop timer and no session log. The link must ask again and come up on protocol 2.
		const double w0 = now_s();
		while (now_s() - w0 < 10.0 && !(link->protocol() == 2 && link->link_up()))
			os_sleep_ms(20);
		check(link->protocol() == 2 && link->link_up(), "protocol answer lost at first: protocol 2 again (s)",
		      now_s() - t_start, "< 10");
		link->release();
		os_sleep_ms(200);
		printf("%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
		return failures;
	}
	if (strcmp(mode, "lag-reconnect") == 0) {
		// Through tests/lag-proxy.py: replies dropped 3-7 s (the link gives up and connects again), then each reply
		// 0.9 s late 7-13 s. Late replies answer the wrong question (VISCA over TCP has no sequence numbers): the late
		// camera information was read as the protocol answer, so the protocol-2 head was taken for an older one and
		// stayed on the older law, green, for the rest of the connection (seen 16 s after the Wi-Fi healed). Driven as
		// the plugin drives: protocol 2 speeds when it is on protocol 2, the older law's speed otherwise.
		double back_at = -1.0;
		bool p2_end = false;
		while (now_s() - t_start < 22.0) {
			const double t = now_s() - t_start;
			if (link->protocol() >= 2)
				link->set_speed_deg(2.0f, 0.0f);
			else
				link->set_pantiltzoom_speed(4.0f, 0.0f, 0.0f);
			std::vector<ptz_backend::head_report> r;
			link->take_reports(r);
			const bool p2 = link->protocol() == 2 && link->link_up();
			if (t > 13.0 && p2 && back_at < 0.0)
				back_at = t;
			p2_end = p2;
			os_sleep_ms(20);
		}
		check(back_at > 0.0 && back_at < 18.0, "after a reconnect into a slow spell: protocol 2 again (s)",
		      back_at, "< 18 (the spell ends at 13)");
		check(p2_end, "...and still on protocol 2 at the end", p2_end, "1");
		link->release();
		os_sleep_ms(200);
		printf("%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
		return failures;
	}
	if (strcmp(mode, "legacy") == 0) {
		check(link->protocol() == 1, "an older X70 head: protocol 1 (exact-speed command)", link->protocol(),
		      "1");
		link->release();
		os_sleep_ms(200);
		return failures;
	}
	check(link->protocol() == 2, "protocol 2 detected", link->protocol(), "2");
	link->set_profile(10.0f, 16.0f, 70.0f);
	{ // the status for the head's phone pages ("Following him ->", calibrated, 13.1 degrees, 120 ms, 0.30 degrees)
		ptz_backend::tracker_status ts;
		ts.id = 11;
		ts.level = 1;
		ts.dir = 2;
		ts.flags = 1 | 2 | 4 | 8;
		ts.people = 1;
		ts.width10 = 131;
		ts.delay_ms = 120;
		ts.play100 = 30;
		link->set_tracker_status(ts);
	}
	check(link->link_up(), "the camera answers (link up)", link->link_up(), "1");
	if (strcmp(mode, "legacy-stop") == 0)
		return legacy_stop_test(link);
	if (strcmp(mode, "outage") == 0) {
		// The head stops answering (pretend-head --outage 2:12) while the tracker drives it: the link gives up and
		// asks again, gets no answer and is marked down ("No camera connection"). Then the tracker stops asking for
		// movement (he stands still, or is lost). When the head answers again, the link must come back by itself,
		// without a movement command and without touching the settings (6 Dec 2026: it stayed down until LOCK made
		// the tracker move).
		const double w0 = now_s();
		while (now_s() - w0 < 14.0 && link->link_up()) {
			link->set_speed_deg(1.0f, 0.0f);
			os_sleep_ms(20);
		}
		const double t_down = now_s() - w0;
		check(!link->link_up(), "head silent while driven: link marked down (s)", t_down, "< 14");
		// idle from here: no speeds are set any more
		const double w1 = now_s();
		while (now_s() - w1 < 20.0 && !link->link_up())
			os_sleep_ms(50);
		const double t_back = now_s() - w0;
		check(link->link_up(), "idle, head answering again: link back by itself (s after drive start)", t_back,
		      "< 20 + down time");
		check(link->protocol() == 2, "back on protocol 2", link->protocol(), "2");
		link->release();
		os_sleep_ms(200);
		printf("%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
		return failures;
	}
	if (strcmp(mode, "refuse") == 0) {
		// Sunday 6 Dec 2026, 13:54: replies stopped for a moment (slow Wi-Fi), the link gave up and tried a new
		// connection, which could not be made; the old one carried on and the camera kept following him, but the
		// dock said "No camera connection" for 16 minutes. Here: pretend-head --outage 2:6 --refuse 2:30, driven all
		// the time. Once the old connection answers again (8 s), the link must be up again, long before the head
		// takes new connections (32 s).
		const double w0 = now_s();
		bool went_down = false;
		double t_down = -1.0, t_back = -1.0;
		while (now_s() - w0 < 20.0) {
			link->set_speed_deg(1.0f, 0.0f);
			std::vector<ptz_backend::head_report> r;
			link->take_reports(r);
			const bool up = link->link_up();
			if (!up && !went_down) {
				went_down = true;
				t_down = now_s() - w0;
			}
			if (up && went_down) {
				t_back = now_s() - w0;
				break;
			}
			os_sleep_ms(20);
		}
		check(went_down, "head silent, no new connection possible: link marked down (s after drive start)",
		      t_down, "a value");
		check(t_back > 0.0 && t_back < 12.0,
		      "old connection answering again: link up again, without a new connection (s after drive start)",
		      t_back, "< 12 (the head refuses new connections until 32 s)");
		check(link->protocol() == 2, "still protocol 2", link->protocol(), "2");
		link->release();
		os_sleep_ms(200);
		printf("%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
		return failures;
	}
	if (strcmp(mode, "held-reply") == 0) {
		// Replies stop for 1.2 s, 1.2 s, 2.2 s and 0.4 s and then come all at once, in order (tests/lag-proxy.py
		// --hold: one packet from the head lost on the Wi-Fi and sent again), while the head turns at a steady
		// 4 deg/s. 13 Dec 2026: the first reply after such a spell, 1.2 s old, was taken for the answer to the
		// request then waiting and stamped with the present time (the camera seemed 3.8 degrees from where it
		// was), and the plugin sent no speeds for 0.7 s at a time, so the head's own stop timer (0.6 s) braked it.
		std::vector<ptz_backend::head_report> all;
		const double t0 = now_s();
		while (now_s() - t0 < 14.5) {
			link->set_speed_deg(4.0f, 0.0f);
			std::vector<ptz_backend::head_report> r;
			link->take_reports(r);
			all.insert(all.end(), r.begin(), r.end());
			os_sleep_ms(15);
		}
		link->set_speed_deg(0, 0);
		// at a steady speed every report lies on one line, pan = c + 4 t; c from the middle one
		std::vector<double> cs;
		size_t first = all.size();
		for (size_t i = 0; i < all.size(); i++)
			if (all[i].t - t0 > 1.5) {
				first = (std::min)(first, i);
				cs.push_back(all[i].pan - 4.0 * (all[i].t - t0));
			}
		std::vector<double> sorted = cs;
		std::sort(sorted.begin(), sorted.end());
		const double c = sorted.empty() ? 0.0 : sorted[sorted.size() / 2];
		double off_line = 0.0, gap = 0.0, slowest = 99.0;
		bool mono = true;
		int in_holds = 0;
		for (size_t i = first; i < all.size(); i++) {
			off_line = (std::max)(off_line, std::fabs(cs[i - first] - c));
			slowest = (std::min)(slowest, (double)all[i].vpan);
			if (i > first) {
				gap = (std::max)(gap, all[i].t - all[i - 1].t);
				mono &= all[i].t > all[i - 1].t;
			}
		}
		// requests go out 25 ms apart, and 0.2 s apart while replies are held up: count the reports from those
		for (size_t i = first; i + 1 < all.size(); i++)
			if (all[i + 1].t - all[i].t > 0.1)
				in_holds++;
		ptz_backend::link_stats ls;
		link->take_link_stats(ls);
		check(all.size() > 300, "angle reports received", (double)all.size(), "> 300");
		check(off_line < 0.15, "every report is where the head was at its time (deg off its path, worst)",
		      off_line, "< 0.15");
		check(mono, "report times keep increasing", mono, "1");
		check(gap < 0.30, "the head's path through the spells is known (s between reports, worst)", gap,
		      "< 0.30");
		check(in_holds >= 20, "...from the replies that were held up (reports more than 0.1 s apart)", in_holds,
		      ">= 20");
		check(slowest > 3.9, "the head kept getting its speeds: it never braked (deg/s, slowest)", slowest,
		      "> 3.9");
		check(ls.reconnects == 0 && link->link_up(), "the connection was kept (reconnects)", ls.reconnects,
		      "0");
		link->release();
		os_sleep_ms(200);
		printf("%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
		return failures;
	}
	const bool late = strcmp(mode, "late") == 0;
	if (late) {
		// The pretend head answers two requests 0.9 s late, after the plugin has stopped waiting (700 ms). Without
		// care those answers stay in the connection and every later answer is read one request late; once the head's
		// clock is fitted only to such answers (after 10 s), every angle is stamped late (the church PC, 29 Nov:
		// a "round trip" of 1 ms, angles about 150 ms old, a video delay measured as 0 ms, and overshoot).
		const double w0 = now_s();
		while (now_s() - w0 < 12.0) {
			link->set_speed_deg(0, 0);
			std::vector<ptz_backend::head_report> r;
			link->take_reports(r);
			os_sleep_ms(15);
		}
		ptz_backend::link_stats before;
		link->take_link_stats(before);
		check(before.failures >= 1, "the late answers were noticed (requests given up)", before.failures,
		      ">= 1");
	}
	// script: still 0.5 s, pan +4 deg/s 1.5 s, still 1.2 s, tilt -2 deg/s 1.0 s, still 1.2 s
	struct seg
	{
		double t1;
		float p, t;
	} script[] = {{0.5, 0, 0}, {2.0, 4, 0}, {3.2, 0, 0}, {4.2, 0, -2}, {5.4, 0, 0}};
	std::vector<ptz_backend::head_report> all;
	const double t0 = now_s();
	double worst_future = 0, worst_age = 0;
	while (now_s() - t0 < 5.4) {
		const double t = now_s() - t0;
		float vp = 0, vt = 0;
		for (auto &s : script)
			if (t < s.t1) {
				vp = s.p;
				vt = s.t;
				break;
			}
		link->set_speed_deg(vp, vt);
		std::vector<ptz_backend::head_report> r;
		link->take_reports(r);
		const double tn = now_s();
		for (auto &x : r) {
			worst_future = std::max(worst_future, x.t - tn);
			worst_age = std::max(worst_age, tn - x.t);
			all.push_back(x);
		}
		os_sleep_ms(15);
	}
	link->set_speed_deg(0, 0);
	const double dur = now_s() - t0;
	check(all.size() / dur >= 30.0, "angle reports per second", all.size() / dur, ">= 30");
	bool mono = true;
	for (size_t i = 1; i < all.size(); i++)
		mono &= all[i].t > all[i - 1].t;
	check(mono, "report times keep increasing", mono, "1");
	check(worst_future <= 0.002, "no report time in the future (s)", worst_future, "<= 0.002");
	check(worst_age <= 0.08, "reports reach the plugin within (s)", worst_age, "<= 0.08");
	// the head's motion, as the plugin's own model of the head predicts it (same profile, commands as sent)
	float peak = 0, pan_end = all.empty() ? 0 : all.back().pan, tilt_end = all.empty() ? 0 : all.back().tilt;
	for (auto &x : all)
		peak = std::max(peak, x.vpan);
	x70::profile_state ps;
	x70::profile_limits lim{10, 16, 70};
	float model = 0;
	for (double t = 0; t < 5.4; t += 0.001) {
		const float vt = (t >= 0.5 && t < 2.0) ? 4.0f : 0.0f;
		x70::profile_step(ps, vt, lim, 0.001f);
		model += ps.v * 0.001f;
	}
	check(std::fabs(peak - 4.0f) < 0.05f, "pan speed reached (deg/s), commanded 4", peak, "4 +/- 0.05");
	check(std::fabs(pan_end - model) < 0.25f, "pan travelled (deg) against the profile model", pan_end - model,
	      "+/- 0.25");
	check(std::fabs(tilt_end + 2.0f) < 0.25f, "tilt travelled (deg), commanded -2 deg/s for 1 s", tilt_end,
	      "-2 +/- 0.25");
	check(link->head_state(0) == 0 && link->head_state(1) == 0, "head says it obeys (pan, tilt)",
	      link->head_state(0), "0");
	// the link's own telemetry (the X70-STATS2 line's link_per_s, rtt_ms, rtt_p95_ms, link_fail, reconnects)
	ptz_backend::link_stats ls;
	const bool have_ls = link->take_link_stats(ls);
	check(have_ls && ls.exchanges / dur >= 30.0, "link telemetry: exchanges per second", ls.exchanges / dur,
	      ">= 30");
	check(ls.rtt_median_ms > 0.0f && ls.rtt_median_ms <= 40.0f, "link telemetry: round trip, median (ms)",
	      ls.rtt_median_ms, "0 - 40");
	check(ls.rtt_p95_ms >= ls.rtt_median_ms && ls.rtt_max_ms >= ls.rtt_p95_ms,
	      "link telemetry: p95 and max in order", ls.rtt_p95_ms, ">= median, <= max");
	check(ls.failures == 0 && ls.reconnects == 0, "link telemetry: no failures or reconnects", ls.failures, "0");
	if (late) // each answer belongs to the request just sent: the head takes 2-12 ms, so a real round trip is >= 2 ms
		check(ls.rtt_median_ms >= 2.0f, "after late answers, still a real round trip (median ms)",
		      ls.rtt_median_ms, ">= 2");
	if (strcmp(mode, "blocked") == 0) {
		// (in this mode the pretend head refuses to move and says so)
	}
	link->release();
	os_sleep_ms(200);
	printf("%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}
