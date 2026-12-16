#include "x70-head-link.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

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
static bool would_block()
{
	return WSAGetLastError() == WSAEWOULDBLOCK;
}
static void set_nonblocking(sock_t s, bool on)
{
	u_long v = on ? 1 : 0;
	ioctlsocket(s, FIONBIO, &v);
}
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t;
static const sock_t BAD_SOCK = -1;
static void sock_close(sock_t s)
{
	close(s);
}
static bool would_block()
{
	return errno == EINPROGRESS || errno == EWOULDBLOCK || errno == EAGAIN;
}
static void set_nonblocking(sock_t s, bool on)
{
	int f = fcntl(s, F_GETFL, 0);
	fcntl(s, F_SETFL, on ? (f | O_NONBLOCK) : (f & ~O_NONBLOCK));
}
#endif

namespace x70head {

static double now_s()
{
	using namespace std::chrono;
	return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// ---------------- the head's numbers, as its page works them out ----------------

const feel_def FEELS[3] = {
	{"Calm", 40.0, 1.4, "Slow, graceful moves for a seated sermon and a tight shot."},
	{"Balanced", 60.0, 1.0, "A natural pace for most services."},
	{"Lively", 90.0, 0.6, "Quick moves for an active stage and a wide shot."},
};

double status::deg(int axis, double turns) const
{
	const double g = axis ? gt : gp;
	return g > 0 ? turns / g * 360.0 : NAN;
}

double status::dps(int axis, double rpm) const
{
	const double g = axis ? gt : gp;
	return g > 0 ? rpm * 6.0 / g : NAN;
}

std::string status::pos(int axis, double turns) const
{
	char b[32];
	const double d = deg(axis, turns);
	if (std::isnan(d))
		snprintf(b, sizeof b, "%s%.2f turns", turns < 0 ? "\xe2\x88\x92" : "", std::fabs(turns));
	else
		snprintf(b, sizeof b, "%s%.1f\xc2\xb0", d < 0 ? "\xe2\x88\x92" : "", std::fabs(d));
	return b;
}

int status::setup_done() const
{
	return ((sd & 1) ? 1 : 0) + ((sd & 2) ? 1 : 0) + (gears_known() ? 1 : 0) + (pl ? 1 : 0) + (tl ? 1 : 0) +
	       ((sd & 4) ? 1 : 0);
}

bool status::feel_values(int i, int &max_rpm, double &ramp_s) const
{
	if (i < 0 || i > 2 || !(gp > 0))
		return false;
	// the head's page: top speed in deg/s to motor RPM, rounded to 5, kept to 10..300
	double r = std::round(FEELS[i].top_dps * gp / 6.0 / 5.0) * 5.0;
	max_rpm = (int)std::max(10.0, std::min(300.0, r));
	ramp_s = FEELS[i].ramp_s;
	return true;
}

std::string status::joy_words(double x) const
{
	char b[80];
	const double top = dps(0, max);
	if (std::isnan(top) || jw <= 0) {
		// an older head, or the gears not known: the head drives the stick as a share of the top speed
		snprintf(b, sizeof b, "%.0f%% of top speed", x * 100.0);
		return b;
	}
	const double n = std::round(x * 2.0 * 10.0) / 10.0, d = x * 2.0 * jw;
	if (d > top)
		snprintf(b, sizeof b, "%.0f\xc2\xb0/s (top speed)", top);
	else
		snprintf(b, sizeof b, "%g picture width%s a second \xc2\xb7 %.0f\xc2\xb0/s", n, n == 1.0 ? "" : "s", d);
	return b;
}

double status::joy_full_in(double ramp_s) const
{
	// the head's joystick follow (x70_joystick_feel.h) reaches full speed in about 1.1 x Smoothness + 0.1 s; the
	// older easing (an older head, or the gears not known) in 2 x Smoothness
	return gp > 0 && jw > 0 ? ramp_s * 1.1 + 0.1 : ramp_s * 2.0;
}

int status::feel_now() const
{
	for (int i = 0; i < 3; i++) {
		int m;
		double r;
		if (feel_values(i, m, r) && m == max && std::fabs(r - ramp) < 0.06)
			return i;
	}
	return -1;
}

const char *status::wifi_words() const
{
	return rssi >= -60 ? "strong" : rssi >= -70 ? "good" : rssi >= -80 ? "weak" : "very weak";
}

std::string url_encode(const std::string &s)
{
	static const char *hex = "0123456789ABCDEF";
	std::string o;
	for (unsigned char c : s) {
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			o += (char)c;
		} else {
			o += '%';
			o += hex[c >> 4];
			o += hex[c & 15];
		}
	}
	return o;
}

// ---------------- a small JSON reader, enough for the head's status ----------------

namespace {
struct jv
{
	enum kind { none, num, str, arr } k = none;
	double n = 0.0;
	std::string s;
	std::vector<jv> a;
};

struct jparse
{
	const char *p, *e;
	void ws()
	{
		while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t'))
			p++;
	}
	bool value(jv &v)
	{
		ws();
		if (p >= e)
			return false;
		if (*p == '"')
			return string(v.s) && (v.k = jv::str, true);
		if (*p == '[') {
			v.k = jv::arr;
			p++;
			ws();
			if (p < e && *p == ']') {
				p++;
				return true;
			}
			for (;;) {
				jv x;
				if (!value(x))
					return false;
				v.a.push_back(std::move(x));
				ws();
				if (p < e && *p == ',') {
					p++;
					continue;
				}
				if (p < e && *p == ']') {
					p++;
					return true;
				}
				return false;
			}
		}
		if (*p == '{') { // not in the status; skipped whole
			int depth = 0;
			bool q = false;
			for (; p < e; p++) {
				if (q) {
					if (*p == '\\')
						p++;
					else if (*p == '"')
						q = false;
				} else if (*p == '"')
					q = true;
				else if (*p == '{')
					depth++;
				else if (*p == '}' && --depth == 0) {
					p++;
					return true;
				}
			}
			return false;
		}
		if (!strncmp(p, "true", 4) && e - p >= 4) {
			v.k = jv::num, v.n = 1, p += 4;
			return true;
		}
		if (!strncmp(p, "false", 5) && e - p >= 5) {
			v.k = jv::num, v.n = 0, p += 5;
			return true;
		}
		if (!strncmp(p, "null", 4) && e - p >= 4) {
			v.k = jv::none, p += 4;
			return true;
		}
		char *end = nullptr;
		std::string tmp(p, (size_t)std::min<ptrdiff_t>(e - p, 40));
		v.n = strtod(tmp.c_str(), &end);
		if (end == tmp.c_str())
			return false;
		// nan / inf from a head with unset numbers are fine as numbers
		p += end - tmp.c_str();
		v.k = jv::num;
		return true;
	}
	bool string(std::string &o)
	{
		if (*p != '"')
			return false;
		p++;
		while (p < e && *p != '"') {
			if (*p == '\\' && p + 1 < e) {
				p++;
				switch (*p) {
				case 'n':
					o += '\n';
					break;
				case 't':
					o += '\t';
					break;
				case 'u': {
					if (e - p < 5)
						return false;
					unsigned cp = (unsigned)strtoul(std::string(p + 1, 4).c_str(), nullptr, 16);
					p += 4;
					if (cp < 0x80)
						o += (char)cp;
					else if (cp < 0x800) {
						o += (char)(0xC0 | (cp >> 6));
						o += (char)(0x80 | (cp & 63));
					} else {
						o += (char)(0xE0 | (cp >> 12));
						o += (char)(0x80 | ((cp >> 6) & 63));
						o += (char)(0x80 | (cp & 63));
					}
					break;
				}
				default:
					o += *p;
				}
				p++;
			} else {
				o += *p++;
			}
		}
		if (p >= e)
			return false;
		p++;
		return true;
	}
	bool object(std::map<std::string, jv> &out)
	{
		ws();
		if (p >= e || *p != '{')
			return false;
		p++;
		for (;;) {
			ws();
			if (p < e && *p == '}') {
				p++;
				return true;
			}
			std::string k;
			if (!string(k))
				return false;
			ws();
			if (p >= e || *p != ':')
				return false;
			p++;
			jv v;
			if (!value(v))
				return false;
			out[k] = std::move(v);
			ws();
			if (p < e && *p == ',')
				p++;
		}
	}
};
} // namespace

bool parse_status(const std::string &json, status &st)
{
	std::map<std::string, jv> o;
	jparse jp{json.data(), json.data() + json.size()};
	if (!jp.object(o) || !o.count("fw") || !o.count("on"))
		return false;
	auto n = [&](const char *k, auto &dst) {
		auto it = o.find(k);
		if (it != o.end() && it->second.k == jv::num && std::isfinite(it->second.n))
			dst = (std::remove_reference_t<decltype(dst)>)it->second.n;
	};
	auto s = [&](const char *k, std::string &dst) {
		auto it = o.find(k);
		if (it != o.end() && it->second.k == jv::str)
			dst = it->second.s;
	};
	auto a = [&](const char *k, auto *dst, size_t count) {
		auto it = o.find(k);
		if (it == o.end() || it->second.k != jv::arr)
			return;
		for (size_t i = 0; i < count && i < it->second.a.size(); i++)
			if (it->second.a[i].k == jv::num && std::isfinite(it->second.a[i].n))
				dst[i] = (std::remove_reference_t<decltype(dst[0])>)it->second.a[i].n;
	};
	n("on", st.on);
	n("trk", st.trk);
	n("src", st.src);
	n("pd", st.pd);
	n("td", st.td);
	n("pt", st.pt);
	n("tt", st.tt);
	n("gp", st.gp);
	n("gt", st.gt);
	n("pl", st.pl);
	n("tl", st.tl);
	n("dp", st.dp);
	n("dt", st.dt);
	n("max", st.max);
	n("ramp", st.ramp);
	n("tsc", st.tsc);
	n("tramp", st.tramp);
	n("rssi", st.rssi);
	a("ps", st.ps, 6);
	n("fw", st.fw);
	n("auto", st.autoupd);
	n("lat", st.lat);
	n("jfw", st.jfw);
	n("jon", st.jon);
	s("ip", st.ip);
	s("jip", st.jip);
	n("ust", st.ust);
	n("upc", st.upc);
	n("utry", st.utry);
	n("chk", st.chk);
	n("obs", st.obs);
	n("jsc", st.jsc);
	n("heap", st.heap);
	n("blk", st.blk);
	s("msg", st.msg);
	n("sd", st.sd);
	a("inv", st.inv, 2);
	a("lm", st.lm, 4);
	a("lv", st.lv, 4);
	{
		auto it = o.find("pp");
		if (it != o.end() && it->second.k == jv::arr)
			for (size_t i = 0; i < 6 && i < it->second.a.size(); i++)
				for (size_t j = 0; j < 2 && j < it->second.a[i].a.size(); j++)
					if (std::isfinite(it->second.a[i].a[j].n))
						st.pp[i][j] = it->second.a[i].a[j].n;
	}
	{
		auto it = o.find("pn");
		if (it != o.end() && it->second.k == jv::arr)
			for (size_t i = 0; i < 6 && i < it->second.a.size(); i++)
				st.pn[i] = it->second.a[i].s;
	}
	n("up", st.up);
	a("why", st.why, 2);
	a("sk", st.sk, 4);
	a("vn", st.vn, 2);
	n("dpw", st.dpw);
	n("v2", st.v2);
	a("tpro", st.tpro, 3);
	a("ts", st.ts, 11);
	n("jw", st.jw);
	n("jws", st.jws);
	n("mv", st.mv);
	a("mt", st.mt, 2);
	s("mtm", st.mtm);
	return true;
}

// ---------------- HTTP, plain and small ----------------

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

// waits until s is ready to write (connected) or read; false on timeout
static bool wait_for(sock_t s, bool write, int ms)
{
#ifdef _WIN32
	fd_set fs;
	FD_ZERO(&fs);
	FD_SET(s, &fs);
	timeval tv{ms / 1000, (ms % 1000) * 1000};
	int r = select((int)s + 1, write ? nullptr : &fs, write ? &fs : nullptr, nullptr, &tv);
	return r > 0;
#else
	// poll, not select: in a process as big as OBS a socket's number can pass select's limit of 1024
	pollfd p{s, (short)(write ? POLLOUT : POLLIN), 0};
	return poll(&p, 1, ms) > 0;
#endif
}

int http(const std::string &address, const std::string &method, const std::string &path, const std::string &form,
	 std::string &body, std::string &err, int timeout_ms)
{
	net_init();
	body.clear();
	err.clear();
	std::string host = address, port = "80";
	const size_t colon = address.rfind(':');
	if (colon != std::string::npos && address.find(':') == colon) { // name:port (not an IPv6 address)
		host = address.substr(0, colon);
		port = address.substr(colon + 1);
	}
	const double t0 = now_s();
	auto left_ms = [&]() { return std::max(1, (int)(timeout_ms - (now_s() - t0) * 1000.0)); };

	addrinfo hints{}, *res = nullptr;
	hints.ai_family = AF_INET; // the head is IPv4 only
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
		err = "cannot find " + host + " on the network";
		return -1;
	}
	sock_t s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
	if (s == BAD_SOCK) {
		freeaddrinfo(res);
		err = "no socket";
		return -1;
	}
	set_nonblocking(s, true);
	int r = connect(s, res->ai_addr, (int)res->ai_addrlen);
	freeaddrinfo(res);
	if (r != 0 && !would_block()) {
		sock_close(s);
		err = "connection refused";
		return -1;
	}
	if (r != 0) {
		if (!wait_for(s, true, std::min(left_ms(), 2500))) {
			sock_close(s);
			err = "no answer from " + host;
			return -1;
		}
		int e = 0;
		socklen_t el = sizeof e;
		getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&e, &el);
		if (e != 0) {
			sock_close(s);
			err = "cannot connect to " + host;
			return -1;
		}
	}
	std::string req = method + " " + path + " HTTP/1.0\r\nHost: " + host + "\r\nConnection: close\r\n";
	if (method == "POST")
		req += "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: " +
		       std::to_string(form.size()) + "\r\n";
	req += "\r\n" + form;
	size_t sent = 0;
	while (sent < req.size()) {
		if (!wait_for(s, true, left_ms())) {
			sock_close(s);
			err = "the head stopped answering";
			return -1;
		}
		int w = (int)send(s, req.data() + sent, (int)(req.size() - sent), 0);
		if (w <= 0) {
			if (would_block())
				continue;
			sock_close(s);
			err = "could not send";
			return -1;
		}
		sent += (size_t)w;
	}
	std::string raw;
	char buf[4096];
	for (;;) {
		if (!wait_for(s, false, left_ms())) {
			sock_close(s);
			err = "the head took too long to answer";
			return -1;
		}
		int got = (int)recv(s, buf, sizeof buf, 0);
		if (got < 0 && would_block())
			continue;
		if (got <= 0)
			break;
		raw.append(buf, (size_t)got);
		if (raw.size() > 256 * 1024)
			break;
	}
	sock_close(s);
	const size_t he = raw.find("\r\n\r\n");
	int code = -1;
	if (raw.compare(0, 5, "HTTP/") == 0) {
		const size_t sp = raw.find(' ');
		if (sp != std::string::npos)
			code = atoi(raw.c_str() + sp + 1);
	}
	if (code < 0 || he == std::string::npos) {
		err = "not an answer from the head";
		return -1;
	}
	body = raw.substr(he + 4);
	return code;
}

