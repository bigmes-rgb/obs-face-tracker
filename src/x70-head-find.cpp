#include "x70-head-find.hpp"
#include "x70-head-link.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cctype>
#include <cstring>
#include <mutex>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET sock_t;
static const sock_t BAD_SOCK = INVALID_SOCKET;
static void sock_close(sock_t s)
{
	closesocket(s);
}
static void set_nonblocking(sock_t s)
{
	u_long v = 1;
	ioctlsocket(s, FIONBIO, &v);
}
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
static const sock_t BAD_SOCK = -1;
static void sock_close(sock_t s)
{
	close(s);
}
static void set_nonblocking(sock_t s)
{
	fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
}
#endif

// waits up to ms for any of socks: for reading (want_write false) or for a connection's outcome (true). ready[k]:
// 0 not yet, 1 ready (readable, or connected), 2 failed. poll on Linux and macOS (select's limit of socket numbers
// below 1024 is easily passed inside OBS), select on Windows (whose limit is a count, 64; a batch is 48).
static int wait_any(const std::vector<sock_t> &socks, bool want_write, int ms, std::vector<int> &ready)
{
	ready.assign(socks.size(), 0);
	if (socks.empty())
		return 0;
#ifdef _WIN32
	fd_set rw, es;
	FD_ZERO(&rw);
	FD_ZERO(&es);
	for (sock_t s : socks) {
		FD_SET(s, &rw);
		FD_SET(s, &es);
	}
	timeval tv{ms / 1000, (ms % 1000) * 1000};
	const int r = select(0, want_write ? nullptr : &rw, want_write ? &rw : nullptr, &es, &tv);
	if (r <= 0)
		return 0;
	int n = 0;
	for (size_t k = 0; k < socks.size(); k++) {
		if (FD_ISSET(socks[k], &es))
			ready[k] = 2;
		else if (FD_ISSET(socks[k], &rw))
			ready[k] = 1;
		n += ready[k] != 0;
	}
	return n;
#else
	std::vector<pollfd> p(socks.size());
	for (size_t k = 0; k < socks.size(); k++)
		p[k] = pollfd{socks[k], (short)(want_write ? POLLOUT : POLLIN), 0};
	if (poll(p.data(), (nfds_t)p.size(), ms) <= 0)
		return 0;
	int n = 0;
	for (size_t k = 0; k < socks.size(); k++) {
		if (p[k].revents & (POLLERR | POLLHUP | POLLNVAL))
			ready[k] = want_write ? 2 : 1;
		else if (p[k].revents & (want_write ? POLLOUT : POLLIN))
			ready[k] = 1;
		n += ready[k] != 0;
	}
	return n;
#endif
}

