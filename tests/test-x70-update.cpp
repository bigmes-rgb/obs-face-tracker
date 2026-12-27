// The tracking update path without OBS or the internet (src/x70-update.cpp, src/x70-brain-host.cpp): a stand-in curl
// on PATH answers as GitHub does for a release with tracking build 102, and hands out a real build-102 library. The
// plugin's own tracking is build 100 (built with -DX70_BUILD=100).
//
//   test-x70-update <work folder> <x70-brain-102 library>
//
// Each case runs in its own process, as each OBS start does. Checked:
//  - the status line names the plugin's build and the tracking build ("Plugin build 100 · tracking build 102");
//  - at start, the newest downloaded build is used, with a 'running-102' file while it runs, gone after a clean
//    unload; and a start after OBS did not close cleanly with build 102 uses the plugin's own tracking and says why;
//  - a check while OBS is live only says what is there; "Check for updates" does not go back by itself to a build OBS
//    did not close cleanly with; a switch a person asks for does, and then says the plugin itself is still build 100
//    and needs the installer; a download that does not match its checksum is not used;
//  - every curl call has the limits that end a stalled transfer within about 15 s.
// Exit code = number of failed checks.
#include "../src/sha256.hpp"
#include "../src/x70-brain-host.hpp"
#include "../src/x70-update.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

#ifndef X70_UPDATE_REPO
#error "build with the same -DX70_UPDATE_REPO as src/x70-update.cpp"
#endif

static int failures = 0;
static void check(bool ok, const char *what, const std::string &got)
{
	printf("  [%s] %-66s %s\n", ok ? " ok " : "FAIL", what, got.c_str());
	if (!ok)
		failures++;
}

static bool has(const std::string &s, const char *what)
{
	return s.find(what) != std::string::npos;
}

static bool exists(const std::string &path)
{
	return access(path.c_str(), F_OK) == 0;
}

static std::string read_file(const std::string &path)
{
	std::string s;
	if (FILE *f = fopen(path.c_str(), "rb")) {
		char b[4096];
		size_t n;
		while ((n = fread(b, 1, sizeof b, f)) > 0)
			s.append(b, n);
		fclose(f);
	}
	return s;
}

static void write_file(const std::string &path, const std::string &text)
{
	if (FILE *f = fopen(path.c_str(), "wb")) {
		fwrite(text.data(), 1, text.size(), f);
		fclose(f);
	}
}

// the short line in the dock and the window: the result first, the plugin's own part on its own line
static void check_words(const char *line, int level, const char *plugin)
{
	const x70update::words w = x70update::current_words();
	const std::string start = line;
	check(w.line.compare(0, start.size(), start) == 0 && w.level == level && w.line.size() < 45,
	      "the dock's line: the result, first and short", w.line);
	check(plugin[0] ? w.plugin.find(plugin) == 0 : w.plugin.empty(), "the plugin's own part, on its own line",
	      w.plugin.empty() ? "(none)" : w.plugin);
}

static std::string work, lib102, abi_tail;

static std::string lib_name(int build)
{
	return "x70-brain-" + std::to_string(build) + abi_tail;
}

// a fresh brains folder for one case, as X70_BRAIN_DIR
static std::string brains(const char *name)
{
	const std::string d = work + "/" + name;
	mkdir(d.c_str(), 0755);
	setenv("X70_BRAIN_DIR", d.c_str(), 1);
	return d;
}

static void copy_lib(const std::string &dir)
{
	write_file(dir + "/" + lib_name(102), read_file(lib102));
}

// GitHub's answer for the newest release; 'digest' as GitHub gives it ("sha256:<hex>")
static void release(const std::string &digest)
{
	const std::string base = "https://github.com/" X70_UPDATE_REPO "/releases/download/x70-102/";
	write_file(work + "/release.json",
		   "{\"tag_name\": \"x70-102\", \"name\": \"Build 102\", \"draft\": false, \"assets\": [\n"
		   "  {\"name\": \"FaceTracker-X70-Setup.exe\", \"size\": 1234, \"browser_download_url\": \"" +
			   base + "FaceTracker-X70-Setup.exe\", \"digest\": \"sha256:00\"},\n  {\"name\": \"" +
			   lib_name(102) + "\", \"size\": 5678, \"browser_download_url\": \"" + base + lib_name(102) +
			   "\", \"digest\": \"" + digest + "\"}\n]}\n");
}

