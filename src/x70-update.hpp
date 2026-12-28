#pragma once
// "Update tracking now": fetch the tracking core of the newest release from GitHub and switch to it while OBS runs
// (x70-brain-host.hpp). Only the tracking core is updated this way; a release whose core no longer fits this plugin
// (another X70_BRAIN_ABI) says so and needs the full installer. The plugin itself (the camera link, the detector, the
// dock and the windows) stays the build the installer brought, so status_line() always shows both builds.
//
// The download is checked against the SHA-256 checksum GitHub publishes for each release file, and only files from
// this plugin's own releases are taken. The system's curl does the transfer (in Windows 10 and later, and in macOS),
// run directly, without a shell.

#include "x70-update-words.hpp"
#include <string>

namespace x70update {

// What a check does with a newer tracking build it finds.
enum class what {
	check_only,   // say that it is there; switch to nothing (OBS is streaming or recording)
	switch_newer, // download it and switch to it, unless OBS did not close cleanly the last time it ran with that
		      // build (x70brain::left_running()): then only say so
	switch_any,   // download it and switch to it (a person asked for this switch)
};

// Start a check in the background. Ignored while one runs.
void start(what w);
bool busy();
// The newer tracking build the last check found and did not switch to (0: none).
int available();
// That build is one OBS did not close cleanly with the last time it ran (x70brain::left_running()): the question
// before switching to it says so.
bool available_not_closed_cleanly();
// The short words for the dock and the X70 Head window (x70-update-words.hpp).
words current_words();
// The long line, for tooltips and the log: the plugin's own build and the tracking build in use, then what the
// last check found ("Plugin build 100 · tracking build 102 (downloaded): ...").
std::string status_line();
// The plugin's own part: fetch the newest installer now, check it, and run it by itself when OBS closes (Windows asks
// for permission then). Pressed again while it waits: do not run it.
void plugin_button();
// OBS is closing, after everything else: start the installer that waits, if any. It waits for OBS to be gone
// (installer/installer-Windows.iss.in, /WAITPID).
void run_installer();
// The plugin is unloading: wait for a running check.
void shutdown();

} // namespace x70update
