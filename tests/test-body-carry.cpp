// Between two poses the body's place is carried to every new picture: as new as the picture, as good as the pose, also in
// front of a busy wall, behind a pulpit and while the camera turns; and never further than the picture bears it out.
// (Measured on two services: what the camera is steered by was 0.12 s old on average, and 0.02 s with this.)
//
//   g++ -O2 -std=c++17 -Wall -Wextra -Isrc tests/test-body-carry.cpp -o tbc && ./tbc
#include "body-carry.hpp"
#include "grey-shrink.hpp"
#include <chrono>
#include <cstdio>
#include <functional>

static int failed = 0;
static void check(bool ok, const char *what)
{
	printf("  %s  %s\n", ok ? "pass" : "FAIL", what);
	failed += !ok;
}

static const int W = 480, H = 270;
static const float K = 4.0f; // full pixels a small one: a 1920 wide picture

// A pattern that is the same at the same place of the thing it is on (0..1)
static float grain(int seed, float x, float y)
{
	const auto at = [&](int i, int j) {
		unsigned h = (unsigned)i * 374761393u + (unsigned)j * 668265263u + (unsigned)seed * 1274126177u;
		h = (h ^ (h >> 13)) * 1274126177u;
		return (float)((h ^ (h >> 16)) & 1023) / 1023.0f;
	};
	const float fx = std::floor(x), fy = std::floor(y), u = x - fx, v = y - fy;
	const int i = (int)fx, j = (int)fy;
	return (at(i, j) * (1 - u) + at(i + 1, j) * u) * (1 - v) + (at(i, j + 1) * (1 - u) + at(i + 1, j + 1) * u) * v;
}

struct scene
{
	float x = 240.0f, y = 90.0f; // the shoulders' middle, small pixels
	float cam = 0.0f;            // how far the camera has turned, small pixels
	float pulpit = -1000.0f;     // its middle on the wall
	float front = -1000.0f;      // those of somebody in front, in other clothes
	float other = -1000.0f;      // somebody else's shoulders
	float noise = 0.0f;
	float nod = 0.0f;  // how much lower the head is than usual
	float open = 0.0f; // so much further open is their jacket, either side
	bool gone = false;
};

// Dark suit, light shirt, a head; the hips 90 below the shoulders
static float person(int seed, float dx, float dy, float nod = 0.0f, float open = 0.0f)
{
	const float hx = dx / 11.0f, hy = (dy - nod + 30.0f) / 15.0f;
	if (hx * hx + hy * hy < 1.0f)
		return 120.0f + 60.0f * grain(seed, dx / 4.0f, (dy - nod) / 4.0f);
	if (dy < -12.0f || std::fabs(dx) > (dy < 0.0f ? 20.0f + dy : 26.0f))
		return -1.0f;
	if (std::fabs(dx) < 5.0f + open && dy < 45.0f)
		return 190.0f + 30.0f * grain(seed + 1, dx / 3.0f, dy / 3.0f);
	return 30.0f + 25.0f * grain(seed + 2, (dx < 0.0f ? dx + open : dx - open) / 6.0f, dy / 6.0f);
}

// (each pixel on and around a body is the mean of 3 x 3 points: an edge between two pixels shows as one)
static std::vector<uint8_t> draw(const scene &s, int frame)
{
	std::vector<uint8_t> g((size_t)W * H);
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			const float side = std::min({std::fabs((float)x - s.x), std::fabs((float)x - s.other),
						     std::fabs((float)x - s.front)});
			const bool fine = side < 32.0f && (float)y > s.y - 50.0f;
			float sum = 0.0f;
			for (int q = fine ? 0 : 4; q < (fine ? 9 : 5); q++) {
				const float px = (float)x + (float)(q % 3 - 1) / 3.0f,
					    py = (float)y + (float)(q / 3 - 1) / 3.0f;
				const float wx = px + s.cam;
				float v = 70.0f + 90.0f * grain(7, wx / 9.0f, py / 5.0f);
				if (const float o = person(50, px - s.other, py - s.y); o >= 0.0f)
					v = o;
				if (!s.gone)
					if (const float b = person(20, px - s.x, py - s.y, s.nod, s.open); b >= 0.0f)
						v = b;
				if (const float f = person(80, px - s.front, py - s.y); f >= 0.0f)
					v = 240.0f - 0.8f * f;
				if (std::fabs(wx - s.pulpit) < 30.0f && py > s.y + 55.0f)
					v = 20.0f + 200.0f * (float)(((int)wx / 6 + y / 6) % 2);
				sum += v;
			}
			float v = fine ? sum / 9.0f : sum;
			if (s.noise > 0.0f)
				v += s.noise * (grain(1000 + frame, (float)x, (float)y) - 0.5f);
			g[(size_t)y * W + x] = (uint8_t)std::max(0.0f, std::min(255.0f, v + 0.5f));
		}
	return g;
}

