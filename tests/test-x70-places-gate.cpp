// The tracker gets the program's pictures only while the computer can take it (x70-places-gate.hpp): tried first, measured
// all the time, off at once and for five minutes when it does not hold. Made-up costs, 60 pictures a second.
//
//   g++ -O2 -std=c++17 -Wall -Wextra -Werror tests/test-x70-places-gate.cpp -o tpg && ./tpg
#include "../src/x70-late-pictures.hpp"
#include "../src/x70-places-gate.hpp"
#include <cstring>
#include <string>
#include <functional>

static int failures = 0;
static void check(bool ok, const char *what, double value, const char *cond)
{
	printf("  [%s] %-66s %8.3f   (pass: %s)\n", ok ? " ok " : "FAIL", what, value, cond);
	failures += !ok;
}

struct pc
{
	std::function<float(int)> cost = [](int) { return 0.15f; }; // ms, of the i-th picture of the program
	std::function<float(double)> busy = [](double) { return 0.4f; };
	std::function<bool(double)> late = [](double) { return false; };
	std::function<float(double)> share = [](double) { return 0.031f; }; // of the pictures shown late
	std::function<bool(double)> wanted = [](double) { return true; };   // the X70 on air and somebody followed
};
struct result
{
	int made = 0, handed = 0, changes = 0, thrown = 0; // thrown away before the first one handed on
	double on_at = -1.0, off_at = -1.0, again_at = -1.0;
	std::string said;
	x70::places_gate gate;
};
static result run(const pc &c, double seconds)
{
	result r;
	for (int i = 0; i < (int)(60 * seconds); i++) {
		const double t = 100.0 + i / 60.0;
		if (r.gate.step(t, c.busy(t - 100.0), c.late(t - 100.0), c.share(t - 100.0))) {
			r.changes++;
			r.said += std::string(r.said.empty() ? "" : " | ") + r.gate.why();
			if (!r.gate.hand_on() && r.off_at < 0.0)
				r.off_at = t - 100.0;
		}
		if (!c.wanted(t - 100.0) || !r.gate.make(t))
			continue;
		r.made++;
		if (r.gate.hand_on()) {
			r.handed++;
			if (r.on_at < 0.0)
				r.on_at = t - 100.0;
			if (r.off_at >= 0.0 && r.again_at < 0.0)
				r.again_at = t - 100.0;
		} else if (r.handed == 0) {
			r.thrown++;
		}
		r.gate.made(c.cost(i));
	}
	return r;
}

