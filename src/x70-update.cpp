#include "x70-update.hpp"
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <thread>
#include <vector>
#include <obs-module.h>
#include <util/pipe.h>
#include <util/platform.h>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <unistd.h>
#endif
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
std::atomic<int> newer{0}; // available()
facts state;               // for the dock's words (x70-update-words.hpp); under mtx
std::string installer;     // the plugin's installer that runs when OBS closes, "" none; under mtx
std::string installer_sum; // its checksum, looked at again before it runs; under mtx

void now_at(step at, int target = 0, const char *problem = "")
{
	std::lock_guard<std::mutex> lk(mtx);
	state.at = at;
	state.target = target;
	state.problem = problem;
	if (at == step::updated) {
		const time_t t = time(nullptr);
		struct tm lt = {};
#ifdef _WIN32
		localtime_s(&lt, &t);
#else
		localtime_r(&t, &lt);
#endif
		char c[16];
		snprintf(c, sizeof c, "%d:%02d %s", lt.tm_hour % 12 ? lt.tm_hour % 12 : 12, lt.tm_min,
			 lt.tm_hour < 12 ? "AM" : "PM");
		state.clock = c;
	}
}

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

// A transfer that stalls (poor Wi-Fi) ends within about 15 s, so closing OBS during a check never waits for long.
const std::vector<std::string> stall_limits = {"--connect-timeout", "10", "--speed-limit", "1000",
					       "--speed-time",      "15"};

std::vector<std::string> with_stall_limits(std::vector<std::string> args)
{
	args.insert(args.begin(), stall_limits.begin(), stall_limits.end());
	return args;
}

const char *installer_name = "FaceTracker-X70-for-OBS-33.exe";

void own_at(part p, int target)
{
	std::lock_guard<std::mutex> lk(mtx);
	state.own = p;
	state.own_target = target;
}

// The newest release's installer, fetched and checked as the tracking is.
void fetch_installer()
{
	const auto fail = [](const char *why) {
		own_at(part::problem, 0);
		blog(LOG_WARNING, "[face-tracker] plugin installer: %s", why);
	};
	own_at(part::loading, x70brain::current()->build);
	std::string json;
	if (!curl(with_stall_limits({"-fsSL", "--max-time", "20", "-H", "Accept: application/vnd.github+json", "-H",
				     "User-Agent: obs-face-tracker-x70",
				     "https://api.github.com/repos/" X70_UPDATE_REPO "/releases/latest"}),
		  json))
		return fail("could not reach GitHub");
	obs_data_t *d = obs_data_create_from_json(json.c_str());
	if (!d)
		return fail("GitHub's answer could not be read");
	const std::string tag = obs_data_get_string(d, "tag_name");
	const int build = tag.rfind("x70-", 0) == 0 ? atoi(tag.c_str() + 4) : 0;
	{
		std::lock_guard<std::mutex> lk(mtx);
		state.latest = build;
	}
	std::string url, digest;
	obs_data_array_t *assets = obs_data_get_array(d, "assets");
	const size_t n = assets ? obs_data_array_count(assets) : 0;
	for (size_t i = 0; i < n; i++) {
		obs_data_t *a = obs_data_array_item(assets, i);
		if (std::string(obs_data_get_string(a, "name")) == installer_name) {
			url = obs_data_get_string(a, "browser_download_url");
			digest = obs_data_get_string(a, "digest");
		}
		obs_data_release(a);
	}
	obs_data_array_release(assets);
	obs_data_release(d);
	if (build <= x70brain::builtin()->build)
		return own_at(part::none, 0); // nothing newer
	if (!url_ok(url) || digest.rfind("sha256:", 0) != 0)
		return fail("no installer with a checksum in the newest release");
	own_at(part::loading, build);
	const std::string dir = x70brain::library_dir();
	os_mkdirs(dir.c_str());
	const std::string path = dir + "/plugin-installer.exe", part_path = path + ".part";
	std::string ignored;
	if (!curl(with_stall_limits({"-fsSL", "--max-time", "900", "-o", part_path, url}), ignored)) {
		os_unlink(part_path.c_str());
		return fail("the download failed");
	}
	if (sha256::of_file(part_path) != digest.substr(7)) {
		os_unlink(part_path.c_str());
		return fail("the download did not match its checksum; not used");
	}
	if (os_file_exists(path.c_str()))
		os_unlink(path.c_str());
	if (os_rename(part_path.c_str(), path.c_str()) != 0) {
		os_unlink(part_path.c_str());
		return fail("it could not be stored");
	}
	{
		std::lock_guard<std::mutex> lk(mtx);
		installer = path;
		installer_sum = digest.substr(7);
	}
	own_at(part::armed, build);
	blog(LOG_INFO, "[face-tracker] plugin installer: build %d is here and runs when OBS closes", build);
}