static void points(const scene &s, float kp[PT_KP][3], float err = 0.0f)
{
	for (int i = 0; i < PT_KP; i++)
		kp[i][0] = kp[i][1] = kp[i][2] = 0.0f;
	const auto put = [&](int i, float dx, float dy) {
		kp[i][0] = (s.x + dx + err) * K;
		kp[i][1] = (s.y + dy + (i < 5 ? s.nod : 0.0f)) * K;
		kp[i][2] = 0.9f;
	};
	put(0, 0, -28);
	put(1, 3, -31);
	put(2, -3, -31);
	put(3, 7, -29);
	put(4, -7, -29);
	put(5, 23, 0);
	put(6, -23, 0);
	put(11, 14, 90);
	put(12, -14, 90);
}

struct result
{
	float y_rms = 0.0f; // the height
	float rms = 0.0f, worst = 0.0f,
	      step = 0.0f; // small pixels; step: the largest jump against the truth in one picture
	int n = 0, lost = 0;
};

// 30 pictures a second; every 4th gets a pose, whose answer is there 3 pictures later
static result run(const std::function<scene(int)> &at, int frames, const std::function<float(int)> &err = nullptr,
		  double *ms = nullptr)
{
	body_carry c;
	result r;
	double sum = 0.0, sum_y = 0.0, took = 0.0;
	float last = 0.0f;
	bool had = false;
	for (int i = 0; i < frames; i++) {
		const scene s = at(i);
		std::vector<uint8_t> g = draw(s, i);
		const auto t0 = std::chrono::steady_clock::now();
		c.picture(i / 30.0, std::move(g), W, H, K);
		if (i >= 3 && (i - 3) % 4 == 0) {
			const scene p = at(i - 3);
			float kp[PT_KP][3];
			const float e = err ? err(i - 3) : 0.0f;
			points(p, kp, e);
			c.pose((i - 3) / 30.0, kp, (p.x + e) * K, (p.y + p.nod - 45.0f) * K);
		}
		took += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		if (i < 8)
			continue;
		double t;
		float x, y;
		if (!c.place(t, x, y) || std::fabs(t - i / 30.0) > 1e-6) {
			r.lost++;
			had = false;
			continue;
		}
		const float e = x / K - s.x;
		sum += e * e;
		sum_y += std::pow(y / K - (s.y + s.nod - 45.0f), 2.0f);
		r.worst = std::max(r.worst, std::fabs(e));
		if (had)
			r.step = std::max(r.step, std::fabs(e - last));
		last = e;
		had = true;
		r.n++;
	}
	r.rms = r.n ? (float)std::sqrt(sum / r.n) : 1e9f;
	r.y_rms = r.n ? (float)std::sqrt(sum_y / r.n) : 1e9f;
	if (ms)
		*ms = took / frames;
	printf("      off %.2f, at worst %.2f, jumps up to %.2f small pixels; not carried in %d of %d pictures\n",
	       r.rms, r.worst, r.step, r.lost, r.n + r.lost);
	return r;
}

