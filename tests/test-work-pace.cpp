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
// speed: how quickly they move in the picture, body heights a second
static use_s run(float look_ms, float follow_ms, float speed = 0.0f, double from = 5.0)
{
	const work_pace p;
	follow_pace pictures;
	look_pace looks;
	use_s u = {0, 0};
	double look_t = -9.0, look_end = -9.0, fol_end = -9.0, fol_t = -9.0;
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
		if (fol_t >= 0.0 && t >= fol_end) {
			const float x = 500.0f * speed * (float)fol_t, b[4] = {x, 100.0f, x + 200.0f, 600.0f};
			pictures.at(fol_t, b);
			fol_t = -9.0;
		}
		if (fol_t < 0.0 && pictures.due(p, t, follow_ms)) {
			pictures.ran(p, t, follow_ms);
			fol_t = t;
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
	printf("== the same PC, they walk quickly: more pictures of the follower\n");
	{
		const use_s u = run(182.0f, 56.0f, 1.0f);
		check(u.follow > 75.0, "one body height a second: the follower, %", u.follow);
		check(u.sum() < 115.0, "... both together, for as long as it lasts, %", u.sum());
		check(run(182.0f, 56.0f, 0.15f).follow < 50.0, "a step to the side is not quick, %",
		      run(182.0f, 56.0f, 0.15f).follow);
		const work_pace p;
		follow_pace f;
		for (int i = 0; i < 20; i++) { // 10 pictures of a quick walk, then they stand
			const float x = 60.0f * (float)std::min(i, 10), b[4] = {x, 100.0f, x + 200.0f, 600.0f};
			f.at(10.0 + 0.1 * i, b);
			if (i == 2)
				check(f.quick(10.0 + 0.1 * i), "noticed by their third picture", i);
		}
		check(!f.quick(12.0), "they have stood for 1 s: over", 0);
		const float far_off[4] = {900.0f, 100.0f, 1100.0f, 600.0f};
		f.at(13.0, far_off);
		check(!f.quick(13.0), "somewhere else after a second without them: not a quick walk", 0);
		f.at(13.0, far_off);
		check(!f.quick(13.0) && p.follow_quick > p.follow, "the same picture twice: no speed", 0);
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
		check(l.alone(t), "... who is not near: their place may be carried on (body-carry.hpp)", 0.0);
		check(l.gap(p, t, 0.1, 1500.0f) < 2.1,
		      "one look took 1.5 s: the next one starts within 0.5 s of its end", l.gap(p, t, 0.1, 1500.0f));
		looks(0.3, true, {own, far_off, close});
		check(!l.settled(t), "somebody comes near: no limit", l.gap(p, t, 0.1, 200.0f));
		check(!l.alone(t), "... and the place is not carried", 0.0);
		looks(6.0, true, {own, far_off, close});
		check(l.settled(t), "... who stays: nothing new", l.gap(p, t, 0.1, 200.0f));
		check(!l.alone(t), "... still not carried", 0.0);
		looks(2.0, true, {own, far_off});
		looks(2.0, true, {own, far_off, close});
		check(l.settled(t), "... missed by the detector for 2 s: nothing new", l.gap(p, t, 0.1, 200.0f));
		looks(1.5, true, {own});
		check(!l.alone(t), "hidden or gone for 1.5 s: not carried yet", 0.0);
		looks(6.5, true, {own});
		check(l.alone(t), "gone for 8 s: carried again", 0.0);
		looks(0.3, true, {own, close});
		check(!l.settled(t), "gone for 8 s and back: new", l.gap(p, t, 0.1, 200.0f));
		looks(5.0, true, {own, close});
		looks(0.3, false, {close});
		check(!l.settled(t), "lost: no limit", l.gap(p, t, 0.1, 200.0f));
	}
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}
