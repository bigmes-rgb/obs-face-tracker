// LOCK and Release, end to end through the real presenter tracker (src/presenter-tracker.cpp) and the answer every
// place shows (src/follow-state.hpp): who is followed, the press's answer, the "Now:" line, when the filter's window is
// drawn again. The plugin's part is done here as face-tracker-ptz.cpp does it: LOCK = Manual + request_lock at the
// yellow cross; Release = Manual + forget the person (the manager's reset); a double-click in the dock's preview =
// person_at on the detector's boxes, then the same LOCK at that person's upper body. Exit code = number of failed
// checks.
#include "../src/follow-state.hpp"
#include "../src/presenter-tracker.hpp"
#include <algorithm>
#include <cmath>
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

// the same, with the pose model's shoulders and hips (the body core is the box's middle)
static pt_det person_kp(float x, float y0, float h, int c)
{
	pt_det d = person(x, y0, h, c);
	const float sw = 0.12f * h;
	const float pts[4][2] = {{x + sw, y0 + 0.2f * h},
				 {x - sw, y0 + 0.2f * h},
				 {x + 0.7f * sw, y0 + 0.52f * h},
				 {x - 0.7f * sw, y0 + 0.52f * h}};
	const int ks[4] = {5, 6, 11, 12};
	for (int i = 0; i < 4; i++) {
		d.kp[ks[i]][0] = pts[i][0];
		d.kp[ks[i]][1] = pts[i][1];
		d.kp[ks[i]][2] = 0.9f;
	}
	d.has_kp = true;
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
	void lock_at(float x, float y, bool clicked = false)
	{
		manual = true;
		pt.request_lock(x, y);
		fs.lock_pressed(t, clicked);
	}
	// a double-click in the dock's preview at (x, y), as face-tracker-ptz.cpp's lock_at_point: false when nobody
	// was there (and nothing was asked of the tracker)
	bool double_click(const std::vector<pt_det> &dets, float x, float y)
	{
		std::vector<x70::person_box> boxes;
		for (const pt_det &d : dets)
			boxes.push_back({d.x0, d.y0, d.x1, d.y1});
		const int i = x70::person_at(boxes, x, y);
		if (i < 0) {
			fs.lock_missed(t);
			return false;
		}
		const x70::person_box &b = boxes[(size_t)i];
		lock_at(0.5f * (b.x0 + b.x1), b.y0 + 0.25f * (b.y1 - b.y0), true);
		return true;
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

// the same person in clothing that matches colour 3 by `like` (the rest in colour `rest`): similarity = like
static pt_det dressed(float x, float y0, float h, float like, int rest)
{
	pt_det d = person(x, y0, h, 3);
	d.sig[3] = like;
	d.sig[rest] = 1.0f - like;
	return d;
}

// The plugin's whole loop around the tracker, with the follower (face-tracker-manager.cpp): a look every 0.25 s whose
// picture is 0.3 s old when it comes back, then follow_stop_wanted / follow_wanted / follow_started; the follower on
// every frame in between (30 a second). The follower keeps to the person it was started on: while that person is
// behind the pulpit it stays on the pulpit (score 0.5); when he steps out beside it, it finds him again.
struct follower_rig
{
	presenter_tracker pt;
	double t = 0.0, next_look = 0.0;
	struct pic
	{
		double t;
		std::vector<pt_det> dets;
	};
	std::vector<pic> pending;
	bool f_on = false;
	float f_box[4] = {0, 0, 0, 0};
	int accepted = 0; // follower results the tracker took
	std::vector<presenter_tracker::measurement> meas;
	float (*slip)(double) = nullptr; // optional: how far the follower's box is off the person at time t (px)
	bool pose = false;               // the looks have shoulders and hips
	// optional: from stuck_from the follower's box stays at stuck_x (on the stage behind him) until it is started
	// again, which puts it back on him
	double stuck_from = 1e18, restarted_t = -1.0;
	float stuck_x = 0.0f;

	// x and hidden: where he is at time t, and whether he is behind the pulpit
	void run_until(double t_end, float (*x)(double), bool (*hidden)(double))
	{
		const float h = 640.0f, y0 = 300.0f;
		for (; t < t_end; t += 1.0 / 30.0) {
			if (t >= next_look - 1e-9) {
				pic p;
				p.t = t;
				if (!hidden(t))
					p.dets.push_back(pose ? person_kp(x(t), y0, h, 3) : person(x(t), y0, h, 3));
				pending.push_back(p);
				next_look += 0.25;
			}
			while (!pending.empty() && pending.front().t + 0.3 <= t + 1e-9) {
				const pic p = pending.front();
				pending.erase(pending.begin());
				pt.update(p.dets, p.t);
				pt.take_event();
				if (pt.follow_stop_wanted())
					f_on = false;
				float b[4];
				if (pt.follow_wanted(b[0], b[1], b[2], b[3])) {
					memcpy(f_box, b, sizeof b);
					f_on = true;
					pt.follow_started();
					if (t >= stuck_from && restarted_t < 0.0)
						restarted_t = t;
				}
			}
			if (f_on && pt.following()) {
				float score = 0.5f;
				if (!hidden(t)) {
					const bool stuck = t >= stuck_from && restarted_t < 0.0;
					const pt_det d =
						person(stuck ? stuck_x : x(t) + (slip ? slip(t) : 0.0f), y0, h, 3);
					f_box[0] = d.x0;
					f_box[1] = d.y0;
					f_box[2] = d.x1;
					f_box[3] = d.y1;
					score = 0.7f;
				}
				if (pt.follow_update(t, f_box[0], f_box[1], f_box[2], f_box[3], score))
					accepted++;
			}
			std::vector<presenter_tracker::measurement> m;
			pt.take_measurements(m);
			meas.insert(meas.end(), m.begin(), m.end());
		}
	}
};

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
	check(r.fs.take_answer(text, level, secs) && level == 1 && text == "LOCKED on the person at the yellow cross.",
	      "answer: LOCKED on the person at the yellow cross (green)", text);
	check(r.fs.who() == who_locked, "who: locked (Manual)", num((float)r.fs.who()));
	check(r.followed_x() > 910.0f && r.followed_x() < 1010.0f, "the reader is followed (x 960)",
	      num(r.followed_x()));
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

	printf("== LOCKED person out of the picture, a stranger walks in near where they were: never taken\n");
	// (Before: the search around the LOCKed person grows to 3 body heights while they are gone, and a newcomer with
	// nobody's track was paired with theirs on position alone; the camera followed the newcomer, still "LOCKED".)
	for (double gone : {2.0, 60.0}) {
		rig s;
		const std::vector<pt_det> him = {person(960.0f, 300.0f, 640.0f, 3)};
		for (int i = 0; i < 6; i++)
			s.look(him);
		s.lock_at(s.cross_x, s.cross_y);
		for (int i = 0; i < 8; i++)
			s.look(him);
		const bool locked_ok = s.fs.who() == who_locked && s.followed_x() > 910.0f && s.followed_x() < 1010.0f;
		for (int i = 0; i < (int)(gone * 4.0); i++)
			s.look({}); // nobody in the picture
		// another person, in other clothing, the same size, one body height from where he was
		const std::vector<pt_det> stranger = {person(1600.0f, 300.0f, 640.0f, 40)};
		for (int i = 0; i < 20; i++) // 5 s
			s.look(stranger);
		const std::string g = num((float)gone) + " s";
		check(locked_ok && s.fs.who() == who_locked && s.fs.lost() && s.followed_x() < 0.0f,
		      ("gone " + g + ": the stranger is not followed (LOCKED, waiting)").c_str(), num(s.followed_x()));
		// he comes back on the other side, with the stranger still there
		const std::vector<pt_det> both = {person(600.0f, 300.0f, 640.0f, 3),
						  person(1600.0f, 300.0f, 640.0f, 40)};
		for (int i = 0; i < 4; i++)
			s.look(both);
		check(!s.fs.lost() && s.followed_x() > 550.0f && s.followed_x() < 650.0f,
		      ("gone " + g + ": he comes back elsewhere and is taken back (x 600)").c_str(),
		      num(s.followed_x()));
	}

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

	printf("== Double-click a person in the dock's preview\n");
	{
		rig d;
		for (int i = 0; i < 8; i++)
			d.look(turned); // Automatic: the bigger preacher (x 410)
		check(d.followed_x() > 360.0f && d.followed_x() < 460.0f, "Automatic follows the preacher first",
		      num(d.followed_x()));
		// on the reader's knees, far below the cross
		check(d.double_click(turned, 1000.0f, 760.0f), "a double-click on the reader's knees finds the reader");
		check((d.fs.packed(d.t) & (32 | 128)) == (32 | 128), "pending, as a double-click (bits 5 and 7)");
		check(follow_state::now_words(d.fs.packed(d.t), lvl).find("you double-clicked") != std::string::npos,
		      "Now line: taking the person you double-clicked", follow_state::now_words(d.fs.packed(d.t), lvl));
		d.look(turned);
		check(d.fs.take_answer(text, level, secs) && level == 1 &&
			      text == "LOCKED on the person you double-clicked.",
		      "answer: LOCKED on the person you double-clicked (green)", text);
		check(d.fs.who() == who_locked && d.followed_x() > 910.0f && d.followed_x() < 1010.0f,
		      "the reader is followed (x 960)", num(d.followed_x()));
		check((d.fs.packed(d.t) & 128) == 0, "bit 7 goes with the pending LOCK");
		for (int i = 0; i < 8; i++)
			d.look(turned);
		check(d.followed_x() > 910.0f && d.followed_x() < 1010.0f, "still the reader 2 s later",
		      num(d.followed_x()));

		check(d.double_click(turned, 538.0f + 20.0f, 500.0f), "just outside the preacher's box counts (20 px)");
		d.look(turned);
		check(d.followed_x() > 360.0f && d.followed_x() < 460.0f, "...and takes the preacher",
		      num(d.followed_x()));
		d.fs.take_answer(text, level, secs);

		check(!d.double_click(turned, 1600.0f, 900.0f), "a double-click on the empty floor finds nobody");
		check(d.fs.take_answer(text, level, secs) && level == 2 && text.find("Nobody there") == 0,
		      "answer at once: Nobody there (amber), not a red problem", text);
		check(!d.fs.pending() && d.fs.warning(d.t).empty(),
		      "nothing pending, no red line in the filter's window");
		d.look(turned);
		check(d.followed_x() > 360.0f && d.followed_x() < 460.0f, "the preacher is still followed",
		      num(d.followed_x()));

		// two people overlapping: A at x 900 (600 px tall), B a step behind at x 1000 (500 px)
		const std::vector<pt_det> overlap = {person(900.0f, 300.0f, 600.0f, 3),
						     person(1000.0f, 350.0f, 500.0f, 40)};
		std::vector<person_box> ob;
		for (const pt_det &p : overlap)
			ob.push_back({p.x0, p.y0, p.x1, p.y1});
		check(person_at(ob, 950.0f, 360.0f) == 0, "overlapping: near A's head takes A",
		      num((float)person_at(ob, 950.0f, 360.0f)));
		check(person_at(ob, 990.0f, 480.0f) == 1, "overlapping: on B's chest takes B",
		      num((float)person_at(ob, 990.0f, 480.0f)));
		check(person_at(ob, 1080.0f, 700.0f) == 1, "only in B's box: B",
		      num((float)person_at(ob, 1080.0f, 700.0f)));
		check(person_at({}, 500.0f, 500.0f) == -1, "nobody seen: nobody");
	}

	printf("== LOCKED, the follower on: he stops behind the pulpit 3 s and steps out half a body height aside\n");
	// (Before: the follower, started again on him where he came out, had every result rejected against the old
	// place, and was started again at every look, for good: no measurement reached the camera, which held 0.5 body
	// heights from him while every screen said following. Identity stress test, Dec 2026.)
	{
		follower_rig f;
		f.pt.manual = true;
		auto x = [](double t) { return t < 7.0 ? 900.0f : 1220.0f; };
		auto hidden = [](double t) { return t >= 4.0 && t < 7.0; };
		f.run_until(1.0, x, hidden);
		f.pt.request_lock(900.0f, 460.0f);
		f.run_until(4.0, x, hidden);
		const bool locked_ok = f.pt.state() == presenter_tracker::st_locked && f.pt.following();
		f.run_until(12.0, x, hidden);
		int n = 0, off = 0;
		for (const auto &m : f.meas)
			if (m.t >= 9.0) {
				n++;
				off += fabsf(m.x - 1220.0f) > 0.15f * 640.0f;
			}
		float x0, y0, x1, y1;
		const float fx = f.pt.predict(f.t, x0, y0, x1, y1) ? 0.5f * (x0 + x1) : -1.0f;
		check(locked_ok, "LOCKED and followed before he goes behind the pulpit");
		check(n >= 30 && off == 0, "the camera is given his new place, 2-5 s after he stepped out (x 1220)",
		      num((float)n) + " measurements, " + num((float)off) + " elsewhere");
		check(fabsf(fx - 1220.0f) < 0.15f * 640.0f && f.pt.state() == presenter_tracker::st_locked,
		      "...he is followed there", num(fx));
		check(f.pt.following() && f.pt.follow_starts() <= 6,
		      "...with the follower (not started again at every look)",
		      num((float)f.pt.follow_starts()) + " starts");
	}

	printf("== Following, a close shot: the follower's box slips onto a waving arm for a moment\n");
	// (13 Dec sermon, the preacher half the picture's width: the follower's box jumped 100-150 px in one picture
	// eleven times a minute and slid back over the next quarter second, while the looks had him standing still. Each
	// slip went to the camera as a step of the person, and it made short false moves.)
	{
		follower_rig f;
		auto x = [](double) { return 900.0f; };
		auto hidden = [](double) { return false; };
		// from 3 s, once a second: 130 px to the left in one picture, back over 0.25 s
		f.slip = [](double t) {
			if (t < 3.0)
				return 0.0f;
			const double p = fmod(t - 3.0, 1.0);
			return p < 0.25 ? (float)(-130.0 * (1.0 - p / 0.25)) : 0.0f;
		};
		f.run_until(13.0, x, hidden);
		int n = 0, off = 0;
		float worst = 0.0f;
		for (const auto &m : f.meas)
			if (m.t >= 3.0 && m.precise) {
				n++;
				const float e = fabsf(m.x - 900.0f);
				off += e > 64.0f;
				worst = std::max(worst, e);
			}
		check(n >= 150 && off == 0, "the camera is not given the slips (none 0.1 body heights off him)",
		      num((float)n) + " measurements, " + num((float)off) + " off, worst " + num(worst) + " px");
		check(f.pt.follow_slips() >= 8, "...each slip is seen as one", num((float)f.pt.follow_slips()));
		check(f.pt.following() && f.pt.follow_starts() <= 3, "...and the follower goes on (not started again)",
		      num((float)f.pt.follow_starts()) + " starts");
	}

	printf("== Following: the follower stays on the stage behind him while he walks off; started again on him\n");
	// (13 Dec, found again at the picture's edge: the follower kept to the spot where he had stood while he walked
	// half a picture away. Started again on him after two looks, its results were judged against that spot and
	// rejected for 1.2 s, and its body-core offset came from that spot: every place handed on was 380 px off him.
	// The camera turned 4 degrees toward the empty spot, then swung back.)
	{
		follower_rig f;
		f.pose = true;
		f.stuck_from = 3.0;
		f.stuck_x = 300.0f;
		// standing at x 300 until 3 s, then walking right at 0.6 body heights a second to x 915
		auto x = [](double t) { return (float)std::min(915.0, 300.0 + 384.0 * std::max(0.0, t - 3.0)); };
		auto hidden = [](double) { return false; };
		f.run_until(9.0, x, hidden);
		const double t_r = f.restarted_t;
		check(t_r > 3.0 && t_r < 4.2, "the follower is started again on him within 1.2 s",
		      num((float)(t_r - 3.0)) + " s");
		int n = 0, off = 0;
		float worst = 0.0f;
		for (const auto &m : f.meas)
			if (m.t >= t_r + 0.5 && m.precise) {
				n++;
				const float e = fabsf(m.x - x(m.t));
				off += e > 64.0f;
				worst = std::max(worst, e);
			}
		check(n >= 100 && off == 0,
		      "...from half a second after that, every place is on him (within 0.1 body heights)",
		      num((float)n) + " measurements, " + num((float)off) + " off, worst " + num(worst) + " px");
		check(f.pt.following() && f.pt.follow_starts() <= 3, "...and the follower goes on",
		      num((float)f.pt.follow_starts()) + " starts");
	}

	printf("== Following someone who sets off walking fast: no result is taken for a slip\n");
	{
		follower_rig f;
		// standing at x 500 until 3 s, then up to 1.5 body heights a second (960 px/s) over 0.4 s, to x 1700
		auto x = [](double t) {
			const double v = 960.0, a = 0.4;
			if (t < 3.0)
				return 500.0f;
			const double u = t - 3.0;
			const double d = u < a ? v * (u - a / M_PI * sin(M_PI * u / a)) * 0.5 : v * (a * 0.5 + (u - a));
			return (float)std::min(1700.0, 500.0 + d);
		};
		auto hidden = [](double) { return false; };
		f.run_until(6.0, x, hidden);
		int n = 0, off = 0;
		for (const auto &m : f.meas)
			if (m.t >= 2.0 && m.precise) {
				n++;
				off += fabsf(m.x - x(m.t)) > 20.0f;
			}
		check(f.pt.follow_slips() == 0 && n >= 100 && off == 0,
		      "every follower result is used, each within 20 px of him",
		      num((float)f.pt.follow_slips()) + " slips, " + num((float)n) + " measurements, " +
			      num((float)off) + " off");
	}

	printf("== LOCKED person out of sight; somebody in similar clothes or a screen showing him: never taken\n");
	// (Before: in Manual, clothing that scored 0.6 took the LOCK anywhere once he had been gone 1 s: a man in a
	// similar dark suit (0.62), or the IMAG screen showing him (0.9), was followed, still "LOCKED", and kept it.)
	{
		// a man in a similar suit (0.62) walks in from the right 2 s after he left, across where he was, and stays
		rig s;
		const std::vector<pt_det> him = {person(960.0f, 300.0f, 640.0f, 3)};
		for (int i = 0; i < 6; i++)
			s.look(him);
		s.lock_at(s.cross_x, s.cross_y);
		for (int i = 0; i < 8; i++)
			s.look(him);
		for (int i = 0; i < 8; i++) // 2 s: nobody
			s.look({});
		float worst = -1.0f;
		for (int i = 0; i < 40; i++) { // 10 s: from x 1850 across his place to x 600, then standing there
			const float wx = std::max(600.0f, 1850.0f - 110.0f * (float)i);
			s.look({dressed(wx, 300.0f, 640.0f, 0.62f, 40)});
			worst = std::max(worst, s.followed_x());
		}
		check(worst < 0.0f && s.fs.who() == who_locked && s.fs.lost(),
		      "a man in a similar suit (0.62) walks across his place: not followed (LOCKED, waiting)",
		      num(worst));
		const std::vector<pt_det> back = {person(960.0f, 300.0f, 640.0f, 3),
						  dressed(600.0f, 300.0f, 640.0f, 0.62f, 40)};
		for (int i = 0; i < 2; i++)
			s.look(back);
		check(!s.fs.lost() && fabsf(s.followed_x() - 960.0f) < 50.0f,
		      "...he comes back where he was: taken back at once (x 960)", num(s.followed_x()));
	}
	{
		// the screen beside the stage shows him (0.9, a little smaller), the whole time; he leaves for 8 s
		rig s;
		const pt_det screen = dressed(1500.0f, 360.0f, 540.0f, 0.9f, 41);
		const std::vector<pt_det> both = {person(700.0f, 300.0f, 640.0f, 3), screen};
		for (int i = 0; i < 6; i++)
			s.look(both);
		s.lock_at(700.0f, 460.0f);
		for (int i = 0; i < 8; i++)
			s.look(both);
		const bool locked_ok = fabsf(s.followed_x() - 700.0f) < 50.0f;
		float worst = -1.0f; // after the first 2 s (until then the camera coasts on his last place, x 700)
		bool on_screen = false;
		for (int i = 0; i < 32; i++) {
			s.look({screen});
			on_screen = on_screen || fabsf(s.followed_x() - 1500.0f) < 200.0f;
			if (i >= 8)
				worst = std::max(worst, s.followed_x());
		}
		check(locked_ok && !on_screen && worst < 0.0f && s.fs.lost(),
		      "a screen showing him (0.9) while he is gone 8 s: not followed", num(worst));
		for (int i = 0; i < 2; i++)
			s.look(both);
		check(!s.fs.lost() && fabsf(s.followed_x() - 700.0f) < 50.0f,
		      "...he comes back: taken back at once (x 700)", num(s.followed_x()));
	}
	{
		// 27 Dec 2026: somebody in other clothes (0.61 of his) crosses in front of him, close, and the box goes with
		// them; he stands on in plain view (partly hidden at first, 0.45), beside somebody else who stays (0.2)
		rig s;
		const pt_det third = dressed(1500.0f, 420.0f, 560.0f, 0.2f, 41);
		const std::vector<pt_det> him = {person(820.0f, 300.0f, 640.0f, 3), third};
		for (int i = 0; i < 6; i++)
			s.look(him);
		s.lock_at(820.0f, 460.0f);
		for (int i = 0; i < 8; i++)
			s.look(him);
		float taken = 0.0f; // how far the box went with them
		for (int i = 0; i < 9; i++) {
			const float wx = 800.0f - 100.0f * (float)i;
			std::vector<pt_det> d = {dressed(wx, 330.0f, 620.0f, 0.61f, 40), third};
			if (i >= 1)
				d.push_back(dressed(820.0f, 300.0f, 640.0f, i < 3 ? 0.45f : 1.0f, 42));
			s.look(d);
			taken = std::max(taken, 820.0f - s.followed_x());
		}
		for (int i = 0; i < 12; i++) // 3 s: they are gone
			s.look(him);
		check(taken > 250.0f, "somebody crosses close in front of him: the box goes with them (px)",
		      num(taken));
		check(!s.fs.lost() && fabsf(s.followed_x() - 820.0f) < 50.0f,
		      "...and he, in plain view all along, is taken back within 3 s (x 820)", num(s.followed_x()));
	}
	{
		// The recorded services with somebody put in front of the presenter: they stand there for 3 s, in clothes
		// that match 0.7, hiding the presenter, then walk on and stay in the picture. (Their clothes were learned as
		// the presenter's meanwhile, and the box stayed on them for as long as they were in view.)
		rig s;
		const pt_det me = person(820.0f, 300.0f, 640.0f, 3);
		for (int i = 0; i < 6; i++)
			s.look({me});
		s.lock_at(820.0f, 460.0f);
		for (int i = 0; i < 8; i++)
			s.look({me});
		for (int i = 0; i < 4; i++) // they come from the right
			s.look({me, dressed(1420.0f - 130.0f * (float)i, 300.0f, 640.0f, 0.7f, 40)});
		for (int i = 0; i < 12; i++)
			s.look({dressed(830.0f, 300.0f, 640.0f, 0.7f, 40)});
		float with_them = 0.0f;
		int back = -1;
		for (int i = 0; i < 24; i++) {
			const float wx = std::max(300.0f, 760.0f - 100.0f * (float)i);
			std::vector<pt_det> d = {dressed(wx, 300.0f, 640.0f, 0.7f, 40)};
			if (i >= 2)
				d.push_back(dressed(820.0f, 300.0f, 640.0f, 0.95f, 42));
			s.look(d);
			with_them = std::max(with_them, 820.0f - s.followed_x());
			if (i >= 2 && back < 0 && fabsf(s.followed_x() - 820.0f) < 50.0f)
				back = i - 2;
		}
		check(with_them > 100.0f, "somebody stands in front of them, then takes the box along (px)",
		      num(with_them));
		check(back >= 0 && back <= 4 && fabsf(s.followed_x() - 820.0f) < 50.0f,
		      "...they are followed again within 1 s of showing, the other still in view (looks)",
		      num((float)back));
	}
	{
		// ... and the follower is then started on them. (It was started on the other's box from the same look, and
		// carried the presenter back there, again and again.)
		presenter_tracker pt;
		pt.manual = true;
		float x0 = 0, y0 = 0, x1 = 0, y1 = 0, wrong_start = 0.0f, started = -1.0f;
		for (int i = 0; i < 60; i++) {
			const double t = 10.0 + i * 0.1;
			const float wx = i < 10 ? 1400.0f - 57.0f * (float)i
						: std::max(300.0f, 830.0f - 40.0f * std::max(0, i - 30));
			std::vector<pt_det> d = {dressed(wx, 300.0f, 640.0f, 0.7f, 40)};
			if (i < 10 || i >= 34)
				d.push_back(dressed(820.0f, 300.0f, 640.0f, i < 10 ? 1.0f : 0.95f, 42));
			if (i == 3)
				pt.request_lock(820.0f, 460.0f);
			pt.update(d, t);
			pt.follow_stop_wanted();
			const bool on_them = i >= 34 && pt.predict(t, x0, y0, x1, y1) &&
					     fabsf(0.5f * (x0 + x1) - 820.0f) < 30.0f;
			if (pt.follow_wanted(x0, y0, x1, y1)) {
				pt.follow_started();
				if (on_them) {
					started = 0.5f * (x0 + x1);
					wrong_start = std::max(wrong_start, fabsf(started - 820.0f));
				}
			}
		}
		check(started > 0.0f && wrong_start < 30.0f && pt.predict(15.9, x0, y0, x1, y1) &&
			      fabsf(0.5f * (x0 + x1) - 820.0f) < 50.0f,
		      "... and the follower starts on them (px beside at worst)", num(wrong_start));
	}
	{
		// ... but not by who only looks alike: turned to the side the presenter matches 0.7, and somebody who has been
		// there all along, close, 0.85, in clothes of their own
		rig s;
		const pt_det other = dressed(1080.0f, 300.0f, 640.0f, 0.85f, 41);
		for (int i = 0; i < 6; i++)
			s.look({person(820.0f, 300.0f, 640.0f, 3), other});
		s.lock_at(820.0f, 460.0f);
		for (int i = 0; i < 12; i++)
			s.look({person(820.0f, 300.0f, 640.0f, 3), other});
		float off = 0.0f;
		for (int i = 0; i < 40; i++) {
			s.look({dressed(820.0f, 300.0f, 640.0f, 0.7f, 40), other});
			off = std::max(off, fabsf(s.followed_x() - 820.0f));
		}
		check(!s.fs.lost() && off < 50.0f,
		      "somebody alike close beside them, 10 s while they are turned away: not followed", num(off));
	}
	{
		// Before the LOCK two people have crossed and changed tracks: the LOCKed track was first seen with the other's
		// clothes. What counts is what the person wears at the LOCK.
		presenter_tracker pt;
		pt.manual = true;
		float x0 = 0, y0 = 0, x1 = 0, y1 = 0, off = 0.0f;
		for (int i = 0; i < 60; i++) {
			const double t = 10.0 + i * 0.1;
			std::vector<pt_det> d = {
				person(820.0f, 300.0f, 640.0f, i < 5 ? 5 : 3)}; // (the change, made short)
			if (i >= 8) // the other one, beside them all the time
				d.push_back(person(1040.0f, 300.0f, 640.0f, 5));
			if (i == 15)
				pt.request_lock(820.0f, 460.0f);
			pt.update(d, t);
			if (i > 15 && pt.predict(t, x0, y0, x1, y1))
				off = std::max(off, fabsf(0.5f * (x0 + x1) - 820.0f));
		}
		check(pt.state() == presenter_tracker::st_locked && off < 30.0f,
		      "LOCKed on a track first seen in other clothes: who was LOCKed is followed (px beside)",
		      num(off));
	}
	{
		// Another one in clothes a little like the presenter's (0.7) was seen beside them for certain once or twice;
		// then the presenter is not found any more. The other one still wears what they wore then, and is not taken
		// for the presenter however long they are in view.
		presenter_tracker pt;
		pt.manual = true;
		float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
		for (int i = 0; i < 80; i++) {
			std::vector<pt_det> d = {dressed(300.0f, 300.0f, 640.0f, 0.7f, 40)};
			if (i < 6)
				d.push_back(dressed(1200.0f, 300.0f, 640.0f, 1.0f, 42));
			if (i == 4)
				pt.request_lock(1200.0f, 460.0f);
			pt.update(d, 10.0 + i * 0.1);
		}
		const bool has = pt.predict(17.9, x0, y0, x1, y1);
		check(!has || 0.5f * (x0 + x1) > 1100.0f,
		      "seen beside them once, in clothes 0.7 like theirs: not taken for them when they are gone",
		      num(has ? 0.5f * (x0 + x1) : -1.0f));
	}
	{
		// Somebody crosses, and from then on the presenter shows another side (0.65 of the clothing of the LOCK),
		// later one that is only like that one (0.35, 0.7). When nobody has been near them for a while their clothing
		// is learned again, and they are found after they were out of sight for 2 s.
		presenter_tracker pt;
		pt.manual = true;
		float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
		for (int i = 0; i < 200; i++) {
			std::vector<pt_det> d;
			if (i < 150 || i >= 170)
				d.push_back(dressed(820.0f, 300.0f, 640.0f,
						    i < 20    ? 1.0f
						    : i < 120 ? 0.65f
							      : 0.35f,
						    42));
			if (i >= 5 && i < 40) // the one who crosses, a little apart from them in the picture
				d.push_back(person(1700.0f - 50.0f * (float)i, 200.0f, 700.0f, 5));
			if (i == 2)
				pt.request_lock(820.0f, 460.0f);
			pt.update(d, 10.0 + i * 0.1);
		}
		const bool has = pt.predict(29.9, x0, y0, x1, y1);
		check(pt.state() == presenter_tracker::st_locked && has && fabsf(0.5f * (x0 + x1) - 820.0f) < 50.0f,
		      "turned round after a crossing: their other side is learned (x 820)", num(0.5f * (x0 + x1)));
	}
	{
		// Two people so close that their boxes always overlap by half, in clothes a little alike (0.7). The LOCKed one
		// turns round (0.5): the other, who has looked like that all along, is not taken for them.
		presenter_tracker pt;
		pt.manual = true;
		float x0 = 0, y0 = 0, x1 = 0, y1 = 0, off = 0.0f;
		for (int i = 0; i < 60; i++) {
			const double t = 10.0 + i * 0.1;
			std::vector<pt_det> d = {dressed(820.0f, 300.0f, 640.0f, i < 20 ? 1.0f : 0.5f, 42),
						 dressed(700.0f, 280.0f, 720.0f, 0.7f, 40)};
			if (i == 4)
				pt.request_lock(820.0f, 460.0f);
			pt.update(d, t);
			if (i > 4 && pt.predict(t, x0, y0, x1, y1))
				off = std::max(off, fabsf(0.5f * (x0 + x1) - 820.0f));
		}
		check(pt.state() == presenter_tracker::st_locked && off < 30.0f,
		      "turned round, somebody a little alike always close by: still followed (px beside)", num(off));
	}
	{
		// Somebody comes, is seen beside the presenter for certain, and crosses; the two change tracks: the box that was
		// the presenter's shows the other's clothes (0.68 like theirs), the other box the presenter, half hidden at first
		// (0.7), then all of them. The camera goes with the presenter.
		presenter_tracker pt;
		pt.manual = true;
		float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
		int looks = -1;
		for (int i = 0; i < 60; i++) {
			const double t = 10.0 + i * 0.1;
			const bool changed = i >= 25;
			std::vector<pt_det> d = {
				dressed(820.0f, 300.0f, 640.0f, changed ? 0.68f : 1.0f, changed ? 41 : 40)};
			if (i >= 8)
				d.push_back(dressed(std::max(1060.0f, 1700.0f - 50.0f * (float)(i - 8)), 300.0f, 640.0f,
						    !changed ? 0.5f
						    : i < 35 ? 0.7f
							     : 0.95f,
						    changed ? 40 : 41));
			if (i == 3)
				pt.request_lock(820.0f, 460.0f);
			pt.update(d, t);
			if (changed && looks < 0 && pt.predict(t, x0, y0, x1, y1) && 0.5f * (x0 + x1) > 1000.0f)
				looks = i - 34;
		}
		check(looks > 0 && looks <= 10 && pt.predict(15.9, x0, y0, x1, y1) && 0.5f * (x0 + x1) > 1000.0f,
		      "crossed and changed tracks: the presenter is followed again within 1 s (looks)",
		      num((float)looks));
	}
	{
		// For a moment two boxes show two parts of the presenter: three looks "beside them for certain". The first box
		// ends; the other is the presenter, and was barred for good.
		rig s;
		for (int i = 0; i < 6; i++)
			s.look({person(820.0f, 300.0f, 640.0f, 3)});
		s.lock_at(820.0f, 460.0f);
		for (int i = 0; i < 8; i++)
			s.look({person(820.0f, 300.0f, 640.0f, 3)});
		for (int i = 0; i < 3; i++)
			s.look({person(760.0f, 340.0f, 600.0f, 3), dressed(960.0f, 300.0f, 640.0f, 0.85f, 41)});
		for (int i = 0; i < 12; i++)
			s.look({dressed(960.0f, 300.0f, 640.0f, 0.85f, 41)});
		check(!s.fs.lost() && fabsf(s.followed_x() - 960.0f) < 50.0f,
		      "one body in two boxes for three looks: followed on in the box that stays (x 960)",
		      num(s.followed_x()));
	}
	{
		// and he is still taken back: on the other side of the picture in his own clothes; near where he was lost
		// in clothes that match less well (another light: 0.65)
		for (int k = 0; k < 2; k++) {
			rig s;
			const std::vector<pt_det> him = {person(960.0f, 300.0f, 640.0f, 3)};
			for (int i = 0; i < 6; i++)
				s.look(him);
			s.lock_at(s.cross_x, s.cross_y);
			for (int i = 0; i < 8; i++)
				s.look(him);
			for (int i = 0; i < 16; i++) // 4 s out of sight
				s.look({});
			const float bx = k == 0 ? 1700.0f : 1200.0f;
			const pt_det d = k == 0 ? person(bx, 300.0f, 640.0f, 3)
						: dressed(bx, 300.0f, 640.0f, 0.65f, 40);
			for (int i = 0; i < 4; i++)
				s.look({d});
			check(!s.fs.lost() && fabsf(s.followed_x() - bx) < 50.0f,
			      k == 0 ? "he comes back on the other side (1.2 body heights away): taken back within 1 s"
				     : "he comes back 0.4 body heights away, clothing 0.65: taken back within 1 s",
			      num(s.followed_x()));
		}
	}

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

	printf("\n== One body, one person: the detector's second box for the same body never becomes somebody ==\n");
	{
		// 13 Dec 2026: the detector answered twice for one body (the whole of him, and his upper body inside that
		// box). The second box became a "person", took every sighting from the presenter, and he was "lost" for 15 s
		// in plain sight.
		auto upper = [](float x, float y0, float h) {
			pt_det d = person(x + 0.06f * h, y0 + 2.0f, 0.62f * h, 3);
			d.score = 0.5f;
			return d;
		};
		rig r;
		for (int i = 0; i < 4; i++)
			r.look({person(600.0f, 100.0f, 800.0f, 3)});
		r.lock_at(600.0f, 300.0f);
		r.look({person(600.0f, 100.0f, 800.0f, 3)});
		check(r.fs.who() == who_locked && r.pt.people() == 1, "LOCKED on the only person");
		int most = 0;
		bool lost = false;
		float x = 600.0f;
		for (int i = 0; i < 30; i++) {
			x -= 12.0f; // he walks left
			std::vector<pt_det> d{person(x, 100.0f, 800.0f, 3)};
			if (i == 3 || i == 4 || i == 11)
				d.push_back(upper(x, 100.0f, 800.0f)); // the part-box inside
			if (i == 7 || i == 15) {
				// ...or the other way round: the sure box is his upper body, the unsure one all of him
				d[0].score = 0.5f;
				pt_det u = upper(x, 100.0f, 800.0f);
				u.score = 0.85f;
				d.insert(d.begin(), u);
			}
			r.look(d);
			most = std::max(most, r.pt.people());
			lost = lost || r.fs.lost() || r.pt.state() != presenter_tracker::st_locked;
		}
		check(most == 1, "one person in view all along (boxes inside his box are him)", num((float)most));
		check(!lost && fabsf(r.followed_x() - x) < 80.0f, "he stays LOCKED and followed while he walks",
		      num(r.followed_x()) + " (he is at " + num(x) + ")");
		// a LOCK click on the part-box takes the person, not a patch of them
		rig c;
		for (int i = 0; i < 4; i++)
			c.look({person(600.0f, 100.0f, 800.0f, 3), upper(600.0f, 100.0f, 800.0f)});
		c.lock_at(648.0f, 230.0f);
		c.look({person(600.0f, 100.0f, 800.0f, 3), upper(600.0f, 100.0f, 800.0f)});
		float x0, y0, x1, y1;
		const bool ok = c.pt.predict(c.t, x0, y0, x1, y1);
		check(ok && c.pt.people() == 1 && (y1 - y0) > 700.0f, "a LOCK on his chest takes all of him",
		      ok ? num(y1 - y0) + " px tall" : "nobody");
		// two people who really stand next to each other, boxes overlapping, are still two
		rig two;
		for (int i = 0; i < 5; i++)
			two.look({person(600.0f, 100.0f, 800.0f, 3), person(800.0f, 120.0f, 780.0f, 5)});
		check(two.pt.people() == 2, "two people side by side (boxes overlap by a third) are two",
		      num((float)two.pt.people()));
		// somebody small behind him, inside his box, is not followed as a person until seen apart from him
		rig beh;
		for (int i = 0; i < 5; i++)
			beh.look({person(600.0f, 100.0f, 800.0f, 3), person(620.0f, 300.0f, 250.0f, 5)});
		const int inside = beh.pt.people();
		for (int i = 0; i < 5; i++)
			beh.look({person(600.0f, 100.0f, 800.0f, 3), person(1100.0f, 300.0f, 250.0f, 5)});
		check(inside == 1 && beh.pt.people() == 2,
		      "someone small inside his box: counted once they step out of it",
		      num((float)inside) + " then " + num((float)beh.pt.people()));
	}

	printf("== LOCKED in a tight shot: a tilt bounce cuts and blurs his box for 4 s (20 Dec 2026, look by look)\n");
	{
		// The detector's looks of 2:38:49-2:38:57 PM, as they were (1280x720, him about 85 % of the height). The
		// tilt bounced (a stale calibration): his box came short while the picture blurred (not at any edge), cut
		// at the bottom or the top, and once beside a box of his hand. Each box shrank the size the tracker had
		// learned for him (to 263 px), the full box after it no longer passed for him, a second person was started
		// on him, and he counted as lost for 14.6 s in plain view; the shrunken track then took his hand's box and a
		// box cut by the picture's corner, and the camera swung 20 degrees to the wall.
		struct box_s
		{
			float x0, y0, x1, y1, score;
		};
		struct look_s
		{
			double t;
			std::vector<box_s> b;
		};
		const std::vector<look_s> day = {
			{5463.591, {{264, 100, 694, 700, 0.82f}}},
			{5463.926, {{256, 106, 683, 685, 0.83f}}},
			{5464.248, {{256, 104, 681, 684, 0.82f}}},
			{5464.583, {{255, 102, 684, 712, 0.86f}}},
			{5464.925, {{265, 98, 683, 686, 0.77f}}},
			{5465.247, {{255, 92, 684, 718, 0.67f}}},
			{5465.558, {{262, 102, 692, 577, 0.66f}}},
			{5465.852, {{258, 100, 687, 697, 0.73f}}},
			{5466.160, {{254, 104, 686, 638, 0.74f}}},
			{5466.484, {{264, 102, 672, 491, 0.70f}}},
			{5466.780, {}},
			{5467.063, {{272, 103, 649, 580, 0.58f}}},
			{5467.362, {{213, 130, 655, 478, 0.83f}}},
			{5467.657, {{189, 259, 654, 615, 0.86f}}},
			{5468.035, {{294, 345, 640, 689, 0.88f}}},
			{5468.351, {{261, 158, 641, 530, 0.56f}}},
			{5468.749, {{287, 1, 642, 181, 0.76f}, {238, 0, 679, 559, 0.36f}}},
			{5469.087, {{273, 1, 656, 203, 0.80f}, {229, 0, 681, 598, 0.38f}}},
			{5469.396, {{245, 0, 678, 694, 0.66f}}},
			{5469.721, {{268, 49, 734, 448, 0.74f}, {659, 240, 750, 438, 0.53f}}},
			{5470.050, {{303, 64, 784, 714, 0.90f}}},
			{5470.349, {{358, 62, 765, 720, 0.88f}}},
			{5470.656, {{424, 67, 811, 720, 0.87f}}},
			{5470.946, {{448, 68, 833, 712, 0.87f}}},
			{5471.247, {{425, 66, 808, 720, 0.90f}}},
			{5471.550, {{296, 68, 786, 698, 0.88f}}},
			{5471.847, {{262, 69, 755, 694, 0.90f}}},
		};
		auto dets_of = [](const look_s &l) {
			std::vector<pt_det> d;
			for (const box_s &b : l.b) {
				pt_det p = person(0.5f * (b.x0 + b.x1), b.y0, b.y1 - b.y0, 3);
				p.x0 = b.x0;
				p.x1 = b.x1;
				p.score = b.score;
				d.push_back(p);
			}
			return d;
		};
		rig r;
		r.pt.pic_w = 1280.0f;
		r.pt.pic_h = 720.0f;
		// LOCKED on him, his full box (as at 2:38:47) for 3 s first
		const look_s first = day.front();
		r.t = first.t - 3.0;
		for (int i = 0; i < 3; i++)
			r.look(dets_of(first));
		r.lock_at(480.0f, 250.0f);
		while (r.t < first.t - 0.3)
			r.look(dets_of(first));
		check(r.fs.who() == who_locked && r.pt.state() == presenter_tracker::st_locked, "LOCKED on him");
		float smallest = 1e9f, x0, y0, x1, y1;
		int most = 0, not_locked = 0;
		for (const look_s &l : day) {
			r.t = l.t;
			r.look(dets_of(l));
			if (r.pt.predict(r.t, x0, y0, x1, y1))
				smallest = std::min(smallest, y1 - y0);
			most = std::max(most, r.pt.people());
			not_locked += r.pt.state() != presenter_tracker::st_locked;
		}
		// and his full box goes on: 3 s more
		const look_s last = day.back();
		for (int i = 0; i < 10; i++) {
			r.t += 0.3;
			r.look(dets_of(last));
			most = std::max(most, r.pt.people());
			not_locked += r.pt.state() != presenter_tracker::st_locked;
		}
		check(smallest > 0.65f * 600.0f,
		      "his size is not learned from the cut and blurred boxes (px tall, at least)",
		      num(smallest) + " (he is about 600)");
		check(most == 1, "one person all along (no second one started on him)", num((float)most));
		check(not_locked <= 1, "he stays LOCKED and seen (looks he was not: at most the one without a box)",
		      num((float)not_locked));
		const bool ok = r.pt.predict(r.t, x0, y0, x1, y1);
		check(ok && fabsf(0.5f * (x0 + x1) - 508.0f) < 40.0f && y1 - y0 > 560.0f,
		      "after it, the tracker's box is his full box again",
		      ok ? num(0.5f * (x0 + x1)) + ", " + num(y1 - y0) + " px tall" : "nobody");
	}

	printf("== LOCKED in a close shot: two half-body boxes, neither inside the other (29 Nov 2026, look by look)\n");
	{
		// One arm moves in front of the chest and the detector splits the body once: two boxes, each 76 % inside
		// the other, and a hand. The second box became a person who stood nearer to every later look than the
		// presenter's own track, took them all, and "seen together with them" could never be taken back: lost for
		// 14 s in plain view, with a sure box (0.85 to 0.93) on them in every look.
		struct box_s
		{
			float x0, y0, x1, y1, score;
		};
		const std::vector<std::vector<box_s>> day = {
			{{300, 29, 494, 295, 0.89f}},
			{{298, 29, 499, 295, 0.89f}},
			{{302, 24, 525, 294, 0.90f}},
			{{306, 24, 526, 292, 0.86f}},
			{{306, 31, 464, 291, 0.83f}, {390, 34, 487, 296, 0.58f}, {467, 92, 516, 247, 0.41f}},
			{{306, 27, 535, 292, 0.85f}},
			{{307, 25, 513, 293, 0.88f}},
			{{303, 27, 486, 295, 0.85f}, {470, 89, 523, 232, 0.52f}},
			{{304, 26, 518, 295, 0.90f}, {474, 105, 523, 230, 0.26f}},
			{{303, 30, 526, 292, 0.84f}},
		};
		auto dets_of = [](const std::vector<box_s> &l) {
			std::vector<pt_det> d;
			for (const box_s &b : l) {
				pt_det p = person(0.5f * (b.x0 + b.x1), b.y0, b.y1 - b.y0, 3);
				p.x0 = b.x0;
				p.x1 = b.x1;
				p.score = b.score;
				d.push_back(p);
			}
			return d;
		};
		int not_locked = 0, looks = 0;
		float worst = 0.0f;
		// the split once, and then again and again; with the follower, which stays on the box it was started on
		for (int again = 0; again < 2; again++) {
			presenter_tracker pt;
			pt.manual = true;
			pt.pic_w = 640.0f;
			pt.pic_h = 360.0f;
			float f[4] = {0.0f, 0.0f, 0.0f, 0.0f}, x0, y0, x1, y1;
			for (int i = 0; i < 43; i++) {
				const int k = std::max(0, i - 3);
				const auto &l =
					day[k < (int)day.size() ? k : (again ? 4 + k % 2 : (int)day.size() - 1)];
				const double t = 10.0 + i * 0.133;
				if (i == 2)
					pt.request_lock(397.0f, 100.0f);
				pt.update(dets_of(l), t);
				pt.follow_stop_wanted();
				// (the look with the split came back with the follower to be started again)
				if (pt.follow_wanted(x0, y0, x1, y1) || (l.size() > 2 && i > 3)) {
					f[0] = l[0].x0, f[1] = l[0].y0, f[2] = l[0].x1, f[3] = l[0].y1;
					pt.follow_started();
				}
				for (int j = 1; j < 4; j++)
					pt.follow_update(t + j / 30.0, f[0], f[1], f[2], f[3], 0.99f);
				if (i < 3)
					continue;
				looks++;
				not_locked += pt.state() != presenter_tracker::st_locked;
				if (pt.predict(t + 0.1, x0, y0, x1, y1))
					worst = std::max(worst, fabsf(0.5f * (x0 + x1) - 405.0f));
			}
		}
		check(not_locked == 0, "they stay LOCKED and seen in every look",
		      num((float)not_locked) + " of " + num((float)looks) + " not");
		check(worst < 66.0f, "...and followed where they are", num(worst) + " px off at worst");
		// two people, the second first seen behind the presenter's shoulder: two people once they are apart, and then
		// the one who is not the presenter cannot be taken for them
		rig two;
		for (int i = 0; i < 3; i++)
			two.look({person(600.0f, 100.0f, 800.0f, 3)});
		two.lock_at(600.0f, 200.0f);
		for (int i = 0; i < 20; i++)
			two.look({person(600.0f, 100.0f, 800.0f, 3),
				  person(std::min(1100.0f, 700.0f + 40.0f * (float)i), 120.0f, 780.0f, 5)});
		const bool both = two.pt.people() == 2 && fabsf(two.followed_x() - 600.0f) < 20.0f;
		check(both, "someone stepping out from behind them is somebody else",
		      num((float)two.pt.people()) + " people");
	}

	printf("== LOCKED, singers in a row right behind (29 Nov 2026): the follower is left alone\n");
	{
		// another person of their size within a quarter body height behind them, found in every look; the follower
		// sits on the presenter all the time. It was started again at almost every look.
		presenter_tracker pt;
		pt.manual = true;
		pt.pic_w = 1920.0f;
		pt.pic_h = 1080.0f;
		float f[4] = {0.0f, 0.0f, 0.0f, 0.0f}, x0, y0, x1, y1;
		int starts = 0;
		for (int i = 0; i < 40; i++) {
			const double t = 10.0 + i * 0.133;
			const pt_det me = person(600.0f, 200.0f, 700.0f, 3);
			if (i == 3)
				pt.request_lock(600.0f, 300.0f);
			pt.update({me, person(740.0f, 160.0f, 690.0f, 5)}, t);
			pt.follow_stop_wanted();
			if (pt.follow_wanted(x0, y0, x1, y1)) {
				f[0] = me.x0, f[1] = me.y0, f[2] = me.x1, f[3] = me.y1;
				pt.follow_started();
				starts++;
			}
			// its box takes in an arm on that side
			for (int j = 1; j < 4; j++)
				pt.follow_update(t + j / 30.0, f[0] + 20.0f, f[1], f[2] + 60.0f, f[3], 0.99f);
		}
		check(starts <= 2, "somebody stands behind them: the follower is not started again and again",
		      num((float)starts) + " starts");
	}

	printf("== LOCKED: somebody goes out of sight behind them, then they turn to the side (29 Nov 2026)\n");
	{
		// The passer-by is carried on unseen where the presenter is. From the side the presenter's clothing matched
		// the passer-by's better than their own from the front: the passer-by got the presenter's box, and the
		// presenter the upper body of a guitarist behind.
		presenter_tracker pt;
		pt.manual = true;
		pt.pic_w = 1920.0f;
		pt.pic_h = 1080.0f;
		float x0 = 0, y0 = 0, x1 = 0, y1 = 0, worst = 0.0f;
		for (int i = 0; i < 30; i++) {
			const double t = 10.0 + i * 0.133;
			std::vector<pt_det> d;
			const bool side = i >= 20;
			pt_det me = person(600.0f, 200.0f, 700.0f, 3);
			if (side)
				me = dressed(600.0f, 200.0f, 700.0f, 0.46f, 5);
			d.push_back(me);
			if (i < 16) // comes from the right and stops behind them
				d.push_back(person(std::max(615.0f, 1050.0f - 40.0f * (float)i), 195.0f, 690.0f, 5));
			if (side)
				d.push_back(dressed(610.0f, 130.0f, 335.0f, 0.55f, 6));
			if (i == 3)
				pt.request_lock(600.0f, 300.0f);
			pt.update(d, t);
			if (side && pt.predict(t, x0, y0, x1, y1))
				worst = std::max(worst, fabsf(y0 - 200.0f));
		}
		check(pt.state() == presenter_tracker::st_locked && worst < 30.0f,
		      "they keep their own box, and nobody unseen gets it", num(worst) + " px off at worst");
	}
	{
		// the same passer-by, still seen in part beside the presenter one look before: expected mostly elsewhere.
		// (Clothing 0.55 for the presenter and 0.95 for them, overlap 1.0 and 0.4.)
		const auto wears = [](pt_det d, float c3, float c5, float c6) {
			d.sig[3] = c3;
			d.sig[5] = c5;
			d.sig[6] = c6;
			return d;
		};
		presenter_tracker pt;
		pt.manual = true;
		pt.pic_w = 1920.0f;
		pt.pic_h = 1080.0f;
		float x0 = 0, y0 = 0, x1 = 0, y1 = 0, worst = 0.0f;
		for (int i = 0; i < 30; i++) {
			const double t = 10.0 + i * 0.1;
			const pt_det me = person(600.0f, 200.0f, 700.0f, 3);
			std::vector<pt_det> d;
			if (i < 20) {
				d.push_back(wears(me, 0.5f, 0.0f, 0.5f));
				d.push_back(
					wears(person(std::min(540.0f, 200.0f + 30.0f * (float)i), 170.0f, 500.0f, 5),
					      0.0f, 0.5f, 0.5f));
			} else { // from the side; and a guitarist's upper body
				d.push_back(wears(me, 0.05f, 0.45f, 0.5f));
				d.push_back(dressed(610.0f, 130.0f, 335.0f, 0.55f, 1));
			}
			if (i == 3)
				pt.request_lock(600.0f, 300.0f);
			pt.update(d, t);
			if (i >= 20 && pt.predict(t, x0, y0, x1, y1))
				worst = std::max(worst, fabsf(y0 - 200.0f));
		}
		check(pt.state() == presenter_tracker::st_locked && worst < 30.0f,
		      "... nor does somebody seen in part beside them", num(worst) + " px off at worst");
	}

	printf("== LOCKED, back in at the picture's edge behind a raised hand (28 Nov 2026)\n");
	{
		// The follower is started on the part that is in the picture, the pose guesses the shoulders there, and the
		// follower stays on it. Then the real shoulders come into view, 110 px to the side: the camera got the first
		// guess for two more seconds.
		presenter_tracker pt;
		pt.manual = true;
		pt.pic_w = 1920.0f;
		pt.pic_h = 1080.0f;
		pt_det part = person_kp(530.0f, 200.0f, 500.0f, 3);
		part.x0 = 460.0f, part.x1 = 600.0f;
		pt_det body = person_kp(640.0f, 200.0f, 500.0f, 3);
		body.x0 = 460.0f, body.x1 = 760.0f;
		float x0, y0, x1, y1, noise = 0.0f, last = 0.0f, after = -1.0f;
		std::vector<presenter_tracker::measurement> m;
		for (int i = 0; i < 40; i++) {
			const double t = 10.0 + i * 0.1;
			pt_det d = i < 12 ? part : body;
			if (i == 30) // one look has the shoulders wrong
				for (int k : {5, 6, 11, 12})
					d.kp[k][0] -= 100.0f;
			if (i == 3)
				pt.request_lock(530.0f, 300.0f);
			pt.update({d}, t);
			pt.follow_stop_wanted();
			if (pt.follow_wanted(x0, y0, x1, y1))
				pt.follow_started();
			for (int j = 1; j < 4; j++)
				pt.follow_update(t + j / 30.0, part.x0, part.y0, part.x1, part.y1, 0.99f);
			pt.take_measurements(m);
			if (m.empty())
				continue;
			last = m.back().x;
			if (i == 16)
				after = last;
			if (i > 28)
				noise = std::max(noise, fabsf(last - 640.0f));
		}
		check(fabsf(after - 640.0f) < 25.0f,
		      "0.5 s after the shoulders come into view the camera gets the body", num(after) + " (640)");
		check(noise < 20.0f, "... and one look with the shoulders wrong does not move it", num(noise) + " px");
	}

	printf("an arm goes out to the side: the camera's aim stays on the body\n");
	// 27 Dec 2026, a preacher at the podium for 30 minutes: they stood 3.3 % of the picture's width left of its middle.
	// The pose model's answers were read in the wrong order (put right in person-detect-core.hpp), which put the
	// shoulders beside the body. The aim is the middle of shoulders and hips, with nothing learned on top.
	{
		presenter_tracker pt;
		pt.manual = true;
		pt.request_lock(640.0f, 250.0f);
		double t = 0.0;
		float aim = 0.0f, before_arm = 0.0f, jump = 0.0f;
		for (int i = 0; i < 60; i++) {
			t += 0.3;
			pt_det d = person_kp(640.0f, 60.0f, 650.0f, 1);
			if (i >= 40) // an arm goes out: the box grows, they do not move
				d.x1 += 150.0f;
			pt.update({d}, t);
			std::vector<presenter_tracker::measurement> ms;
			pt.take_measurements(ms);
			if (!ms.empty())
				aim = ms.back().x;
			if (i == 39)
				before_arm = aim;
			if (i >= 40)
				jump = std::max(jump, fabsf(aim - before_arm));
		}
		check(fabsf(before_arm - 640.0f) < 0.012f * 1280.0f,
		      "the aim is on the middle of the body (within 1.2 % of the width)",
		      num((before_arm - 640.0f) / 12.8f) + " %");
		check(jump < 0.003f * 1280.0f, "an arm going out does not move it", num(jump) + " px");
	}

	printf("== LOCK on somebody small, in a wide shot\n");
	{
		// 29 Nov 2026: people on the stage 65 px high (of 360), scored 0.31 to 0.44, and the audience in front
		const auto shot = [](float small_score) {
			std::vector<pt_det> r = {person(700.0f, 300.0f, 130.0f, 1), person(1040.0f, 500.0f, 180.0f, 2),
						 person(400.0f, 480.0f, 200.0f, 3)};
			r[0].score = small_score;
			return r;
		};
		const auto locked_x = [&](float small_score, float x, float y) {
			presenter_tracker pt;
			pt.manual = true;
			double t = 0.0;
			for (int i = 0; i < 6; i++) {
				if (i == 3)
					pt.request_lock(x, y);
				t += 0.2;
				pt.update(shot(small_score), t);
			}
			float b[4] = {0, 0, 0, 0};
			return pt.predict(t, b[0], b[1], b[2], b[3]) ? 0.5f * (b[0] + b[2]) : -1.0f;
		};
		check(fabsf(locked_x(0.35f, 700.0f, 330.0f) - 700.0f) < 20.0f,
		      "pointed at, seen with a score of 0.35: they are LOCKed, not the audience",
		      num(locked_x(0.35f, 700.0f, 330.0f)));
		check(fabsf(locked_x(0.2f, 700.0f, 330.0f) - 700.0f) > 100.0f,
		      "a score of 0.2 is furniture: whoever is nearest", num(locked_x(0.2f, 700.0f, 330.0f)));
		check(fabsf(locked_x(0.35f, 1040.0f, 540.0f) - 1040.0f) < 20.0f, "pointed at the audience: that person",
		      num(locked_x(0.35f, 1040.0f, 540.0f)));
	}

	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}
