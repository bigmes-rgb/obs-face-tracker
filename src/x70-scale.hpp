#pragma once
// How far the picture really slides when the head turns, measured one whole move at a time.
//
// Every picture the background's slide (from the global motion) is compared with the slide that the scale in use
// expects from the head's turn. Over a whole move, from rest to rest, both add up to the move's full length whatever
// the video delay (a delay set a little wrong moves the slide between pictures, not out of the move), so each move
// tells how wrong the scale is: a zoom since the calibration, a calibration made at another zoom, or, for tilt, a gear
// number that does not match pan's. (20 Dec 2026: the stored calibration was the worship's wider picture, and tilt took
// its degrees from pan's scale with pan's gear number set 1.77 times too low; the picture slid 1.8-2.1 times as far as
// expected on pan and 2.7-3.3 times on tilt for eight minutes, and tilt bounced until it was switched off.)
#include <cmath>
#include <deque>

namespace x70 {

class scale_meter {
public:
	// One picture at time t: e, the slide in pixels the scale in use expects from the head's turn since the picture
	// before; m, the background's measured slide in pixels (positive the same way as e when they agree); ok, both known
	// (a good match, the head's angle reported then). size: the picture's size along this axis, pixels.
	void add(double t, double e, double m, bool ok, float size)
	{
		const bool moving = std::fabs(e) > MOVING_PX;
		if (!in_move) {
			if (!moving) {
				// at rest: kept for a moment, the picture may show a move a little before the head's report does
				pre.push_back({t, ok ? m : 0.0, ok});
				while (!pre.empty() && t - pre.front().t > PRE_S)
					pre.pop_front();
				return;
			}
			in_move = true;
			t_start = t;
			se = sabs = sm = bad_e = 0.0;
			bad = 0;
			n = 0;
			for (const auto &p : pre) {
				sm += p.m;
				bad += p.ok ? 0 : 1;
				n++;
			}
			pre.clear();
			t_rest = -1.0;
		}
		n++;
		if (ok) {
			se += e;
			sabs += std::fabs(e);
			sm += m;
		} else {
			bad++;
			bad_e += std::fabs(e);
		}
		if (moving)
			t_rest = -1.0;
		else if (t_rest < 0.0)
			t_rest = t;
		// the move ends once the head has rested REST_S (the picture's slide has come in by then); a long one is
		// measured in parts
		const bool rested = t_rest >= 0.0 && t - t_rest >= REST_S;
		if (rested || t - t_start >= PART_S) {
			finish(size);
			if (!rested) { // a part of a longer move: the rest of it is measured on its own
				in_move = true;
				t_start = t;
				se = sabs = sm = bad_e = 0.0;
				bad = 0;
				n = 0;
			}
		}
	}

	// The newest finished move: ratio, the slide measured / expected; share, the move's expected slide as a share of the
	// picture's size along this axis.
	bool take(float &ratio, float &share)
	{
		if (!have)
			return false;
		have = false;
		ratio = last_ratio;
		share = last_share;
		return true;
	}

	void reset()
	{
		in_move = have = false;
		pre.clear();
	}

	static constexpr double MOVING_PX = 0.2; // a picture's expected slide above this: the head is turning
	static constexpr double REST_S = 0.5;
	static constexpr double PRE_S = 0.4;
	static constexpr double PART_S = 6.0;
	static constexpr double NEED = 0.03; // a move of 3 % of the picture at least
	static constexpr double ONE_WAY = 0.8;
	static constexpr double BAD_MAX = 0.1;

private:
	void finish(float size)
	{
		in_move = false;
		t_rest = -1.0;
		// big enough, one way (a move that turns round adds up to little, and its play takes some of it), and the
		// pictures that could not be matched hold little of it
		if (size <= 0.0f || std::fabs(se) < NEED * size || std::fabs(se) < ONE_WAY * sabs ||
		    bad_e > BAD_MAX * (sabs + bad_e) || bad > BAD_MAX * n + 1)
			return;
		last_ratio = (float)(sm / se);
		last_share = (float)(std::fabs(se) / size);
		have = true;
	}

	struct pic_s
	{
		double t, m;
		bool ok;
	};
	std::deque<pic_s> pre;
	bool in_move = false, have = false;
	double t_start = 0.0, t_rest = -1.0;
	double se = 0.0, sabs = 0.0, sm = 0.0, bad_e = 0.0;
	int bad = 0, n = 0;
	float last_ratio = 1.0f, last_share = 0.0f;
};

} // namespace x70
