// see x70-fast-line.hpp
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <iphlpapi.h>
#ifndef SIO_UDP_CONNRESET // (in mswsock.h in some SDKs, which needs more of its own)
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include "x70-fast-line.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace x70 {

#define HEAD_TCP_PORT 5678  // the plugin's own connection
#define HEAD_UDP_PORT 52381 // Sony's port for VISCA over IP; the head answers on it since its first builds

std::string fast_line::test_address;
int fast_line::test_port = 0;

fast_line::~fast_line()
{
	close_line();
#ifdef _WIN32
	if (started)
		WSACleanup();
#endif
}

void fast_line::close_line()
{
	if (sock == NO_SOCK)
		return;
#ifdef _WIN32
	closesocket((SOCKET)sock);
#else
	::close((int)sock);
#endif
	sock = NO_SOCK;
	last_rx = -1.0;
	clock.clear();
	got.clear();
}

// The head's address: the other end of this program's own connection to a camera port. False when there is none, or
// two different ones (two cameras: which is this tracker's is not known here).
bool fast_line::find_head(uint32_t &addr_be)
{
#ifdef _WIN32
	ULONG size = 0;
	if (GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS, 0) !=
	    ERROR_INSUFFICIENT_BUFFER)
		return false;
	size += 4096; // (connections made in between)
	std::vector<uint64_t> buf(size / 8 + 1);
	auto *tab = reinterpret_cast<MIB_TCPTABLE_OWNER_PID *>(buf.data());
	if (GetExtendedTcpTable(tab, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS, 0) != NO_ERROR)
		return false;
	const DWORD me = GetCurrentProcessId();
	bool have = false;
	for (DWORD i = 0; i < tab->dwNumEntries; i++) {
		const auto &r = tab->table[i];
		if (r.dwOwningPid != me || r.dwState != MIB_TCP_STATE_ESTAB ||
		    ntohs((u_short)r.dwRemotePort) != HEAD_TCP_PORT)
			continue;
		if (have && addr_be != r.dwRemoteAddr)
			return false;
		addr_be = r.dwRemoteAddr;
		have = true;
	}
	return have;
#else
	(void)addr_be;
	return false;
#endif
}

void fast_line::open_if_due(double now)
{
	if (sock != NO_SOCK) {
		// nothing for a while: the head may have another address by now, or does not answer here; look again
		const double since = std::max(opened, last_rx);
		if (now - since > 3.0 * LOOK_S)
			close_line();
		else
			return;
	}
	if (now - looked < (answered_ever || opened <= 0.0 ? LOOK_S : LOOK_NONE_S))
		return;
	looked = now;
	uint32_t addr = 0;
	int port = test_port ? test_port : HEAD_UDP_PORT;
	if (!test_address.empty()) {
		if (inet_pton(AF_INET, test_address.c_str(), &addr) != 1)
			return;
	} else if (!find_head(addr)) {
		return;
	}
#ifdef _WIN32
	if (!started) {
		WSADATA wd;
		if (WSAStartup(MAKEWORD(2, 2), &wd) != 0)
			return;
		started = true;
	}
	const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s == INVALID_SOCKET)
		return;
	u_long nb = 1;
	bool ok = ioctlsocket(s, FIONBIO, &nb) == 0;
	// "nobody listens there" must not turn into an error on the next receive
	BOOL off = FALSE;
	DWORD n = 0;
	WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof(off), nullptr, 0, &n, nullptr, nullptr);
#else
	const int s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0)
		return;
	bool ok = fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK) == 0;
#endif
	struct sockaddr_in sa;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons((unsigned short)port);
	memcpy(&sa.sin_addr, &addr, 4);
	// connected: only what comes from the head itself is taken
	ok = ok && ::connect(s, (struct sockaddr *)&sa, sizeof(sa)) == 0;
	sock = (intptr_t)s;
	if (!ok) {
		close_line();
		return;
	}
	opened = now;
	last_rx = -1.0;
	clock.clear();
}

void fast_line::send(double now, bool with_speeds, float pan, float tilt)
{
	if (sock == NO_SOCK || now - last_tx < SEND_S)
		return;
	uint8_t m[24];
	int n = 8;
	seq++;
	m[0] = 0x01; // an inquiry (it has an answer)
	m[1] = 0x10;
	m[2] = 0;
	m[4] = (uint8_t)(seq >> 24);
	m[5] = (uint8_t)(seq >> 16);
	m[6] = (uint8_t)(seq >> 8);
	m[7] = (uint8_t)seq;
	m[n++] = 0x81;
	m[n++] = 0x09;
	m[n++] = 0x7E;
	m[n++] = with_speeds ? 0x03 : 0x02; // the same two messages as on the first line (v2_exchange)
	if (with_speeds) {
		for (float v : {pan, tilt}) {
			// (not a number: stand, not full speed)
			const auto u = (uint16_t)(int16_t)std::lround(
				std::isfinite(v) ? std::max(-320.0f, std::min(320.0f, v)) * 100.0f : 0.0f);
			for (int sh = 12; sh >= 0; sh -= 4)
				m[n++] = (uint8_t)((u >> sh) & 15);
		}
	}
	m[n++] = 0xFF;
	m[3] = (uint8_t)(n - 8);
	tx_at[seq & 255] = now;
	tx_seq[seq & 255] = seq;
	last_tx = now;
	// lost here (the PC's own queue is full) is the same as lost on the way
	(void)::send(
#ifdef _WIN32
		(SOCKET)sock,
#else
		(int)sock,
#endif
		(const char *)m, n, 0);
	cnt.sent++;
}

