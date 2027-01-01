#pragma once
// May the tracker have the program's pictures (x70-smooth-shot.hpp: newer_pictures)? They tell it sooner where the presenter
// is, but each has to be made small on OBS's video thread, and OBS comes first. So nobody decides that once and for all:
// it is measured on the computer it runs on. At first the pictures are only made, timed and thrown away. When that was cheap
// and OBS has time to spare, the tracker gets them, and it is measured on. As soon as it does not hold any more it stops,
// at once, and is tried again five minutes later.
// The same once more for the next step: whether the presenter is looked for in the picture at once, on OBS's video thread too,
// so that the very picture that goes out is cropped by where they are in it.
// No dependency on OBS: tests/test-x70-places-gate.cpp.

#include <algorithm>
#include <cstdio>

namespace x70 {

class places_gate {
public:
	static constexpr int TRY = 60;        // pictures made and thrown away first
	static constexpr float MEAN = 0.5f;   // ms a picture may take on average ...
	static constexpr float SLOW = 1.5f;   // ... and 95 of 100 at most
	static constexpr float BUSY = 0.75f;  // share of the time between two pictures OBS may need for one ...
	static constexpr float CALM = 0.9f;   // ... and while it shows none late
	static constexpr float NONE = 0.001f; // that is: fewer than this, of the last 20 s
	static constexpr double REST = 300.0; // s without, after it did not hold

	// What is said of it in the log, when it is so and when it is not.
	explicit places_gate(const char *so = "the tracker gets the program's pictures",
			     const char *not_so = "no program pictures for the tracker")
		: yes(so), no(not_so)
	{
	}

	// The smooth shot was switched on.
	void start()
	{
		const places_gate fresh(yes, no);
		*this = fresh;
	}

	// t: seconds. Is a picture to be made now, and does the tracker get it?
	bool make(double t) const { return !(resting && t < until); }
	bool hand_on() const { return on; }

	// One was made: what it took on the video thread, ms.
	void made(float took)
	{
		ms[(first + n) % N] = took;
		if (n < N)
			n++;
		else
			first = (first + 1) % N;
	}

	// With every picture of the program. busy: what OBS needs for a picture, as a share of the time it has; late: it shows
	// pictures late (x70-late-pictures.hpp), share: how many, under 0 when that is not known yet. True when it was just
	// switched on or off: say why().
	bool step(double t, float busy, bool late, float share)
	{
		if (resting) {
			if (t < until)
				return false;
			start();
		}
		if (n < TRY)
			return false;
		const float m = mean(), s = slow();
		const bool cheap = m < MEAN && s < SLOW;
		if (cheap && !late && share < 0.0f && busy >= BUSY && busy < CALM)
			return false; // (in a few seconds it is known whether it shows any late)
		if (cheap && !late && busy < (share >= 0.0f && share < NONE ? CALM : BUSY)) {
			const bool was = on;
			on = true;
			if (!was)
				snprintf(
					said, sizeof said,
					"%s: one takes %.2f ms here (95 of 100 under %.2f), and OBS needs %.0f %% of its time",
					yes, m, s, 100.0f * busy);
			return !was;
		}
		if (!cheap)
			snprintf(said, sizeof said,
				 "%s for five minutes: one takes %.2f ms here (95 of 100 under %.2f)", no, m, s);
		else if (late)
			snprintf(said, sizeof said, "%s for five minutes: OBS shows %.1f %% of its pictures late", no,
				 100.0f * share);
		else
			snprintf(
				said, sizeof said,
				"%s for five minutes: OBS needs %.0f %% of its time, and shows %.1f %% of its pictures late",
				no, 100.0f * busy, 100.0f * std::max(0.0f, share));
		on = false;
		resting = true;
		until = t + REST;
		return true;
	}
	const char *why() const { return said; }
	const char *now(double t) const { return on ? "on" : make(t) ? "being tried" : "resting"; }

	float mean() const // of the last TRY
	{
		float s = 0.0f;
		const int k = std::min(n, TRY);
		for (int i = n - k; i < n; i++)
			s += ms[(first + i) % N];
		return k ? s / (float)k : 0.0f;
	}
	float slow() const // 95 of 100 take less
	{
		if (!n)
			return 0.0f;
		float s[N];
		for (int i = 0; i < n; i++)
			s[i] = ms[(first + i) % N];
		float *at = s + std::min(n - 1, (n * 95 + 99) / 100 - 1);
		std::nth_element(s, at, s + n);
		return *at;
	}

private:
	static constexpr int N = 300; // pictures looked back: 5 s
	float ms[N] = {};
	int n = 0, first = 0;
	bool on = false, resting = false;
	double until = 0.0;
	char said[240] = "";
	const char *yes, *no;
};

} // namespace x70
