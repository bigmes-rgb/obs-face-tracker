#pragma once
// "Update tracking now": fetch the tracking core of the newest release from GitHub and switch to it while OBS runs
// (x70-brain-host.hpp). Only the tracking core is updated this way; a release whose core no longer fits this plugin
// (another X70_BRAIN_ABI) says so and needs the full installer.
//
// The download is checked against the SHA-256 checksum GitHub publishes for each release file, and only files from
// this plugin's own releases are taken. The system's curl does the transfer (in Windows 10 and later, and in macOS),
// run directly, without a shell.

#include <string>

namespace x70update {

// Start a check (and the update, when there is a newer core) in the background. Ignored while one runs.
void start();
bool busy();
// One line for the dock: what is in use, and what the last check found.
std::string status_line();
// The plugin is unloading: wait for a running check.
void shutdown();

} // namespace x70update
