// Finding the X70 head on the network by itself (src/x70-head-find.cpp), against tests/mock-head.py:
//   python3 tests/mock-head.py --port 8093 --state ready &
//   g++ -O2 -std=c++17 -pthread tests/test-x70-head-find.cpp src/x70-head-find.cpp src/x70-head-link.cpp
//       src/x70-head-view.cpp src/x70-status.cpp -o test-x70-head-find
//   ./test-x70-head-find 8093
// The multicast DNS question byte for byte, answers with and without name compression, other devices' answers
// ignored, the head's /s told apart from other web pages, and the network scan finding the pretend head among
// addresses that refuse.
#include "../src/x70-head-find.hpp"
#include "../src/x70-head-link.hpp"

#include <atomic>
#include <chrono>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int failures = 0;
static void check(bool ok, const char *what, const std::string &got = std::string())
{
	printf("  [%s] %-62s %s\n", ok ? " ok " : "FAIL", what, got.c_str());
	if (!ok)
		failures++;
}

static void put_name(std::vector<uint8_t> &p, const char *a, const char *b)
{
	p.push_back((uint8_t)strlen(a));
	p.insert(p.end(), a, a + strlen(a));
	p.push_back((uint8_t)strlen(b));
	p.insert(p.end(), b, b + strlen(b));
	p.push_back(0);
}
static void put_a(std::vector<uint8_t> &p, uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
	const uint8_t rest[] = {0, 1, 0x80, 1, 0, 0, 0, 120, 0, 4, a, b, c, d}; // type A, class IN (cache flush), TTL, 4
	p.insert(p.end(), rest, rest + sizeof rest);
}


// waits (really) for a finder's search on its thread to end
static void settle(x70head::head_finder &f)
{
	for (int i = 0; i < 200 && f.searching(); i++)
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	std::this_thread::sleep_for(std::chrono::milliseconds(5));
}

static void finder_rules()
{
	printf("when to look\n");
	std::atomic<int> asked{0};
	std::string answer;
	x70head::head_finder f([&](std::string &how, const std::atomic<bool> *) {
		asked++;
		how = "test";
		return answer;
	});
	double t = 100.0;
	// the head answers: nothing happens
	for (int i = 0; i < 100; i++, t += 0.25)
		f.tick(t, "x70head.local", true, true);
	check(asked == 0, "the head answers: no search");
	// it goes away: a search 10 s later, not before
	const double gone = t;
	while (t < gone + 9.5) {
		f.tick(t, "x70head.local", false, true);
		t += 0.25;
	}
	check(asked == 0, "away 9.5 s: not yet");
	while (t < gone + 10.5) {
		f.tick(t, "x70head.local", false, true);
		t += 0.25;
	}
	settle(f);
	check(asked == 1, "away 10 s: one search", std::to_string(asked));
	// nothing found: again after 30 s, then 60 s
	f.tick(t, "x70head.local", false, true);
	check(f.failed() == 1, "found nothing: counted");
	const double after = t;
	while (t < after + 29.0) {
		f.tick(t, "x70head.local", false, true);
		t += 0.5;
	}
	check(asked == 1, "29 s later: still waiting", std::to_string(f.next_in(t)));
	while (t < after + 30.5) {
		f.tick(t, "x70head.local", false, true);
		t += 0.5;
	}
	settle(f);
	f.tick(t, "x70head.local", false, true);
	check(asked == 2 && f.failed() == 2, "30 s later: the second search");
	char b[32];
	snprintf(b, sizeof b, "%.0f s", f.next_in(t));
	check(f.next_in(t) > 55.0 && f.next_in(t) <= 60.0, "the next one a minute later", b);
	// found at a new address: given once
	answer = "10.0.0.77";
	f.find_now();
	f.tick(t, "x70head.local", false, true);
	settle(f);
	f.tick(t, "x70head.local", false, true);
	std::string a, how;
	check(asked == 3 && f.take(a, how) && a == "10.0.0.77" && how == "test", "Find now: found, given", a);
	check(!f.take(a, how), "...once");
	// the dock puts it in: a new address, answering
	for (int i = 0; i < 8; i++, t += 0.25)
		f.tick(t, "10.0.0.77", true, false);
	check(f.failed() == 0 && f.next_in(t) < 0, "answers at the new address: nothing planned");

	// an address typed for something else (not the head's) is never searched for by itself
	x70head::head_finder g([&](std::string &, const std::atomic<bool> *) {
		asked++;
		return std::string("10.0.0.77");
	});
	const int before = asked;
	for (int i = 0; i < 400; i++, t += 0.25)
		g.tick(t, "10.0.0.5", false, false);
	check(asked == before, "another camera's address: left alone");
	g.find_now(); // ...unless someone asks
	g.tick(t, "10.0.0.5", false, false);
	settle(g);
	g.tick(t, "10.0.0.5", false, false);
	check(asked == before + 1 && g.take(a, how) && a == "10.0.0.77", "...unless someone asks");

	// no address at all: at once
	x70head::head_finder e([&](std::string &, const std::atomic<bool> *) {
		asked++;
		return std::string();
	});
	const int b2 = asked;
	e.tick(t, "", false, true);
	settle(e);
	check(asked == b2 + 1, "no address: looks at once");

	// OBS closing during a search: it stops within a moment
	{
		auto t0 = std::chrono::steady_clock::now();
		{
			x70head::head_finder slow([](std::string &, const std::atomic<bool> *stop) {
				for (int i = 0; i < 1000 && !*stop; i++)
					std::this_thread::sleep_for(std::chrono::milliseconds(10));
				return std::string();
			});
			slow.tick(1.0, "", false, true);
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
			check(slow.searching(), "a long search running");
		}
		const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
		snprintf(b, sizeof b, "%.2f s", secs);
		check(secs < 0.5, "closing stops it at once", b);
	}
	// two docks: one search at a time
	{
		std::atomic<bool> go{false};
		std::atomic<int> runs{0};
		auto wait_fn = [&](std::string &, const std::atomic<bool> *stop) {
			runs++;
			while (!go && !*stop)
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			return std::string();
		};
		x70head::head_finder d1(wait_fn), d2(wait_fn);
		d1.tick(1.0, "", false, true);
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
		d2.tick(1.0, "", false, true);
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
		check(runs == 1 && d1.searching() && !d2.searching(), "a second dock waits for the first");
		go = true;
		settle(d1);
		d1.tick(2.0, "", false, true);
		d2.tick(3.5, "", false, true);
		settle(d2);
		check(runs == 2, "...then has its turn", std::to_string(runs));
	}
}