// ---------------- the link ----------------

link::link(const std::string &address) : addr(address)
{
	th = std::thread([this] { run(); });
}

link::~link()
{
	quit = true;
	cv.notify_all();
	if (th.joinable())
		th.join();
}

status link::get() const
{
	std::lock_guard<std::mutex> lk(m);
	status s = st;
	s.age = last_ok < 0 ? -1.0 : now_s() - last_ok;
	s.online = s.valid && s.age >= 0 && s.age < 4.0;
	return s;
}

void link::watch(int l)
{
	std::lock_guard<std::mutex> lk(m);
	const double now = now_s();
	bool wake = now > watched_until;
	watched_until = now + 20.0;
	if (l) {
		if (now > live_until) { // from a glance to live: ask now, not at the next glance
			next_poll = now;
			wake = true;
		}
		live_until = now + 3.0; // live while the window keeps asking (it does five times a second)
	}
	if (wake)
		cv.notify_all();
}

// a request that starts the camera moving: a preset recalled (/p?n=2, nothing else), or a place to drive to (/go)
static bool is_move(const std::string &p)
{
	if (p.compare(0, 3, "/go") == 0)
		return true;
	return p.compare(0, 3, "/p?") == 0 && p.find("save") == std::string::npos &&
	       p.find("clear") == std::string::npos && p.find("name") == std::string::npos;
}

