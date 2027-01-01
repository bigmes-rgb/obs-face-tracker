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
	float nod = 0.0f; // how much lower the head is than usual
	bool gone = false;
};

// Dark suit, light shirt, a head; the hips 90 below the shoulders
static float person(int seed, float dx, float dy, float nod = 0.0f)
{
	const float hx = dx / 11.0f, hy = (dy - nod + 30.0f) / 15.0f;
	if (hx * hx + hy * hy < 1.0f)
		return 120.0f + 60.0f * grain(seed, dx / 4.0f, (dy - nod) / 4.0f);
	if (dy < -12.0f || std::fabs(dx) > (dy < 0.0f ? 20.0f + dy : 26.0f))
		return -1.0f;
	if (std::fabs(dx) < 5.0f && dy < 45.0f)
		return 190.0f + 30.0f * grain(seed + 1, dx / 3.0f, dy / 3.0f);
	return 30.0f + 25.0f * grain(seed + 2, dx / 6.0f, dy / 6.0f);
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
					if (const float b = person(20, px - s.x, py - s.y, s.nod); b >= 0.0f)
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
