// LOCK and Release, end to end through the real presenter tracker (src/presenter-tracker.cpp) and the answer every
// place shows (src/follow-state.hpp): who is followed, the press's answer, the "Now:" line, when the filter's window is
// drawn again. The plugin's part is done here as face-tracker-ptz.cpp does it: LOCK = Manual + request_lock at the
// yellow cross; Release = Manual + forget the person (the manager's reset). Exit code = number of failed checks.
#include "../src/follow-state.hpp"
#include "../src/presenter-tracker.hpp"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int failures = 0;
static void check(bool ok, const char *what, const std::string &got = std::string())
{
	printf("  [%s] %-66s %s\n", ok ? " ok " : "FAIL", what, got.c_str());
	if (!ok)
		failures++;
}

// a person standing with the middle of the body at x, top of the head at y0, h px tall, wearing colour c
static pt_det person(float x, float y0, float h, int c)
{
	pt_det d;
	memset(&d, 0, sizeof d);
	d.x0 = x - 0.2f * h;
	d.x1 = x + 0.2f * h;
	d.y0 = y0;
	d.y1 = y0 + h;
	d.score = 0.85f;
	for (int k = 0; k < PT_SIG; k++)
		d.sig[k] = k == c ? 1.0f : 0.0f;
	d.has_sig = true;
	return d;
}

struct rig
{
	presenter_tracker pt;
	x70::follow_state fs;
	bool manual = false;
	double t = 0.0;
	std::string ev;
	// the yellow cross on a 1920x1080 picture (framing point 50 %, head 25 % from the top)
	const float cross_x = 960.0f, cross_y = 270.0f;

	// one detector look (about 4 a second) and the plugin's ticks until the next one
	void look(const std::vector<pt_det> &dets)
	{
		pt.manual = manual;
		pt.update(dets, t);
		ev = pt.take_event();
		for (int k = 0; k < 8; k++) {
			fs.tick(t, manual, (int)pt.state(), k == 0 ? ev : std::string());
			t += 1.0 / 30.0;
		}
	}
	void lock_at(float x, float y)
	{
		manual = true;
		pt.request_lock(x, y);
		fs.lock_pressed(t);
	}
	void release()
	{
		manual = true;
		pt.reset();
		fs.release_pressed(t);
	}
	float followed_x()
	{
		float x0, y0, x1, y1;
		return pt.predict(t, x0, y0, x1, y1) ? 0.5f * (x0 + x1) : -1.0f;
	}
};

static std::string num(float v)
{
	char b[32];
	snprintf(b, sizeof b, "%.0f", v);
	return b;
}

