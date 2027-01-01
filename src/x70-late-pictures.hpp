#pragma once
// How many of its pictures OBS shows late. When OBS's render thread is not done in time, the picture before goes out
// once more and the next one jumps: in a camera move that is a stutter in the stream, however smoothly the head turns
// (27 Dec 2026: OBS counted 9 % late, and 10 % of the public stream's pictures in camera moves were repeats).
// Fed with OBS's own counters about once a second; no dependency on OBS.

#include <cstdint>

namespace x70 {

class late_pictures {
public:
	static constexpr double SPAN = 20.0;    // s looked back
	static constexpr double MIN_SPAN = 8.0; // s before anything is said
	static constexpr double GAP = 5.0;      // s without a count: start afresh
	static constexpr float SHOW = 0.02f;    // said from this share on ...
	static constexpr float QUIET = 0.007f;  // ... until it is below this

	// t: seconds; late, all: OBS's counts so far (obs_get_lagged_frames, obs_get_total_frames)
	void add(double t, uint32_t late, uint32_t all)
	{
		// the counters start again when OBS's video settings change
		if (n && (all < at(n - 1).all || late < at(n - 1).late || t < at(n - 1).t))
			n = first = 0;
		// nobody asked for a while: what OBS did in that time says nothing about now
		if (n && t - at(n - 1).t > GAP)
			n = first = 0;
		if (n && t - at(n - 1).t < 0.5)
			return;
		if (n == N) {
			first = (first + 1) % N;
			n--;
		}
		s[(first + n++) % N] = {t, late, all};
		while (n > 2 && t - at(1).t >= SPAN) {
			first = (first + 1) % N;
			n--;
		}
		const sample &a = at(0), &b = at(n - 1);
		known = b.t - a.t >= MIN_SPAN && b.all > a.all;
		ones = b.late - a.late;
		now = known ? (float)ones / (float)(b.all - a.all) : 0.0f;
		showing = known && (showing ? now > QUIET : now >= SHOW);
	}
	float share() const { return now; } // of the pictures of the last SPAN seconds
	bool sure() const { return known; } // (long enough counted to say so)
	// The same for who wants to know whether it shows any late: 0 for a single one, under 0 while not known. (One of the
	// few hundred of the first seconds would be more than one in a thousand.)
	float share_of_many() const { return !known ? -1.0f : ones <= 1 ? 0.0f : now; }
	bool show() const { return showing; } // worth a line in the dock

private:
	struct sample
	{
		double t;
		uint32_t late, all;
	};
	static constexpr int N = 64;
	sample s[N];
	int n = 0, first = 0;
	float now = 0.0f;
	uint32_t ones = 0;
	bool known = false, showing = false;
	const sample &at(int i) const { return s[(first + i) % N]; }
};

} // namespace x70