void run(what w)
{
	const x70brain::module *now = x70brain::current();
	newer = 0;
	now_at(step::checking);
	say(std::string("checking for a newer tracking build (in use: ") + now->name + ")...");
	std::string json;
	if (!curl(with_stall_limits({"-fsSL", "--max-time", "20", "-H", "Accept: application/vnd.github+json", "-H",
				     "User-Agent: obs-face-tracker-x70",
				     "https://api.github.com/repos/" X70_UPDATE_REPO "/releases/latest"}),
		  json)) {
		now_at(step::problem, 0, "no internet");
		say("could not reach GitHub (no internet, or curl is missing). Tracking goes on unchanged.");
		return;
	}
	obs_data_t *d = obs_data_create_from_json(json.c_str());
	if (!d) {
		now_at(step::problem, 0, "GitHub did not answer properly");
		say("GitHub's answer could not be read. Tracking goes on unchanged.");
		return;
	}
	const std::string tag = obs_data_get_string(d, "tag_name");
	{
		std::lock_guard<std::mutex> lk(mtx);
		state.latest = tag.rfind("x70-", 0) == 0 ? atoi(tag.c_str() + 4) : 0;
	}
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
		now_at(step::problem, 0, other_abi ? "this one needs the installer" : "nothing for this computer");
		say(other_abi ? "the newest release (" + tag +
					") needs the full installer and an OBS restart. Tracking goes on unchanged."
			      : "the newest release (" + tag + ") has no tracking update for this computer.");
		return;
	}
	const int build = atoi(name.c_str() + strlen("x70-brain-"));
	if (build <= now->build) {
		now_at(step::newest);
		say(std::string("up to date (") + now->name + ").");
		return;
	}
	if (!url_ok(url) || digest.rfind("sha256:", 0) != 0) {
		now_at(step::problem, 0, "the file is not what it should be");
		say("the update's address or checksum is not what it should be; not used.");
		return;
	}
	const std::string b = std::to_string(build);
	const bool not_closed_cleanly = x70brain::left_running(build);
	if (w == what::check_only && not_closed_cleanly) {
		// live, and this is the build OBS did not close cleanly with: say so, so nobody tries it on air unawares
		newer = build;
		now_at(step::ready, build);
		say("tracking build " + b +
		    " is available, but OBS did not close cleanly the last time it ran with it. It is not switched to "
		    "while OBS is streaming or recording; best try it again after the service (Update tracking).");
		return;
	}
	if (w == what::check_only) {
		newer = build;
		now_at(step::ready, build);
		say("tracking build " + b +
		    " is available. It is not switched to while OBS is streaming or recording: press Update tracking to "
		    "switch now (tracking pauses for a moment).");
		return;
	}
	if (w == what::switch_newer && not_closed_cleanly) {
		newer = build;
		now_at(step::ready, build);
		say("tracking build " + b +
		    " is available, but OBS did not close cleanly the last time it ran with it, so it is not switched to "
		    "by itself. Press Update tracking to try it again.");
		return;
	}
	const std::string dir = x70brain::library_dir();
	os_mkdirs(dir.c_str());
	const std::string final_path = dir + "/" + x70brain::library_name(build);
	const std::string part = final_path + ".part";
	now_at(step::loading, build);
	say("downloading tracking build " + b + "...");
	std::string ignored;
	if (!curl(with_stall_limits({"-fsSL", "--max-time", "300", "-o", part, url}), ignored)) {
		os_unlink(part.c_str());
		now_at(step::problem, 0, "the download failed");
		say("the download failed. Tracking goes on unchanged.");
		return;
	}
	if (sha256::of_file(part) != digest.substr(7)) {
		os_unlink(part.c_str());
		now_at(step::problem, 0, "the download was damaged");
		say("the download did not match its checksum; not used. Tracking goes on unchanged.");
		return;
	}
	if (os_file_exists(final_path.c_str()))
		os_unlink(final_path.c_str());
	if (os_rename(part.c_str(), final_path.c_str()) != 0) {
		os_unlink(part.c_str());
		now_at(step::problem, 0, "it could not be stored");
		say("the update could not be stored. Tracking goes on unchanged.");
		return;
	}
	std::string msg;
	if (!x70brain::load_build(build, msg)) {
		now_at(step::problem, 0, "it could not be started");
		say(msg);
		return;
	}
	now_at(step::updated);
	const x70brain::module *own = x70brain::builtin();
	std::string done = "switched the tracking to build " + b +
			   " while running; it picks the presenter up again at its next look.";
	if (build > own->build)
		done += std::string(" The plugin itself (camera link, dock, detector) is still ") + own->name +
			": close OBS after the service and run the plugin installer to bring those to build " + b + ".";
	say(done);
}
} // namespace

