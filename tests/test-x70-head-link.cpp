// The plugin's link to the X70 head's settings (src/x70-head-link.cpp), against tests/mock-head.py:
//   python3 tests/mock-head.py --port 8091 --state ready --fw 47 --lat 48 &
//   g++ -O2 -std=c++17 -pthread tests/test-x70-head-link.cpp src/x70-head-link.cpp src/x70-head-view.cpp
//       src/x70-status.cpp -o test-x70-head-link
//   ./test-x70-head-link 127.0.0.1:8091
// Every request the head's window makes: the status, settings, presets with any name, the stick, text pages, the
// Wi-Fi form, the whole update of the head and the joystick box (including its restarts), and losing the head.
#include "../src/x70-head-link.hpp"
#include "../src/x70-head-view.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <thread>

static int failures = 0;
static void check(bool ok, const char *what, const std::string &got = std::string())
{
	printf("  [%s] %-62s %s\n", ok ? " ok " : "FAIL", what, got.c_str());
	if (!ok)
		failures++;
}
static std::string num(double v)
{
	char b[32];
	snprintf(b, sizeof b, "%g", v);
	return b;
}
static bool wait_until(const std::function<bool()> &f, double secs)
{
	for (int i = 0; i < (int)(secs * 20); i++) {
		if (f())
			return true;
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}
	return f();
}

