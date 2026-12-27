#pragma once
// The X70 Head window: everything the head's own phone page offers (driving, presets, movement, the guided setup,
// calibration, updates of the head and the joystick box, Wi-Fi, logs), inside OBS and in its own look. Opened from
// the Face Tracker dock (the head line, its button) and from Tools > X70 Head. One window; it talks to the head the
// selected filter drives, through x70head::link (src/x70-head-link.hpp), so OBS never waits for the head.

#include <functional>
#include <string>

#include "x70-update-words.hpp"
#include "x70-uplink-host.hpp"

class QWidget;

// What only OBS knows. Each may be empty (the render test fills a few).
struct x70_head_hooks
{
	std::function<std::string()> address;         // the head's address from the selected filter ("" none)
	std::function<void()> open_tracking_settings; // the Face Tracker filter's own window
	std::function<x70update::words()> tracking;   // how the tracking's last update went, the plugin's own part
	std::function<void()> plugin_update;          // its button: install when OBS closes, or not after all
	std::function<std::string()> tracking_line;   // the long story of both, for the tooltip
	std::function<void()> update_tracking;        // fetch the newest tracking core now
	std::function<bool()> tracking_busy;          // ... while it runs
	std::function<bool()> live; // OBS is streaming or recording: ask before anything that stops the head
	// the tracker's own calibration of the camera (from the picture): its words ("" not measured yet), and while it
	// runs, busy and its percent
	std::function<std::string(int &progress, bool &busy)> calibration;
	std::function<void()> calibrate; // run it now
	// the shake test (System): its words ("" never run), and while it runs, busy and its percent
	std::function<std::string(int &progress, bool &busy)> shake;
	std::function<void(bool run)> shake_run; // run it now, or stop it
	// sending the logs to the owner's own server (System): how it is set and what it is doing; and saving it
	std::function<x70uplink::view()> uplink;
	std::function<void(bool on, const std::string &url, const std::string &device)> uplink_save;
	std::function<std::string()> finding;     // what OBS's search for the head is doing ("" nothing)
	std::function<void()> find_head;          // look for the head on the network now
	std::function<void(int)> preset_recalled; // preset n (0-5) was recalled: tracking pauses there while it runs
};

// page: x70head::page (-1 keeps the one shown last)
void x70_head_window_open(QWidget *parent, const x70_head_hooks &hooks, int page = -1);
// The window itself, for the render test (nullptr until opened).
QWidget *x70_head_window();
// OBS closes: the window goes, and the stick stops.
void x70_head_window_close();
