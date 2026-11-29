#include "x70-update.hpp"
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>
#include <obs-module.h>
#include <util/pipe.h>
#include <util/platform.h>
#include "sha256.hpp"
#include "x70-brain-host.hpp"

#ifndef X70_UPDATE_REPO
#define X70_UPDATE_REPO "bigmes-rgb/obs-face-tracker"
#endif

namespace x70update {

namespace {
std::mutex mtx;
std::string last; // what the last check found
std::thread worker;
std::atomic<bool> running{false};

void say(const std::string &s)
{
	{
		std::lock_guard<std::mutex> lk(mtx);
		last = s;
	}
	blog(LOG_INFO, "[face-tracker] tracking update: %s", s.c_str());
}

std::string curl_path()
{
#ifdef _WIN32
	const char *root = getenv("SystemRoot");
	return std::string(root ? root : "C:\\Windows") + "\\System32\\curl.exe";
#elif defined(__APPLE__)
	return "/usr/bin/curl";
#else
	return "curl";
#endif
}

// Run curl with these arguments; its output in 'out'. True when it succeeded.
bool curl(const std::vector<std::string> &args, std::string &out)
{
	out.clear();
	os_process_args_t *a = os_process_args_create(curl_path().c_str());
	for (const auto &s : args)
		os_process_args_add_arg(a, s.c_str());
	os_process_pipe_t *p = os_process_pipe_create2(a, "r");
	os_process_args_destroy(a);
	if (!p)
		return false;
	uint8_t buf[4096];
	size_t n;
	while ((n = os_process_pipe_read(p, buf, sizeof buf)) > 0)
		out.append((const char *)buf, n);
	return os_process_pipe_destroy(p) == 0;
}

// A file of this plugin's own releases, nothing else.
bool url_ok(const std::string &u)
{
	const std::string prefix = "https://github.com/" X70_UPDATE_REPO "/releases/download/";
	if (u.compare(0, prefix.size(), prefix) != 0)
		return false;
	for (char c : u)
		if (!(isalnum((unsigned char)c) || strchr("/:._-", c)))
			return false;
	return true;
}

void run()
{
	const x70brain::module *now = x70brain::current();
	say(std::string("checking for a newer tracking version (in use: ") + now->name + ")...");
	std::string json;
	if (!curl({"-fsSL", "--max-time", "20", "-H", "Accept: application/vnd.github+json", "-H",
		   "User-Agent: obs-face-tracker-x70",
		   "https://api.github.com/repos/" X70_UPDATE_REPO "/releases/latest"},
		  json)) {
		say("could not reach GitHub (no internet, or curl is missing). Tracking goes on unchanged.");
		return;
	}
	obs_data_t *d = obs_data_create_from_json(json.c_str());
	if (!d) {
		say("GitHub's answer could not be read. Tracking goes on unchanged.");
		return;
	}
	const std::string tag = obs_data_get_string(d, "tag_name");
	char tail[64];
	snprintf(tail, sizeof tail, "-%s-abi%d%s", x70brain::platform_name(), X70_BRAIN_ABI,
		 x70brain::library_suffix());
	char other_tail[48];
	snprintf(other_tail, sizeof other_tail, "-%s-abi", x70brain::platform_name());
	std::string name, url, digest;
	bool other_abi = false;
	obs_data_array_t *assets = obs_data_get_array(d, "assets");
	const size_t n = assets ? obs_data_array_count(assets) : 0;
	for (size_t i = 0; i < n; i++) {
		obs_data_t *a = obs_data_array_item(assets, i);
		const std::string nm = obs_data_get_string(a, "name");
		if (nm.rfind("x70-brain-", 0) == 0 && nm.size() > strlen(tail) &&
		    nm.compare(nm.size() - strlen(tail), strlen(tail), tail) == 0) {
			name = nm;
			url = obs_data_get_string(a, "browser_download_url");
			digest = obs_data_get_string(a, "digest");
		} else if (nm.rfind("x70-brain-", 0) == 0 && nm.find(other_tail) != std::string::npos) {
			other_abi = true;
		}
		obs_data_release(a);
	}
	obs_data_array_release(assets);
	obs_data_release(d);
	if (name.empty()) {
		say(other_abi ? "the newest release (" + tag +
					") needs the full installer and an OBS restart. Tracking goes on unchanged."
			      : "the newest release (" + tag + ") has no tracking update for this computer.");
		return;
	}
	const int build = atoi(name.c_str() + strlen("x70-brain-"));
	if (build <= now->build) {
		say(std::string("up to date (") + now->name + ").");
		return;
	}
	if (!url_ok(url) || digest.rfind("sha256:", 0) != 0) {
		say("the update's address or checksum is not what it should be; not used.");
		return;
	}
	const std::string dir = x70brain::library_dir();
	os_mkdirs(dir.c_str());
	const std::string final_path = dir + "/" + x70brain::library_name(build);
	const std::string part = final_path + ".part";
	say("downloading build " + std::to_string(build) + "...");
	std::string ignored;
	if (!curl({"-fsSL", "--max-time", "300", "-o", part, url}, ignored)) {
		os_unlink(part.c_str());
		say("the download failed. Tracking goes on unchanged.");
		return;
	}
	if (sha256::of_file(part) != digest.substr(7)) {
		os_unlink(part.c_str());
		say("the download did not match its checksum; not used. Tracking goes on unchanged.");
		return;
	}
	if (os_file_exists(final_path.c_str()))
		os_unlink(final_path.c_str());
	if (os_rename(part.c_str(), final_path.c_str()) != 0) {
		os_unlink(part.c_str());
		say("the update could not be stored. Tracking goes on unchanged.");
		return;
	}
	std::string msg;
	if (x70brain::load_library(final_path, msg))
		say("switched to build " + std::to_string(build) +
		    " while running. Tracking picks the presenter up again at its next look.");
	else
		say(msg);
}
} // namespace

void start()
{
	bool expected = false;
	if (!running.compare_exchange_strong(expected, true))
		return;
	if (worker.joinable())
		worker.join();
	worker = std::thread([]() {
		run();
		running = false;
	});
}

bool busy()
{
	return running;
}

std::string status_line()
{
	const x70brain::module *m = x70brain::current();
	std::string s = std::string("Tracking ") + m->name + (m == x70brain::builtin() ? " (built in)" : " (updated)");
	std::lock_guard<std::mutex> lk(mtx);
	if (!last.empty())
		s += ": " + last;
	return s;
}

void shutdown()
{
	if (worker.joinable())
		worker.join();
}

} // namespace x70update

extern "C" void x70_update_shutdown(void)
{
	x70update::shutdown();
}
