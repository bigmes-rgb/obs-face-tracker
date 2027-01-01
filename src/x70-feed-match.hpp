#pragma once
// Is the X70 the camera on air, and how late does the program picture come in against the X70's own feed? The plugin
// tracks on the X70's own feed; the stream carries the switcher's program picture, which shows the X70 only some of
// the time and arrives over another cable. Both are reduced to a small grey picture per frame, and compared.
// They are compared patch by patch and the middle patch counts, so a title or a logo laid over a part of the program
// changes nothing. Measured on a service (27 Dec 2026): 0.98 and more while the X70 is on air, under 0.14 on another
// camera; the switcher cuts from one camera to the next, from one frame to the next.
// No OBS in here: tests/test-x70-feed-match.cpp runs it on made-up pictures.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

namespace x70 {

static constexpr int FEED_W = 64, FEED_H = 36;
static constexpr int FEED_ROWS = 28; // the rows compared: not the bottom, where titles are laid over the picture
static constexpr int FEED_N = FEED_W * FEED_ROWS;

struct feed_thumb
{
	double t = 0.0;       // when the frame came in, s
	float contrast = 0.f; // spread of the grey values (0-255); a black or blank picture has next to none
	std::vector<float> v; // FEED_N values, mean 0, spread 1
};
static constexpr int PATCH_W = 8, PATCH_H = 7, PATCHES = (FEED_W / PATCH_W) * (FEED_ROWS / PATCH_H);
// the same picture cut in patches, each brought to mean 0 and length 1 (less where there is next to no pattern)
struct feed_patches
{
	float v[PATCHES][PATCH_W * PATCH_H];
	bool seen[PATCHES]; // there is a pattern to compare
};

// The small picture of a frame: its brightness values, 'step' bytes apart in a row, rows 'stride' bytes apart.
void feed_shrink(const uint8_t *luma, int step, int stride, int width, int height, feed_thumb &out);
void feed_cut(const feed_thumb &a, feed_patches &out);
float feed_alike(const feed_patches &a, const feed_patches &b); // 1: the same picture

class feed_match {
public:
	void reset();
	void own(feed_thumb &&f);     // a frame of the X70's own feed
	void program(feed_thumb &&f); // a frame of the program picture
	void work(double now);        // judge the program frames that are old enough (every tick)

	// how much later the program shows the same moment than the own feed (may be negative), s
	double offset() const { return off; }
	bool offset_known() const { return off_known; }
	// The program frame that came in at t: 1 the X70 is on air, 0 another camera. At a cut it changes from one frame to
	// the next, exactly there (it is known by the time the frame goes out), so what hangs on it cannot be seen to
	// change; over a fade it goes with the fade. Good for frames at least KNOWN_S old.
	float weight(double t) const;
	bool on_air() const { return on; }
	float score() const { return last_score; } // how alike the newest judged frame was

	// ---- At once, for a stream that is not held back: is the newest program frame the X70's? In doubt it is not.
	// The own feed shows the same moment only later, so the two cannot be compared right away. What is known at once is
	// whether the frame goes on from the one before (on 129,000 frames of the X70 on air one was never less than 0.67
	// like the next; at 30 frames a second and with a camera swung round fast 0.3 to 0.5; at a cut between two cameras
	// under 0.15). So every own frame is compared with the program frame of its moment, and what that says holds for the
	// newer ones as long as they go on from there, also while the own feed stalls for two seconds. Right after a cut
	// there is only the newest own frame, about 0.1 s older, and that has to be clearly alike: pictures of two cameras
	// were never more than 0.35 alike (9.8 million pairs of one service, the same preacher at the same pulpit among
	// them: 0.24), and the X70's own, 0.08 s apart and turning fast, less than 0.5 once in 500.
	bool live() const { return live_on; }
	double live_since() const { return run_t; } // the frames since then go on from each other (no cut between them)
	float live_weight() const { return live_w; } // the same for a crop: at once at a cut, eased through a fade

	static constexpr double JUDGE_S = 0.35; // a program frame is judged this long after it came in
	static constexpr double KNOWN_S = 0.95;

private:
	static constexpr float ON = 0.70f, OFF = 0.40f, JUMP = 0.35f;
	static constexpr double ON_FOR = 0.2, OFF_FOR = 0.1;
	static constexpr double CUT_S = 0.055; // a jump within so little is a cut (one mixed frame at 30 a second)
	static constexpr double BLIND_S = 2.0; // no own feed for so long: the X70 no longer counts as on air
	static constexpr int LAGS = 37;        // offsets tried: +- 0.3 s, a 60th of a second apart
	static constexpr double LAG_STEP = 1.0 / 60;
	struct spell
	{
		double a, a2; // the program goes over to the X70 from a to a2 (the same at a cut) ...
		double b, b2; // ... and away from b to b2; b < 0: not yet
	};
	bool own_at(double t, feed_patches &out); // the own feed at t, between two frames
	void judge(const feed_thumb &p);
	void measure(double t);

	std::deque<feed_thumb> owns, progs;
	size_t judged = 0; // progs before this one are done
	std::deque<spell> spells;
	bool on = false;
	double since = -1.0;   // the state has looked like changing since
	double told_t = -1e18; // when that could last be judged
	float last_score = 0.0f;
	std::deque<std::pair<double, float>> scores; // the last second's
	double off = 0.0;
	bool off_known = false;
	double sum[LAGS] = {}, sum_w = 0.0;
	feed_thumb tmp;
	feed_patches now_p, own_p;
	// live
	static constexpr float GOES_ON = 0.4f, CLEAR = 0.5f, SAME = 0.7f;
	static constexpr double VERDICT_S = 2.2; // a verdict holds so long without a new one (the own feed stalls)
	static constexpr double OWN_OLD_S = 0.2; // an own frame older than this says nothing about the newest frame
	static constexpr double FADE_S = 0.3, LATE_S = 0.15;
	struct fresh_s
	{
		double t;
		feed_patches p;
	};
	void live_program(const feed_thumb &f);
	void live_own(const feed_thumb &f);
	std::deque<fresh_s> fresh; // the last program frames
	feed_patches own_p_new;
	double own_t_new = -1e18, run_t = -1e18, verdict_t = -1e18;
	int verdict = 0; // on the frames of this run: 1 the X70's, -1 not, 0 not known yet
	bool live_on = false;
	float live_w = 0.0f;
	std::vector<float> before; // the program frame judged before (is the picture moving?)
	float moved = 0.0f;
};

} // namespace x70
