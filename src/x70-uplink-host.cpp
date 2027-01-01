#include "x70-uplink-host.hpp"
#include "x70-uplink.hpp"
#include "x70-head-link.hpp"
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/pipe.h>
#include <util/platform.h>
#include <util/threading.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <mutex>
#include <thread>
#ifndef _WIN32
#include <unistd.h>
#endif

// The owner's server, when the build was given one (CMake X70_UPLINK_URL): then switching it on is all there is to do.
#ifndef X70_UPLINK_URL
#define X70_UPLINK_URL ""
#endif
// (the build must hand the address over whole: "https://..." or nothing)
static_assert(sizeof(X70_UPLINK_URL) == 1 ||
		      (sizeof(X70_UPLINK_URL) > 12 && X70_UPLINK_URL[0] == 'h' && X70_UPLINK_URL[4] == 's' &&
		       X70_UPLINK_URL[5] == ':' && X70_UPLINK_URL[6] == '/' && X70_UPLINK_URL[7] == '/'),
	      "X70_UPLINK_URL must be an https:// address");

namespace x70uplink {
namespace {

std::string curl_path()
{
#ifdef _WIN32
	const char *root = getenv("SystemRoot");
	return std::string(root ? root : "C:\\Windows") + "\\System32\\curl.exe";
#else
	return "curl";
#endif
}

// One request with the system's curl. The key is in header_file, so it is never on a command line. A request that
// stalls ends by itself, so closing OBS never waits for long.
int curl_post(const std::string &url, const std::string &header_file, const std::string &body_file, std::string &reply)
{
	reply.clear();
	const std::string hdr = "@" + header_file, body = "@" + body_file;
	const char *args[] = {"-sS",
			      "--connect-timeout",
			      "6",
			      "--max-time",
			      "25",
			      "--speed-limit",
			      "2000",
			      "--speed-time",
			      "8",
			      "-X",
			      "POST",
			      "-H",
			      hdr.c_str(),
			      "-H",
			      "Content-Type: application/octet-stream",
			      "-H",
			      "Expect:",
			      "--data-binary",
			      body.c_str(),
			      "-w",
			      "\n%{http_code}",
			      url.c_str()};
	os_process_args_t *a = os_process_args_create(curl_path().c_str());
	for (const char *s : args)
		os_process_args_add_arg(a, s);
	os_process_pipe_t *p = os_process_pipe_create2(a, "r");
	os_process_args_destroy(a);
	if (!p)
		return 0;
	std::string out;
	uint8_t buf[4096];
	size_t n;
	while ((n = os_process_pipe_read(p, buf, sizeof buf)) > 0 && out.size() < (1u << 20))
		out.append((const char *)buf, n);
	os_process_pipe_destroy(p);
	const size_t nl = out.rfind('\n');
	if (nl == std::string::npos)
		return 0;
	reply = out.substr(0, nl);
	return atoi(out.c_str() + nl + 1);
}

std::string pc_name()
{
#ifdef _WIN32
	const char *n = getenv("COMPUTERNAME");
	return n ? n : "";
#else
	char n[128] = "";
	gethostname(n, sizeof n - 1);
	return n;
#endif
}

struct host
{
	std::string dir;
	engine *e = nullptr;
	std::thread th;
	std::mutex m;
	std::condition_variable cv;
	bool stop = false;
	std::atomic<bool> service{false}; // OBS is live and the logs are being sent
	std::string head;                 // the head's address
	std::string head_report;          // a report is wanted, and why ("" no)
};
host *h = nullptr;

const double HEAD_REPORT_EVERY_S = 120.0;

// The head's own report, kept next to the settings and sent like any other file. Asked for when a service begins
// or ends, when a shake test finishes, and every 2 minutes while OBS is not live; never in between during a service,
// so the head gets no extra work while it follows.
void write_head_report(const std::string &addr, const std::string &why)
{
	std::string diag, log, err;
	const bool d = x70head::http(addr, "GET", "/diag", "", diag, err, 2500) == 200;
	const bool l = x70head::http(addr, "GET", "/log", "", log, err, 2500) == 200;
	if (!d && !l)
		return;
	char day[16] = "", at[32] = "";
	const time_t now = time(nullptr);
	if (const struct tm *t = localtime(&now)) {
		strftime(day, sizeof day, "%Y-%m-%d", t);
		strftime(at, sizeof at, "%Y-%m-%d %H:%M:%S", t);
	}
	const std::string dir = h->dir + "/head";
	os_mkdirs(dir.c_str());
	const std::string path = dir + "/head-report " + day + ".txt";
	const std::string text = std::string("==== ") + at + "  " + why + " ====\n[why it moves]\n" + diag +
				 "\n[recent events]\n" + log + "\n\n";
	FILE *f = os_fopen(path.c_str(), "ab");
	if (!f)
		return;
	fwrite(text.data(), 1, text.size(), f);
	fclose(f);
}

void run()
{
	os_set_thread_name("x70-uplink");
	const auto t0 = std::chrono::steady_clock::now();
	std::unique_lock<std::mutex> lk(h->m);
	while (!h->stop) {
		std::string addr, why;
		std::swap(why, h->head_report);
		addr = h->head;
		lk.unlock();
		const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
		// Besides the start and the end of a service: every 2 minutes while OBS is neither streaming nor recording
		// (setting up, testing), so what the head saw is on the server without anyone copying it. Never while live.
		static double last_report = -1e9;
		if (why.empty() && now - last_report >= HEAD_REPORT_EVERY_S && !obs_frontend_streaming_active() &&
		    !obs_frontend_recording_active())
			why = "every 2 minutes while OBS is not live";
		if (!why.empty() && !addr.empty() && h->e->get().on) {
			write_head_report(addr, why);
			last_report = now;
		}
		h->service = h->e->get().on && (obs_frontend_streaming_active() || obs_frontend_recording_active());
		const double wait = h->e->step(now);
		lk.lock();
		h->cv.wait_for(lk, std::chrono::duration<double>(wait),
			       []() { return h->stop || !h->head_report.empty(); });
	}
}

void on_frontend(enum obs_frontend_event ev, void *)
{
	if (!h)
		return;
	const char *what = nullptr;
	switch (ev) {
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
		what = "streaming began";
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
		what = "streaming ended";
		break;
	case OBS_FRONTEND_EVENT_RECORDING_STARTED:
		what = "recording began";
		break;
	case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
		what = "recording ended";
		break;
	default:
		return;
	}
	h->e->set_live(obs_frontend_streaming_active() || obs_frontend_recording_active());
	host_event("service", what);
	host_head_report(what);
}

} // namespace

bool host_service()
{
	return h && h->service;
}

view host_view()
{
	view v;
	if (!h)
		return v;
	const settings s = h->e->get();
	v.on = s.on;
	v.url = s.url;
	v.device = s.device;
	v.line = h->e->status(v.level);
	return v;
}

void host_save(bool on, const std::string &url, const std::string &device)
{
	if (!h)
		return;
	settings s;
	s.on = on;
	s.url = url;
	s.device = device;
	h->e->set(s);
	blog(LOG_INFO, "[x70-uplink] %s", on ? "on" : "off");
	h->cv.notify_all();
}

void host_watch(const std::string &dir, const std::vector<std::string> &endings, const std::string &prefix)
{
	if (h)
		h->e->watch(dir, endings, prefix);
}

void host_event(const std::string &kind, const std::string &text)
{
	if (h)
		h->e->event(kind, text);
}

void host_head(const std::string &address)
{
	if (!h)
		return;
	std::lock_guard<std::mutex> lk(h->m);
	h->head = address;
}

void host_head_report(const std::string &why)
{
	if (!h)
		return;
	{
		std::lock_guard<std::mutex> lk(h->m);
		h->head_report = why;
	}
	h->cv.notify_all();
}

} // namespace x70uplink

