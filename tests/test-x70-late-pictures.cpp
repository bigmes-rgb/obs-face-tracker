// When the dock says that OBS shows pictures late (src/x70-late-pictures.hpp).
//   g++ -O2 -std=c++17 tests/test-x70-late-pictures.cpp -o test-x70-late-pictures
#include "../src/x70-late-pictures.hpp"
#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *what, double value, const char *cond)
{
	printf("  [%s] %-72s %8.4f   (pass: %s)\n", ok ? " ok " : "FAIL", what, value, cond);
	failures += !ok;
}

int main()
{
	x70::late_pictures l;
	double t = 100.0;
	uint32_t all = 1000, late = 50; // (what was late before is not counted)
	double said_at = -1.0, gone_at = -1.0;
	// share: of the pictures late from now on; asked four times a second, as the dock does
	auto run = [&](double seconds, double share) {
		double owed = 0.0;
		for (int i = 0; i < (int)(seconds * 4); i++) {
			t += 0.25;
			all += 15;
			owed += 15 * share;
			late += (uint32_t)owed;
			owed -= (uint32_t)owed;
			l.add(t, late, all);
			if (l.show() && said_at < 0.0)
				said_at = t;
			if (!l.show() && said_at > 0.0 && gone_at < 0.0)
				gone_at = t;
		}
	};
	run(60, 0.0);
	check(!l.show(), "all in time: nothing is said", l.share(), "no");
	run(60, 0.013);
	check(!l.show(), "1.3 % late (the church's computer at rest): nothing is said", l.share(), "no");
	const double t0 = t;
	run(60, 0.09);
	check(l.show(), "9 % late (the same while the camera follows): said", l.share(), "yes");
	check(l.share() > 0.085f && l.share() < 0.095f, "...with the right share", l.share(), "0.09");
	check(said_at - t0 > 0.5 && said_at - t0 < 10.0, "...after (s)", said_at - t0, "< 10");
	run(10, 0.013);
	check(gone_at < 0.0, "a calmer moment: still said", l.share(), "no flicker");
	const double t1 = t;
	run(40, 0.001);
	check(gone_at > 0.0 && gone_at - t1 < 21.0, "in time again: gone after (s)", gone_at - t1, "< 21");
	// OBS's video settings change: its counters start again
	all = 0;
	late = 0;
	run(5, 0.5);
	check(!l.show(), "the counters start again: nothing is said from 5 s of them", l.share(), "no");
	run(10, 0.5);
	check(l.show(), "...then it counts on", l.share(), "yes");
	// nobody asks for ten minutes, and OBS was late in some of them (6 % in all); asked again, all is in time
	run(60, 0.0);
	check(!l.show(), "in time again", l.share(), "no");
	t += 600;
	all += 36000;
	late += 2160;
	said_at = -1.0;
	run(60, 0.0);
	check(said_at < 0.0, "late while nobody asked: nothing is said of it afterwards", l.share(), "no");
	printf("%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures != 0;
}