int main(int argc, char **argv)
{
	const std::string addr = argc > 1 ? argv[1] : "127.0.0.1:8091";
	using x70head::status;

	printf("== reading the head\n");
	std::string body, err;
	int code = x70head::http(addr, "GET", "/s", "", body, err, 3000);
	check(code == 200, "GET /s answers 200", num(code) + " " + err);
	status direct;
	check(x70head::parse_status(body, direct) && direct.fw == 47, "its JSON parses (build 47)", num(direct.fw));
	check(!x70head::parse_status("{\"a\":1}", direct), "something else is not taken for the status");
	check(direct.jw == (direct.gp > 0 ? 9.0 : 0.0) && direct.jws == 2, "the joystick's picture width parses",
	      num(direct.jw));
	// the motor test switches (head build 53): an older head has none, and the shake test says so
	check(direct.mt[0] == -1 && direct.mt[1] == -1, "an older head reports no motor test switches",
	      num(direct.mt[0]));
	{
		status newer;
		std::string with = body;
		with.insert(with.find('{') + 1, "\"mt\":[0,1],\"mtm\":\"Stop the head first, then switch.\",");
		check(x70head::parse_status(with, newer) && newer.mt[0] == 0 && newer.mt[1] == 1 &&
			      newer.mtm == "Stop the head first, then switch.",
		      "a newer head's motor test switches and its answer parse", newer.mtm);
	}

	auto l = x70head::get(addr);
	check(x70head::get(addr) == l, "one link per head address");
	// the window open: it says so five times a second, and the link asks twice a second while it does
	std::atomic<bool> window_open{true};
	std::thread window([&] {
		while (window_open) {
			l->watch(1);
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
		}
	});
	check(wait_until([&] { return l->get().online; }, 3), "the link is online within 3 s");
	status s = l->get();
	check(s.pn[0] == "Pulpit" && s.ps[0] && s.ps[1] && !s.ps[3], "presets and names", s.pn[0] + ", " + s.pn[1]);
	check(s.gp == 120 && s.gt == 80 && s.gears_known(), "gears", num(s.gp) + " / " + num(s.gt));
	check(s.lm[0] && s.lm[3] && s.lv[0] == -20 && s.lv[3] == 6, "limits", num(s.lv[0]) + " .. " + num(s.lv[1]));
	check(s.setup_done() == 6, "guided setup: 6 of 6", num(s.setup_done()));
	check(s.ts[0] == 11 && s.ts[10] == 200, "the tracker's status as the head has it", num(s.ts[0]));
	check(s.pos(0, 1.0) == "3.0\xc2\xb0", "angles in degrees with the gears", s.pos(0, 1.0));
	check(std::string(s.wifi_words()) == "strong", "Wi-Fi in words", s.wifi_words());
	check(s.update_available() == false && s.lat < 0, "newest build not asked for yet");

	printf("== what the window shows, worked out as the head's page does\n");
	{
		const x70head::headline h = x70head::headline_of(s);
		check(h.text.find("Following") == 0 && h.lvl == x70head::lv_good && h.moving,
		      "the headline is the tracker's own words (green, moving)", h.text);
		check(h.who == "Automatic", "who is followed", h.who);
		check(h.where.find("Pan ") == 0, "where it points", h.where);
		const auto hl = x70head::health(s);
		int bad = 0;
		for (const auto &c : hl)
			bad += c.lvl != x70head::lv_good;
		check(hl.size() == 9 && bad == 0, "health: nine lines, all good", num((double)bad) + " not good");
		const auto st = x70head::steps(s);
		bool all = st.size() == 6;
		for (const auto &x : st)
			all = all && x.done;
		check(all, "guided setup: six steps, all done", st[3].detail);
		check(x70head::alerts(s).empty(), "nothing to raise at the top");
		check(x70head::preset_name(s, 0) == "Pulpit" && x70head::preset_name(s, 4) == "Preset 5",
		      "preset names (with the default for an empty one)", x70head::preset_name(s, 4));
		check(x70head::uptime_words(3 * 3600 + 7 * 60) == "3 h 7 min", "running time in words",
		      x70head::uptime_words(3 * 3600 + 7 * 60));
		x70head::status off = s;
		off.on = 0;
		check(x70head::headline_of(off).text == "Motors are off" &&
			      x70head::headline_of(off).lvl == x70head::lv_problem,
		      "motors off wins over the tracker's words", x70head::headline_of(off).text);
		x70head::status fresh = s;
		fresh.pl = fresh.tl = 0;
		fresh.lm[0] = fresh.lm[1] = fresh.lm[2] = fresh.lm[3] = 0;
		fresh.dpw = 1;
		const auto al = x70head::alerts(fresh);
		check(al.size() == 1 && al[0].go == x70head::pg_setup,
		      "unfinished setup is raised with its page; the default password is not", num((double)al.size()));
		int lvl = 0;
		x70head::status lim = s;
		lim.why[0] = 6;
		check(x70head::stick_trace(lim, -1.0f, 0.0f, lvl).find("left limit") != std::string::npos &&
			      lvl == x70head::lv_problem,
		      "the stick at a limit says which", x70head::stick_trace(lim, -1.0f, 0.0f, lvl));
	}

	printf("== changing settings: each answer shows at once\n");
	l->cmd("/set?max=55&ramp=1.4");
	bool ok = wait_until([&] { return l->get().max == 55; }, 2);
	check(ok, "top speed 55", num(l->get().max));
	check(std::fabs(l->get().ramp - 1.4) < 1e-6, "smoothness 1.4 s", num(l->get().ramp));
	int fm = 0;
	double fr = 0;
	ok = s.feel_values(0, fm, fr) && fm == 300 && fr == 1.4; // 40 deg/s x 120 / 6 = 800 rpm, kept to 300
	check(ok, "Calm worked out from the gears (as the page does)", num(fm) + " rpm");
	status g9;
	g9.gp = 9.0;
	ok = g9.feel_values(1, fm, fr) && fm == 90 && g9.feel_values(2, fm, fr) && fm == 135;
	check(ok, "Balanced / Lively for 9 motor turns per camera turn", "90 / 135 rpm");
	status js; // the joystick's full speed, as the head works it out
	js.gp = 4.22;
	js.max = 120;
	js.jw = 9.0;
	check(js.joy_words(0.5) == "1 picture width a second \xc2\xb7 9\xc2\xb0/s" &&
		      js.joy_words(0.2) == "0.4 picture widths a second \xc2\xb7 4\xc2\xb0/s" &&
		      js.joy_words(1.0) == "2 picture widths a second \xc2\xb7 18\xc2\xb0/s",
	      "joystick speed in picture widths: Precise / Normal / Fast", js.joy_words(0.5));
	js.max = 30; // 42.7 deg/s at the pan gear
	js.jw = 25.0;
	check(js.joy_words(1.0) == "43\xc2\xb0/s (top speed)", "... never past the top speed", js.joy_words(1.0));
	check(std::fabs(js.joy_full_in(1.0) - 1.2) < 1e-9,
	      "the stick reaches full speed in about 1.1 x Smoothness + 0.1 s", num(js.joy_full_in(1.0)));
	status older = js; // an older head (no picture width) or the gears not known: as before
	older.jw = 0;
	check(older.joy_words(0.5) == "50% of top speed" && std::fabs(older.joy_full_in(1.0) - 2.0) < 1e-9,
	      "an older head: a share of the top speed, full speed in 2 x Smoothness", older.joy_words(0.5));
	l->cmd("/set?invt=1");
	check(wait_until([&] { return l->get().inv[1] == 1; }, 2), "flip up / down");
	l->cmd("/set?invt=1");
	check(wait_until([&] { return l->get().inv[1] == 0; }, 2), "...and back");

	printf("== presets, with any name\n");
	const std::string name = "Altar & Choir \xc3\xa9 #2";
	l->cmd("/p?n=3&save=1&name=" + x70head::url_encode(name));
	check(wait_until([&] { return l->get().ps[3] == 1; }, 2), "saved in slot 4");
	check(l->get().pn[3] == name, "the name arrives exactly", l->get().pn[3]);
	l->cmd("/p?n=3&clear=1");
	check(wait_until([&] { return l->get().ps[3] == 0 && l->get().pn[3].empty(); }, 2), "deleted");

	printf("== the on-screen stick\n");
	const double p0 = l->get().pt;
	l->stick(1.0f, 0.0f);
	std::this_thread::sleep_for(std::chrono::milliseconds(1200));
	const double p1 = l->get().pt;
	check(p1 > p0 + 0.1, "full right for 1.2 s turns it right", num(p0) + " -> " + num(p1));
	l->stick(0.0f, 0.0f);
	std::this_thread::sleep_for(std::chrono::milliseconds(900));
	const double p2 = l->get().pt;
	std::this_thread::sleep_for(std::chrono::milliseconds(700));
	check(std::fabs(l->get().pt - p2) < 0.02, "let go: it stops", num(p2) + " -> " + num(l->get().pt));

	printf("== STOP\n");
	l->cmd("/stop");
	check(l->get().stop == 1, "STOP: on its way at once", num(l->get().stop));
	check(wait_until([&] { return l->get().stop == 2; }, 3), "...and the head took it (the window says so)",
	      num(l->get().stop));

	printf("== text pages and the Wi-Fi form\n");
	l->fetch_text("/log");
	check(wait_until([&] { return l->text("/log").find("preset 4 saved") != std::string::npos; }, 3),
	      "recent events", "");
	uint64_t g1 = 0;
	l->text("/log", &g1);
	l->fetch_text("/log");
	check(wait_until(
		      [&] {
			      uint64_t g2 = 0;
			      l->text("/log", &g2);
			      return g2 > g1;
		      },
		      3),
	      "asking again brings a newer copy");
	l->post("/wifisave", {{"s", "Church Hall"}, {"p", "pa ss&word"}, {"s2", ""}, {"p2", ""}, {"d", ""}});
	check(wait_until([&] { return !l->get().answering; }, 8), "Wi-Fi saved: the head restarts (not answering)");
	l->cmd("/stop"); // pressed while it restarts: never dropped, tried again until it answers (for 5 s)
	check(wait_until([&] { return l->get().stop == 2; }, 6),
	      "a STOP pressed while it restarts reaches it once it is back (tried again)", num(l->get().stop));
	check(wait_until([&] { return l->get().answering; }, 15), "...and comes back");
	l->fetch_text("/log");
	check(wait_until([&] { return l->text("/log").find("Wi-Fi saved: Church Hall") != std::string::npos; }, 3),
	      "the head got the Wi-Fi name exactly");

	{ // an update asked for while the head moved, then left (the window hidden): it never starts later on its own
		x70head::update_watch late;
		x70head::status moving = l->get();
		moving.src = 2;
		moving.vn[0] = 3.0;
		late.ask_when_still(100.0);
		check(!late.go_now(moving, 101.0), "an update waits while the head moves");
		check(!late.go_now(moving, 100.0 + 3600.0) && late.end == 2 && !late.why.empty(),
		      "...and is given up (not sent an hour later)", late.why);
	}

	printf("== updating the head and the joystick box\n");
	l->cmd("/fw");
	ok = wait_until([&] { return l->get().lat == 48; }, 3);
	check(ok, "Check: build 48 is newer", num(l->get().lat));
	check(l->get().update_available(), "update available");
	x70head::update_watch uw;
	auto clock = [] {
		return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	};
	uw.start(l->get(), clock());
	l->cmd("/fwgo");
	bool saw_down = false, saw_dl = false, steps_in_order = true;
	int best_pct = 0, last_stage = 1;
	std::string titles;
	const bool done = wait_until(
		[&] {
			status u = l->get();
			uw.feed(u, clock());
			if (uw.stage < last_stage)
				steps_in_order = false;
			last_stage = uw.stage;
			if (titles.find(uw.title()) == std::string::npos)
				titles += uw.title() + " / ";
			if (!u.answering)
				saw_down = true;
			if (u.online && u.ust == 2) {
				saw_dl = true;
				best_pct = std::max(best_pct, u.upc);
			}
			return u.online && u.fw == 48;
		},
		30);
	check(saw_down, "the head restarted (not answering for a moment)");
	check(saw_dl && best_pct > 0, "the download's progress was seen", num(best_pct) + " %");
	check(done, "the head runs build 48", num(l->get().fw));
	ok = wait_until(
		[&] {
			uw.feed(l->get(), clock());
			if (titles.find(uw.title()) == std::string::npos)
				titles += uw.title() + " / ";
			return l->get().jfw == 48;
		},
		12);
	check(ok, "the joystick box follows (build 48)", num(l->get().jfw));
	uw.feed(l->get(), clock());
	check(steps_in_order && uw.end == 1 && uw.head_build == 48, "the window's steps went forward to the end",
	      num(uw.stage));
	check(uw.step_state(6) == x70head::update_watch::done && uw.finished(), "...and the joystick box step is done",
	      uw.box_words);
	check(uw.title() == "Update finished" && titles.find("Head done, joystick box next") != std::string::npos,
	      "its titles", titles);
	check(x70head::everything_current(l->get()), "both on the newest build");

	// the window closed: the link drops back to a glance (every 5 s) by itself
	window_open = false;
	window.join();
	std::this_thread::sleep_for(std::chrono::milliseconds(3500)); // live lapses 3 s after the last look
	const uint64_t gq = l->generation();
	l->watch(0);
	std::this_thread::sleep_for(std::chrono::milliseconds(2600));
	check(l->generation() - gq <= 1, "the window closed: the dock's glance asks every 5 s, not twice a second",
	      num((double)(l->generation() - gq)) + " answers in 2.6 s");

	printf("== losing the head\n");
	auto gone = x70head::get("127.0.0.1:1");
	gone->watch(1);
	ok = wait_until([&] { return !gone->get().error.empty(); }, 6);
	check(ok, "an address with no head says why", gone->get().error);
	check(!gone->get().online && !gone->get().valid, "...and is not online");
	const auto t_stop = std::chrono::steady_clock::now();
	gone->cmd("/stop");
	ok = wait_until([&] { return gone->get().stop == -1; }, 9);
	const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_stop).count();
	check(ok && took > 4.5, "a STOP no head takes: tried for 5 s, then it says it did not reach the head",
	      num(gone->get().stop) + " after " + num(took) + " s");

	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}