void link::cmd(const std::string &path)
{
	{
		std::lock_guard<std::mutex> lk(m);
		if (path == "/stop" || path.compare(0, 6, "/stop?") == 0) {
			// STOP before anything else waiting, and the moves still waiting are dropped: nothing starts after it
			cmds.erase(std::remove_if(cmds.begin(), cmds.end(), is_move), cmds.end());
			cmds.push_front(path);
			sx = sy = 0.0f;
			if (stop_since < 0.0)
				stop_since = now_s();
			st.stop = 1;
			st.stop_n++;
			gen++;
		} else {
			cmds.push_back(path);
		}
		watched_until = std::max(watched_until, now_s() + 20.0);
	}
	cv.notify_all();
}

void link::stick(float x, float y)
{
	{
		std::lock_guard<std::mutex> lk(m);
		sx = std::max(-1.0f, std::min(1.0f, x));
		sy = std::max(-1.0f, std::min(1.0f, y));
		watched_until = std::max(watched_until, now_s() + 20.0);
	}
	cv.notify_all();
}

void link::post(const std::string &path, const std::map<std::string, std::string> &fields)
{
	std::string f;
	for (auto &kv : fields) {
		if (!f.empty())
			f += '&';
		f += url_encode(kv.first) + "=" + url_encode(kv.second);
	}
	{
		std::lock_guard<std::mutex> lk(m);
		posts.push_back({path, f});
	}
	cv.notify_all();
}

