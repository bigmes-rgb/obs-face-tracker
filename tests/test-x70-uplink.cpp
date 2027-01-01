// The log uploader (src/x70-uplink.cpp) against the real receiver (tools/telemetry-server/x70_telemetry.py), with
// the system's curl in between, as in the plugin. The files on the "server" must come out byte for byte the files
// on the "PC": while they grow, after the server was away, after OBS restarted, and never faster than allowed while
// OBS is live. And the receiver must refuse what it should: a wrong key, a name that leaves its folder, a body too
// large, a read without the read key.
//
// Build: g++ -O2 -std=c++17 -Wall -Wextra -Werror -Isrc tests/test-x70-uplink.cpp src/x70-uplink.cpp -o test-x70-uplink
// Run:   ./test-x70-uplink tools/telemetry-server/x70_telemetry.py <a free port>

#include "../src/x70-auto-record.hpp"
#include "x70-uplink.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace x70uplink;

static int failures = 0, checks = 0;
#define CHECK(cond, ...)                      \
	do {                                  \
		checks++;                     \
		if (!(cond)) {                \
			failures++;           \
			printf("  FAILED: "); \
			printf(__VA_ARGS__);  \
			printf("\n");         \
		}                             \
	} while (0)

static std::string run(const std::string &cmd)
{
	std::string out;
	FILE *p = popen(cmd.c_str(), "r");
	if (!p)
		return out;
	char b[4096];
	size_t n;
	while ((n = fread(b, 1, sizeof b, p)) > 0)
		out.append(b, n);
	pclose(p);
	return out;
}

static long long posted = 0; // bytes of the pieces sent
static int requests = 0;

// as the plugin does it: curl, the key from a file, the body from a file, the status after the answer
static int curl_post(const std::string &url, const std::string &hdr, const std::string &body, std::string &reply)
{
	std::error_code ec;
	posted += (long long)fs::file_size(body, ec);
	requests++;
	const std::string out = run("curl -sS --max-time 10 -X POST -H @'" + hdr + "' -H 'Expect:' --data-binary @'" +
				    body + "' -w '\\n%{http_code}' '" + url + "' 2>/dev/null");
	const size_t nl = out.rfind('\n');
	if (nl == std::string::npos)
		return 0;
	reply = out.substr(0, nl);
	return atoi(out.c_str() + nl + 1);
}

static std::string slurp(const std::string &p)
{
	std::ifstream f(p, std::ios::binary);
	std::stringstream s;
	s << f.rdbuf();
	return s.str();
}

static void grow(const std::string &p, size_t n, unsigned &seed)
{
	std::ofstream f(p, std::ios::binary | std::ios::app);
	std::string s;
	while (s.size() < n) {
		seed = seed * 1664525u + 1013904223u;
		char b[64];
		snprintf(b, sizeof b, "%u,%u,row\r\n", seed, seed >> 7);
		s += b;
	}
	f << s;
}

struct server
{
	std::string script, root, dir;
	int port;
	long max_file = 0; // >0: the receiver's own limit for one file (MAX_FILE), made small
	void start()
	{
		const size_t slash = script.rfind('/');
		const std::string from = slash == std::string::npos ? "." : script.substr(0, slash);
		const std::string py = max_file > 0 ? "python3 -B -c 'import sys; sys.path.insert(0, \"" + from +
							      "\"); import x70_telemetry as t; t.MAX_FILE = " +
							      std::to_string(max_file) + "; t.main()'"
						    : "python3 '" + script + "'";
		const int rc = system((py + " --dir '" + dir + "' --write-key-file '" + root +
				       "/wkey' --read-key-file '" + root + "/rkey' --auto-accept AUTO-PC --port " +
				       std::to_string(port) + " --quota-mb 50 > '" + root +
				       "/server.log' 2>&1 & echo $! > '" + root + "/pid" + std::to_string(port) + "'")
					      .c_str());
		(void)rc;
		for (int i = 0; i < 50; i++) {
			if (run("curl -s --max-time 1 http://127.0.0.1:" + std::to_string(port) + "/x70/v1/health") ==
			    "ok\n")
				return;
			usleep(100000);
		}
		printf("  the receiver did not start: %s\n", slurp(root + "/server.log").c_str());
	}
	void stop()
	{
		const int rc = system(
			("kill $(cat '" + root + "/pid" + std::to_string(port) + "') 2>/dev/null; sleep 0.3").c_str());
		(void)rc;
	}
};

