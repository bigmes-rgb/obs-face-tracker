// The telemetry's parts without OBS (src/x70-telemetry.hpp): CSV quoting, SRT times, and the subtitle track of a
// recording (a cue a second, events shown for a few seconds with people's first, pauses left out, a track carried on
// by a newer tracking). Exit code = number of failed checks.
#include "../src/x70-telemetry.hpp"
#include <cstdio>
#include <string>

static int failures = 0;
static void check(bool ok, const char *what, const std::string &got)
{
	printf("  [%s] %-60s %s\n", ok ? " ok " : "FAIL", what, got.c_str());
	if (!ok)
		failures++;
}

static int count(const std::string &s, const char *what)
{
	int n = 0;
	for (size_t k = s.find(what); k != std::string::npos; k = s.find(what, k + 1))
		n++;
	return n;
}

int main()
{
	using namespace x70;
	printf("== telemetry: CSV, SRT times, the recording's subtitles\n");
	check(csv_field("plain") == "plain", "a plain field stays as it is", csv_field("plain"));
	check(csv_field("a, b") == "\"a, b\"", "a comma: quoted", csv_field("a, b"));
	check(csv_field("say \"hi\"") == "\"say \"\"hi\"\"\"", "quotes doubled", csv_field("say \"hi\""));
	check(csv_field("two\nlines") == "\"two lines\"", "a new line: one line", csv_field("two\nlines"));
	check(srt_time(0.0) == "00:00:00,000", "SRT time 0", srt_time(0.0));
	check(srt_time(3725.25) == "01:02:05,250", "SRT time 1 h 2 min 5.25 s", srt_time(3725.25));

	// a recording from t = 100 s: ticks 30 a second for 10 s, paused from 104 to 106 s
	subtitle_track tr;
	std::string out;
	tr.start(100.0);
	auto ev = [&](double t, int who, const char *d) {
		tel_event e;
		e.t = t;
		e.who = who;
		e.what = "x";
		e.detail = d;
		tr.event(e);
	};
	for (int i = 0; i < 300; i++) {
		const double t = 100.0 + i / 30.0;
		if (i == 30) // 101 s
			ev(t, by_tracker, "camera follows");
		if (i == 31)
			ev(t, by_person, "LOCK (dock)");
		if (i == 120) // 104 s
			tr.pause(t);
		if (i == 180) // 106 s
			tr.resume(t);
		out += tr.tick(t, "STILL");
	}
	out += tr.stop(110.0);
	const int cues = count(out, " --> ");
	check(cues == 8, "a cue a second, 2 s of pause left out (10 s - 2 s)", std::to_string(cues));
	check(out.rfind("1\n00:00:00,000 --> 00:00:01,000\nSTILL\n\n", 0) == 0, "the first cue: its second, its state",
	      out.substr(0, 40));
	const size_t c2 = out.find("2\n00:00:01,000 --> 00:00:02,000\n");
	const size_t lock = out.find("OPERATOR: LOCK (dock)", c2), fol = out.find("TRACKER: camera follows", c2);
	check(c2 != std::string::npos && lock != std::string::npos && fol != std::string::npos && lock < fol,
	      "people's events before the tracker's", c2 == std::string::npos ? "no cue 2" : out.substr(c2, 90));
	check(count(out, "OPERATOR: LOCK (dock)") == 3, "an event shows for 3 s", std::to_string(count(out, "OPERATOR")));
	check(out.find("5\n00:00:04,000 --> 00:00:05,000") != std::string::npos &&
		      out.find("00:00:08,000 -->") == std::string::npos,
	      "after the pause the video's time goes on from where it paused", "");
	check(out.find("8\n00:00:07,000 --> 00:00:08,000") != std::string::npos, "the last cue: the 8th second", "");

	// carried on by a newer tracking at 105.5 s (from cue 7, recording started at 100 s, nothing paused)
	subtitle_track t2;
	std::string o2;
	t2.start(100.0, 0.0, 7, 105.5);
	for (int i = 0; i < 45; i++)
		o2 += t2.tick(105.5 + i / 30.0, "FOLLOWING");
	o2 += t2.stop(107.0);
	check(o2.rfind("7\n00:00:05,500 --> 00:00:06,000\n", 0) == 0, "carried on: numbers go on, starts at the switch",
	      o2.substr(0, 36));
	check(o2.find("8\n00:00:06,000 --> 00:00:07,000\n") != std::string::npos, "...then a cue a second again", "");

	// a busy second: at most 3 event lines
	subtitle_track t3;
	std::string o3;
	t3.start(0.0);
	for (int k = 0; k < 6; k++) {
		tel_event e;
		e.t = 0.1 * k;
		e.who = by_tracker;
		e.detail = "event " + std::to_string(k);
		t3.event(e);
	}
	o3 += t3.tick(0.7, "STILL");
	o3 += t3.tick(1.1, "STILL");
	check(count(o3, "TRACKER: ") == 3 && o3.find("event 5") != std::string::npos && o3.find("event 0") == std::string::npos,
	      "at most 3 event lines, the newest", o3);
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}
