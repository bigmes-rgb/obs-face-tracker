// The Windows side of the second line to the head (src/x70-fast-line.cpp) on a real Windows, against
// tests/pretend-head.py on the head's own ports: it finds the head through Windows' table of connections, opens its
// socket, gets answers, never makes a tick wait, closes cleanly.
//   test-x70-fast-line-win <seconds> [the pretend head's UDP port, when it could not have the head's own]
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "../src/x70-fast-line.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

static int failures = 0;
static void check(bool ok, const char *what, double v, const char *cond)
{
	printf("  [%s] %-60s %10.3f   (pass: %s)\n", ok ? " ok " : "FAIL", what, v, cond);
	failures += !ok;
}
static double now_s()
{
	LARGE_INTEGER f, c;
	QueryPerformanceFrequency(&f);
	QueryPerformanceCounter(&c);
	return (double)c.QuadPart / (double)f.QuadPart;
}
struct run_s
{
	bool opened = false;
	double first = -1.0, p99_ms = 0.0, worst_ms = 0.0;
	x70::fast_line::counts k;
};
static run_s run(double secs)
{
	run_s r;
	std::vector<double> ms;
	auto *line = new x70::fast_line;
	const double t0 = now_s();
	for (int i = 0; now_s() - t0 < secs; i++) {
		const double t = now_s();
		line->receive(t);
		line->send(t, true, i % 120 < 60 ? 5.0f : -5.0f, 0.0f);
		line->open_if_due(t);
		if (line->answers(t) && r.first < 0.0)
			r.first = t - t0;
		r.opened |= line->open();
		ms.push_back((now_s() - t) * 1e3);
		Sleep(15);
	}
	r.k = line->take_counts();
	delete line;
	std::sort(ms.begin(), ms.end());
	r.p99_ms = ms[ms.size() * 99 / 100];
	r.worst_ms = ms.back();
	return r;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	const double secs = argc > 1 ? atof(argv[1]) : 8.0;
	x70::fast_line::test_port = argc > 2 ? atoi(argv[2]) : 0;
	printf("== without a connection to a head\n");
	run_s r = run(2.0);
	check(!r.opened, "no head connected: no second line", r.opened, "0");
	WSADATA wd;
	WSAStartup(MAKEWORD(2, 2), &wd);
	const SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
	sockaddr_in a = {};
	a.sin_family = AF_INET;
	a.sin_port = htons(5678);
	inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
	const int rc = connect(s, (sockaddr *)&a, sizeof(a));
	check(rc == 0, "the pretend head takes the connection", rc, "0");
	printf("== with it\n");
	r = run(secs);
	check(r.opened, "the head's address found in Windows' table, line open", r.opened, "1");
	check(r.first >= 0.0 && r.first < 1.0, "first answer after (s)", r.first, "< 1");
	check(r.k.sent > 20 * secs, "messages sent", r.k.sent, "> 20 a second");
	check(r.k.answered > 0.9 * r.k.sent, "answered", r.k.answered, "> 90 %");
	check(r.k.silence < 0.5, "longest silence (s)", r.k.silence, "< 0.5");
	check(r.p99_ms < 2.0, "time taken in a tick, 99th percentile (ms)", r.p99_ms, "< 2");
	printf("        longest tick %.2f ms\n", r.worst_ms);
	closesocket(s);
	WSACleanup();
	printf(failures ? "FAILED: %d\n" : "all passed\n", failures);
	return failures ? 1 : 0;
}