// rounds of the engine with the clock moved on by hand, until it has nothing left (or the rounds run out)
static void rounds(engine &e, double &now, int n, double dt = 2.0)
{
	for (int i = 0; i < n; i++) {
		e.step(now);
		now += dt;
		if (e.behind() == 0 && i > 0)
			break;
	}
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		printf("usage: test-x70-uplink <x70_telemetry.py> <port>\n");
		return 2;
	}
	const std::string root = fs::temp_directory_path().string() + "/x70-uplink-test-" + std::to_string(getpid());
	fs::remove_all(root);
	fs::create_directories(root + "/pc/sessions");
	fs::create_directories(root + "/pc/obs-logs");
	const std::string wkey = "write-key-0123456789abcdefghij", rkey = "read-key-0123456789abcdefghijkl";
	std::ofstream(root + "/wkey") << wkey << "\n";
	std::ofstream(root + "/rkey") << rkey << "\n";
	server srv{argv[1], root, root + "/srv", atoi(argv[2])};
	const std::string base = "http://127.0.0.1:" + std::to_string(srv.port);
	const std::string got = root + "/srv/OBS-PC/";
	unsigned seed = 7;
	double now = 1000.0;

	printf("Names and addresses\n");
	CHECK(url_ok("https://logs.example.org") && url_ok("https://example.org/x") && url_ok(base), "good addresses");
	CHECK(!url_ok("http://example.org") && !url_ok("https://ex ample.org") && !url_ok("https://a/../b") &&
		      !url_ok("ftp://example.org") && !url_ok("https://example.org/?a=b"),
	      "an address that is not plain https was taken");
	CHECK(clean_device("OBS PC #1") == "OBSPC1" && clean_device("") == "pc" && clean_device("../x") == "x",
	      "device names");
	CHECK(url_encode("session 2026-12-13 12-18-18.events.csv") == "session%202026-12-13%2012-18-18.events.csv",
	      "encoding");

	srv.start();
	const std::string a = root + "/pc/sessions/session 2026-12-13 12-18-18.csv";
	const std::string b = root + "/pc/sessions/session 2026-12-13 12-18-18.events.csv";
	const std::string c = root + "/pc/obs-logs/2026-12-13 12-00-00.txt";
	grow(a, 300000, seed);
	grow(b, 4000, seed);
	grow(c, 20000, seed);
	std::ofstream(root + "/pc/sessions/notes.bin") << "not a log";

	printf("Off: nothing is sent\n");
	{
		engine e(root + "/state", curl_post);
		e.watch(root + "/pc/sessions", {".csv"});
		rounds(e, now, 3);
		int lvl = -1;
		CHECK(requests == 0 && e.status(lvl).rfind("Off.", 0) == 0 && lvl == 0, "requests %d, status %s",
		      requests, e.status(lvl).c_str());
	}

	printf("The files arrive byte for byte, and go on arriving as they grow\n");
	{
		engine e(root + "/state", curl_post);
		e.watch(root + "/pc/sessions", {".csv"});
		e.watch(root + "/pc/obs-logs", {".txt"}, "obs-log ");
		settings s;
		s.on = true;
		s.url = base + "/";
		s.key = wkey;
		s.device = "OBS-PC";
		e.set(s);
		rounds(e, now, 20);
		CHECK(slurp(got + "session 2026-12-13 12-18-18.csv") == slurp(a), "the session log differs");
		CHECK(slurp(got + "session 2026-12-13 12-18-18.events.csv") == slurp(b), "the events differ");
		CHECK(slurp(got + "obs-log 2026-12-13 12-00-00.txt") == slurp(c), "OBS's log differs");
		CHECK(!fs::exists(got + "notes.bin"), "a file that is not a log was sent");
		int lvl = 0;
		const std::string st = e.status(lvl);
		CHECK(st.rfind("Up to date: 3 files on 127.0.0.1", 0) == 0 && lvl == 1, "status: %s", st.c_str());
		for (int i = 0; i < 5; i++) {
			grow(a, 30000, seed);
			grow(b, 300, seed);
			now += 12.0;
			rounds(e, now, 10);
		}
		CHECK(slurp(got + "session 2026-12-13 12-18-18.csv") == slurp(a) &&
			      slurp(got + "session 2026-12-13 12-18-18.events.csv") == slurp(b),
		      "the files differ after growing");
		const int before = requests;
		now += 12.0;
		rounds(e, now, 5);
		CHECK(requests == before, "%d requests with nothing new to send", requests - before);

		printf("Something worth a look reaches the server at once\n");
		e.event("shake-test", "Neither setting makes the shake \"clearly\" smaller.\nline two");
		e.step(now);
		const std::string ev = slurp(got + "events.jsonl");
		CHECK(ev.find("\"kind\":\"shake-test\"") != std::string::npos &&
			      ev.find("\\\"clearly\\\"") != std::string::npos &&
			      ev.find("\"dev\":\"OBS-PC\"") != std::string::npos &&
			      ev.find("\"received\":\"") != std::string::npos,
		      "the event on the server: %s", ev.c_str());
		int notes = 0;
		for (const auto &f : fs::directory_iterator(root + "/srv/_notify"))
			notes += f.path().extension() == ".json";
		CHECK(notes == 1, "%d notes for whatever passes events on", notes);

		printf("The settings are kept on the PC, the key off the command line\n");
		settings again = s;
		again.key.clear(); // "leave the key as it is"
		e.set(again);
		CHECK(e.get().key == wkey && e.get().url == base, "key or address lost: %s", e.get().url.c_str());
		CHECK(slurp(root + "/state/uplink-auth.txt") == "Authorization: Bearer " + wkey + "\n",
		      "the key's header file");
	}

	printf("OBS restarts mid-service, and the server was away meanwhile: nothing lost, nothing twice\n");
	{
		srv.stop();
		grow(a, 120000, seed);
		engine e(root + "/state", curl_post); // the settings come from the PC
		CHECK(e.get().on && e.get().key == wkey && e.get().device == "OBS-PC", "the settings were not kept");
		e.watch(root + "/pc/sessions", {".csv"});
		for (int i = 0; i < 4; i++) {
			e.step(now);
			now += 2.0;
		}
		int lvl = 0;
		const std::string st = e.status(lvl);
		CHECK(st.find("is not answering") != std::string::npos &&
			      st.find("wait on this PC") != std::string::npos && lvl == 2,
		      "status: %s", st.c_str());
		const int before = requests;
		for (int i = 0; i < 30; i++) { // a minute with the server away: it asks less and less often
			e.step(now);
			now += 2.0;
		}
		CHECK(requests - before <= 4, "%d requests in a minute to a server that is away", requests - before);
		srv.start();
		now += 61.0;
		rounds(e, now, 30);
		CHECK(slurp(got + "session 2026-12-13 12-18-18.csv") == slurp(a),
		      "the session log differs after the gap");
		CHECK(e.status(lvl).rfind("Up to date", 0) == 0, "status: %s", e.status(lvl).c_str());
	}

	printf("While OBS is live it sends slowly\n");
	{
		engine e(root + "/state", curl_post);
		e.watch(root + "/pc/sessions", {".csv"});
		e.set_live(true);
		rounds(e, now, 3, 5.0); // learns where the server is
		grow(a, 6000000, seed);
		now += 11.0;
		const long long before = posted;
		const double t0 = now;
		for (int i = 0; i < 12; i++) { // a minute
			e.step(now);
			now += 5.0;
		}
		const double rate = (double)(posted - before) / (now - t0);
		CHECK(rate <= 1.25 * (double)LIVE_BYTES_PER_S && rate >= 0.5 * (double)LIVE_BYTES_PER_S,
		      "%.0f bytes a second while live (allowed %lld)", rate, (long long)LIVE_BYTES_PER_S);
		int lvl = 0;
		CHECK(e.status(lvl).find("MB to go (slowly while OBS is live)") != std::string::npos, "status: %s",
		      e.status(lvl).c_str());
		e.set_live(false);
		rounds(e, now, 60);
		CHECK(slurp(got + "session 2026-12-13 12-18-18.csv") == slurp(a),
		      "the session log differs after catching up");
	}

	printf("OBS starts again while live, and the server has every file already: only asked, nothing sent twice\n");
	{
		fs::create_directories(root + "/pc/many");
		for (int i = 0; i < 20; i++)
			grow(root + "/pc/many/session " + std::to_string(i) + ".csv", 150000, seed);
		{
			engine e(root + "/state", curl_post);
			e.watch(root + "/pc/many", {".csv"});
			rounds(e, now, 60);
		}
		engine e(root + "/state", curl_post);
		e.watch(root + "/pc/many", {".csv"});
		e.set_live(true);
		const long long before = posted;
		const int asked = requests;
		rounds(e, now, 6, 5.0);
		int lvl = 0;
		CHECK(e.status(lvl).rfind("Up to date: 20 files", 0) == 0, "status: %s", e.status(lvl).c_str());
		CHECK(posted == before && requests - asked == 20,
		      "%lld bytes in %d requests, of files the server has already", posted - before, requests - asked);
	}

	printf("A file longer than the server takes: left there, and the others go on\n");
	{
		server small = srv;
		small.dir = root + "/srv-small";
		small.port = srv.port + 1;
		small.max_file = 1000000;
		small.start();
		fs::create_directories(root + "/pc/long");
		const std::string l = root + "/pc/long/session long.csv", o = root + "/pc/long/session other.csv";
		const std::string there = small.dir + "/OBS-PC/";
		grow(l, 2000000, seed);
		grow(o, 20000, seed);
		for (int start = 0; start < 2; start++) { // and the same after OBS is started again
			engine e(root + "/state", curl_post);
			e.watch(root + "/pc/long", {".csv"});
			settings s = e.get();
			s.url = "http://127.0.0.1:" + std::to_string(small.port);
			s.key = wkey;
			e.set(s);
			rounds(e, now, 10);
			e.set_live(true);
			const long long before = posted;
			const int asked = requests;
			const size_t had = slurp(o).size();
			for (int i = 0; i < 24; i++, now += 5.0) { // two minutes of a service
				grow(l, 50000, seed);
				grow(o, 2000, seed);
				e.step(now);
			}
			const long long news = (long long)(slurp(o).size() - had);
			CHECK(posted - before <= news && requests - asked <= 24,
			      "%lld bytes in %d requests in two minutes, for %lld new ones", posted - before,
			      requests - asked, news);
			for (int i = 0; i < 3; i++, now += 12.0)
				e.step(now);
			CHECK(slurp(there + "session other.csv") == slurp(o), "the other file differs");
			const std::string part = slurp(there + "session long.csv");
			CHECK(!part.empty() && (long)part.size() <= small.max_file &&
				      slurp(l).compare(0, part.size(), part) == 0,
			      "the long file's beginning differs (%zu bytes)", part.size());
			int lvl = 0;
			CHECK(e.status(lvl).rfind("Up to date", 0) == 0 && lvl == 1, "status: %s",
			      e.status(lvl).c_str());
			s.url = base;
			e.set(s);
		}
		small.stop();
	}

	printf("A recording's pictures: once finished, after the logs, byte for byte, within the live pace\n");
	{
		// as the recorder leaves it: the length in the head only when it is finished
		auto video = [&](const std::string &p, uint32_t len, bool finished) {
			std::string v = "RIFF" + std::string(4, '\0') + "AVI ";
			for (uint32_t i = (uint32_t)v.size(); i < len; i++)
				v += (char)((i * 2654435761u) >> 24);
			const uint32_t n = finished ? len - 8 : 0;
			for (int i = 0; i < 4; i++)
				v[4 + i] = (char)(n >> (8 * i));
			std::ofstream(p, std::ios::binary | std::ios::trunc) << v;
		};
		fs::create_directories(root + "/pc/rec");
		const std::string v1 = root + "/pc/rec/x70-rec-20261227-140000.avi",
				  l1 = root + "/pc/rec/x70-rec-20261227-140000.csv",
				  on = got + "x70-rec-20261227-140000";
		engine e(root + "/state", curl_post);
		e.watch(root + "/pc/rec", {".csv", ".mjpg", ".avi"});
		e.set_live(true);
		video(v1, 900000, false);
		grow(l1, 5000, seed);
		for (int i = 0; i < 12; i++, now += 5.0)
			e.step(now);
		CHECK(slurp(on + ".csv") == slurp(l1), "the recording's numbers did not arrive");
		CHECK(!fs::exists(on + ".avi"), "pictures were sent while the recording was still running");
		int lvl = 0;
		CHECK(e.status(lvl).rfind("Up to date", 0) == 0, "status while recording: %s", e.status(lvl).c_str());
		video(v1, 900000, true);
		grow(l1, 600000, seed); // the logs have more to send too
		bool first = true, slow = true;
		for (int i = 0; i < 24; i++, now += 5.0) {
			const long long before = posted;
			e.step(now);
			slow = slow && posted - before <= 10 * LIVE_BYTES_PER_S;
			if (fs::exists(on + ".avi") && slurp(on + ".csv") != slurp(l1))
				first = false;
		}
		CHECK(first, "pictures went before the logs were there");
		CHECK(slow, "more than the live allowance in one step");
		CHECK(slurp(on + ".avi") == slurp(v1), "the pictures differ on the server");
		const int asked = requests;
		for (int i = 0; i < 6; i++, now += 5.0)
			e.step(now);
		CHECK(requests == asked, "%d requests with nothing new to send", requests - asked);
		// the live pictures: as they grow, after the logs, before a recording's
		const std::string p1 = root + "/pc/rec/x70-live-20261227-140000.mjpg",
				  v2 = root + "/pc/rec/x70-rec-20261227-143000.avi",
				  pg = got + "x70-live-20261227-140000.mjpg", vg = got + "x70-rec-20261227-143000.avi";
		video(v2, 300000, true);
		bool order = true;
		for (int i = 0; i < 40; i++, now += 5.0) {
			if (i < 20) { // one picture a second of 25 KB, and the log beside it
				grow(p1, 125000, seed);
				grow(l1, 9000, seed);
			}
			e.step(now);
			if (i == 5)
				CHECK(fs::exists(pg) && fs::file_size(pg) + 260000 > fs::file_size(p1),
				      "the live pictures lag behind");
			// new data is looked for every 10 s: the log is never further behind than that
			if (i < 20 && fs::file_size(on + ".csv") + 2 * 9000 < fs::file_size(l1))
				order = false;
		}
		CHECK(order, "the live pictures kept the log waiting");
		CHECK(slurp(pg) == slurp(p1) && slurp(vg) == slurp(v2), "live pictures or the recording differ");
		// far more than one service: the rest stays on this PC (sparse files: nothing is read)
		auto big = [&](const std::string &p, uint64_t len) {
			video(p, 100, true);
			fs::resize_file(p, len);
			const uint32_t n = (uint32_t)(len - 8);
			std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
			f.seekp(4);
			for (int i = 0; i < 4; i++)
				f.put((char)(n >> (8 * i)));
		};
		big(root + "/pc/rec/x70-rec-20261227-150000.avi", (uint64_t)VIDEO_MAX);
		for (int i = 0; i < 6; i++, now += 5.0)
			e.step(now);
		CHECK(!fs::exists(got + "x70-rec-20261227-150000.avi"), "more pictures than allowed were sent");
		CHECK(e.status(lvl).rfind("Up to date", 0) == 0, "status: %s", e.status(lvl).c_str());
	}

	printf("Record starts by itself: when, how often, and never without the logs being sent\n");
	{
		x70::auto_record r;
		double t = 0.0;
		auto go = [&](double s, bool ok, int st, bool rec) { // the reasons given in s seconds
			int n = 0;
			for (const double end = t + s; t < end; t += 0.25)
				n += r.step(t, ok, st, rec) != nullptr;
			return n;
		};
		CHECK(go(3600, false, 11, false) == 0, "started while OBS is not live or no logs are sent");
		CHECK(go(3600, true, 22, false) == 0 && go(600, true, 39, false) == 0 && go(600, true, 21, false) == 0,
		      "started with nobody followed");
		CHECK(go(100, true, 10, false) == 0, "started before two minutes of following");
		CHECK(go(25, true, 11, false) == 1, "did not start after two minutes of following");
		CHECK(go(300, true, 11, true) == 0 && go(800, true, 21, false) == 0, "started again too soon");
		CHECK(go(200, true, 11, false) == 0 && go(1, true, 21, false) == 0,
		      "started for a moment out of sight");
		CHECK(go(5, true, 21, false) == 1, "did not start when the person went out of sight");
		CHECK(go(300, true, 11, true) == 0 && go(1100, true, 11, false) == 0 && go(120, true, 11, false) == 1,
		      "not 25 minutes after the last one");
		int n = 3;
		for (int i = 0; i < 40; i++)
			n += go(1300, true, 11, false) + go(5, true, 21, false);
		CHECK(n == x70::auto_record::MOST, "%d recordings in one service", n);
		// an hour of worship with the person lost all the time leaves enough for the sermon after it
		go(60, false, 11, false);
		n = 0;
		for (int i = 0; i < 60; i++)
			n += go(55, true, 11, false) + go(5, true, 21, false);
		CHECK(n >= 2 && n <= 4, "%d recordings in an hour of worship", n);
		n = 0;
		for (int i = 0; i < 40; i++)
			n += go(55, true, 11, false) + go(5, true, 21, false);
		CHECK(n >= 2, "%d recordings in the 40 minutes after it", n);
		go(60, false, 11, false);
		CHECK(go(130, true, 11, false) == 1, "the next service did not start afresh");
		// someone presses Record: not a second one right after it
		go(60, false, 11, false);
		CHECK(go(60, true, 11, false) == 0 && go(300, true, 11, true) == 0 && go(290, true, 11, false) == 0,
		      "started right after a recording someone made");
	}

	printf("A new PC: nobody types a key; the server accepts the PC by its code\n");
	{
		engine e(root + "/state2", curl_post);
		e.watch(root + "/pc/obs-logs", {".txt"}, "second ");
		settings s;
		s.on = true;
		s.url = base;
		s.device = "NEW-PC";
		e.set(s);
		for (int i = 0; i < 3; i++, now += 2.0)
			e.step(now);
		int lvl = 0;
		const std::string st = e.status(lvl);
		const size_t cp = st.find("Its code: ");
		const std::string pc = cp == std::string::npos ? "" : st.substr(cp + 10, 6);
		CHECK(st.rfind("Waiting for ", 0) == 0 && pc.size() == 6 && lvl == 2, "status: %s", st.c_str());
		const std::string key = e.get().key;
		CHECK(key.size() >= 48 &&
			      slurp(root + "/state2/uplink-auth.txt") == "Authorization: Bearer " + key + "\n",
		      "the PC made no key of its own");
		CHECK(!fs::exists(root + "/srv/NEW-PC"), "a file arrived before the PC was accepted");
		const std::string cli = "python3 '" + std::string(argv[1]) + "' --dir '" + root + "/srv' ";
		const std::string asking = run(cli + "--pending");
		CHECK(asking.find("NEW-PC") != std::string::npos && asking.find("code " + pc) != std::string::npos,
		      "--pending: %s", asking.c_str());
		CHECK(system((cli + "--accept NEW-PC 000000 2>/dev/null").c_str()) != 0, "accepted with a wrong code");
		for (int i = 0; i < 20; i++, now += 2.0)
			e.step(now);
		CHECK(!fs::exists(root + "/srv/NEW-PC"), "a file arrived after a refused accept");
		CHECK(system((cli + "--accept NEW-PC " + pc + " >/dev/null").c_str()) == 0,
		      "the right code was not taken");
		for (int i = 0; i < 40 && e.behind() != 0; i++, now += 2.0)
			e.step(now);
		CHECK(slurp(root + "/srv/NEW-PC/second 2026-12-13 12-00-00.txt") == slurp(c) && !slurp(c).empty(),
		      "after it was accepted the file did not arrive whole");
		CHECK(e.status(lvl).rfind("Up to date", 0) == 0 && lvl == 1, "status: %s", e.status(lvl).c_str());
		CHECK(slurp(root + "/srv/_devices/NEW-PC").find(key) == std::string::npos,
		      "the server keeps the key itself");
		auto post = [&](const std::string &k, const std::string &dev) {
			return atoi(
				run("curl -s -o /dev/null -w '%{http_code}' --max-time 5 -X POST -H 'Authorization: Bearer " +
				    k + "' --data-binary x '" + base + "/x70/v1/append?dev=" + dev +
				    "&name=x.txt&off=0'")
					.c_str());
		};
		CHECK(post("another-pcs-key-0123456789abcdef", "NEW-PC") == 401, "another key wrote as this PC");
		CHECK(post(key, "OTHER-PC") == 401, "this PC's key wrote as another PC");
		CHECK(post(key, "_devices") == 401, "a device name that is one of the receiver's own folders");
		CHECK(system((cli + "--forget NEW-PC >/dev/null").c_str()) == 0 && post(key, "NEW-PC") == 401,
		      "a forgotten PC still writes");

		// a PC the owner named beforehand: switched on, and its files arrive with nothing else done
		engine a2(root + "/state3", curl_post);
		a2.watch(root + "/pc/obs-logs", {".txt"}, "auto ");
		settings s3;
		s3.on = true;
		s3.url = base;
		s3.device = "AUTO-PC";
		a2.set(s3);
		for (int i = 0; i < 10 && a2.behind() != 0; i++, now += 2.0)
			a2.step(now);
		CHECK(slurp(root + "/srv/AUTO-PC/auto 2026-12-13 12-00-00.txt") == slurp(c),
		      "the PC named beforehand was not accepted by itself: %s", a2.status(lvl).c_str());
		CHECK(post("a-strangers-key-0123456789abcdef", "AUTO-PC") == 401, "a second key wrote under that name");
		const int asked =
			atoi(run("curl -s -o /dev/null -w '%{http_code}' --max-time 5 -d '' -X POST -H 'Authorization: "
				 "Bearer a-strangers-key-0123456789abcdef' '" +
				 base + "/x70/v1/enrol?dev=AUTO-PC'")
				     .c_str());
		CHECK(asked == 202 || asked == 429, "a second key under that name was accepted too (%d)", asked);

		// whoever reads asks the same way, and is accepted by hand only
		const std::string rk2 = "a-readers-own-key-0123456789abcdef";
		const std::string RH = " -H 'Authorization: Bearer " + rk2 + "' ";
		auto get = [&](const std::string &h) {
			return atoi(run("curl -s -o /dev/null -w '%{http_code}' --max-time 5" + h + "'" + base +
					"/x70/v1/list?dev=OBS-PC'")
					    .c_str());
		};
		std::this_thread::sleep_for(std::chrono::milliseconds(2100)); // (strangers are held to one ask in 2 s)
		const std::string ans = run("curl -s --max-time 5 -d '' -X POST" + RH + "'" + base +
					    "/x70/v1/enrol?dev=AUTO-PC&role=read'");
		const size_t q = ans.find("\"code\": \"");
		const std::string rc = q == std::string::npos ? "" : ans.substr(q + 9, 6);
		CHECK(ans.find("\"accepted\": false") != std::string::npos && rc.size() == 6,
		      "a reader was accepted by itself: %s", ans.c_str());
		CHECK(get(RH) == 401, "a reader read before it was accepted");
		CHECK(system((cli + "--accept read.AUTO-PC " + rc + " >/dev/null").c_str()) == 0 && get(RH) == 200,
		      "an accepted reader cannot read");
		CHECK(post(rk2, "AUTO-PC") == 401, "a reader's key wrote");
		CHECK(get(" -H 'Authorization: Bearer " + a2.get().key + "' ") == 401, "a PC's key read");
		CHECK(system((cli + "--forget read.AUTO-PC >/dev/null").c_str()) == 0 && get(RH) == 401,
		      "a forgotten reader still reads");
		s.key = key;
		s.url = "http://example.org";
		e.set(s);
		const int before = requests;
		rounds(e, now, 3);
		CHECK(requests == before && e.status(lvl).rfind("The address must start with https://", 0) == 0,
		      "a plain http address was used: %s", e.status(lvl).c_str());
	}

	printf("What the receiver refuses\n");
	{
		const std::string W = " -H 'Authorization: Bearer " + wkey + "' ",
				  R = " -H 'Authorization: Bearer " + rkey + "' ";
		auto code = [&](const std::string &args) {
			return atoi(run("curl -s -o /dev/null -w '%{http_code}' --max-time 5 " + args).c_str());
		};
		CHECK(code("-X POST" + W + "--data-binary x '" + base +
			   "/x70/v1/append?dev=OBS-PC&name=..%2Fevil.txt&off=0'") == 400,
		      "a name that leaves the folder");
		CHECK(code("-X POST" + W + "--data-binary x '" + base + "/x70/v1/append?dev=..&name=a.txt&off=0'") ==
			      400,
		      "a device that leaves the folder");
		CHECK(code("-X POST" + W + "--data-binary x '" + base +
			   "/x70/v1/append?dev=OBS-PC&name=.hidden&off=0'") == 400,
		      "a hidden name");
		CHECK(!fs::exists(root + "/srv/evil.txt") && !fs::exists(root + "/evil.txt"),
		      "a file outside the folder");
		std::ofstream(root + "/big.bin") << std::string((1 << 20) + 10, 'x');
		CHECK(code("-X POST" + W + "-H 'Expect:' --data-binary @'" + root + "/big.bin' '" + base +
			   "/x70/v1/append?dev=OBS-PC&name=big.txt&off=0'") == 413,
		      "a body over the limit");
		CHECK(code("-X POST" + R + "--data-binary x '" + base +
			   "/x70/v1/append?dev=OBS-PC&name=r.txt&off=0'") == 401,
		      "the read key was taken for writing");
		CHECK(code("-X POST" + W + "--data-binary x '" + base +
			   "/x70/v1/append?dev=OBS-PC&name=gap.txt&off=5'") == 409,
		      "a piece that does not join on");
		CHECK(code("-X POST" + W + "--data-binary 'not json' '" + base + "/x70/v1/event?dev=OBS-PC'") == 400,
		      "an event that is not JSON");
		CHECK(code("'" + base + "/x70/v1/list?dev=OBS-PC'") == 401 &&
			      code(W + "'" + base + "/x70/v1/list?dev=OBS-PC'") == 401,
		      "the list without the read key");
		CHECK(code(R + "'" + base + "/x70/v1/file?dev=OBS-PC&name=..%2F..%2Fwkey'") == 400,
		      "reading outside the folder");
		CHECK(code("'" + base + "/x70/v1/health'") == 200 && code("'" + base + "/'") == 404,
		      "health, and no other page");

		printf("Reading back with the read key\n");
		const std::string list = run("curl -s" + R + "'" + base + "/x70/v1/list?dev=OBS-PC'");
		CHECK(list.find("\"name\": \"session 2026-12-13 12-18-18.csv\"") != std::string::npos &&
			      list.find("\"size\": " + std::to_string(fs::file_size(a))) != std::string::npos,
		      "the list: %s", list.substr(0, 300).c_str());
		const std::string whole = slurp(b);
		const std::string tail =
			run("curl -s" + R + "'" + base +
			    "/x70/v1/file?dev=OBS-PC&name=session%202026-12-13%2012-18-18.events.csv&from=1000'");
		CHECK(tail == whole.substr(1000), "a file read from the middle differs (%zu bytes)", tail.size());
		CHECK(run("curl -s" + R + "'" + base + "/x70/v1/events?dev=OBS-PC'").find("shake-test") !=
			      std::string::npos,
		      "the events read back");
	}

	srv.stop();
	fs::remove_all(root);
	printf("%d checks, %d failed\n", checks, failures);
	printf(failures ? "FAILED\n" : "PASSED\n");
	return failures ? 1 : 0;
}