void start(what w)
{
	bool expected = false;
	if (!running.compare_exchange_strong(expected, true))
		return;
	if (worker.joinable())
		worker.join();
	worker = std::thread([w]() {
		run(w);
		running = false;
	});
}

void plugin_button()
{
	{
		std::lock_guard<std::mutex> lk(mtx);
		if (!installer.empty()) { // it waits: not after all
			installer.clear();
			state.own = part::none;
			blog(LOG_INFO, "[face-tracker] plugin installer: cancelled");
			return;
		}
	}
	bool expected = false;
	if (!running.compare_exchange_strong(expected, true))
		return;
	if (worker.joinable())
		worker.join();
	worker = std::thread([]() {
		fetch_installer();
		running = false;
	});
}

void run_installer()
{
	std::string path, sum;
	{
		std::lock_guard<std::mutex> lk(mtx);
		path.swap(installer);
		sum = installer_sum;
	}
	if (path.empty())
		return;
	if (sha256::of_file(path) != sum) {
		blog(LOG_WARNING, "[face-tracker] plugin installer: changed since it was fetched; not used");
		return;
	}
#ifdef _WIN32
	char args[96];
	// a window with its progress, no questions; it waits for this OBS to be gone first
	snprintf(args, sizeof args, "/SILENT /SUPPRESSMSGBOXES /NORESTART /WAITPID=%lu", GetCurrentProcessId());
	for (char &c : path)
		if (c == '/')
			c = '\\';
	wchar_t *wpath = nullptr;
	os_utf8_to_wcs_ptr(path.c_str(), 0, &wpath);
	wchar_t wargs[96];
	size_t i = 0;
	for (; args[i]; i++)
		wargs[i] = (wchar_t)args[i];
	wargs[i] = 0;
	SHELLEXECUTEINFOW e = {};
	e.cbSize = sizeof e;
	e.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
	e.lpVerb = L"runas"; // Windows asks for permission: the plugin's folder belongs to all users
	e.lpFile = wpath;
	e.lpParameters = wargs;
	e.nShow = SW_SHOWNORMAL;
	const bool ok = wpath && ShellExecuteExW(&e);
	blog(ok ? LOG_INFO : LOG_WARNING, "[face-tracker] plugin installer: %s",
	     ok ? "started, OBS is closing" : "not started (permission not given?); the plugin stays as it is");
	bfree(wpath);
#else
	// (tests: a stand-in installer that notes how it was started)
	const std::string cmd = "'" + path + "' /SILENT /SUPPRESSMSGBOXES /NORESTART /WAITPID=" +
				std::to_string((long)getpid());
	if (system(cmd.c_str()) != 0)
		blog(LOG_WARNING, "[face-tracker] plugin installer: not started");
#endif
}

bool busy()
{
	return running;
}

int available()
{
	const int b = newer;
	return b > x70brain::current()->build ? b : 0;
}

bool available_not_closed_cleanly()
{
	const int b = available();
	return b > 0 && x70brain::left_running(b);
}

words current_words()
{
	facts f;
	{
		std::lock_guard<std::mutex> lk(mtx);
		f = state;
	}
	f.tracking = x70brain::current()->build;
	f.plugin = x70brain::builtin()->build;
	f.skipped = !x70brain::start_note().empty();
	return say_it(f);
}

std::string status_line()
{
	const x70brain::module *m = x70brain::current();
	const x70brain::module *own = x70brain::builtin();
	std::string s = std::string("Plugin ") + own->name + " \xc2\xb7 tracking " + m->name +
			(m == own ? " (built in)" : " (downloaded)");
	std::string why;
	{
		std::lock_guard<std::mutex> lk(mtx);
		why = last;
	}
	if (why.empty())
		why = x70brain::start_note();
	if (why.empty() && m != own && m->build > own->build)
		why = std::string("the camera link, dock and detector are still ") + own->name +
		      " (the plugin installer brings them to " + m->name + ").";
	if (!why.empty())
		s += ": " + why;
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

extern "C" void x70_update_run_installer(void)
{
	x70update::run_installer();
}

// The plugin's own build (the release's x70-<build>), for the OBS log at start.
extern "C" int x70_plugin_build(void)
{
	return x70brain::builtin()->build;
}