void link::fetch_text(const std::string &path)
{
	{
		std::lock_guard<std::mutex> lk(m);
		text_want.push_back(path);
	}
	cv.notify_all();
}

std::string link::text(const std::string &path, uint64_t *text_gen) const
{
	std::lock_guard<std::mutex> lk(m);
	auto it = texts.find(path);
	if (text_gen)
		*text_gen = it == texts.end() ? 0 : it->second.second;
	return it == texts.end() ? std::string() : it->second.first;
}

void link::got(const std::string &body, double now)
{
	std::lock_guard<std::mutex> lk(m);
	status n = st;
	if (parse_status(body, n)) {
		n.valid = true;
		n.answering = true;
		n.error.clear();
		st = n;
		last_ok = now;
		gen++;
	}
}

void link::failed(const std::string &err, double)
{
	std::lock_guard<std::mutex> lk(m);
	if (st.error != err || st.answering) {
		st.error = err;
		st.answering = false;
		gen++;
	}
}

void link::run()
{
	double next_stick = 0.0;
	bool was_online = false;
	while (!quit) {
		std::string path, method = "GET", form;
		bool is_text = false, is_stick = false, is_stop = false;
		{
			std::unique_lock<std::mutex> lk(m);
			const double now = now_s();
			const bool watched = now < watched_until;
			const bool moving = sx != 0.0f || sy != 0.0f;
			if (!posts.empty()) {
				path = posts.front().first;
				form = posts.front().second;
				method = "POST";
				posts.pop_front();
			} else if ((moving || stick_was_moving) && now >= next_stick) {
				char b[64];
				snprintf(b, sizeof b, "/j?x=%.3f&y=%.3f", sx, sy);
				path = b;
				is_stick = true;
				stick_was_moving = moving;
				next_stick = now + 0.1;
			} else if (!cmds.empty()) {
				path = cmds.front();
				cmds.pop_front();
				is_stop = path == "/stop" || path.compare(0, 6, "/stop?") == 0;
			} else if (!text_want.empty()) {
				path = text_want.front();
				text_want.erase(text_want.begin());
				is_text = true;
			} else if (watched && now >= next_poll) {
				path = "/s";
				// live: twice a second (as the head's own page in its setup); a glance: every 5 s; while the
				// head restarts for an update, every second
				const bool updating = st.ust > 0;
				next_poll = now + (now < live_until ? 0.5 : updating ? 1.0 : 5.0);
			} else {
				double wait = watched ? std::min(next_poll,
								 (moving || stick_was_moving) ? next_stick : 1e18) -
								now
						      : 1.0;
				wait = std::max(0.02, std::min(1.0, wait));
				cv.wait_for(lk, std::chrono::milliseconds((int)(wait * 1000.0)));
				continue;
			}
		}
		std::string body, err;
		const int code = http(addr, method, path, form, body, err, is_text ? 5000 : is_stick ? 1500 : 3000);
		const double now = now_s();
		if (code == 200) {
			if (is_text) {
				std::lock_guard<std::mutex> lk(m);
				auto &t = texts[path];
				t.first = body;
				t.second++;
				gen++;
			} else {
				got(body, now);
			}
		} else {
			failed(code > 0 ? "the head answered " + std::to_string(code) : err, now);
		}
		if (is_stop) {
			// a STOP is never dropped quietly: while the head does not take it, it is tried again (first, before
			// anything else waiting) for 5 s, then the window is told it did not reach the head
			std::unique_lock<std::mutex> lk(m);
			if (code == 200) {
				st.stop = 2;
				stop_since = -1.0;
			} else if (stop_since >= 0.0 && now - stop_since < 5.0) {
				if (cmds.empty() || cmds.front() != path)
					cmds.push_front(path);
				cv.wait_for(lk, std::chrono::milliseconds(
							250)); // not in a tight loop (a refused connection is quick)
			} else {
				st.stop = -1;
				stop_since = -1.0;
			}
			gen++;
		}
		const bool on = get().online;
		if (on != was_online) {
			was_online = on;
			gen++;
		}
	}
}

