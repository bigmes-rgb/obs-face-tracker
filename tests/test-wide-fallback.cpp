// The wide shot while the person followed is out of the picture (src/wide-fallback.hpp): when OBS is switched to the
// wide scene and back, and what is noted about each loss. Ticks at 30 a second, looks at 4 a second, as in OBS.
// Exit code = number of failed checks.
#include "../src/wide-fallback.hpp"
#include <cstdio>
#include <string>
#include <vector>

static int failures = 0;
static void check(bool ok, const char *what, const std::string &got = std::string())
{
	printf("  [%s] %-70s %s\n", ok ? " ok " : "FAIL", what, got.c_str());
	if (!ok)
		failures++;
}

static std::string num(double v)
{
	char b[32];
	snprintf(b, sizeof b, "%.2f", v);
	return b;
}

struct rig
{
	x70::wide_fallback wf;
	double t = 100.0, last_look = 100.0;
	bool enabled = true, following = true, seen = true, paused = false, looking = true;
	int people = 1;
	std::vector<std::pair<double, int>> actions; // when, what

	// run for secs; the UI answers go_wide with `switched` at once
	void run(double secs, bool switched = true)
	{
		const double end = t + secs - 1e-9;
		while (t < end) {
			t += 1.0 / 30.0;
			if (looking && t - last_look >= 0.25)
				last_look = t;
			const x70::wide_fallback::action a = wf.tick(t, enabled, following, seen, paused, people, last_look);
			if (a != x70::wide_fallback::none) {
				actions.push_back({t, (int)a});
				if (a == x70::wide_fallback::go_wide)
					wf.result(switched);
			}
		}
	}
	int count(int a) const
	{
		int n = 0;
		for (const auto &x : actions)
			n += x.second == a;
		return n;
	}
	double when(int a) const
	{
		for (const auto &x : actions)
			if (x.second == a)
				return x.first;
		return -1.0;
	}
};

