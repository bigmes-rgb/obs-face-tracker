#pragma once
// What the dock and the X70 Head window say about updates, in one place: the result first and short (the dock is often
// narrow, and cuts a line at its end), the plugin's own part on a line of its own.
// (27 Dec 2026: "Update tracking" had switched to build 192 in two seconds, but the line began "Plugin build 183", the
// rest was cut off, and the button was pressed four more times.)
// Header-only and without OBS: the dock's pictures and the tests use the real words.

#include <string>

namespace x70update {

enum class step {
	none,     // nothing asked yet
	checking, // asking GitHub
	ready,    // a newer tracking is there, not switched to
	loading,  // fetching it
	updated,  // switched to it, since OBS started
	newest,   // asked: there is nothing newer
	problem,  // it did not work: why
};

// The plugin's own part (the dock, the camera link, the detector): its installer, which can only run once OBS is closed.
enum class part {
	none,    // nothing fetched
	loading, // fetching the installer
	armed,   // here and checked: it runs by itself when OBS closes
	problem, // it could not be fetched
};

struct facts
{
	step at = step::none;
	int tracking = 0; // the tracking build in use
	int plugin = 0;   // the plugin's own build (the dock, the camera link, the detector)
	int target = 0;   // the build it is about (ready, loading)
	int latest = 0;   // the newest release's build, 0: not known
	part own = part::none;
	int own_target = 0;   // the build its installer brings
	std::string clock;    // when it was updated ("2:19 PM")
	std::string problem;  // a few words
	bool skipped = false; // at the start a newer downloaded build was left out (OBS did not close cleanly with it)
};

struct words
{
	std::string line;          // the result, short
	bool loading = false;      // an update is running (the button says so)
	int level = 0;             // 0 quiet, 1 good, 2 something to do or to wait for, 3 did not work
	std::string plugin;        // the plugin's own part, empty when there is nothing to do about it
	std::string plugin_button; // ... and what its button does, empty: no button
	int plugin_level = 0;
};

inline words say_it(const facts &f)
{
	const auto n = [](int b) { return std::to_string(b); };
	words w;
	w.loading = f.at == step::loading;
	switch (f.at) {
	case step::checking:
		w.line = "Checking for updates...";
		w.level = 2;
		break;
	case step::ready:
		w.line = "Tracking " + n(f.target) + " is ready";
		w.level = 2;
		break;
	case step::loading:
		w.line = "Updating to " + n(f.target) + "...";
		w.level = 2;
		break;
	case step::updated:
		w.line = "\xe2\x9c\x93 Updated to " + n(f.tracking) + (f.clock.empty() ? "" : " at " + f.clock);
		w.level = 1;
		break;
	case step::newest:
		w.line = "\xe2\x9c\x93 Up to date: tracking " + n(f.tracking);
		w.level = 1;
		break;
	case step::problem:
		w.line = "Not updated: " + f.problem;
		w.level = 3;
		break;
	case step::none:
		w.line = "Tracking " + n(f.tracking) + (f.skipped ? " (a newer one was left out)" : "");
		w.level = f.skipped ? 2 : 0;
		break;
	}
	const int to = f.latest > f.tracking ? f.latest : f.tracking;
	if (f.plugin > 0 && f.plugin < to) {
		switch (f.own) {
		case part::loading:
			w.plugin = "Fetching the plugin's build " + n(f.own_target) + "...";
			w.plugin_level = 2;
			break;
		case part::armed:
			w.plugin = "\xe2\x9c\x93 Plugin " + n(f.own_target) + " installs when you close OBS";
			w.plugin_button = "Cancel";
			w.plugin_level = 1;
			break;
		case part::problem:
			w.plugin = "The plugin's build " + n(to) + " could not be fetched";
			w.plugin_button = "Try again";
			w.plugin_level = 3;
			break;
		case part::none:
			w.plugin = "Plugin " + n(f.plugin) + ", newer: " + n(to);
			w.plugin_button = "Install when OBS closes";
			break;
		}
	}
	return w;
}

} // namespace x70update
