#pragma once
// The log uplink inside OBS (x70-uplink.hpp has the sender itself): one for the whole of OBS, on its own thread,
// with the system's curl doing the requests. Off until an address and a key are typed into the X70 Head window.

#include <string>
#include <vector>

namespace x70uplink {

struct view
{
	bool on = false;
	std::string url, device;
	bool has_key = false;
	std::string line; // what it is doing, for the window
	int level = 0;    // 0 off, 1 fine, 2 attention, 3 not working
};

view host_view();
// An empty key keeps the one stored.
void host_save(bool on, const std::string &url, const std::string &key, const std::string &device);
void host_watch(const std::string &dir, const std::vector<std::string> &endings, const std::string &prefix = "");
void host_event(const std::string &kind, const std::string &text);
// The head's address ("" none): a copy of its own report is kept when a service begins and ends, and sent too.
void host_head(const std::string &address);
void host_head_report(const std::string &why);

} // namespace x70uplink

extern "C" {
void x70_uplink_start(void);
void x70_uplink_shutdown(void);
}