int main()
{
	using namespace x70;
	std::string text;
	int level = 0;
	double secs = 0.0;

	printf("== Automatic: the biggest person is taken\n");
	rig r;
	// the preacher at x 700 (big, near the camera's line), a reader at x 1250 (smaller)
	const std::vector<pt_det> two = {person(700.0f, 300.0f, 640.0f, 3), person(1250.0f, 330.0f, 480.0f, 40)};
	for (int i = 0; i < 8; i++)
		r.look(two);
	check(r.fs.who() == who_auto, "Automatic follows somebody", num((float)r.fs.who()));
	check(r.followed_x() > 650.0f && r.followed_x() < 750.0f, "...the biggest person (x 700)", num(r.followed_x()));
	r.fs.take_answer(text, level, secs);
	int lvl = 0;
	check(follow_state::now_words(r.fs.packed(r.t), lvl).find("Automatic, following") != std::string::npos,
	      "Now line: Automatic, following", follow_state::now_words(r.fs.packed(r.t), lvl));

	printf("== LOCK on the reader: the camera is turned so the reader is at the yellow cross\n");
	// the camera turned right by 290 px: the reader is now at 960, the preacher at 410
	const std::vector<pt_det> turned = {person(410.0f, 300.0f, 640.0f, 3), person(960.0f, 330.0f, 480.0f, 40)};
	for (int i = 0; i < 6; i++)
		r.look(turned);
	r.lock_at(r.cross_x, r.cross_y);
	check(r.fs.pending(), "LOCK pressed: pending until the next look");
	check(follow_state::now_words(r.fs.packed(r.t), lvl).find("LOCK pressed") != std::string::npos && lvl == 2,
	      "Now line says LOCK pressed (amber)", follow_state::now_words(r.fs.packed(r.t), lvl));
	r.look(turned);
	check(!r.fs.pending(), "the next look answers it");
	check(r.fs.take_answer(text, level, secs) && level == 1 && text.find("LOCKED") == 0, "answer: LOCKED (green)",
	      text);
	check(r.fs.who() == who_locked, "who: locked (Manual)", num((float)r.fs.who()));
	check(r.followed_x() > 910.0f && r.followed_x() < 1010.0f, "the reader is followed (x 960)", num(r.followed_x()));
	check((r.fs.packed(r.t) & 64) != 0, "the preview pulses (a LOCK took in the last 1.5 s)");
	for (int i = 0; i < 8; i++)
		r.look(turned);
	check((r.fs.packed(r.t) & 64) == 0, "...and stops pulsing after 1.5 s");
	check(r.fs.who() == who_locked && r.followed_x() > 910.0f && r.followed_x() < 1010.0f,
	      "still the reader 2 s later (the bigger preacher does not take it back)", num(r.followed_x()));

	printf("== LOCKED person walks out of the picture: waits for them, never someone else\n");
	const std::vector<pt_det> preacher_only = {person(410.0f, 300.0f, 640.0f, 3)};
	for (int i = 0; i < 60; i++) // 15 s
		r.look(preacher_only);
	check(r.fs.who() == who_locked && r.fs.lost(), "who: locked, lost", num((float)r.fs.who()));
	check(follow_state::now_words(r.fs.packed(r.t), lvl).find("out of the picture") != std::string::npos &&
		      lvl == 2,
	      "Now line: out of the picture (amber)", follow_state::now_words(r.fs.packed(r.t), lvl));
	r.look(turned);
	r.look(turned);
	check(r.fs.who() == who_locked && !r.fs.lost(), "the reader is back: followed again");

	printf("== Release: follows nobody, and keeps following nobody\n");
	r.release();
	check(r.fs.take_answer(text, level, secs) && level == 2 && text.find("Released") == 0,
	      "answer: Released (amber), at once", text);
	for (int i = 0; i < 40; i++) // 10 s with both people in view
		r.look(turned);
	check(r.fs.who() == who_released, "who: released", num((float)r.fs.who()));
	check(r.followed_x() < 0.0f, "nobody is followed, the camera holds (10 s, two people in view)",
	      num(r.followed_x()));
	check(follow_state::now_words(r.fs.packed(r.t), lvl).find("following nobody") != std::string::npos,
	      "Now line: following nobody", follow_state::now_words(r.fs.packed(r.t), lvl));

	printf("== Release from Automatic: it must not take the biggest person again\n");
	rig a;
	for (int i = 0; i < 8; i++)
		a.look(two);
	check(a.fs.who() == who_auto, "Automatic follows somebody first");
	a.release(); // the plugin switches "Choosing the person" to Manual with it
	for (int i = 0; i < 40; i++)
		a.look(two);
	check(a.fs.who() == who_released && a.followed_x() < 0.0f, "10 s later: still nobody",
	      num((float)a.fs.who()) + " " + num(a.followed_x()));
	// the operator turns the camera onto the reader (now at the cross, 960) and presses LOCK
	for (int i = 0; i < 6; i++)
		a.look(turned);
	a.lock_at(a.cross_x, a.cross_y);
	a.look(turned);
	check(a.fs.who() == who_locked && a.followed_x() > 910.0f && a.followed_x() < 1010.0f,
	      "LOCK after it follows the one at the cross (the reader, not the bigger preacher)", num(a.followed_x()));

	printf("== LOCK with nobody in the picture\n");
	rig e;
	for (int i = 0; i < 4; i++)
		e.look({});
	e.lock_at(e.cross_x, e.cross_y);
	e.look({});
	check(e.fs.take_answer(text, level, secs) && level == 3 && text.find("nobody") != std::string::npos,
	      "answer: found nobody (red)", text);
	check(e.fs.who() == who_released, "who: nobody (Manual)", num((float)e.fs.who()));
	const double shown = e.t;
	check(e.fs.warning(shown + 8.5).find("found nobody") != std::string::npos,
	      "the filter's window shows it in place of the Now: line while the dock does", e.fs.warning(shown + 8.5));
	check(e.fs.warning(shown + 10.5).empty(), "...and not after 10 s");
	e.fs.refresh_due(shown + 2.0); // drawn with it
	e.fs.tick(shown + 10.5, true, 0, std::string());
	check(e.fs.refresh_due(shown + 10.6), "...and the window is drawn again when it goes");
	e.lock_at(e.cross_x, e.cross_y);
	e.look({person(960.0f, 300.0f, 640.0f, 3)});
	check(e.fs.take_answer(text, level, secs) && level == 1 && e.fs.warning(e.t).empty(),
	      "a LOCK that takes replaces the red line at once", text);

	printf("== LOCK while the detector does not look (camera not showing in OBS)\n");
	rig n;
	n.lock_at(n.cross_x, n.cross_y);
	for (int k = 0; k < 60; k++) { // 2 s of ticks, no look
		n.fs.tick(n.t, true, 0, std::string());
		n.t += 1.0 / 30.0;
	}
	check(n.fs.pending() && !n.fs.take_answer(text, level, secs), "2 s: still waiting, no answer yet");
	for (int k = 0; k < 40; k++) {
		n.fs.tick(n.t, true, 0, std::string());
		n.t += 1.0 / 30.0;
	}
	check(!n.fs.pending() && n.fs.take_answer(text, level, secs) && level == 3 &&
		      text.find("did not take") != std::string::npos,
	      "3 s: did not take (red)", text);

	printf("== the filter's window is drawn again when who changes, at most once a second\n");
	follow_state f;
	f.tick(0.0, false, 1, "");
	check(f.refresh_due(0.0), "first state: drawn");
	f.tick(0.1, false, 1, "");
	check(!f.refresh_due(0.1), "no change: not drawn");
	f.tick(0.2, false, 3, ""); // lost
	check(!f.refresh_due(0.2), "a change 0.2 s later: waits");
	f.tick(0.5, false, 1, ""); // found again
	check(!f.refresh_due(0.5), "...still waiting at 0.5 s");
	check(f.refresh_due(1.05), "...drawn at 1 s, with the latest state");
	check(!f.refresh_due(2.5), "nothing new after: not drawn");

	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}
