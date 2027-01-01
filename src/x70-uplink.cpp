#include "x70-uplink.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <cctype>
#include <fstream>
#include <random>
#include <sstream>

namespace x70uplink {

namespace fs = std::filesystem;

static const double SCAN_EVERY_S = 10.0;
static const double STEP_S = 2.0, LIVE_STEP_S = 5.0; // (each piece is one run of curl: fewer of them while live)

// OBS's paths are UTF-8 (the Windows user's folder may hold any letters)
static fs::path to_path(const std::string &s)
{
#ifdef __cpp_lib_char8_t
	return fs::path(std::u8string(s.begin(), s.end()));
#else
	return fs::u8path(s);
#endif
}

static std::string from_path(const fs::path &p)
{
	const auto u = p.u8string();
	return std::string(u.begin(), u.end());
}
static const int FILE_AGE_DAYS = 4; // older files stay on this PC

static bool ends(const std::string &name, const std::string &e)
{
	return name.size() > e.size() && name.compare(name.size() - e.size(), e.size(), e) == 0;
}

// The recorder writes the file's length into its head when it finishes (flight_recorder::avi_end()). Until then the
// head still changes, and the server only ever adds to the end of what it has.
static bool video_finished(std::ifstream &in, int64_t size)
{
	unsigned char b[8] = {0};
	in.seekg(0);
	if (!in.read((char *)b, 8))
		return false;
	const int64_t says = (int64_t)b[4] | (int64_t)b[5] << 8 | (int64_t)b[6] << 16 | (int64_t)b[7] << 24;
	return size > 8 && memcmp(b, "RIFF", 4) == 0 && says == size - 8;
}

bool url_ok(const std::string &u)
{
	const bool https = u.rfind("https://", 0) == 0;
	const bool local = u.rfind("http://127.0.0.1", 0) == 0 || u.rfind("http://localhost", 0) == 0;
	if ((!https && !local) || u.size() > 200 || u.size() < 12)
		return false;
	for (const char c : u)
		if (!(isalnum((unsigned char)c) || strchr("/:._-", c)))
			return false;
	return u.find("..") == std::string::npos;
}

std::string clean_device(const std::string &name)
{
	std::string d;
	for (const char c : name)
		if ((isalnum((unsigned char)c) || ((c == '-' || c == '_') && !d.empty())) && d.size() < 32)
			d += c;
	return d.empty() ? "pc" : d;
}

std::string url_encode(const std::string &s)
{
	std::string o;
	char b[4];
	for (const unsigned char c : s) {
		if (isalnum(c) || c == '-' || c == '_' || c == '.') {
			o += (char)c;
		} else {
			snprintf(b, sizeof b, "%%%02X", c);
			o += b;
		}
	}
	return o;
}

static std::string json_string(const std::string &s)
{
	std::string o = "\"";
	char b[8];
	for (const unsigned char c : s) {
		if (c == '"' || c == '\\') {
			o += '\\';
			o += (char)c;
		} else if (c < 0x20) {
			snprintf(b, sizeof b, "\\u%04x", c);
			o += b;
		} else {
			o += (char)c;
		}
	}
	return o + "\"";
}

// the number after "size": in the server's answer (-1: none)
static int64_t answer_size(const std::string &reply)
{
	const size_t i = reply.find("\"size\"");
	if (i == std::string::npos)
		return -1;
	size_t j = reply.find(':', i);
	if (j == std::string::npos)
		return -1;
	j++;
	while (j < reply.size() && reply[j] == ' ')
		j++;
	if (j >= reply.size() || !isdigit((unsigned char)reply[j]))
		return -1;
	return (int64_t)strtoll(reply.c_str() + j, nullptr, 10);
}

// A key of this PC's own, made once: the server keeps only its SHA-256 once the PC is accepted there.
static std::string new_key()
{
	std::random_device rd;
	std::string k;
	char b[12];
	for (int i = 0; i < 8; i++) {
		snprintf(b, sizeof b, "%08x", (unsigned)rd());
		k += b;
	}
	return k;
}

// The text of "name": "text" in a small JSON answer ("" if it is not there).
static std::string answer_text(const std::string &reply, const std::string &name)
{
	size_t p = reply.find("\"" + name + "\"");
	if (p == std::string::npos || (p = reply.find(':', p)) == std::string::npos ||
	    (p = reply.find('"', p)) == std::string::npos)
		return "";
	const size_t e = reply.find('"', p + 1);
	std::string t = e == std::string::npos ? "" : reply.substr(p + 1, e - p - 1);
	for (const char c : t)
		if (!isalnum((unsigned char)c))
			return "";
	return t.substr(0, 12);
}

engine::engine(const std::string &state_dir, transport t) : dir(state_dir), post(std::move(t))
{
	std::error_code ec;
	fs::create_directories(to_path(dir), ec);
	load();
}

void engine::load()
{
	std::ifstream f(to_path(dir + "/uplink.txt"));
	std::string line;
	while (std::getline(f, line)) {
		const size_t eq = line.find('=');
		if (eq == std::string::npos)
			continue;
		const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
		if (k == "on")
			cfg.on = v == "1";
		else if (k == "url")
			cfg.url = v;
		else if (k == "key")
			cfg.key = v;
		else if (k == "device")
			cfg.device = v;
	}
}

void engine::save() const
{
	{
		std::ofstream f(to_path(dir + "/uplink.txt"), std::ios::trunc);
		f << "on=" << (cfg.on ? 1 : 0) << "\nurl=" << cfg.url << "\ndevice=" << cfg.device
		  << "\nkey=" << cfg.key << "\n";
	}
	// the key as curl reads it (-H @file), so it is never on a command line
	std::ofstream h(to_path(dir + "/uplink-auth.txt"), std::ios::trunc);
	h << "Authorization: Bearer " << cfg.key << "\n";
}

void engine::set(const settings &s)
{
	std::lock_guard<std::mutex> lk(m);
	settings n = s;
	n.device = clean_device(s.device);
	while (!n.url.empty() && n.url.back() == '/')
		n.url.pop_back();
	for (std::string *p : {&n.url, &n.key})
		p->erase(std::remove_if(p->begin(), p->end(),
					[](char c) { return c == '\n' || c == '\r' || c == ' '; }),
			 p->end());
	const bool other_server = n.url != cfg.url;
	const bool other_place = other_server || n.device != cfg.device;
	if (n.key.empty() && !other_server)
		n.key = cfg.key; // (another server never sees this one's key: a new one is made for it)
	cfg = n;
	pair_code.clear();
	save();
	if (other_place)
		for (auto &f : files) { // another server: ask it what it has
			f.second.sent = -1;
			f.second.skip = false;
		}
	fails = 0;
	wait_until = 0.0;
	failing_since = -1.0;
}

settings engine::get() const
{
	std::lock_guard<std::mutex> lk(m);
	return cfg;
}

void engine::watch(const std::string &d, const std::vector<std::string> &endings, const std::string &prefix)
{
	std::lock_guard<std::mutex> lk(m);
	for (const auto &w : watches)
		if (w.dir == d && w.prefix == prefix)
			return;
	watches.push_back({d, prefix, endings});
	next_scan = 0.0;
}

void engine::event(const std::string &kind, const std::string &text)
{
	char t[40] = "";
	const time_t now = time(nullptr);
	if (const struct tm *g = gmtime(&now))
		strftime(t, sizeof t, "%Y-%m-%dT%H:%M:%SZ", g);
	std::lock_guard<std::mutex> lk(m);
	if (events.size() >= 50)
		events.pop_front();
	events.push_back("{\"t\":" + json_string(t) + ",\"kind\":" + json_string(kind) +
			 ",\"text\":" + json_string(text) + "}");
}

void engine::set_live(bool l)
{
	std::lock_guard<std::mutex> lk(m);
	live = l;
}

void engine::scan()
{
	std::vector<watched> ws;
	{
		std::lock_guard<std::mutex> lk(m);
		ws = watches;
	}
	const auto oldest = fs::file_time_type::clock::now() - std::chrono::hours(24 * FILE_AGE_DAYS);
	for (const auto &w : ws) {
		std::error_code ec;
		for (fs::directory_iterator it(to_path(w.dir), ec), end; !ec && it != end; it.increment(ec)) {
			if (!it->is_regular_file(ec))
				continue;
			const std::string name = from_path(it->path().filename());
			bool wanted = false;
			for (const auto &e : w.endings)
				wanted = wanted || (name.size() > e.size() &&
						    name.compare(name.size() - e.size(), e.size(), e) == 0);
			if (!wanted || it->last_write_time(ec) < oldest)
				continue;
			const std::string path = from_path(it->path());
			file &f = files[path];
			if (f.path.empty()) {
				f.path = path;
				// the server takes letters, digits, space and ._()- in a name
				for (const char c : w.prefix + name)
					f.name += isalnum((unsigned char)c) || strchr(" ._()-", c) ? c : '_';
				if (f.name.size() > 120)
					f.name.erase(0, f.name.size() - 120);
				if (!isalnum((unsigned char)f.name[0]))
					f.name[0] = 'x';
				f.video = ends(name, ".avi");
				f.late = f.video ? 2 : ends(name, ".mjpg") ? 1 : 0;
			}
			// The size from the file itself, not from the folder's list: on Windows the list keeps the size a file
			// had when it was opened until it is closed, so a log OBS is still writing reads as empty there.
			std::ifstream in(it->path(), std::ios::binary | std::ios::ate);
			const std::streamoff sz = in ? (std::streamoff)in.tellg() : (std::streamoff)-1;
			if (sz >= 0)
				f.size = (int64_t)sz;
			if (f.video && f.waits()) {
				f.whole = sz >= 0 && video_finished(in, f.size) ? f.whole + 1 : 0;
				if (!f.waits()) {
					int64_t all = 0;
					for (const auto &o : files)
						all += o.second.video && !o.second.waits() && !o.second.skip
							       ? o.second.size
							       : 0;
					f.skip = all > VIDEO_MAX;
				}
			}
		}
	}
}

// Sends the next piece of f (at most max_bytes). False: the server did not take it (no answer, or it said no).
bool engine::send_piece(file &f, int64_t max_bytes, int64_t &sent_bytes)
{
	sent_bytes = 0;
	// Where the server is, is asked with nothing in hand: after a restart it has most files already, and a piece of
	// each would only be refused (20 files while live: 3 MB for nothing).
	const bool ask = f.sent < 0;
	const int64_t from = std::max<int64_t>(0, f.sent);
	const int64_t n = ask ? 0 : std::max<int64_t>(0, std::min({f.size - from, max_bytes, PIECE_MAX}));
	std::string piece((size_t)n, '\0');
	if (n > 0) {
		std::ifstream in(to_path(f.path), std::ios::binary);
		in.seekg(from);
		in.read(&piece[0], n);
		piece.resize((size_t)std::max<std::streamsize>(0, in.gcount()));
	}
	const std::string body = dir + "/uplink-piece.bin";
	{
		std::ofstream out(to_path(body), std::ios::binary | std::ios::trunc);
		out.write(piece.data(), (std::streamsize)piece.size());
	}
	settings c;
	{
		std::lock_guard<std::mutex> lk(m);
		c = cfg;
	}
	char off[32];
	snprintf(off, sizeof off, "%lld", (long long)from);
	std::string reply;
	const int code = post(c.url + "/x70/v1/append?dev=" + url_encode(c.device) + "&name=" + url_encode(f.name) +
				      "&off=" + off,
			      dir + "/uplink-auth.txt", body, reply);
	const int64_t there = answer_size(reply);
	if ((code == 200 || code == 409) && there >= 0) {
		if (code == 200)
			sent_bytes = (int64_t)piece.size();
		f.sent = there;
		// The server's file is longer than ours: another file of that name, left alone. Or it refused a piece that
		// does join on: its file is as long as it lets one grow (600 MiB), and the rest stays on this PC. Offered
		// again and again, that piece took 80 KB/s of a service's upload.
		f.skip = there > f.size || (code == 409 && there == from && !piece.empty());
		state = 1;
		return true;
	}
	if (code == 400 || code == 413) { // it does not take this file: not asked again
		f.skip = true;
		state = 1;
		return true;
	}
	state = code == 401 || code == 403 ? 3 : code == 0 || code >= 500 ? 2 : 5;
	return false;
}

double engine::step(double now)
{
	settings c;
	bool is_live;
	{
		std::lock_guard<std::mutex> lk(m);
		c = cfg;
		is_live = live;
		now_s = now;
	}
	if (!c.on) {
		std::lock_guard<std::mutex> lk(m);
		state = 0;
		last_step = -1.0;
		return STEP_S;
	}
	if (!url_ok(c.url)) {
		std::lock_guard<std::mutex> lk(m);
		state = 4;
		return STEP_S;
	}
	if (c.key.empty()) { // no key yet: this PC makes its own, and asks the server to accept it
		std::lock_guard<std::mutex> lk(m);
		if (cfg.key.empty()) {
			cfg.key = new_key();
			save();
		}
		c = cfg;
	}
	if (now >= next_scan) {
		scan();
		next_scan = now + SCAN_EVERY_S;
	}
	const double rate = (double)(is_live ? LIVE_BYTES_PER_S : IDLE_BYTES_PER_S);
	const double pace = is_live ? LIVE_STEP_S : STEP_S;
	if (last_step >= 0.0)
		allowance = std::min(allowance + rate * (now - last_step), rate * 10.0);
	else
		allowance = rate * pace;
	last_step = now;
	if (now < wait_until)
		return pace;

	bool ok = true;
	// what is worth a look goes first
	while (ok) {
		std::string ev;
		{
			std::lock_guard<std::mutex> lk(m);
			if (events.empty())
				break;
			ev = events.front();
		}
		const std::string body = dir + "/uplink-piece.bin";
		{
			std::ofstream out(to_path(body), std::ios::binary | std::ios::trunc);
			out << ev;
		}
		std::string reply;
		const int code = post(c.url + "/x70/v1/event?dev=" + url_encode(c.device), dir + "/uplink-auth.txt",
				      body, reply);
		if (code == 200 || code == 400 || code == 413) {
			std::lock_guard<std::mutex> lk(m);
			if (!events.empty() && events.front() == ev)
				events.pop_front();
			state = 1;
		} else {
			state = code == 401 || code == 403 ? 3 : code == 0 || code >= 500 ? 2 : 5;
			ok = false;
		}
	}
	// then the files: the ones with the least to send first, so the small event logs are never behind the big one,
	// and the pictures after every log
	std::vector<file *> order;
	for (auto &f : files)
		if (!f.second.skip && !f.second.waits() && (f.second.sent < 0 || f.second.sent < f.second.size))
			order.push_back(&f.second);
	std::sort(order.begin(), order.end(), [](const file *a, const file *b) {
		if (a->late != b->late)
			return a->late < b->late;
		return a->size - std::max<int64_t>(0, a->sent) < b->size - std::max<int64_t>(0, b->sent);
	});
	for (file *f : order) {
		if (!ok)
			break;
		// (a file not asked about yet costs one small request to learn where the server is)
		for (int i = 0; i < 64 && ok && !f->skip && (f->sent < 0 || f->sent < f->size) && allowance >= 1.0;
		     i++) {
			const int64_t before = f->sent;
			int64_t n = 0;
			ok = send_piece(*f, (int64_t)allowance, n);
			allowance -= (double)n;
			if (n == 0 && f->sent == before)
				break; // nothing moved (the file cannot be read just now)
		}
	}
	int64_t left = 0;
	bool known = true;
	int count = 0;
	for (const auto &f : files) {
		if (f.second.skip || f.second.waits())
			continue;
		count++;
		if (f.second.sent < 0)
			known = false;
		else
			left += std::max<int64_t>(0, f.second.size - f.second.sent);
	}
	// the server does not know this key: ask it to accept this PC (someone accepts it there, by its code)
	std::string asked_code;
	int asked = -1;
	if (!ok && state == 3) {
		std::string reply;
		{
			std::ofstream out(to_path(dir + "/uplink-piece.bin"), std::ios::binary | std::ios::trunc);
		}
		asked = post(c.url + "/x70/v1/enrol?dev=" + url_encode(c.device), dir + "/uplink-auth.txt",
			     dir + "/uplink-piece.bin", reply);
		asked_code = answer_text(reply, "code");
		if (asked == 0 || asked >= 500)
			state = 2;
	}
	std::lock_guard<std::mutex> lk(m);
	n_files = count;
	if (ok) {
		todo = known ? left : -1;
		fails = 0;
		failing_since = -1.0;
		last_ok = now;
		return pace;
	}
	if ((asked == 200 || asked == 202 || asked == 429) && !asked_code.empty()) {
		pair_code = asked_code;
		state = 6;
		wait_until = now + (asked == 200 ? 0.0 : 30.0);
		return pace;
	}
	// not taken: wait longer each time, up to a minute, so a server that is away costs nothing
	if (failing_since < 0.0)
		failing_since = now;
	fails++;
	const double wait = std::min(60.0, 5.0 * (double)(1 << std::min(fails, 4)));
	wait_until = now + wait;
	return pace;
}

int64_t engine::behind() const
{
	std::lock_guard<std::mutex> lk(m);
	return todo;
}

std::string engine::status(int &level) const
{
	std::lock_guard<std::mutex> lk(m);
	char b[200];
	std::string host = cfg.url;
	const size_t p = host.find("://");
	if (p != std::string::npos)
		host.erase(0, p + 3);
	host = host.substr(0, host.find('/'));
	switch (cfg.on ? state.load() : 0) {
	case 0:
		level = 0;
		return cfg.on ? "Starting." : "Off. The logs stay on this PC.";
	case 4:
		level = 2;
		return cfg.url.empty() ? "The server's address is missing." : "The address must start with https://";
	case 3:
		level = 3;
		return "The server does not accept this PC, and gives no code to accept it by. Is it the log receiver?";
	case 6:
		level = 2;
		return "Waiting for " + host + " to accept this PC. Its code: " + pair_code + ".";
	case 2:
		level = 2;
		snprintf(b, sizeof b,
			 "%s is not answering (for %.0f min). The logs wait on this PC and go when it is back.",
			 host.c_str(), failing_since >= 0.0 ? (now_s - failing_since) / 60.0 : 0.0);
		return b;
	case 5:
		level = 3;
		return "The server answered, but not as the log receiver does. Check the address.";
	default:
		break;
	}
	level = 1;
	if (todo < 0)
		return "Connecting to " + host + ".";
	if (todo < 64 * 1024)
		snprintf(b, sizeof b, "Up to date: %d file%s on %s.", n_files, n_files == 1 ? "" : "s", host.c_str());
	else
		snprintf(b, sizeof b, "Sending to %s: %.1f MB to go%s.", host.c_str(), (double)todo / 1048576.0,
			 live ? " (slowly while OBS is live)" : "");
	return b;
}

} // namespace x70uplink