int main()
{
	using gate = x70::places_gate;
	printf("== a computer that can take it\n");
	{
		const result r = run({}, 600.0);
		check(r.thrown == gate::TRY, "pictures thrown away first", r.thrown, "60");
		check(r.on_at >= 0.99 && r.on_at < 1.05, "handed on from (s)", r.on_at,
		      "1, as soon as they are measured");
		check(r.changes == 1 && r.off_at < 0.0, "changes in ten minutes", r.changes, "1");
		check(r.said.find("gets") != std::string::npos && r.said.find("0.15 ms") != std::string::npos,
		      "said once, with the numbers", (double)r.said.size(), "yes");
		printf("   \"%s\"\n", r.said.c_str());
	}
	printf("== nobody is followed for a while: no measuring, no decision\n");
	{
		pc c;
		c.wanted = [](double t) { return t > 30.0 && (t < 30.5 || t > 50.0); };
		const result r = run(c, 60.0);
		check(r.on_at > 50.4 && r.on_at < 50.6, "handed on from (s)", r.on_at,
		      "50.5: 30 pictures before, 30 now");
	}
	printf("== each picture takes too long\n");
	{
		pc c;
		c.cost = [](int) { return 0.6f; };
		const result r = run(c, 290.0);
		check(r.handed == 0, "never handed on", r.handed, "0");
		check(r.made == gate::TRY, "...and after the first 60 none is made", r.made, "60");
		check(r.changes == 1 && r.said.find("0.60 ms") != std::string::npos, "said once, with the numbers",
		      r.changes, "1");
		printf("   \"%s\"\n", r.said.c_str());
		const result q = run(c, 900.0);
		check(q.made == 3 * gate::TRY, "tried again every five minutes, in 15 minutes made", q.made, "180");
		check(q.handed == 0, "...and never handed on", q.handed, "0");
	}
	printf("== quick on average, but one in ten takes 2 ms\n");
	{
		pc c;
		c.cost = [](int i) { return i % 10 == 0 ? 2.0f : 0.1f; };
		const result r = run(c, 100.0);
		check(r.handed == 0 && r.changes == 1, "never handed on", r.handed, "0");
	}
	printf("== one in fifty takes 4 ms: that is how computers are\n");
	{
		pc c;
		c.cost = [](int i) { return i % 50 == 7 ? 4.0f : 0.15f; };
		const result r = run(c, 600.0);
		check(r.changes == 1 && r.off_at < 0.0, "handed on, and stays so", r.changes, "1");
	}
	printf("== it gets slow after a minute\n");
	{
		pc c;
		c.cost = [](int i) { return i > 3600 ? 3.0f : 0.15f; };
		const result r = run(c, 100.0);
		check(r.off_at > 60.0 && r.off_at < 60.3, "off at (s)", r.off_at, "within 0.3 s");
		const result s = run({[](int i) { return i > 3600 && i < 3700 ? 3.0f : 0.15f; }}, 400.0);
		check(s.again_at > s.off_at + gate::REST && s.again_at < s.off_at + gate::REST + 1.1,
		      "it was for a moment only: handed on again (s later)", s.again_at - s.off_at,
		      "300 and the 60 pictures");
	}
	printf("== OBS itself gets short of time\n");
	{
		pc c;
		c.busy = [](double t) { return t > 20.0 && t < 21.0 ? 0.8f : 0.5f; };
		const result r = run(c, 200.0);
		check(r.off_at >= 20.0 && r.off_at < 20.05, "off at (s)", r.off_at, "20, at once");
		check(r.again_at < 0.0 && r.said.find("OBS needs 80 %") != std::string::npos,
		      "...for five minutes, and said why", r.changes, "2 changes");
		c.busy = [](double) { return 0.4f; };
		c.late = [](double t) { return t > 20.0; };
		const result q = run(c, 200.0);
		check(q.off_at >= 20.0 && q.off_at < 20.05 && q.said.find("3.1 %") != std::string::npos,
		      "pictures shown late: off at (s), and said why", q.off_at, "20, at once");
		const result z = run(c, 900.0);
		check(z.again_at < 0.0, "...and not on again while that lasts", z.changes, "never");
	}
	printf("== OBS needs 85 %% of its time\n");
	{
		pc c;
		c.busy = [](double) { return 0.85f; };
		c.share = [](double t) { return t < 8.0 ? -1.0f : 0.0f; }; // (known after eight seconds)
		const result r = run(c, 600.0);
		check(r.on_at >= 8.0 && r.on_at < 8.05 && r.changes == 1,
		      "...and shows none late: handed on from (s), and stays so", r.on_at, "8, when that is known");
		c.share = [](double t) { return t < 8.0 ? -1.0f : t < 50.0 ? 0.0f : 0.0017f; };
		const result q = run(c, 200.0);
		check(q.off_at >= 50.0 && q.off_at < 50.05 && q.said.find("85 %") != std::string::npos &&
			      q.said.find("0.2 %") != std::string::npos,
		      "2 of 1,200 late: off at (s), and said why", q.off_at, "50, at once");
		c.share = [](double) { return 0.01f; };
		const result u = run(c, 100.0);
		check(u.handed == 0 && u.changes == 1, "...and shows 1 % late: never handed on", u.handed, "0");
		c.share = [](double) { return 0.0f; };
		c.busy = [](double) { return 0.95f; };
		const result z = run(c, 100.0);
		check(z.handed == 0, "it needs 95 %, none late: never handed on", z.handed, "0");
	}
	printf("== OBS needs 80 %% of its time; its own count of late pictures, from when it is switched on\n");
	for (const int fps : {60, 30})
		for (const int ones : {1, 2}) {
			x70::places_gate g;
			x70::late_pictures l;
			uint32_t all = 5000, late = 7;
			for (int i = 0; i < 40 * fps; i++) {
				const double t = 100.0 + (double)i / fps;
				all++;
				late += i == 3 * fps || (ones == 2 && i == 4 * fps);
				l.add(t, late, all);
				g.step(t, 0.8f, l.show(), l.share_of_many());
				if (g.make(t))
					g.made(0.1f);
			}
			// (one picture of the first 480 is more than one in a thousand)
			char what[100];
			snprintf(what, sizeof what, "%d late after 3 s, at %d pictures a second: handed on", ones, fps);
			check(g.hand_on() == (ones == 1), what, g.hand_on(), ones == 1 ? "1" : "0");
		}
	printf("== the second one, with words of its own\n");
	{
		x70::places_gate g("so it is", "not so");
		for (int i = 0; i < 100; i++) {
			g.step(i / 60.0, 0.4f, false, 0.0f);
			g.made(0.1f);
		}
		const bool on = g.hand_on() && std::strstr(g.why(), "so it is: one takes 0.10 ms") == g.why();
		for (int i = 100; i < 200; i++) {
			g.step(i / 60.0, 0.4f, false, 0.0f);
			g.made(0.7f);
		}
		check(on && !g.hand_on() && std::strstr(g.why(), "not so for five minutes: one takes") == g.why(),
		      "on, and off when it takes 0.7 ms", g.mean(), "said both times");
		g.start();
		for (int i = 0; i < 100; i++) {
			g.step(1000.0 + i / 60.0, 0.4f, false, 0.0f);
			g.made(0.1f);
		}
		check(std::strstr(g.why(), "so it is: ") == g.why(), "...the same after it is switched on again", 1,
		      "yes");
	}
	printf("== switched off and on again\n");
	{
		x70::places_gate g;
		for (int i = 0; i < 100; i++) {
			g.step(i / 60.0, 0.4f, false, 0.0f);
			g.made(0.1f);
		}
		const bool was = g.hand_on();
		g.start();
		check(was && !g.hand_on() && g.make(2.0), "it is tried from the start", g.hand_on(),
		      "not handed on at first");
		check(std::strcmp(g.now(2.0), "being tried") == 0, "...and the log's line says so", 1, "yes");
	}
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures != 0;
}