namespace x70head {

static void net_init()
{
#ifdef _WIN32
	static std::once_flag once;
	std::call_once(once, [] {
		WSADATA w;
		WSAStartup(MAKEWORD(2, 2), &w);
	});
#endif
}

static double now_s()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static std::string ip_text(const uint8_t *a)
{
	char b[20];
	snprintf(b, sizeof b, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
	return b;
}

// "key" then a colon (spaces allowed around it), then what the value starts with ("" for anything)
static bool has_key(const std::string &body, const char *key, const char *starts = "")
{
	const std::string k = std::string("\"") + key + "\"";
	for (size_t at = body.find(k); at != std::string::npos; at = body.find(k, at + 1)) {
		size_t i = at + k.size();
		while (i < body.size() && isspace((unsigned char)body[i]))
			i++;
		if (i >= body.size() || body[i] != ':')
			continue;
		i++;
		while (i < body.size() && isspace((unsigned char)body[i]))
			i++;
		if (body.compare(i, strlen(starts), starts) == 0)
			return true;
	}
	return false;
}

bool looks_like_head(const std::string &body)
{
	// keys only the head's sendStatus has together (x70_head.ino), and its JSON parses as the head's status
	if (!has_key(body, "gp") || !has_key(body, "ps", "[") || !has_key(body, "fw") || !has_key(body, "jsc"))
		return false;
	status st;
	return parse_status(body, st);
}

// ---- multicast DNS (RFC 6762): one question for the A record, asked from an ordinary port, so the head's responder
// answers straight back to it ("legacy unicast", section 6.7) as well as, with the QU bit, by unicast

std::vector<uint8_t> mdns_question(const std::string &name)
{
	std::vector<uint8_t> q = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0}; // id 0, flags 0, one question
	size_t start = 0;
	while (start <= name.size()) {
		size_t dot = name.find('.', start);
		if (dot == std::string::npos)
			dot = name.size();
		const size_t len = dot - start;
		if (len > 0 && len < 64) {
			q.push_back((uint8_t)len);
			q.insert(q.end(), name.begin() + (long)start, name.begin() + (long)dot);
		}
		start = dot + 1;
	}
	q.push_back(0);
	q.push_back(0); // type A
	q.push_back(1);
	q.push_back(0x80); // class IN, unicast answer wanted
	q.push_back(1);
	return q;
}

// a (possibly compressed) name at p[i], lower case with dots; i moves past it. False if it runs off the packet.
static bool read_name(const uint8_t *p, size_t n, size_t &i, std::string &out)
{
	out.clear();
	size_t j = i;
	bool jumped = false;
	for (int hops = 0; hops < 32; hops++) {
		if (j >= n)
			return false;
		const uint8_t len = p[j];
		if (len == 0) {
			if (!jumped)
				i = j + 1;
			return true;
		}
		if ((len & 0xC0) == 0xC0) {
			if (j + 1 >= n)
				return false;
			if (!jumped)
				i = j + 2;
			jumped = true;
			j = ((size_t)(len & 0x3F) << 8) | p[j + 1];
			continue;
		}
		if (j + 1 + len > n)
			return false;
		if (!out.empty())
			out += '.';
		for (size_t k = 0; k < len; k++)
			out += (char)tolower(p[j + 1 + k]);
		j += 1 + len;
	}
	return false;
}

bool mdns_answer(const uint8_t *p, size_t n, const std::string &name, std::string &ip)
{
	if (n < 12 || !(p[2] & 0x80)) // a response
		return false;
	std::string want = name;
	std::transform(want.begin(), want.end(), want.begin(), [](unsigned char c) { return (char)tolower(c); });
	const int qd = p[4] << 8 | p[5];
	const int rr = (p[6] << 8 | p[7]) + (p[8] << 8 | p[9]) + (p[10] << 8 | p[11]);
	size_t i = 12;
	std::string nm;
	for (int k = 0; k < qd; k++) {
		if (!read_name(p, n, i, nm) || i + 4 > n)
			return false;
		i += 4;
	}
	for (int k = 0; k < rr; k++) {
		if (!read_name(p, n, i, nm) || i + 10 > n)
			return false;
		const int type = p[i] << 8 | p[i + 1];
		const size_t len = (size_t)(p[i + 8] << 8 | p[i + 9]);
		i += 10;
		if (i + len > n)
			return false;
		if (type == 1 && len == 4 && nm == want) {
			ip = ip_text(p + i);
			return true;
		}
		i += len;
	}
	return false;
}

std::string mdns_lookup(const std::string &name, int timeout_ms, const std::atomic<bool> *stop)
{
	net_init();
	sock_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s == BAD_SOCK)
		return "";
	set_nonblocking(s);
#ifdef _WIN32
	DWORD ttl = 255; // as multicast DNS sends it; Windows takes a DWORD here, BSD and macOS a byte
#else
	unsigned char ttl = 255;
#endif
	setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, (const char *)&ttl, sizeof ttl);
	sockaddr_in to{};
	to.sin_family = AF_INET;
	to.sin_port = htons(5353);
	inet_pton(AF_INET, "224.0.0.251", &to.sin_addr);
	const std::vector<uint8_t> q = mdns_question(name);
	std::string ip;
	const double t0 = now_s();
	int asked = 0;
	while (ip.empty() && !(stop && *stop)) {
		const double left = timeout_ms / 1000.0 - (now_s() - t0);
		if (left <= 0.0)
			break;
		if (asked < 3 && now_s() - t0 >= asked * 0.5) { // asked again twice: a Wi-Fi device may miss one
			sendto(s, (const char *)q.data(), (int)q.size(), 0, (const sockaddr *)&to, sizeof to);
			asked++;
		}
		const int ms = std::max(1, std::min(100, (int)(left * 1000.0)));
		std::vector<int> ready;
		if (wait_any({s}, false, ms, ready) <= 0)
			continue;
		uint8_t buf[1500];
		const int got = (int)recv(s, (char *)buf, sizeof buf, 0);
		if (got > 0)
			mdns_answer(buf, (size_t)got, name, ip);
	}
	sock_close(s);
	return ip;
}

