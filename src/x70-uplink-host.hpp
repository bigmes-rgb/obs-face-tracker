#pragma once
// The log uplink inside OBS (x70-uplink.hpp has the sender itself): one for the whole of OBS, on its own thread,
// with the system's curl doing the requests. Off until switched on in the X70 Head window. Nobody types a key: this
// PC makes its own, and the server's owner accepts the PC there by the code the window shows.

#include <string>
#include <vector>

namespace x70uplink {

struct view
{
	bool on = false;
	std::string url, device;
	std::string line; // what it is doing, for the window
	int level = 0;    // 0 off, 1 fine, 2 attention, 3 not working
};

view host_view();
// OBS is live and the logs are being sent. Cheap: asked every video frame.
bool host_service();
void host_save(bool on, const std::string &url, const std::string &device);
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
