#pragma once
// How often the detector and the follower run while somebody is followed: each has a share of one processor thread, by
// what it really takes on this PC (wall time). A fast PC runs both as often as they are of use; a busy one runs them less
// often instead of taking the time from the video. (27 Dec 2026, a PC that OBS keeps half busy: a look took 0.32 s and ran
// back to back, and 8 to 9 % of the video's pictures were late while somebody was followed, against 1.3 % otherwise.)
// Used by the plugin and by tools/detect_bench.cpp.
// No dependency on ncnn or OBS, so it can be tested on its own (tests/test-work-pace.cpp).

#include <algorithm>
#include <cmath>
#include <vector>
#include "pt-det.hpp"

struct work_pace
{
	// The detector (with its pose), while all is well with who is followed. On recorded services, run at the speed of that
	// PC, 2 looks a second were as good as 5, also when somebody crossed in front.
	float look = 0.25f;
	// The follower, with the pose on every picture it takes: fewer pictures, not pictures without the pose. (7 a second
	// were as steady as 15. For the same time, 15 pictures of which 5 had the pose were 15 times as jumpy: the
	// follower's own box breathes.)
	float follow = 0.45f;
	// ... and while they move quickly in the picture. (Recordings played at double speed, over 0.9 body heights a second:
	// with 8 pictures a second the box was half as far off them again as without a limit, with this it is not.)
	float follow_quick = 0.85f;
	float alert_s = 3.0f; // s the detector runs without a limit when something is new

	// s from the start of one run to the start of the next, of something that takes ms
	static double gap(float ms, float share) { return share > 0.0f ? 1e-3 * ms / share : 0.0; }
};

// Runs of something, with a gap between their starts. The mean gap is kept, although pictures come at fixed times.
class paced {
public:
	bool due(double t) const { return t >= next - 1e-6 || t < last; }
	void ran(double t, double gap)
	{
		next = std::max(t < last ? t : next, t - gap) + gap;
		last = t;
	}

private:
	double next = 0.0, last = 0.0;
};

// The follower: more pictures while who is followed moves quickly in the picture.
class follow_pace {
public:
	bool due(const work_pace &p, double t, float ms) const
	{
		return pictures.due(t) || (quick(t) && t - taken_t >= work_pace::gap(ms, p.follow_quick) - 1e-6);
	}
	// A picture was taken; ms: what one takes
	void ran(const work_pace &p, double t, float ms)
	{
		pictures.ran(t, work_pace::gap(ms, quick(t) ? p.follow_quick : p.follow));
		taken_t = t;
	}
	// Where they are in the picture of time t
	void at(double t, const float box[4])
	{
		const float x = 0.5f * (box[0] + box[2]), h = std::max(1.0f, box[3] - box[1]);
		const double dt = t - box_t;
		if (dt <= 0.0 || dt > 0.5)
			speed = 0.0f;
		else
			speed += 0.5f * (std::fabs(x - box_x) / (h * (float)dt) - speed);
		if (speed > QUICK)
			quick_to = t + HOLD;
		else if (dt <= 0.0)
			quick_to = 0.0;
		box_t = t;
		box_x = x;
	}
	bool quick(double t) const { return t < quick_to; }

private:
	static constexpr float QUICK = 0.35f; // body heights a second
	static constexpr double HOLD = 0.7;   // s after the last picture in which they were that quick
	paced pictures;
	double taken_t = 0.0, box_t = 0.0, quick_to = 0.0;
	float box_x = 0.0f, speed = 0.0f;
};

// The detector: without a limit until somebody has been followed for a while, when they are lost, and when somebody else
// comes near them.
class look_pace {
public:
	// After each look. box: where the followed person is expected in that picture (only read when following)
	void looked(const work_pace &p, double t, bool following, const float box[4], const std::vector<pt_det> &all)
	{
		int near_n = 0;
		if (following) {
			const float h = box[3] - box[1];
			for (const pt_det &d : all) {
				const float ix = std::min(d.x1, box[2]) - std::max(d.x0, box[0]);
				const float iy = std::min(d.y1, box[3]) - std::max(d.y0, box[1]);
				const float in = std::max(0.0f, ix) * std::max(0.0f, iy);
				const float a = (d.x1 - d.x0) * (d.y1 - d.y0), b = (box[2] - box[0]) * h;
				const bool own = in > 0.5f * std::min(a, b);
				near_n += d.score >= 0.3f && !own && ix > -NEAR_BY * h && d.y1 - d.y0 > 0.4f * h;
			}
		}
		if (t < seen_t) {
			quiet_from = seen_t = 0.0;
			beside_t = -1e9;
		}
		if (t - most_t > FORGET)
			most = 0;
		if (near_n > 0)
			beside_t = t;
		if (!following || near_n > most)
			quiet_from = t + p.alert_s;
		if (near_n >= most) {
			most = near_n;
			most_t = t;
		}
		seen_t = t;
	}
	bool settled(double t) const { return t >= quiet_from; }
	// Nobody else has been near them for a while: what is in their place in the picture is them
	bool alone(double t) const { return t - beside_t > ALONE; }
	// s between the starts of two looks: set in the settings, or longer
	double gap(const work_pace &p, double t, double set, float look_ms) const
	{
		if (!settled(t))
			return set;
		return std::max(set, std::min(work_pace::gap(look_ms, p.look), 1e-3 * look_ms + REST_MAX));
	}

private:
	static constexpr float NEAR_BY = 0.5f;  // body heights beside them
	static constexpr double REST_MAX = 0.5; // s: one slow look does not leave them unwatched for long
	static constexpr double ALONE = 2.0;    // s since somebody else was near them
	static constexpr double FORGET = 5.0;   // s: people who stand beside them all along are nothing new
	double quiet_from = 0.0, seen_t = 0.0, most_t = -1e9, beside_t = -1e9;
	int most = 0;
};
