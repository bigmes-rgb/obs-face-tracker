#pragma once
// Sends the tracker's log files to the owner's own server as they grow, so nobody has to carry files after a
// service: the session log and its events, the shake test's files, OBS's log, and the head's own log and
// diagnostics. The server is tools/telemetry-server/x70_telemetry.py; the address and the key are typed into the
// X70 Head window and stored on this PC only, never in this repository.
//
// How: every couple of seconds it looks at the folders it was told to watch and sends the new bytes of each file
// ("append at offset n"); the server answers with the file's size there, which is where the next piece starts. So a
// lost answer, a server that was away, or OBS restarted mid-service lose nothing and repeat nothing. While OBS is
// live it sends at most LIVE_BYTES_PER_S, far below a stream's own traffic; when the server does not answer, the
// files simply wait on this PC.
//
// No OBS or Qt here: the request itself is handed in (the plugin runs the system's curl, as its updates do;
// tests/test-x70-uplink.cpp runs curl against the real receiver).

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace x70uplink {

struct settings
{
	bool on = false;
	std::string url;    // "https://logs.example.org" (what comes before /x70/v1)
	std::string key;    // this PC's own key (made by itself; the server accepts the PC, see step())
	std::string device; // this PC's name on the server ("OBS-PC")
};

// One request: POST url with the body in body_file, and the header in header_file ("Authorization: Bearer ...").
// Returns the HTTP status (0: no answer) and the answer's text.
using transport = std::function<int(const std::string &url, const std::string &header_file,
				    const std::string &body_file, std::string &reply)>;

static const int64_t LIVE_BYTES_PER_S = 40 * 1024;  // while OBS is streaming or recording
static const int64_t IDLE_BYTES_PER_S = 400 * 1024; // otherwise (catching up after a service)
static const int64_t PIECE_MAX = 512 * 1024;        // one request (the server takes 1 MiB)
static const int64_t VIDEO_MAX = 240ll << 20;       // of recordings' pictures (.avi) in all; the rest stays on this PC

// "https://host/path" with nothing odd in it; plain http only for this machine itself (the tests).
bool url_ok(const std::string &url);
std::string clean_device(const std::string &name); // letters, digits, - and _ only, 32 at most ("pc" if nothing left)
std::string url_encode(const std::string &s);

class engine {
public:
	// state_dir: where the settings, the key's header file and the piece being sent are kept (this PC only)
	engine(const std::string &state_dir, transport t);

	// Saved at once. An empty key keeps the one stored (for another address a new one is made).
	void set(const settings &s);
	settings get() const;

	// Files in dir whose names end in one of the endings (".csv", ".txt") and that changed in the last days are
	// sent, under prefix + their own name. A recording's pictures (".avi") go once they are finished, and only with
	// what the logs leave of the allowance: the logs are always there first.
	void watch(const std::string &dir, const std::vector<std::string> &endings, const std::string &prefix = "");
	// Something worth a look on the server (a service began or ended, a shake test finished). kind: one word.
	void event(const std::string &kind, const std::string &text);
	void set_live(bool live);

	// One round. now: seconds on any steady clock. Returns the seconds to wait before the next.
	double step(double now);

	// One line for the window. level: 0 off, 1 fine, 2 attention, 3 not working.
	std::string status(int &level) const;
	int64_t behind() const; // bytes not on the server yet (-1: not known yet)

private:
	struct file
	{
		std::string path, name;
		int64_t sent = -1; // the server has this many bytes (-1: not asked yet)
		int64_t size = 0;  // on this PC
		bool skip = false; // the server has another file of this name, or does not take it
		int late =
			0; // sent after: 0 the logs, 1 the live pictures (.mjpg, as they grow), 2 a recording's (.avi)
		bool video = false; // a recording's pictures: not before 'whole' says they are finished
		int whole = 0;      // looks in a row that found it finished
		bool waits() const { return video && whole < 2; }
	};
	void load();
	void save() const;
	void scan();
	bool send_piece(file &f, int64_t max_bytes, int64_t &sent_bytes);

	const std::string dir;
	transport post;

	mutable std::mutex m;
	settings cfg;
	struct watched
	{
		std::string dir, prefix;
		std::vector<std::string> endings;
	};
	std::vector<watched> watches;
	std::deque<std::string> events; // JSON, waiting to go
	bool live = false;

	// the sender's own (step() only)
	std::map<std::string, file> files; // by path
	double next_scan = 0.0, last_step = -1.0, failing_since = -1.0, last_ok = -1.0;
	double wait_until = 0.0;
	int fails = 0;
	double allowance = 0.0; // bytes it may send now
	// for status()
	// 0 off, 1 fine, 2 no answer, 3 key refused, 4 bad address, 5 server says no, 6 waiting to be accepted
	std::atomic<int> state{0};
	int64_t todo = -1;
	std::string pair_code; // what the server calls this PC's key while it waits to be accepted
	int n_files = 0;
	double now_s = 0.0;
};

} // namespace x70uplink
