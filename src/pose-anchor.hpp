#pragma once
// Puts the follower's box where the body is.
//
// The follower (NanoTrack) gives a box in every picture, but its box breathes, takes in an arm, and slides onto a
// pulpit or a neighbour while its score stays at 0.99; the camera saw all of that as the person moving. The pose model,
// run on the same picture around that box, says where the shoulders, hips and face are. This moves the box with them:
// its middle goes with the body core and its top with the face, by as much as those moved since the follower was started.
// The box keeps the place it was started on, so whoever reads it (presenter-tracker.cpp) need not know.
// Between the two, the body decides: it cannot be somewhere else 1/15 s later, while the follower's box can jump onto
// somebody passing behind (and then the pose is looked for where the body last was).
// No dependency on ncnn or OBS, so it can be tested on its own (tests/test-pose-anchor.cpp).

#include <algorithm>
#include <cmath>
#include "pt-det.hpp"

class pose_anchor {
public:
	// A pose whose core or face is this far (body heights) from where the last ones had it is somebody else's
	static constexpr float NEAR_BODY = 0.25f;
	// Neither a body nor the follower's box on it moves this far (body heights) between two pictures
	static constexpr float JUMP = 0.12f;
	static constexpr int JUMP_AGREE = 6; // unless this many poses in a row put it there
	// The follower's box has left the body when it is this far off it, or this much smaller or bigger than it was started
	// (on somebody further away or nearer)
	static constexpr float LEFT = 0.3f, SMALLER = 0.65f, BIGGER = 1.5f;
	static constexpr float SURE = 0.35f; // a body point counts from this confidence, as in presenter-tracker.cpp
	static constexpr float HIPS = 0.2f;  // how fast the hips' place under the shoulders is learnt, a pose

	// The follower was started (again).
	void start() { *this = pose_anchor(); }

	// Where to look for the pose: the follower's box (x0, y0, x1, y1), moved to where the last pose had the body; and
	// where the body last was when that box jumped.
	void look_at(const float raw[4], float at[4]) const
	{
		if (have && std::fabs(0.5f * (raw[0] + raw[2] - raw_last[0] - raw_last[2])) > JUMP * h)
			std::copy(last, last + 4, at);
		else
			shift(raw, at, dx, dy);
	}

	// The pose found there. True when it places the body: box() then puts the follower's box there.
	bool put(const float raw[4], const float k[PT_KP][3])
	{
		const float cx = 0.5f * (raw[0] + raw[2]);
		if (!have) {
			w = raw[2] - raw[0];
			h = std::max(1.0f, raw[3] - raw[1]);
		}
		if (k[5][2] < SURE || k[6][2] < SURE)
			return false;
		const float sx = 0.5f * (k[5][0] + k[6][0]);
		float core = sx + (have_hips ? 0.5f * hips : 0.0f);
		if (k[11][2] >= SURE && k[12][2] >= SURE && k[11][1] < raw[1] + dy + h && k[12][1] < raw[1] + dy + h) {
			const float off = 0.5f * (k[11][0] + k[12][0]) - sx;
			hips = have_hips ? hips + HIPS * (off - hips) : off;
			have_hips = true;
			core = sx + 0.5f * off;
		}
		if (!have) {
			if (std::fabs(core - cx) > NEAR_BODY * h)
				return false;
			core_last = core;
			core0 = core - cx; // the box is where it was started: the body core sits here in it
			have = true;
		}
		const float nx = core - core0 - cx;
		if (std::fabs(nx - dx) > JUMP * h && std::fabs(core - core_last) > JUMP * h && ++jumps < JUMP_AGREE)
			return false; // somebody close by
		jumps = 0;
		core_last = core;
		dx = nx;
		// the face
		float sy = 0.0f;
		int n = 0;
		for (int q = 0; q < 5; q++)
			if (k[q][2] >= SURE) {
				sy += k[q][1];
				n++;
			}
		if (n >= 3) {
			const float face = sy / (float)n;
			if (!have_face && face > raw[1] - 0.1f * h && face < raw[1] + 0.5f * h) {
				face0 = face - raw[1];
				have_face = true;
			}
			const float ny = face - face0 - raw[1];
			if (have_face &&
			    (std::fabs(ny - dy) <= NEAR_BODY * h || std::fabs(face - face_last) <= JUMP * h))
				dy = ny;
			face_last = face;
		}
		std::copy(raw, raw + 4, raw_last);
		shift(raw, last, dx, dy);
		return true;
	}

	// Has the follower's box left the body? Then start the follower again on fresh(): the body's place, the size it had.
	bool left(const float raw[4]) const
	{
		const float rh = raw[3] - raw[1];
		return have && (std::fabs(dx) > LEFT * h || rh < SMALLER * h || rh > BIGGER * h);
	}
	void fresh(const float raw[4], float out[4]) const
	{
		const float cx = 0.5f * (raw[0] + raw[2]) + dx;
		out[0] = cx - 0.5f * w;
		out[1] = raw[1] + dy;
		out[2] = cx + 0.5f * w;
		out[3] = out[1] + h;
	}

	// The follower's box, moved to where the body is (while no pose places it: by as much as the last one did).
	void box(const float raw[4], float out[4]) const { shift(raw, out, dx, dy); }

private:
	static void shift(const float raw[4], float out[4], float x, float y)
	{
		out[0] = raw[0] + x;
		out[1] = raw[1] + y;
		out[2] = raw[2] + x;
		out[3] = raw[3] + y;
	}
	bool have = false, have_face = false, have_hips = false;
	float core0 = 0.0f, face0 = 0.0f; // the core from the box's middle, and the face from its top, when started
	float dx = 0.0f, dy = 0.0f;       // how far the follower's box has slipped off the body since
	float w = 0.0f, h = 1.0f;         // the box as it was started
	float face_last = 0.0f;
	float core_last = 0.0f; // where the last pose had the core, in the picture
	int jumps = 0;
	float raw_last[4] = {0, 0, 0, 0}, last[4] = {0, 0, 0, 0}; // the follower's box then, and where it was put
	float hips = 0.0f;                                        // the hips' middle, from the shoulders' middle
};
