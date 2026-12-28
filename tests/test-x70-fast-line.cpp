// The second line to the head (src/x70-fast-line.cpp) beside the plugin's own connection (src/libvisca-thread.cpp),
// against tests/pretend-head.py, driven the way the tracker drives: 60 ticks a second, a new speed now and then.
//   test-x70-fast-line <port> <udp port or 0> <seconds> [measure]
// Prints how old the newest report was, tick by tick; with "measure" it only prints (for a before and after on a network
// with real losses), otherwise the values are checked.
#include <obs-module.h>
#include <util/platform.h>
#include "../src/libvisca-thread.hpp"
#include "../src/x70-fast-line.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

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

int main(int argc, char **argv)
{
	const int port = argc > 1 ? atoi(argv[1]) : 5678, udp = argc > 2 ? atoi(argv[2]) : 0;
	const double secs = argc > 3 ? atof(argv[3]) : 10.0;
	const bool measure = argc > 4 && strcmp(argv[4], "measure") == 0;
	if (udp) {
		x70::fast_line::test_address = "127.0.0.1";
		x70::fast_line::test_port = udp;
	}
	obs_data_t *d = obs_data_create();
	obs_data_set_string(d, "address", "127.0.0.1");
	obs_data_set_int(d, "port", port);
	auto *link = new libvisca_thread();
	link->set_config(d);
	obs_data_release(d);
	double t0 = now_s();
	while (now_s() - t0 < 6.0 && link->protocol() < 2)
		os_sleep_ms(20);
	printf("== the head's reports, second line %s\n", udp ? "on" : "off");
	if (link->protocol() < 2) {
		printf("no protocol 2\n");
		return 1;
	}
	auto *line = new x70::fast_line;
	std::vector<ptz_backend::head_report> all;
	std::vector<double> age;
	double newest = -1.0, worst_future = -1.0;
	int up = 0, ticks = 0, used = 0, sent = 0, answered = 0;
	t0 = now_s();
	for (double next = t0; next - t0 < secs; next += 1.0 / 60.0) {
		while (now_s() < next)
			os_sleep_ms(1);
		const double t = now_s();
		x70::head_dev head(link, *line);
		head.begin(t);
		std::vector<ptz_backend::head_report> r;
		head.take_reports(r);
		for (const auto &x : r) {
			all.push_back(x);
			newest = x.t;
			worst_future = std::max(worst_future, x.t - t);
		}
		// back and forth, 6 degrees a second, turning every 1.5 s, as fast as he ever walks
		head.set_speed_deg(std::fmod(t - t0, 3.0) < 1.5 ? 6.0f : -6.0f, 0.0f);
		up += head.link_up();
		ticks++;
		head.end();
		if (t - t0 > 1.0 && newest > 0)
			age.push_back(t - newest);
		const auto c = line->take_counts();
		used += c.used;
		sent += c.sent;
		answered += c.answered;
	}
	std::vector<double> s = age;
	std::sort(s.begin(), s.end());
	auto part = [&](double lim) {
		return 100.0 * (double)(s.end() - std::upper_bound(s.begin(), s.end(), lim)) / (double)s.size();
	};
	int gaps = 0;
	double gap = 0.0, step = 0.0;
	bool mono = true;
	for (size_t i = 1; i < all.size(); i++) {
		const double dt = all[i].t - all[i - 1].t;
		gap = std::max(gap, dt);
		gaps += dt > 0.35;
		mono &= dt > 0;
		// the head's speed never passes 6 degrees a second: a report under a wrong time shows as a jump
		step = std::max(step, std::fabs(all[i].pan - all[i - 1].pan) - 6.1 * dt);
	}
	printf("  reports %zu; age of the newest: middle %.0f ms, 99 of 100 under %.0f ms, worst %.2f s; older than 0.3 s "
	       "%.1f %% of the time, than 1.6 s %.1f %%\n",
	       all.size(), 1000 * s[s.size() / 2], 1000 * s[s.size() * 99 / 100], s.back(), part(0.3), part(1.6));
	printf("  silences over 0.35 s: %d, longest %.2f s; second line: %d sent, %d answered, %d used; link up %.0f %%\n",
	       gaps, gap, sent, answered, used, 100.0 * up / ticks);
	check(mono, "report times keep increasing", mono, "1");
	check(worst_future <= 0.002, "no report time in the future (s)", worst_future, "<= 0.002");
	if (!measure) {
		check(s.back() < 0.3, "age of the newest report, worst (s)", s.back(), "< 0.3");
		check(step < 0.12, "every report is where the head was at its time (deg past its speed)", step, "< 0.12");
		check(up == ticks, "the link counts as up all the time (ticks it did not)", ticks - up, "0");
		check(sent > 20 * secs && answered > 0.95 * sent, "the second line answers (part)",
		      sent ? (double)answered / sent : 0, "> 0.95");
	} else {
		printf("  largest step past the head's speed: %.2f degrees\n", step);
	}
	delete line;
	link->release();
	os_sleep_ms(200);
	if (!measure)
		printf("%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}