void fast_line::receive(double now)
{
	if (sock == NO_SOCK)
		return;
	if (last_rx >= 0.0)
		cnt.silence = std::max(cnt.silence, (float)(now - last_rx));
	uint8_t b[96];
	for (int k = 0; k < 64; k++) {
		const int n = (int)::recv(
#ifdef _WIN32
			(SOCKET)sock,
#else
			(int)sock,
#endif
			(char *)b, sizeof(b), 0);
		if (n <= 0)
			break;
		answer(b, n, now);
	}
}

static uint32_t halves(const uint8_t *b, int n)
{
	uint32_t v = 0;
	for (int i = 0; i < n; i++)
		v = v << 4 | (b[i] & 15u);
	return v;
}

// 8 bytes of header (01 11, length, our number), then the angle report as on the first line: 90 50, pan, tilt (8
// half-bytes, thousandths of a degree), their speeds (4, hundredths of a degree a second), the two states, the head's
// millisecond clock (8), flags, FF.
void fast_line::answer(const uint8_t *b, int n, double now)
{
	if (n != 8 + 38 || b[0] != 0x01 || b[1] != 0x11 || b[8] != 0x90 || b[9] != 0x50 || b[n - 1] != 0xFF)
		return;
	const uint32_t s = (uint32_t)b[4] << 24 | (uint32_t)b[5] << 16 | (uint32_t)b[6] << 8 | b[7];
	if (tx_seq[s & 255] != s || s == 0)
		return; // not one of the last 256 (about 6 s)
	const uint8_t *p = b + 10;
	ptz_backend::head_report r;
	r.pan = (float)(int32_t)halves(p, 8) * 0.001f;
	r.tilt = (float)(int32_t)halves(p + 8, 8) * 0.001f;
	r.vpan = (float)(int16_t)halves(p + 16, 4) * 0.01f;
	r.vtilt = (float)(int16_t)halves(p + 20, 4) * 0.01f;
	r.st_pan = p[24] & 15;
	r.st_tilt = p[25] & 15;
	const double head = halves(p + 26, 8) * 0.001;
	r.flags = p[34] & 15;
	const double off = tx_at[s & 255] - head;
	if (!clock.empty() && std::fabs(off - clock.back().second) > 7.0)
		clock.clear(); // the head restarted
	clock.push_back({now, off});
	while (now - clock.front().first > CLOCK_S)
		clock.pop_front();
	double best = off;
	for (const auto &c : clock)
		best = std::max(best, c.second);
	// (the fastest trip to the head, with its 2 ms turn, is about 2 ms)
	r.t = std::min(now, head + best + 0.002);
	last_rx = now;
	answered_ever = true;
	cnt.answered++;
	if (got.empty() || r.t > got.back().t)
		got.push_back(r);
	if (got.size() > 200)
		got.erase(got.begin());
}

fast_line::counts fast_line::take_counts()
{
	const counts c = cnt;
	cnt = counts();
	return c;
}

// ---- the plugin's connection with the second line beside it

void head_dev::begin(double now)
{
	t = now;
	speeds = false;
	if (!dev)
		return;
	if (dev->protocol() >= 2) {
		line.open_if_due(now);
		line.receive(now);
	} else {
		line.close_line();
	}
}

void head_dev::end()
{
	if (dev && line.open())
		line.send(t, speeds, sp, st);
}

void head_dev::take_reports(std::vector<ptz_backend::head_report> &out)
{
	std::vector<ptz_backend::head_report> first;
	dev->take_reports(first);
	out.clear();
	auto give = [&](const ptz_backend::head_report &r) {
		if (r.t <= line.given_t)
			return false; // older than what the tracker has: it was held up on the way
		line.given_t = r.t;
		out.push_back(r);
		return true;
	};
	for (const auto &r : first) {
		line.first_t = std::max(line.first_t, r.t);
		give(r);
	}
	if (line.first_t >= 0.0)
		line.cnt.first_silence = std::max(line.cnt.first_silence, (float)(t - line.first_t));
	for (const auto &r : line.got) {
		line.line_rep = r;
		line.have_line_rep = true;
		if (r.t > line.first_t + FILL_S && give(r))
			line.cnt.used++;
	}
	line.got.clear();
}

int head_dev::head_state(int axis)
{
	// the newer of the two lines says; the first one says nothing (-1) once its last report is a second old
	if (line.have_line_rep && line.line_rep.t > line.first_t + FILL_S && t - line.line_rep.t < 1.0)
		return axis ? line.line_rep.st_tilt : line.line_rep.st_pan;
	return dev->head_state(axis);
}

} // namespace x70