std::string own_address()
{
	net_init();
	// a UDP socket "connected" to an outside address sends nothing, but takes the address of the way out
	sock_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s == BAD_SOCK)
		return "";
	sockaddr_in to{};
	to.sin_family = AF_INET;
	to.sin_port = htons(53);
	inet_pton(AF_INET, "8.8.8.8", &to.sin_addr);
	std::string ip;
	if (connect(s, (const sockaddr *)&to, sizeof to) == 0) {
		sockaddr_in me{};
		socklen_t l = sizeof me;
		if (getsockname(s, (sockaddr *)&me, &l) == 0 && me.sin_addr.s_addr != 0)
			ip = ip_text((const uint8_t *)&me.sin_addr.s_addr);
	}
	sock_close(s);
	return ip;
}

std::string scan_for_head(const std::string &own, int port, int wait_ms, const std::atomic<bool> *stop)
{
	net_init();
	in_addr base{};
	if (inet_pton(AF_INET, own.c_str(), &base) != 1)
		return "";
	uint8_t a[4];
	memcpy(a, &base.s_addr, 4);
	// 1. who takes a connection on the port, 48 at a time (Windows' select takes at most 64)
	std::vector<std::string> open;
	for (int first = 1; first <= 254 && !(stop && *stop); first += 48) {
		std::vector<std::pair<sock_t, int>> batch;
		for (int h = first; h < first + 48 && h <= 254; h++) {
			sock_t s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
			if (s == BAD_SOCK)
				continue;
			set_nonblocking(s);
			sockaddr_in to{};
			to.sin_family = AF_INET;
			to.sin_port = htons((unsigned short)port);
			uint8_t t[4] = {a[0], a[1], a[2], (uint8_t)h};
			memcpy(&to.sin_addr.s_addr, t, 4);
			connect(s, (const sockaddr *)&to, sizeof to);
			batch.push_back({s, h});
		}
		const double t0 = now_s();
		std::vector<bool> done(batch.size(), false);
		for (;;) {
			const int left = wait_ms - (int)((now_s() - t0) * 1000.0);
			if (left <= 0 || (stop && *stop))
				break;
			std::vector<sock_t> waiting;
			std::vector<size_t> which;
			for (size_t k = 0; k < batch.size(); k++)
				if (!done[k]) {
					waiting.push_back(batch[k].first);
					which.push_back(k);
				}
			if (waiting.empty())
				break;
			std::vector<int> ready;
			if (wait_any(waiting, true, std::min(left, 100), ready) <= 0)
				continue; // (a tenth of a second at a time, to stop soon when asked)
			for (size_t w = 0; w < waiting.size(); w++) {
				if (!ready[w])
					continue;
				const size_t k = which[w];
				done[k] = true;
				int e = 0;
				socklen_t el = sizeof e;
				getsockopt(batch[k].first, SOL_SOCKET, SO_ERROR, (char *)&e, &el);
				if (ready[w] == 1 && e == 0) {
					uint8_t t[4] = {a[0], a[1], a[2], (uint8_t)batch[k].second};
					open.push_back(ip_text(t));
				}
			}
		}
		for (auto &b : batch)
			sock_close(b.first);
	}
	// 2. which of them is the head
	for (const std::string &ip : open) {
		if (stop && *stop)
			break;
		std::string body, err;
		const std::string addr = port == 80 ? ip : ip + ":" + std::to_string(port);
		if (http(addr, "GET", "/s", "", body, err, 1000) == 200 && looks_like_head(body))
			return addr;
	}
	return "";
}