int main()
{
	using W = x70::wide_fallback;
	double secs = 0.0;
	int people = 0;

	printf("== the person walks out for 12 s: wide after 5 s, back 1.5 s after they are seen again\n");
	{
		rig r;
		r.run(3.0);
		check(r.actions.empty(), "following and seen: nothing");
		r.seen = false;
		r.people = 2;
		const double lost_at = r.t;
		r.run(4.9);
		check(r.actions.empty(), "4.9 s out of the picture: still on the camera");
		r.run(0.2);
		check(r.count(W::go_wide) == 1, "5 s: OBS switched to the wide scene",
		      num(r.when(W::go_wide) - lost_at) + " s");
		check(r.wf.wide_shown(), "...and it is known to be shown");
		r.run(7.0);
		check(r.count(W::go_wide) == 1, "asked once, not again while it lasts");
		r.seen = true;
		r.people = 1;
		const double back_at = r.t;
		r.run(1.4);
		check(r.count(W::go_back) == 0, "seen again 1.4 s: the camera is still catching up, wide stays");
		r.run(0.2);
		check(r.count(W::go_back) == 1, "1.5 s: back to the camera", num(r.when(W::go_back) - back_at) + " s");
		check(!r.wf.wide_shown(), "...and the wide scene is known to be gone");
		bool got = r.wf.take_loss(secs, people);
		check(got && secs > 11.9 && secs < 12.2 && people == 2,
		      "noted: out of sight 12 s, up to 2 people seen meanwhile", num(secs) + " s, " + std::to_string(people));
		check(!r.wf.take_loss(secs, people), "...once");
	}

	printf("== the detector misses a few looks: no wide shot, nothing noted\n");
	{
		rig r;
		for (int i = 0; i < 10; i++) {
			r.seen = false;
			r.run(0.6);
			r.seen = true;
			r.run(1.0);
		}
		check(r.actions.empty(), "0.6 s gaps, ten times: never switched");
		check(!r.wf.take_loss(secs, people), "no loss noted (shorter than 2 s)");
	}

	printf("== flicker while coming back: the 1.5 s start again\n");
	{
		rig r;
		r.seen = false;
		r.run(6.0);
		r.seen = true;
		r.run(1.0);
		r.seen = false;
		r.run(0.3);
		r.seen = true;
		const double again = r.t;
		r.run(2.0);
		check(r.count(W::go_back) == 1 && r.when(W::go_back) - again >= 1.49,
		      "back 1.5 s after the last time they were seen again", num(r.when(W::go_back) - again) + " s");
	}

	printf("== paused: the operator holds the camera on purpose, no wide shot\n");
	{
		rig r;
		r.paused = true;
		r.seen = false;
		r.run(10.0);
		check(r.actions.empty(), "10 s out of sight while paused: no switch");
		r.paused = false;
		r.run(0.1);
		check(r.count(W::go_wide) == 1, "resumed with nobody in sight: the wide shot at once");
	}

	printf("== no wide scene chosen: nothing switched, losses still noted\n");
	{
		rig r;
		r.enabled = false;
		r.seen = false;
		r.people = 4;
		r.run(8.0);
		r.seen = true;
		r.run(2.0);
		check(r.actions.empty(), "never switched");
		const bool got = r.wf.take_loss(secs, people);
		check(got && secs > 7.9 && people == 4, "loss noted: 8 s, 4 people",
		      num(secs) + " s, " + std::to_string(people));
	}

	printf("== the camera is not on air: OBS is not switched, and not asked again for this loss\n");
	{
		rig r;
		r.seen = false;
		r.run(12.0, false);
		check(r.count(W::go_wide) == 1 && !r.wf.wide_shown(), "asked once; the UI said no");
		r.seen = true;
		r.run(2.0);
		check(r.count(W::go_back) == 0, "found: no switch back (it never switched)");
		r.seen = false;
		r.run(6.0, true);
		check(r.count(W::go_wide) == 2 && r.wf.wide_shown(), "the next loss asks again (and now it switched)");
	}

	printf("== Automatic gives up on the person: the wide shot stays until somebody is followed and seen\n");
	{
		rig r;
		r.seen = false;
		r.run(10.0);
		r.following = false; // Automatic's wait is over: nobody followed for a moment
		r.run(1.0);
		check(r.count(W::go_back) == 0 && r.wf.wide_shown(), "nobody followed: still wide");
		const bool got = r.wf.take_loss(secs, people);
		check(got && secs > 9.9, "the loss is noted when it is given up", num(secs) + " s");
		r.following = true; // the biggest person on stage is taken
		r.seen = true;
		r.run(2.0);
		check(r.count(W::go_back) == 1, "somebody followed and seen 1.5 s: back to the camera");
	}

	printf("== Release while the wide shot is on: stays wide until LOCK takes somebody\n");
	{
		rig r;
		r.seen = false;
		r.run(6.0);
		r.following = false;
		r.run(5.0);
		check(r.count(W::go_back) == 0, "released: still wide");
		r.following = true;
		r.seen = true;
		r.run(2.0);
		check(r.count(W::go_back) == 1, "LOCK took somebody: back to the camera");
	}

	printf("== the camera's source stops while it is not shown: back at once, and no more wide shots\n");
	{
		rig r;
		r.seen = false;
		r.run(6.0);
		check(r.wf.wide_shown(), "wide");
		r.looking = false; // no frames from the hidden source: the detector stops looking
		const double stopped = r.last_look;
		r.run(4.0);
		check(r.count(W::go_back_blind) == 1, "3 s without a look: back to the camera",
		      num(r.when(W::go_back_blind) - stopped) + " s");
		check(r.wf.gave_up_blind() && !r.wf.wide_shown(), "...and it says so in the filter's window");
		r.looking = true;
		r.seen = true;
		r.run(2.0);
		r.seen = false;
		r.run(10.0);
		check(r.count(W::go_wide) == 1, "the next loss: no wide shot (it would go blind again)");
		r.wf.settings_changed();
		r.run(0.1);
		check(r.count(W::go_wide) == 2, "after the settings change it tries again");
	}

	printf("== the wide scene setting is cleared while wide: OBS is left as it is\n");
	{
		rig r;
		r.seen = false;
		r.run(6.0);
		r.enabled = false;
		r.run(0.1);
		r.seen = true;
		r.run(3.0);
		check(r.count(W::go_back) == 0 && !r.wf.wide_shown(), "no switch back; nothing shown by us");
	}

	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}