int main(int argc, char **argv)
{
	finder_rules();
	printf("multicast DNS question\n");
	{
		const std::vector<uint8_t> q = x70head::mdns_question("x70head.local");
		const uint8_t want[] = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 7, 'x', '7', '0', 'h', 'e', 'a', 'd', 5, 'l', 'o',
					'c', 'a', 'l', 0, 0, 1, 0x80, 1};
		check(q == std::vector<uint8_t>(want, want + sizeof want), "header, x70head.local, type A, class IN + unicast");
	}

	printf("multicast DNS answers\n");
	{
		// the way ESP32's responder answers: no question, one answer, the name written out
		std::vector<uint8_t> p = {0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0};
		put_name(p, "x70head", "local");
		put_a(p, 10, 1, 2, 3);
		std::string ip;
		check(x70head::mdns_answer(p.data(), p.size(), "x70head.local", ip) && ip == "10.1.2.3", "plain answer",
		      ip);

		// a legacy-unicast answer: the question repeated, the answer's name a pointer to it (offset 12)
		std::vector<uint8_t> c = {0, 0, 0x84, 0, 0, 1, 0, 1, 0, 0, 0, 0};
		put_name(c, "X70HEAD", "local");
		c.insert(c.end(), {0, 1, 0, 1});
		c.insert(c.end(), {0xC0, 12});
		put_a(c, 192, 168, 7, 44);
		ip.clear();
		check(x70head::mdns_answer(c.data(), c.size(), "x70head.local", ip) && ip == "192.168.7.44",
		      "compressed name, any letter case", ip);

		// another device's answer first, then the head's in the additional records
		std::vector<uint8_t> m = {0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 1};
		put_name(m, "printer", "local");
		put_a(m, 10, 0, 0, 9);
		put_name(m, "x70head", "local");
		put_a(m, 10, 0, 0, 77);
		ip.clear();
		check(x70head::mdns_answer(m.data(), m.size(), "x70head.local", ip) && ip == "10.0.0.77",
		      "another device's record skipped", ip);

		ip.clear();
		std::vector<uint8_t> o = {0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0};
		put_name(o, "printer", "local");
		put_a(o, 10, 0, 0, 9);
		check(!x70head::mdns_answer(o.data(), o.size(), "x70head.local", ip) && ip.empty(),
		      "only another device: nothing");

		std::vector<uint8_t> q = x70head::mdns_question("x70head.local"); // our own question, looped back
		check(!x70head::mdns_answer(q.data(), q.size(), "x70head.local", ip), "a question is not an answer");

		std::vector<uint8_t> loop = {0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0xC0, 12}; // a pointer to itself
		check(!x70head::mdns_answer(loop.data(), loop.size(), "x70head.local", ip), "a looping pointer: nothing");
		std::vector<uint8_t> cut(p.begin(), p.end() - 3);
		check(!x70head::mdns_answer(cut.data(), cut.size(), "x70head.local", ip), "a cut-off packet: nothing");
	}

	printf("the head's status page, told apart\n");
	{
		check(!x70head::looks_like_head("<html><body>Router login</body></html>"), "a router's page: no");
		check(!x70head::looks_like_head("{\"fw\":12,\"name\":\"printer\"}"), "other JSON with fw: no");
		check(!x70head::looks_like_head(""), "nothing: no");
	}

	if (argc < 2) {
		printf("(no mock head port given: the scan against tests/mock-head.py is skipped)\n");
		return failures ? 1 : 0;
	}
	const int port = atoi(argv[1]);
	{
		std::string body, err;
		const int code = x70head::http("127.0.0.1:" + std::to_string(port), "GET", "/s", "", body, err, 2000);
		check(code == 200 && x70head::looks_like_head(body), "the pretend head's /s: yes");
	}

	printf("asking every address of the network\n");
	{
		const auto t0 = std::chrono::steady_clock::now();
		// as if this PC were 127.0.0.9: the scan goes through 127.0.0.1 to .254; only .1 has the pretend head
		const std::string found = x70head::scan_for_head("127.0.0.9", port, 700);
		const double secs =
			std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
		check(found == "127.0.0.1:" + std::to_string(port), "found the head among 254 addresses", found);
		char b[64];
		snprintf(b, sizeof b, "%.1f s", secs);
		check(secs < 8.0, "within a few seconds", b);
		check(x70head::scan_for_head("not an address", port, 300).empty(), "no own address: nothing");
	}
	{
		// nobody on that port anywhere
		const std::string none = x70head::scan_for_head("127.0.0.9", port + 1, 300);
		check(none.empty(), "no head on the network: nothing", none);
	}

	printf("%s\n", failures ? "FAILED" : "all passed");
	return failures ? 1 : 0;
}