std::string find_head(std::string &how, const std::atomic<bool> *stop)
{
	how.clear();
	const std::string by_name = mdns_lookup("x70head.local", 1500, stop);
	if (!by_name.empty() && !(stop && *stop)) {
		std::string body, err;
		if (http(by_name, "GET", "/s", "", body, err, 1500) == 200 && looks_like_head(body)) {
			how = "by its name, x70head.local";
			return by_name;
		}
	}
	const std::string own = own_address();
	if (own.empty() || (stop && *stop))
		return "";
	const std::string found = scan_for_head(own, 80, 700, stop);
	if (!found.empty())
		how = "by asking every address of this network";
	return found;
}

// ---- when to look

struct head_finder::shared
{
	std::mutex m;
	std::atomic<bool> stop{false};
	bool running = false, done = false;
	std::string found, how;
};

// one search at a time in OBS (two docks on the same head would otherwise both ask the whole network)
static std::atomic<bool> one_running{false};

static const double AWAY_FIRST = 10.0;                           // s the head has not answered before the first search
static const double AGAIN[] = {30.0, 60.0, 120.0, 300.0, 600.0}; // after each search that found nothing

head_finder::head_finder(search_fn search) : sh_(std::make_shared<shared>()), search_(std::move(search)) {}

head_finder::~head_finder()
{
	sh_->stop = true;
	if (th_.joinable())
		th_.join();
}

bool head_finder::searching() const
{
	std::lock_guard<std::mutex> lk(sh_->m);
	return sh_->running;
}

double head_finder::next_in(double now) const
{
	if (searching())
		return 0.0;
	return next_ < 0.0 ? -1.0 : std::max(0.0, next_ - now);
}

void head_finder::find_now()
{
	now_asked_ = true;
}

bool head_finder::take(std::string &address, std::string &how)
{
	if (take_addr_.empty())
		return false;
	address = take_addr_;
	how = take_how_;
	take_addr_.clear();
	take_how_.clear();
	return true;
}

void head_finder::start(double now)
{
	if (th_.joinable())
		th_.join(); // the last one, finished
	bool idle = false;
	if (!one_running.compare_exchange_strong(idle, true)) {
		next_ = now + 2.0; // another dock is looking: after it
		return;
	}
	{
		std::lock_guard<std::mutex> lk(sh_->m);
		sh_->running = true;
		sh_->done = false;
	}
	next_ = -1.0;
	auto sh = sh_;
	auto fn = search_;
	th_ = std::thread([sh, fn]() {
		std::string how;
		const std::string found = fn(how, &sh->stop);
		{
			std::lock_guard<std::mutex> lk(sh->m);
			sh->found = found;
			sh->how = how;
			sh->running = false;
			sh->done = true;
		}
		one_running = false;
	});
}

void head_finder::collect(double now)
{
	std::string found, how;
	{
		std::lock_guard<std::mutex> lk(sh_->m);
		if (!sh_->done)
			return;
		sh_->done = false;
		found = sh_->found;
		how = sh_->how;
	}
	if (th_.joinable())
		th_.join();
	if (found.empty()) {
		next_ = now + AGAIN[std::min(failed_, (int)(sizeof AGAIN / sizeof AGAIN[0]) - 1)];
		failed_++;
		return;
	}
	failed_ = 0;
	next_ = now + AGAIN[0]; // (if the address is not taken, or the head is there but the link has not caught up)
	if (found != addr_) {
		take_addr_ = found;
		take_how_ = how;
	}
}

void head_finder::tick(double now, const std::string &address, bool answering, bool replaceable)
{
	collect(now);
	if (!have_addr_ || address != addr_) {
		have_addr_ = true;
		addr_ = address;
		away_since_ = -1.0;
		next_ = -1.0;
		failed_ = 0;
	}
	if (answering) {
		away_since_ = -1.0;
		next_ = -1.0;
		failed_ = 0;
		now_asked_ = false;
		return;
	}
	if (away_since_ < 0.0)
		away_since_ = now;
	if (searching())
		return;
	if (now_asked_) {
		now_asked_ = false;
		start(now);
		return;
	}
	if (!replaceable)
		return;
	if (next_ < 0.0)
		next_ = address.empty() ? now : away_since_ + AWAY_FIRST;
	if (now >= next_)
		start(now);
}

} // namespace x70head