// The pictures come over another cable: 60 a second, 'early' s before the camera's own, darker, and the scene a little to
// the side. The poses are still the own feed's, whose pictures fall between these. Judged at each picture's own moment.
static result other_cable(const std::function<scene(double)> &at, double seconds, double early)
{
	static constexpr float ASIDE = 3.0f;
	body_carry c;
	result r;
	double sum = 0.0;
	for (int i = 0; i < (int)(seconds * 60.0); i++) {
		const double t = i / 60.0 + 0.004; // the moment it shows, by the own feed's clock
		scene s = at(t);
		s.x += ASIDE;
		s.cam -= ASIDE;
		std::vector<uint8_t> g = draw(s, i);
		for (uint8_t &v : g)
			v = (uint8_t)(0.86f * (float)v + 16.0f);
		c.picture(t, std::move(g), W, H, K);
		// the own feed is 'early' behind; a pose every 8 pictures, of the own picture 0.1 s before
		const double own = t - early - 0.1;
		if (i % 8 == 0 && own > 0.0) {
			const double tp = std::floor(own * 30.0) / 30.0;
			const scene p = at(tp);
			float kp[PT_KP][3];
			points(p, kp);
			c.pose(tp, kp, p.x * K, (p.y - 45.0f) * K);
		}
		if (own < 0.2)
			continue;
		double tc;
		float x, y;
		if (!c.place(tc, x, y) || std::fabs(tc - t) > 1e-6) {
			r.lost++;
			continue;
		}
		const float e = x / K - at(t).x;
		sum += e * e;
		r.worst = std::max(r.worst, std::fabs(e));
		r.n++;
	}
	r.rms = r.n ? (float)std::sqrt(sum / r.n) : 1e9f;
	printf("      off %.2f, at worst %.2f small pixels; not carried in %d of %d pictures\n", r.rms, r.worst, r.lost,
	       r.n + r.lost);
	return r;
}

// Of each picture only the part is made where they were last (body_carry::part_for), as on OBS's video thread, 60 a second.
// Next to it the same with whole pictures. frozen: from this picture on the part stays where it is.
struct parts
{
	int same = 0, other = 0, none = 0, alone = 0, not_wanted = 0; // the part's place against the whole's
	float worst = 0.0f;                                           // off the truth, small pixels
	double size = 0.0;                                            // of the whole picture
	int after = 0;                                                // places after 'frozen'
};
static parts by_parts(const std::function<scene(double)> &at, double seconds, int frozen = 1 << 30)
{
	body_carry whole, part;
	parts r;
	x70::small_part was = x70::small_part::whole(W, H);
	double sizes = 0.0;
	int n = 0;
	for (int i = 0; i < (int)(seconds * 60.0); i++) {
		const double t = i / 60.0;
		const scene s = at(t);
		const std::vector<uint8_t> g = draw(s, i);
		body_carry::area_s a;
		x70::small_part p = x70::small_part::whole(W, H);
		// (at first they come from the camera's own feed, whole)
		const bool wanted = i < 12 || (part.area(a) ? body_carry::part_for(a, t, W, H, K, p)
							    : whole.area(a) && body_carry::part_for(a, t, W, H, K, p));
		if (i >= frozen)
			p = was;
		was = p;
		if (wanted) {
			std::vector<uint8_t> v;
			for (int y = p.y0; y < p.y0 + p.h; y++)
				v.insert(v.end(), g.begin() + (ptrdiff_t)y * W + p.x0,
					 g.begin() + (ptrdiff_t)y * W + p.x0 + p.w);
			part.picture(t, std::move(v), p, K);
			if (i >= 12) {
				sizes += (double)(p.w * p.h) / (W * H);
				n++;
			}
		}
		r.not_wanted += !wanted;
		whole.picture(t, std::vector<uint8_t>(g), W, H, K);
		if (i >= 8 && i % 8 == 0) { // a pose every 8 pictures, of the one 6 before
			const double tp = (i - 6) / 60.0;
			const scene q = at(tp);
			float kp[PT_KP][3];
			points(q, kp);
			const bool known = whole.pose(tp, kp, q.x * K, (q.y + q.nod - 45.0f) * K);
			part.pose(tp, kp, q.x * K, (q.y + q.nod - 45.0f) * K, known);
		}
		if (i < 12)
			continue;
		double ta, tb;
		float xa, ya, xb, yb;
		const bool there = whole.place(ta, xa, ya) && std::fabs(ta - t) < 1e-6,
			   here = part.place(tb, xb, yb) && std::fabs(tb - t) < 1e-6;
		if (here) {
			r.worst = std::max(r.worst, std::fabs(xb / K - s.x));
			r.after += i >= frozen;
			if (!there)
				r.alone++;
			else if (std::hypot(xa - xb, ya - yb) / K < 0.05f)
				r.same++;
			else
				r.other++;
		} else {
			r.none += there;
		}
	}
	r.size = n ? sizes / n : 1.0;
	printf("      the same place %d, another %d, none %d; at worst %.2f off; %.0f %% of the picture\n", r.same,
	       r.other, r.none, r.worst, 100.0 * r.size);
	return r;
}

