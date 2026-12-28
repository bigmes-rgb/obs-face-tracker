// The follower's box put where the body is (src/pose-anchor.hpp): what it must follow, and what it must not.
//   g++ -O2 -std=c++17 -Wall -Wextra -Werror tests/test-pose-anchor.cpp -o test-pose-anchor && ./test-pose-anchor
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include "../src/pt-det.hpp"
// Windows' own headers define these names, and in the plugin they come before pose-anchor.hpp. (27 Dec 2026: a constant
// in there was called NEAR, and the plugin did not compile on Windows.)
#define near
#define far
#define NEAR near
#define FAR far
#define small char
#define interface struct
#define IN
#define OUT
#define ERROR 0
#include "../src/pose-anchor.hpp"
#undef near
#undef far
#undef NEAR
#undef FAR
#undef small
#undef interface
#undef IN
#undef OUT
#undef ERROR

static int failures = 0;

static void check(bool ok, const char *what, float got)
{
	printf("  [%s] %-88s %.1f\n", ok ? " ok " : "FAIL", what, got);
	if (!ok)
		failures++;
}

// somebody 300 px tall standing at x, their head's top at y: shoulders, hips and face as the pose model gives them
struct body_s
{
	float x, y;
	bool hips = true, face = true;
	float lean = 0.0f; // the hips to the side of the shoulders

	void points(float k[PT_KP][3]) const
	{
		memset(k, 0, sizeof(float) * PT_KP * 3);
		const auto put = [&](int i, float px, float py, float c) {
			k[i][0] = px;
			k[i][1] = py;
			k[i][2] = c;
		};
		for (int i = 0; i < 5; i++)
			put(i, x + (float)(i - 2) * 5.0f, y + 30.0f, face ? 0.8f : 0.1f);
		put(5, x + 35.0f, y + 65.0f, 0.8f);
		put(6, x - 35.0f, y + 65.0f, 0.8f);
		put(11, x + lean + 20.0f, y + 160.0f, hips ? 0.7f : 0.1f);
		put(12, x + lean - 20.0f, y + 160.0f, hips ? 0.7f : 0.1f);
	}
};

struct rig
{
	pose_anchor a;
	float out[4] = {0, 0, 0, 0};

	// one picture: the follower's box (middle, top), the body the pose model finds; true when it was used
	bool step(float cx, float top, const body_s &b)
	{
		const float raw[4] = {cx - 60.0f, top, cx + 60.0f, top + 300.0f};
		float k[PT_KP][3];
		b.points(k);
		const bool ok = a.put(raw, k);
		a.box(raw, out);
		return ok;
	}
	float x() const { return 0.5f * (out[0] + out[2]); }
	float top() const { return out[1]; }
};

int main()
{
	printf("== The box goes with the body, not with the follower's slips\n");
	{
		rig r;
		r.step(310.0f, 50.0f, {300.0f, 50.0f});
		check(fabsf(r.x() - 310.0f) < 0.1f && fabsf(r.top() - 50.0f) < 0.1f,
		      "started: the box stays where it was started, off the body's middle or not", r.x());
		float worst = 0.0f;
		for (int i = 1; i <= 20; i++) { // it slides 120 px onto the pulpit; they stand still
			r.step(310.0f - 6.0f * (float)i, 50.0f, {300.0f, 50.0f});
			worst = std::max(worst, fabsf(r.x() - 310.0f));
		}
		check(worst < 0.1f, "the follower slides 120 px onto the pulpit, they stand: the box stays on them",
		      worst);
	}
	{
		rig r;
		r.step(300.0f, 50.0f, {300.0f, 50.0f});
		float worst = 0.0f;
		for (int i = 1; i <= 20; i++) { // they walk 160 px; the follower stays behind on something
			r.step(300.0f, 50.0f, {300.0f + 8.0f * (float)i, 50.0f});
			worst = std::max(worst, fabsf(r.x() - 300.0f - 8.0f * (float)i));
		}
		check(worst < 0.1f, "they walk 160 px, the follower does not: the box walks with them", worst);
	}
	{
		rig r;
		r.step(300.0f, 50.0f, {300.0f, 50.0f});
		r.step(300.0f, 0.0f, {300.0f, 50.0f});
		check(fabsf(r.top() - 50.0f) < 0.1f,
		      "an arm goes up and the follower's box with it: the top stays with the face", r.top());
		body_s b{300.0f, 50.0f};
		b.face = false;
		r.step(300.0f, 10.0f, b);
		check(fabsf(r.top() - 60.0f) < 0.1f, "no face seen: the top moves as the follower's does", r.top());
	}
	{
		// 29 Nov service, somebody walking behind the presenter: the follower's box jumped onto them in one picture
		rig r;
		r.step(300.0f, 50.0f, {300.0f, 50.0f});
		r.step(302.0f, 50.0f, {302.0f, 50.0f});
		float at[4];
		const float jumped[4] = {222.0f - 60.0f, 50.0f, 222.0f + 60.0f, 350.0f};
		r.a.look_at(jumped, at);
		check(fabsf(0.5f * (at[0] + at[2]) - 302.0f) < 0.1f,
		      "the follower jumps 80 px onto a passer-by: the pose is looked for where they were",
		      0.5f * (at[0] + at[2]));
		const bool used = r.step(222.0f, 50.0f, {304.0f, 50.0f});
		check(used && fabsf(r.x() - 304.0f) < 0.1f, "... found there, the box stays on them", r.x());
		check(!r.a.left(jumped), "... 80 px off: the follower may come back by itself", 304.0f - 222.0f);
		const float far_off[4] = {200.0f - 60.0f, 50.0f, 200.0f + 60.0f, 350.0f};
		r.step(200.0f, 50.0f, {305.0f, 50.0f});
		check(r.a.left(far_off) && fabsf(r.x() - 305.0f) < 0.1f,
		      "... 105 px off: it is to be started again on them", r.x());
	}
	printf("== What a pose may not do\n");
	{
		rig r;
		r.step(300.0f, 50.0f, {300.0f, 50.0f});
		const bool used = r.step(304.0f, 50.0f, {420.0f, 50.0f});
		check(!used && fabsf(r.x() - 304.0f) < 0.1f, "the pose of somebody 120 px beside them is not theirs",
		      r.x());
		body_s b{300.0f, 50.0f};
		b.lean = 24.0f;
		r.step(300.0f, 50.0f, b); // the hips 24 px to the side: the core 12
		for (int i = 0; i < 30; i++)
			r.step(300.0f, 50.0f, b);
		const float with = r.x();
		b.hips = false;
		r.step(300.0f, 50.0f, b);
		check(fabsf(r.x() - with) < 0.5f, "the hips go out of sight: no jump", r.x() - with);
	}
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}