static void wait_done()
{
	for (int i = 0; i < 400 && x70update::busy(); i++)
		std::this_thread::sleep_for(std::chrono::milliseconds(25));
}

static std::string curl_calls()
{
	return read_file(work + "/curl.log");
}

// each case in its own process (a fresh plugin, as at an OBS start); the exit code is its failed checks
template<class F> static void run_case(const char *title, F f)
{
	printf("== %s\n", title);
	fflush(stdout);
	unlink((work + "/curl.log").c_str());
	const pid_t pid = fork();
	if (pid == 0) {
		failures = 0;
		f();
		fflush(stdout);
		_exit(failures);
	}
	int st = 0;
	waitpid(pid, &st, 0);
	const int n = WIFEXITED(st) ? WEXITSTATUS(st) : 1;
	if (!WIFEXITED(st))
		printf("  [FAIL] the case ended abnormally\n");
	failures += n;
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: test-x70-update <work folder> <x70-brain-102 library>\n");
		return 2;
	}
	work = argv[1];
	lib102 = argv[2];
	mkdir(work.c_str(), 0755);
	abi_tail = x70brain::library_name(0).substr(strlen("x70-brain-0"));
	const std::string hex = sha256::of_file(lib102);
	check(hex.size() == 64, "the build-102 library can be read", lib102);

	// the stand-in curl: notes its arguments, answers the release question, hands out the library for a download
	const std::string bin = work + "/bin";
	mkdir(bin.c_str(), 0755);
	write_file(bin + "/curl", "#!/bin/sh\n"
				  "echo \"$*\" >> \"$FAKE_DIR/curl.log\"\n"
				  "out=\"\"; url=\"\"\n"
				  "while [ $# -gt 0 ]; do\n"
				  "  case \"$1\" in\n"
				  "    -o) out=\"$2\"; shift 2;;\n"
				  "    -H|--max-time|--connect-timeout|--speed-limit|--speed-time) shift 2;;\n"
				  "    *) url=\"$1\"; shift;;\n"
				  "  esac\n"
				  "done\n"
				  "case \"$url\" in\n"
				  "  https://api.github.com/*) cat \"$FAKE_DIR/release.json\";;\n"
				  "  *) [ -n \"$out\" ] && cp \"$FAKE_LIB\" \"$out\";;\n"
				  "esac\n");
	chmod((bin + "/curl").c_str(), 0755);
	setenv("FAKE_DIR", work.c_str(), 1);
	setenv("FAKE_LIB", lib102.c_str(), 1);
	const char *path = getenv("PATH");
	setenv("PATH", (bin + ":" + (path ? path : "/usr/bin:/bin")).c_str(), 1);
	release("sha256:" + hex);

	run_case("OBS starts with tracking build 102 downloaded (and closed cleanly last time)", []() {
		const std::string d = brains("clean-start");
		copy_lib(d);
		x70brain::load_newest_installed();
		check(x70brain::current()->build == 102, "build 102 is in use", x70brain::current()->name);
		check(exists(d + "/running-102"), "running-102 is there while it runs", "");
		const std::string line = x70update::status_line();
		check(has(line, "Plugin build 100 \xc2\xb7 tracking build 102 (downloaded)"),
		      "the status line: both builds", line);
		check(has(line, "camera link, dock and detector are still build 100"),
		      "the status line: what is still the plugin's build", "");
		check_words("Tracking 102", 0, "Plugin 100, newer: 102");
		x70brain::clean_exit();
		check(!exists(d + "/running-102"), "OBS closes cleanly: running-102 is gone", "");
	});

	run_case("OBS starts after it did not close cleanly while build 102 ran", []() {
		const std::string d = brains("crashed-start");
		copy_lib(d);
		write_file(d + "/running-102", "left by a run that did not close\n");
		x70brain::load_newest_installed();
		check(x70brain::current() == x70brain::builtin(), "the plugin's own tracking (build 100) is in use",
		      x70brain::current()->name);
		const std::string line = x70update::status_line();
		check(has(line, "Plugin build 100 \xc2\xb7 tracking build 100 (built in)"),
		      "the status line: both builds", line);
		check(has(line, "build 102 was not used at start: OBS did not close cleanly"),
		      "the status line says why", "");
		check_words("Tracking 100 (a newer one was left out)", 2, "");
		x70brain::clean_exit();
		check(exists(d + "/running-102"), "running-102 stays (the next start uses build 100 too)", "");
	});

	run_case("Check for updates while OBS streams or records", []() {
		const std::string d = brains("live-check");
		x70update::start(x70update::what::check_only);
		wait_done();
		check(x70brain::current() == x70brain::builtin(), "the tracking is not switched",
		      x70brain::current()->name);
		check(x70update::available() == 102 && !x70update::available_not_closed_cleanly(),
		      "build 102 is offered (the button: Update tracking)", std::to_string(x70update::available()));
		check(!exists(d + "/" + lib_name(102)), "nothing was downloaded", "");
		check_words("Tracking 102 is ready", 2, "Plugin 100, newer: 102");
		const std::string line = x70update::status_line();
		check(has(line, "tracking build 102 is available") &&
			      has(line, "not switched to while OBS is streaming"),
		      "the status line says what is there", line);
		const std::string calls = curl_calls();
		check(has(calls, "--connect-timeout 10 --speed-limit 1000 --speed-time 15") &&
			      has(calls, "api.github.com"),
		      "the check's curl ends a stalled transfer", calls.substr(0, calls.find('\n')));
	});

	run_case("Check for updates while live, after OBS did not close cleanly with build 102", []() {
		const std::string d = brains("live-check-crashed");
		write_file(d + "/running-102", "left by a run that did not close\n");
		x70update::start(x70update::what::check_only);
		wait_done();
		check(x70brain::current() == x70brain::builtin(), "the tracking is not switched",
		      x70brain::current()->name);
		check(x70update::available() == 102 && x70update::available_not_closed_cleanly(),
		      "build 102 is offered, marked as the build OBS did not close cleanly with",
		      std::to_string(x70update::available()));
		const std::string line = x70update::status_line();
		check(has(line, "tracking build 102 is available, but OBS did not close cleanly") &&
			      has(line, "after the service"),
		      "the status line still says OBS did not close cleanly with it", line);
	});

	run_case("Check for updates (not live) after OBS did not close cleanly with build 102, then Update tracking",
		 []() {
			 const std::string d = brains("retry");
			 write_file(d + "/running-102", "left by a run that did not close\n");
			 x70update::start(x70update::what::switch_newer);
			 wait_done();
			 check(x70brain::current() == x70brain::builtin(), "not switched back to build 102 by itself",
			       x70brain::current()->name);
			 check(x70update::available() == 102, "build 102 is offered",
			       std::to_string(x70update::available()));
			 check(has(x70update::status_line(), "OBS did not close cleanly the last time it ran with it"),
			       "the status line says why", x70update::status_line());
			 // the person presses Update tracking
			 x70update::start(x70update::what::switch_any);
			 wait_done();
			 check(x70brain::current()->build == 102, "Update tracking: build 102 is in use",
			       x70brain::current()->name);
			 check_words("\xe2\x9c\x93 Updated to 102 at ", 1, "Plugin 100, newer: 102");
			 check(x70update::available() == 0, "nothing more is offered",
			       std::to_string(x70update::available()));
			 const std::string line = x70update::status_line();
			 check(has(line, "Plugin build 100 \xc2\xb7 tracking build 102 (downloaded)"),
			       "the status line: both builds", line);
			 check(has(line, "switched the tracking to build 102") &&
				       has(line,
					   "The plugin itself (camera link, dock, detector) is still build 100") &&
				       has(line, "run the plugin installer"),
			       "the status line: what is still build 100, and the installer", "");
			 const std::string calls = curl_calls();
			 const size_t dl = calls.find(" -o ");
			 check(dl != std::string::npos &&
				       calls.rfind("--connect-timeout 10 --speed-limit 1000 --speed-time 15", dl) !=
					       std::string::npos,
			       "the download's curl ends a stalled transfer", "");
			 x70brain::clean_exit();
			 check(!exists(d + "/running-102"), "OBS closes cleanly: running-102 is gone (next start: 102)",
			       "");
		 });

	run_case("Check for updates (not live), nothing left behind: switched at once, then up to date", []() {
		const std::string d = brains("not-live");
		x70update::start(x70update::what::switch_newer);
		wait_done();
		check(x70brain::current()->build == 102, "build 102 is in use", x70brain::current()->name);
		check(exists(d + "/" + lib_name(102)), "the download is kept for the next start", "");
		check(exists(d + "/running-102"), "running-102 is there while it runs", "");
		x70update::start(x70update::what::switch_newer);
		wait_done();
		check(has(x70update::status_line(), "up to date (build 102)"), "a second check: up to date",
		      x70update::status_line());
		check_words("\xe2\x9c\x93 Up to date: tracking 102", 1, "Plugin 100, newer: 102");
	});

	run_case("A download that does not match its checksum", []() {
		const std::string d = brains("bad-checksum");
		release("sha256:" + std::string(64, '0'));
		x70update::start(x70update::what::switch_any);
		wait_done();
		check(x70brain::current() == x70brain::builtin(), "not used", x70brain::current()->name);
		check(!exists(d + "/" + lib_name(102)) && !exists(d + "/" + lib_name(102) + ".part") &&
			      !exists(d + "/running-102"),
		      "nothing is left in the folder", "");
		check(has(x70update::status_line(), "did not match its checksum"), "the status line says so",
		      x70update::status_line());
		check_words("Not updated: ", 3, "Plugin 100, newer: 102");
	});

	// the plugin's own part: fetched, checked, and run once OBS closes (a stand-in installer notes how it was started)
	const auto plugin_release = [](const std::string &digest) {
		const std::string base = "https://github.com/" X70_UPDATE_REPO "/releases/download/x70-103/";
		write_file(work + "/release.json",
			   "{\"tag_name\": \"x70-103\", \"assets\": [{\"name\": \"FaceTracker-X70-for-OBS-33.exe\", "
			   "\"browser_download_url\": \"" +
				   base + "FaceTracker-X70-for-OBS-33.exe\", \"digest\": \"" + digest + "\"}]}\n");
	};
	const std::string setup = work + "/setup.sh";
	write_file(setup, "#!/bin/sh\necho \"$*\" > \"$FAKE_DIR/setup.log\"\n");
	setenv("FAKE_LIB", setup.c_str(), 1);
	run_case("Install when OBS closes", [&]() {
		const std::string d = brains("plugin-part");
		plugin_release("sha256:" + sha256::of_file(setup));
		x70update::plugin_button();
		wait_done();
		x70update::words w = x70update::current_words();
		check(w.plugin == "\xe2\x9c\x93 Plugin 103 installs when you close OBS" && w.plugin_button == "Cancel",
		      "fetched: it waits for OBS to close", w.plugin);
		check(!exists(work + "/setup.log"), "nothing runs while OBS runs", "");
		chmod((d + "/plugin-installer.exe").c_str(), 0755);
		x70update::shutdown();
		x70update::run_installer();
		const std::string how = read_file(work + "/setup.log");
		check(how == "/SILENT /SUPPRESSMSGBOXES /NORESTART /WAITPID=" + std::to_string((long)getpid()) + "\n",
		      "OBS closes: it runs, and waits for this OBS to be gone", how);
	});
	run_case("Install when OBS closes, then Cancel", [&]() {
		unlink((work + "/setup.log").c_str());
		brains("plugin-cancel");
		x70update::plugin_button();
		wait_done();
		x70update::plugin_button();
		x70update::run_installer();
		check(!exists(work + "/setup.log"), "OBS closes: nothing runs", "");
		check(x70update::current_words().plugin_button != "Cancel", "and it is offered again", "");
	});
	run_case("The plugin's installer damaged, and changed after it was fetched", [&]() {
		const std::string d = brains("plugin-bad");
		plugin_release("sha256:" + std::string(64, '0'));
		x70update::plugin_button();
		wait_done();
		check(x70update::current_words().plugin_level == 3 && !exists(d + "/plugin-installer.exe"),
		      "a wrong checksum: not used, and it says so", x70update::current_words().plugin);
		plugin_release("sha256:" + sha256::of_file(setup));
		x70update::plugin_button();
		wait_done();
		write_file(d + "/plugin-installer.exe", "#!/bin/sh\necho changed > \"$FAKE_DIR/setup.log\"\n");
		chmod((d + "/plugin-installer.exe").c_str(), 0755);
		x70update::run_installer();
		check(!exists(work + "/setup.log"), "changed since: OBS closes, nothing runs", "");
	});

	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}