// A link let go is ended on a thread of its own, never where it was let go (OBS's UI thread): its thread can be inside
// a request for seconds (an address where nothing answers, a name nobody knows), and waiting for it there froze OBS.
// Made once and never destroyed: nothing waits for a thread while the plugin's library is being unloaded.
namespace {
struct reaper_s
{
	std::mutex m;
	std::condition_variable cv;
	std::deque<link *> q;
	std::thread th;
	bool closed = false;
};
reaper_s &reaper()
{
	static reaper_s *r = new reaper_s;
	return *r;
}
}

static void retire(link *l)
{
	l->stop();
	reaper_s &r = reaper();
	{
		std::lock_guard<std::mutex> lk(r.m);
		if (!r.closed) {
			if (!r.th.joinable())
				r.th = std::thread([&r] {
					std::unique_lock<std::mutex> lk2(r.m);
					for (;;) {
						r.cv.wait(lk2, [&r] { return !r.q.empty() || r.closed; });
						if (r.q.empty())
							return;
						link *x = r.q.front();
						r.q.pop_front();
						lk2.unlock();
						delete x;
						lk2.lock();
					}
				});
			r.q.push_back(l);
			r.cv.notify_all();
			return;
		}
	}
	delete l; // OBS is closing: here
}

void shutdown()
{
	reaper_s &r = reaper();
	{
		std::lock_guard<std::mutex> lk(r.m);
		r.closed = true;
	}
	r.cv.notify_all();
	if (r.th.joinable())
		r.th.join();
}

void link::stop()
{
	quit = true;
	cv.notify_all();
}

std::shared_ptr<link> get(const std::string &address)
{
	if (address.empty())
		return nullptr;
	static std::mutex rm;
	static std::map<std::string, std::weak_ptr<link>> links;
	std::lock_guard<std::mutex> lk(rm);
	auto &w = links[address];
	auto l = w.lock();
	if (!l) {
		l = std::shared_ptr<link>(new link(address), retire);
		w = l;
	}
	return l;
}

} // namespace x70head

extern "C" void x70_head_links_shutdown(void)
{
	x70head::shutdown();
}