// The quick way of comparing rows against one pixel after the other: whole numbers, so the very same.
static void the_same_sums()
{
	printf("Rows compared eight pixels at a time and one by one:\n");
	unsigned seed = 1;
	std::vector<uint8_t> u(200), v(3 * 200);
	int other = 0;
	for (int i = 0; i < 20000; i++) {
		const int kind = i % 4; // noise; nearly alike; all the way apart; an edge
		const auto next = [&]() { return (seed = seed * 1103515245u + 12345u) >> 16; };
		for (auto &p : v)
			p = (uint8_t)(kind == 2 ? 255 * (next() & 1) : next());
		for (size_t k = 0; k < u.size(); k++)
			u[k] = (uint8_t)(kind == 1   ? (v[200 + k] + next() % 3) & 255
					 : kind == 2 ? 255 * (next() & 1)
					 : kind == 3 ? 255 * (k > 90)
						     : next());
		const int from = 1 + (int)(next() % 40), n = (int)(next() % 150);
		const uint8_t *a = u.data() + from, *b = v.data() + 200 + from;
		other += x70::grey_off(a, b, n) != x70::grey_off(a, b, n, false);
		const x70::grey_slopes q = x70::grey_shift(a, b, 200, n), w = x70::grey_shift(a, b, 200, n, false);
		other += q.xx != w.xx || q.xy != w.xy || q.yy != w.yy || q.xe != w.xe || q.ye != w.ye;
	}
	check(other == 0, "the same sums, 20,000 rows of every length");
}