using namespace x70uplink;

void x70_uplink_start(void)
{
	if (h)
		return;
	char *cfg = obs_module_config_path("");
	if (!cfg)
		return;
	std::string dir = cfg;
	bfree(cfg);
	while (!dir.empty() && (dir.back() == '/' || dir.back() == '\\'))
		dir.pop_back();
	os_mkdirs(dir.c_str());
	h = new host;
	h->dir = dir;
	h->e = new engine(dir, curl_post);
	settings s = h->e->get();
	if (s.device.empty() || s.url.empty()) { // never set: this PC's own name, and the address this build came with
		if (s.device.empty())
			s.device = pc_name();
		if (s.url.empty())
			s.url = X70_UPLINK_URL;
		s.key.clear();
		h->e->set(s);
	}
	// OBS's own log, and the head's report (the filter adds its recordings and session logs)
	char *logs = os_get_config_path_ptr("obs-studio/logs");
	if (logs) {
		h->e->watch(logs, {".txt"}, "obs-log ");
		bfree(logs);
	}
	h->e->watch(dir + "/head", {".txt"});
	obs_frontend_add_event_callback(on_frontend, nullptr);
	h->th = std::thread(run);
}

void x70_uplink_shutdown(void)
{
	if (!h)
		return;
	obs_frontend_remove_event_callback(on_frontend, nullptr);
	{
		std::lock_guard<std::mutex> lk(h->m);
		h->stop = true;
	}
	h->cv.notify_all();
	if (h->th.joinable())
		h->th.join();
	delete h->e;
	delete h;
	h = nullptr;
}
