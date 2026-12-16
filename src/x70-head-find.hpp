#pragma once
// Finding the X70 head on the network without being told its address. A router may give the head a new address
// after a power cut; the address typed in the filter then leads nowhere and OBS loses the head (tracking, the dock's
// head line, the X70 Head window). The plugin finds it again by itself, two ways:
//  1. It asks for the head's name, x70head.local, itself (one multicast DNS question). Windows can look up .local
//     names since Windows 10 but does not on every PC, so the plugin does not leave it to Windows.
//  2. If nobody answers that, it asks every address of the PC's own network (the 254 around its own address) for
//     the head's status page, many at once: a few seconds. Only the head answers /s with its status.
// Every answer is checked: an address is taken only if its /s is the head's status. No OBS or Qt here:
// tests/test-x70-head-find.cpp.

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace x70head {

// The head's own /s answer, told apart from any other device's web page.
bool looks_like_head(const std::string &body);

// Multicast DNS, the A record of name (e.g. "x70head.local"): the question, and the address in an answer to it.
std::vector<uint8_t> mdns_question(const std::string &name);
bool mdns_answer(const uint8_t *p, size_t n, const std::string &name, std::string &ip);
// Asks the network; "" when nobody answered within timeout_ms. stop (may be null): give up at once when it is set.
std::string mdns_lookup(const std::string &name, int timeout_ms, const std::atomic<bool> *stop = nullptr);

// This PC's own IPv4 address on the network that leads out (the one the head's router sees), "" without one.
std::string own_address();

// Asks every address of own's /24 (1 to 254, own included) on port for the head's status, 48 at a time. The first
// that is the head, or "". wait_ms: how long a batch waits for connections.
std::string scan_for_head(const std::string &own, int port, int wait_ms, const std::atomic<bool> *stop = nullptr);

// Both, in order. how says which found it (for the dock's words and the log). "" when the head was not found.
std::string find_head(std::string &how, const std::atomic<bool> *stop = nullptr);

// When to look, and what came of it: one per dock. tick() is called a few times a second (UI thread); the search runs
// on a thread of its own, at most one in OBS at a time, and stops within a moment when the finder goes (OBS closing).
//  - It looks when the head has not answered at the address in use for 10 s (at once with no address), but only if
//    that address may be replaced: empty, a name (x70head.local), or the address the head was last seen at. An
//    address typed for another camera is never touched.
//  - Not found: it looks again after 30 s, 1, 2, 5 and then every 10 minutes, while the head stays away.
//  - Found somewhere else: take() gives the address once; the dock puts it in the filter's settings.
class head_finder {
public:
	using search_fn = std::function<std::string(std::string &how, const std::atomic<bool> *stop)>;
	explicit head_finder(search_fn search = find_head);
	~head_finder();
	head_finder(const head_finder &) = delete;
	head_finder &operator=(const head_finder &) = delete;

	// address in use; whether the head answers there (or is busy restarting for an update); may it be replaced
	void tick(double now, const std::string &address, bool answering, bool replaceable);
	void find_now();                                   // someone asked: look at the next tick, whatever the wait
	bool searching() const;                            // a search of this finder is running
	double next_in(double now) const;                  // s until the next search, -1 none planned
	int failed() const { return failed_; }             // searches that found nothing since the head was last seen
	bool take(std::string &address, std::string &how); // a head found at another address: once

private:
	struct shared;
	std::shared_ptr<shared> sh_;
	search_fn search_;
	std::thread th_;
	std::string addr_;
	bool have_addr_ = false;
	double away_since_ = -1.0, next_ = -1.0;
	int failed_ = 0;
	bool now_asked_ = false;
	std::string take_addr_, take_how_;
	void start(double now);
	void collect(double now);
};

} // namespace x70head