int main()
{
	const auto stands = [](int i) {
		scene s;
		s.x += 2.0f * std::sin(i * 0.08f);
		return s;
	};
	// sets off, walks at 90 small pixels a second (a body height in two seconds), stops, goes back
	const auto walk = [](int i) {
		scene s;
		const float t = (float)i / 30.0f;
		s.x = 150.0f + 90.0f * std::min(1.5f, std::max(0.0f, t - 1.0f)) -
		      90.0f * std::max(0.0f, std::min(1.5f, t - 3.5f));
		s.y += 1.5f * std::sin(t * 12.0f);
		return s;
	};
	double ms = 0.0;
	result r;

	the_same_sums();
	printf("They stand and sway:\n");
	r = run(stands, 120, nullptr, &ms);
	check(r.rms < 0.35f && r.lost == 0, "the place is that of the newest picture");
	check(ms < 8.0, "and costs little");
	printf("      %.3f ms a picture on this machine\n", ms);

	printf("They set off, walk, stop and go back:\n");
	r = run(walk, 180);
	check(r.rms < 0.5f && r.worst < 1.6f && r.lost == 0, "the place goes with them, from the first picture");

	printf("The same with a noisy picture:\n");
	r = run(
		[&](int i) {
			scene s = walk(i);
			s.noise = 40.0f;
			return s;
		},
		180);
	check(r.rms < 0.6f && r.lost == 0, "no worse");

	printf("The same behind a pulpit, which stands still:\n");
	r = run(
		[&](int i) {
			scene s = walk(i);
			s.pulpit = 215.0f;
			return s;
		},
		180);
	check(r.rms < 0.5f && r.worst < 1.6f && r.lost == 0, "the pulpit does not hold the place back");

	printf("The camera turns after them, quickly:\n");
	r = run(
		[&](int i) {
			scene s = walk(i);
			s.cam = 5.0f * (float)std::max(0, std::min(40, i - 50));
			s.x -= 0.8f * s.cam * 0.5f;
			return s;
		},
		180);
	check(r.rms < 0.6f && r.lost == 0, "the wall sliding behind them does not take the place along");

	printf("Somebody walks past behind:\n");
	r = run(
		[&](int i) {
			scene s = stands(i);
			s.other = 480.0f - 5.0f * (float)i;
			return s;
		},
		110);
	check(r.rms < 0.4f && r.worst < 1.5f, "the place stays where it belongs");

	printf("Somebody walks past in front, and the poses are theirs meanwhile:\n");
	const auto passed = [&](int i) {
		scene s = stands(i);
		s.front = 480.0f - 4.0f * (float)i;
		return s;
	};
	r = run(passed, 150, [&](int i) {
		const scene s = passed(i);
		return std::fabs(s.front - s.x) < 30.0f ? s.front - s.x : 0.0f;
	});
	check(r.worst < 2.0f && r.lost < 45, "the place does not go along, and is right again after");

	printf("The same slower, faster and from the other side:\n");
	for (const float v : {-6.0f, -2.7f, 2.7f, 4.0f, 6.0f}) { // small pixels a picture
		const auto by = [&](int i) {
			scene s = stands(i);
			s.front = s.x + v * ((float)i - 75.0f);
			return s;
		};
		r = run(by, 150, [&](int i) {
			const scene s = by(i);
			return std::fabs(s.front - s.x) < 30.0f ? s.front - s.x : 0.0f;
		});
		check(r.worst < 2.0f && r.lost < 60, "the place does not go along");
	}

	// From one picture to the next hardly anything of it changes, from one pose to the next too much: the two halves no longer
	// fit where the whole is.
	printf("Their jacket opens and closes, standing and walking:\n");
	for (const bool walking : {false, true}) {
		r = run(
			[&](int i) {
				scene s = walking ? walk(i) : stands(i);
				s.open = 2.5f * (1.0f - std::cos((float)i * 0.2f));
				return s;
			},
			180);
		check(r.rms < 0.4f && r.worst < 1.5f, "the place stays where it belongs");
		check(r.lost <= 5, "and is there nearly all the time");
	}

	printf("They nod, to read and look up again:\n");
	r = run(
		[&](int i) {
			scene s = stands(i);
			s.nod = 4.0f + 4.0f * std::sin((float)i * 0.25f);
			return s;
		},
		150);
	printf("      the height off %.2f\n", r.y_rms);
	check(r.y_rms < 0.5f && r.rms < 0.4f && r.lost == 0, "the height is that of the face, not of the chest");

	printf("Poses that are off by up to a pixel either way:\n");
	r = run(stands, 180, [](int i) { return (i / 4) % 2 ? 1.0f : -1.0f; });
	check(r.worst < 1.5f, "the place is no further off than they are");

	printf("The pictures come over another cable, before the camera's own:\n");
	r = other_cable(
		[](double t) {
			scene s;
			s.x = 150.0f + 90.0f * (float)std::min(1.5, std::max(0.0, t - 1.0)) -
			      90.0f * (float)std::max(0.0, std::min(1.5, t - 3.0));
			return s;
		},
		5.0, 0.06);
	check(r.rms < 0.6f && r.worst < 2.0f && r.lost == 0,
	      "the place is that of their moment, in the own feed's pixels");

	printf("No pictures for a while (the smooth shot switched off and on, somebody near them), then they come again:\n");
	for (const bool poses : {false, true}) {
		float worst = 0.0f;
		int right = 0, none = 0, old = 0;
		for (const int gap : {1, 3, 8, 17, 90})
			for (int phase = 0; phase < 4; phase++) {
				body_carry c;
				const auto at = [&](int i) { return walk(i + 8 * phase); };
				for (int i = 0; i < 50 + gap; i++) {
					if (i < 30 || i >= 30 + gap)
						c.picture(i / 30.0, draw(at(i), i), W, H, K);
					// (the poses are made of the same pictures, and go on all the time or end too)
					if (i >= 3 && (i - 3) % 4 == 0 && (poses || i < 33)) {
						const scene p = at(i - 3);
						float kp[PT_KP][3];
						points(p, kp);
						const double tp = (i - 3) / 30.0;
						double t;
						float x, y;
						if (c.pose(tp, kp, p.x * K, (p.y - 45.0f) * K) && c.place(t, x, y))
							old += t < tp - 1e-6;
					}
					double t;
					float x, y;
					if (i < 30 + gap)
						continue;
					if (!c.place(t, x, y) || std::fabs(t - i / 30.0) > 1e-6) {
						none++;
						continue;
					}
					right++;
					worst = std::max(worst, std::fabs(x / K - at(i).x));
				}
			}
		printf("      poses %s: a place in %d pictures, at worst %.2f off; none in %d\n",
		       poses ? "go on" : "end too", right, worst, none);
		check(worst < 1.6f && old == 0 && (!poses || right > 2 * none),
		      poses ? "the next pose places them again, and never in an old picture"
			    : "no place from before is taken for one of now");
	}
	{
		// 60 pictures a second, switched off: a pose comes for the picture after the last one. Its own place is the
		// newer one, and nothing older may stand in for it.
		body_carry c;
		float kp[PT_KP][3];
		const auto at = [](int i) {
			scene s;
			s.x = 150.0f + 1.5f * (float)i;
			return s;
		};
		const auto pose = [&](int i) {
			const scene p = at(i);
			points(p, kp);
			return c.pose(i / 60.0, kp, p.x * K, (p.y - 45.0f) * K);
		};
		for (int i = 0; i < 12; i++)
			c.picture(i / 60.0, draw(at(i), i), W, H, K);
		const bool before = pose(6);
		check(before && !pose(12),
		      "switched off: a pose newer than the last picture is not put back to that one");
	}

	printf("Only the part of each picture around them is made, and compared with the whole one:\n");
	{
		struct
		{
			const char *what;
			std::function<scene(double)> at;
			double seconds;
		} const scenes[] = {
			{"they set off, walk, stop and go back",
			 [&](double t) { return walk((int)std::lround(t * 30.0)); }, 6.0},
			{"they run, three times as fast as anybody walks",
			 [](double t) {
				 scene s;
				 s.x = 100.0f + 270.0f * (float)std::min(1.0, std::max(0.0, t - 1.0));
				 return s;
			 },
			 2.6},
			{"the camera is swung after them",
			 [](double t) {
				 scene s;
				 const float u = (float)std::min(1.0, std::max(0.0, (t - 1.0) / 0.8));
				 s.cam = 200.0f * u * u * (3 - 2 * u);
				 s.x = 340.0f - 0.9f * s.cam;
				 return s;
			 },
			 3.0},
			{"they nod, with a noisy picture",
			 [](double t) {
				 scene s;
				 s.nod = 4.0f + 4.0f * (float)std::sin(5.0 * t);
				 s.noise = 24.0f;
				 return s;
			 },
			 4.0},
			{"at the picture's edge",
			 [](double t) {
				 scene s;
				 s.x = 30.0f + 16.0f * (float)std::cos(2.0 * t);
				 return s;
			 },
			 4.0},
		};
		for (const auto &q : scenes) {
			printf("    %s\n", q.what);
			const parts a = by_parts(q.at, q.seconds);
			check(a.other == 0 && a.none * 50 <= a.same,
			      "the same place as in the whole, or (1 in 50 at most) none");
			check(a.size < 0.25, "...from less than a quarter of it");
		}
		printf("    somebody walks past in front\n");
		const auto crossed = [](double t) {
			scene s;
			s.front = 60.0f + 110.0f * (float)t;
			return s;
		};
		const parts x = by_parts(crossed, 4.0);
		check(x.other == 0 && x.alone == 0 && x.worst < 2.0f, "no place the whole picture does not give");
		printf("    the part stays where it is, and they walk out of it\n");
		const auto out = [](double t) {
			scene s;
			s.x = 150.0f + 90.0f * (float)std::max(0.0, t - 1.0);
			return s;
		};
		const parts f = by_parts(out, 3.0, 66);
		check(f.other == 0 && f.worst < 1.6f, "near its edge there is no place, never a wrong one");
		check(f.after > 3 && f.none > 60, "...and none once they are out of it");
	}
	{
		body_carry c;
		body_carry::area_s a;
		x70::small_part p;
		check(!c.area(a) && !body_carry::part_for(a, 0.0, W, H, K, p), "nobody followed: no part is wanted");
		a = {1.0, 800, 200, 1000, 500, 0, 0};
		check(body_carry::part_for(a, 1.05, W, H, K, p) && !body_carry::part_for(a, 1.4, W, H, K, p),
		      "...nor when it was too long ago");
		a = {1.0, 2100, 200, 2300, 500, 0, 0};
		check(!body_carry::part_for(a, 1.01, W, H, K, p), "...nor outside the picture");
		a = {1.0, NAN, 200, 2300, 500, 0, 0};
		check(!body_carry::part_for(a, 1.01, W, H, K, p), "...nor of a place that is no number");
	}

	printf("Small grey pictures of a frame:\n");
	{
		bool right = true;
		for (const int step : {1, 2, 4})
			for (const int w : {64, 70, 72})
				for (const int up : {1, -1}) {
					const int h = 21, first = step == 1 ? 0 : 1, stride = w * step + 6;
					std::vector<uint8_t> f((size_t)stride * h);
					for (size_t i = 0; i < f.size(); i++)
						f[i] = (uint8_t)((i * 7919u) >> 3);
					// (the last row ends where its last value does)
					std::vector<uint8_t> g(f.begin(), f.begin() + stride * (h - 1) +
										  (w - 1) * step + first + 1),
						o;
					int gw = 0, gh = 0;
					const uint8_t *from = g.data() + first + (up > 0 ? 0 : stride * (h - 1));
					x70::grey_shrink4(from, step, up * stride, w, h, o, gw, gh);
					right = right && gw == w / 4 && gh == h / 4 && o.size() == (size_t)gw * gh;
					for (int y = 0; right && y < gh; y++)
						for (int x = 0; x < gw; x++) {
							int sum = 0;
							for (int q = 0; q < 16; q++)
								sum += from[(4 * y + q / 4) * up * stride +
									    (4 * x + q % 4) * step];
							right = right && o[(size_t)(y * gw + x)] == (sum + 8) / 16;
						}
				}
		check(right, "every value is the mean of its 4 x 4, whatever the format, the width or the way up");
		bool same = true;
		int tried = 0;
		for (const int step : {1, 2, 4})
			for (const int up : {1, -1}) {
				const int w = 72, h = 40, first = step == 1 ? 0 : 1, stride = w * step + 6;
				std::vector<uint8_t> f((size_t)stride * h), all, o;
				for (size_t i = 0; i < f.size(); i++)
					f[i] = (uint8_t)((i * 7919u) >> 3);
				const uint8_t *from = f.data() + first + (up > 0 ? 0 : stride * (h - 1));
				int gw = 0, gh = 0;
				x70::grey_shrink4(from, step, up * stride, w, h, all, gw, gh);
				for (int x0 = 0; x0 < gw; x0 += 5)
					for (int y0 = 0; y0 < gh; y0 += 3)
						for (int pw = 1; x0 + pw <= gw; pw += 4) {
							const x70::small_part p = {x0, y0, pw, gh - y0, gw, gh};
							same = same &&
							       x70::grey_part4(from, step, up * stride, w, h, p, o) &&
							       o.size() == (size_t)p.w * p.h;
							for (size_t i = 0; same && i < o.size(); i++)
								same = o[i] ==
								       all[((size_t)y0 + i / pw) * gw + x0 + i % pw];
							tried++;
						}
				for (const x70::small_part &p : {x70::small_part{-1, 0, 4, 4, gw, gh},
								 {0, 0, gw + 1, 4, gw, gh},
								 {0, gh - 3, 4, 4, gw, gh},
								 {0, 0, 4, 4, gw + 1, gh},
								 {0, 0, 0, 4, gw, gh}})
					same = same && !x70::grey_part4(from, step, up * stride, w, h, p, o);
			}
		check(same && tried == 288, "a part has the values of the whole, and none is made outside the picture");
	}

	printf("When there is nothing to go by:\n");
	{
		body_carry c;
		float kp[PT_KP][3];
		double t;
		float x, y;
		scene s;
		points(s, kp);
		check(!c.pose(0.0, kp, 960, 180) && !c.place(t, x, y), "a pose without its picture places nothing");
		for (int i = 0; i < 4; i++)
			c.picture(i / 30.0, draw(s, i), W, H, K);
		check(c.pose(1 / 30.0, kp, 960, 180) && c.place(t, x, y) && std::fabs(t - 0.1) < 1e-6,
		      "a pose of an older picture gives the place in the newest");
		check(!c.pose(0.5, kp, 960, 180) && !c.place(t, x, y),
		      "one of a picture it never had ends the carrying");
		c.pose(1 / 30.0, kp, 960, 180);
		int i = 4;
		for (; i < 40 && c.picture(i / 30.0, draw(s, i), W, H, K); i++)
			;
		check(i > 10 && i < 25, "without a new pose it ends after 0.6 s");
		for (int j = 0; j < 3; j++, i++)
			c.picture(i / 30.0, draw(s, i), W, H, K);
		c.pose((i - 1) / 30.0, kp, 960, 180);
		scene away = s;
		away.gone = true;
		check(c.carrying() && !c.picture(i / 30.0, draw(away, i), W, H, K) && !c.place(t, x, y),
		      "nobody is there any more: no place is made up");
		i++;
		c.picture(i / 30.0, draw(s, i), W, H, K);
		points(s, kp);
		kp[5][2] = 0.1f;
		check(!c.pose(i / 30.0, kp, 960, 180), "a pose without shoulders is not carried");
		points(s, kp);
		c.pose(i / 30.0, kp, 960, 180);
		c.start();
		check(!c.place(t, x, y), "somebody else is followed: the old place is gone");
		c.pose(i / 30.0, kp, 960, 180);
		i++;
		check(!c.picture(i / 30.0, std::vector<uint8_t>(320 * 180, 90), 320, 180, 6.0f),
		      "another picture size starts afresh");
		{
			body_carry d;
			for (int j = 0; j < 6; j++)
				d.picture(j / 60.0, draw(s, j), W, H, K);
			points(s, kp);
			d.pose(2 / 60.0, kp, 960, 180);
			const bool before = d.carrying();
			d.clear();
			const bool carried = d.picture(6 / 60.0, draw(s, 6), W, H, K) || d.place(t, x, y);
			check(before && !carried && !d.pose(2 / 60.0, kp, 960, 180),
			      "after a cut nothing is carried, and a pose from before it starts nothing");
			check(d.pose(6 / 60.0 + 0.005, kp, 960, 180) && d.place(t, x, y), "...one from after it does");
		}
		for (float &v : kp[5])
			v = NAN;
		c.picture((i + 1) / 30.0, std::vector<uint8_t>(320 * 180, 90), 320, 180, 6.0f);
		check(!c.pose((i + 1) / 30.0, kp, NAN, 180), "a pose that is not a number is not carried");
	}
	printf(failed ? "%d FAILED\n" : "all passed\n", failed);
	return failed ? 1 : 0;
}
