// How often the detector and the follower run (src/work-pace.hpp).
//   g++ -O2 -std=c++17 -Wall -Wextra -Werror tests/test-work-pace.cpp -o test-work-pace && ./test-work-pace
#include "../src/work-pace.hpp"
#include <cstdio>

static int failures = 0;

static void check(bool ok, const char *what, double got)
{
	printf("  [%s] %-88s %.2f\n", ok ? " ok " : "FAIL", what, got);
	if (!ok)
		failures++;
}

static pt_det person(float x, float h, float score = 0.8f)
{
	pt_det d{};
	d.x0 = x - 0.2f * h, d.x1 = x + 0.2f * h, d.y0 = 100.0f, d.y1 = 100.0f + h;
	d.score = score;
	return d;
}

// 20 s of following on a PC where a look and a picture of the follower take this long: the share of a thread each gets
struct use_s
{
	double look, follow;
	double sum() const { return look + follow; }
};
static use_s run(float look_ms, float follow_ms, double from = 5.0)
{
	const work_pace p;
	paced pictures;
	look_pace looks;
	use_s u = {0, 0};
	double look_t = -9.0, look_end = -9.0, fol_end = -9.0;
	const float box[4] = {500.0f, 100.0f, 700.0f, 600.0f};
	for (int i = 0; i < 30 * 25; i++) {
		const double t = i / 30.0;
		const bool count = t >= from;
		if (look_end > 0.0 && t >= look_end) {
			looks.looked(p, t, true, box, {person(600.0f, 500.0f)});
			look_end = -9.0;
		}
		if (look_end < 0.0 && t - look_t >= looks.gap(p, t, 0.1, look_ms) - 1e-6) {
			look_t = t;
			look_end = t + 1e-3 * look_ms;
			u.look += count ? 1e-3 * look_ms : 0.0;
		}
		if (t >= fol_end && pictures.due(t)) {
			pictures.ran(t, work_pace::gap(follow_ms, p.follow));
			fol_end = t + 1e-3 * follow_ms;
			u.follow += count ? 1e-3 * follow_ms : 0.0;
		}
	}
	const double s = 25.0 - from;
	return {100.0 * u.look / s, 100.0 * u.follow / s};
}

int main()
{
	printf("== the PC at the church (27 Dec 2026): a look 0.18 s, a picture of the follower with its pose 56 ms\n");
	{
		const use_s u = run(182.0f, 56.0f);
		check(u.sum() < 85.0, "both together well below one thread, %", u.sum());
		check(u.look > 20.0, "... and both still at work: the detector, %", u.look);
		check(u.follow > 40.0, "... the follower, %", u.follow);
	}
	printf("== everything takes twice as long\n");
	{
		const use_s u = run(364.0f, 112.0f);
		check(u.sum() < 100.0, "still below one thread, %", u.sum());
	}
	printf("== a fast PC: nothing is held back that is of use\n");
	{
		const use_s u = run(30.0f, 11.5f);
		check(u.look > 21.0, "7 looks a second or more, %", u.look);
		check(u.follow > 34.0, "the follower on every picture, %", u.follow);
	}
	printf("== the detector's limit\n");
	{
		const work_pace p;
		const float box[4] = {500.0f, 100.0f, 700.0f, 600.0f};
		const pt_det own = person(600.0f, 500.0f), far_off = person(1300.0f, 500.0f),
			     close = person(860.0f, 500.0f);
		look_pace l;
		double t = 0.0;
		auto looks = [&](double s, bool following, const std::vector<pt_det> &all) {
			for (const double end = t + s; t < end; t += 0.3)
				l.looked(p, t, following, box, all);
		};
		looks(5.0, false, {});
		check(!l.settled(t), "nobody followed: no limit", l.gap(p, t, 0.1, 200.0f));
		looks(1.0, true, {own});
		check(!l.settled(t), "just LOCKed: no limit", l.gap(p, t, 0.1, 200.0f));
		looks(4.0, true, {own, far_off});
		check(l.settled(t), "followed for a while, somebody further off: a look every 0.7 s",
		      l.gap(p, t, 0.1, 200.0f));
		check(l.gap(p, t, 0.1, 1500.0f) < 2.1,
		      "one look took 1.5 s: the next one starts within 0.5 s of its end", l.gap(p, t, 0.1, 1500.0f));
		looks(0.3, true, {own, far_off, close});
		check(!l.settled(t), "somebody comes near: no limit", l.gap(p, t, 0.1, 200.0f));
		looks(6.0, true, {own, far_off, close});
		check(l.settled(t), "... who stays: nothing new", l.gap(p, t, 0.1, 200.0f));
		looks(2.0, true, {own, far_off});
		looks(2.0, true, {own, far_off, close});
		check(l.settled(t), "... missed by the detector for 2 s: nothing new", l.gap(p, t, 0.1, 200.0f));
		looks(8.0, true, {own});
		looks(0.3, true, {own, close});
		check(!l.settled(t), "gone for 8 s and back: new", l.gap(p, t, 0.1, 200.0f));
		looks(5.0, true, {own, close});
		looks(0.3, false, {close});
		check(!l.settled(t), "lost: no limit", l.gap(p, t, 0.1, 200.0f));
	}
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}
