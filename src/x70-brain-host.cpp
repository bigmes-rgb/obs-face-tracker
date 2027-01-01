#include "x70-brain-host.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <obs-module.h>
#include <util/platform.h>

namespace x70brain {

// ---------------- which brain is in use

namespace {
std::mutex reg_mtx;
const module *cur = nullptr;
int cur_gen = 0;
bool scanned = false;

// the 'running-<build>' files (load_build())
std::mutex mark_mtx;
std::vector<std::string> marks_written; // by this run: removed at a clean unload
std::string skipped_note;               // why a downloaded build was not used at start

std::string mark_path(int build)
{
	return library_dir() + "/running-" + std::to_string(build);
}

bool written_by_this_run(const std::string &path)
{
	std::lock_guard<std::mutex> lk(mark_mtx);
	return std::find(marks_written.begin(), marks_written.end(), path) != marks_written.end();
}
} // namespace

const module *current()
{
	std::lock_guard<std::mutex> lk(reg_mtx);
	if (!cur)
		cur = builtin();
	return cur;
}

int generation()
{
	std::lock_guard<std::mutex> lk(reg_mtx);
	return cur_gen;
}

const char *platform_name()
{
#if defined(_WIN32)
	return "windows-x64";
#elif defined(__APPLE__)
	return "macos-universal";
#else
	return "linux-x86_64";
#endif
}

const char *library_suffix()
{
#if defined(_WIN32)
	return ".dll";
#elif defined(__APPLE__)
	return ".dylib";
#else
	return ".so";
#endif
}

std::string library_name(int build)
{
	char name[96];
	snprintf(name, sizeof name, "x70-brain-%d-%s-abi%d%s", build, platform_name(), X70_BRAIN_ABI, library_suffix());
	return name;
}

std::string library_dir()
{
	if (const char *env = getenv("X70_BRAIN_DIR")) // tests
		return env;
	char *p = obs_module_config_path("brains");
	std::string dir = p ? p : "";
	bfree(p);
	return dir;
}

bool load_library(const std::string &path, std::string &message, bool force)
{
	void *lib = os_dlopen(path.c_str());
	if (!lib) {
		message = "The tracking update could not be loaded (" + path + ").";
		return false;
	}
	void *sym = os_dlsym(lib, X70_BRAIN_ENTRY);
	if (!sym) {
		os_dlclose(lib);
		message =
			"This tracking update needs the full installer and an OBS restart (its connection to the plugin "
			"changed).";
		return false;
	}
	const module *m = reinterpret_cast<entry_fn>(sym)();
	if (!m || m->abi != X70_BRAIN_ABI || !m->create || !m->destroy) {
		os_dlclose(lib);
		message =
			"This tracking update needs the full installer and an OBS restart (its connection to the plugin "
			"changed).";
		return false;
	}
	const module *now = current();
	if (!force && m->build <= now->build) {
		os_dlclose(lib);
		message = std::string("Already up to date (") + now->name + ").";
		return false;
	}
	{
		std::lock_guard<std::mutex> lk(reg_mtx);
		cur = m;
		cur_gen++;
	}
	// never closed: a brain switched away from stays in memory until OBS quits (see x70-brain-host.hpp)
	blog(LOG_INFO, "[face-tracker] tracking: %s is now in use (%s)", m->name, path.c_str());
	message = std::string("Tracking updated to ") + m->name + " while running.";
	return true;
}

void load_newest_installed()
{
	{
		std::lock_guard<std::mutex> lk(reg_mtx);
		if (scanned)
			return;
		scanned = true;
	}
	const std::string dir = library_dir();
	if (dir.empty())
		return;
	char tail[64];
	snprintf(tail, sizeof tail, "-%s-abi%d%s", platform_name(), X70_BRAIN_ABI, library_suffix());
	std::vector<int> builds;
	os_dir_t *d = os_opendir(dir.c_str());
	if (!d)
		return;
	for (struct os_dirent *e = os_readdir(d); e; e = os_readdir(d)) {
		const std::string n = e->d_name;
		if (e->directory || n.rfind("x70-brain-", 0) != 0 || n.size() <= strlen(tail) ||
		    n.compare(n.size() - strlen(tail), strlen(tail), tail) != 0)
			continue;
		const int b = atoi(n.c_str() + strlen("x70-brain-"));
		if (b > 0)
			builds.push_back(b);
	}
	os_closedir(d);
	std::sort(builds.rbegin(), builds.rend());
	for (int b : builds) {
		if (b <= current()->build)
			break;
		if (left_running(b)) {
			// OBS crashed, or was ended, while this build ran: the plugin's own tracking (from the installer) instead
			const std::string note =
				"tracking build " + std::to_string(b) +
				" was not used at start: OBS did not close cleanly the last time it ran with "
				"it. The plugin's own tracking (" +
				builtin()->name + ") is in use; updating the tracking tries build " +
				std::to_string(b) + " again.";
			{
				std::lock_guard<std::mutex> lk(mark_mtx);
				skipped_note = note;
			}
			blog(LOG_WARNING, "[face-tracker] %s (%s is still there)", note.c_str(), mark_path(b).c_str());
			break;
		}
		std::string msg;
		if (load_build(b, msg))
			break;
		blog(LOG_WARNING, "[face-tracker] tracking build %d not used: %s", b, msg.c_str());
	}
}

bool load_build(int build, std::string &message)
{
	const std::string mark = mark_path(build);
	const bool there = os_file_exists(mark.c_str());
	// before the build is loaded: if it brings OBS down, from here on, the file stays
	if (FILE *f = os_fopen(mark.c_str(), "w")) {
		fprintf(f,
			"Tracking build %d is in use. This file goes when OBS closes cleanly; if it is still here at the "
			"next start, that start uses the plugin's own tracking.\n",
			build);
		fclose(f);
	} else {
		blog(LOG_WARNING, "[face-tracker] tracking: %s could not be written", mark.c_str());
	}
	if (!load_library(library_dir() + "/" + library_name(build), message)) {
		if (!there)
			os_unlink(mark.c_str());
		return false;
	}
	std::lock_guard<std::mutex> lk(mark_mtx);
	if (std::find(marks_written.begin(), marks_written.end(), mark) == marks_written.end())
		marks_written.push_back(mark);
	return true;
}

bool left_running(int build)
{
	const std::string mark = mark_path(build);
	return os_file_exists(mark.c_str()) && !written_by_this_run(mark);
}

std::string start_note()
{
	std::lock_guard<std::mutex> lk(mark_mtx);
	return skipped_note;
}

void clean_exit()
{
	std::lock_guard<std::mutex> lk(mark_mtx);
	for (const auto &m : marks_written)
		os_unlink(m.c_str());
	marks_written.clear();
}

// ---------------- the presenter handle

handle::handle()
{
	load_newest_installed();
	mod = current();
	gen = generation();
	inst = mod->create();
}

handle::~handle()
{
	std::lock_guard<std::mutex> lk(mtx);
	if (inst)
		mod->destroy(inst);
	inst = nullptr;
}

void handle::set_cam_shift(const cam_shift_fn &f)
{
	// (the filter sets it each tick: only a change on or off is handed on; the function itself is always the same)
	if ((bool)f == (bool)shift)
		return;
	shift = f;
	inst->pt_cam_shift(f);
}

void handle::reset()
{
	std::lock_guard<std::mutex> lk(mtx);
	inst->pt_reset();
}

void handle::update(const std::vector<pt_det> &dets, double t)
{
	inst->pt_options(manual, lock_hold);
	inst->pt_update(dets, t);
}

void handle::request_lock(float x, float y)
{
	std::lock_guard<std::mutex> lk(mtx);
	inst->pt_request_lock(x, y);
}

bool handle::predict(double t, float &x0, float &y0, float &x1, float &y1) const
{
	return inst->pt_predict(t, x0, y0, x1, y1);
}
void handle::velocity(float &vx, float &vy) const
{
	inst->pt_velocity(vx, vy);
}
bool handle::head_point(double t, float &x, float &y) const
{
	return inst->pt_head_point(t, x, y);
}
bool handle::torso_x(double t, float &x) const
{
	return inst->pt_torso_x(t, x);
}
bool handle::pose(double t, float kp[PT_KP][3]) const
{
	return inst->pt_pose(t, kp);
}
float handle::facing(double t) const
{
	return inst->pt_facing(t);
}
bool handle::arms_up(double t) const
{
	return inst->pt_arms_up(t);
}
bool handle::follow_wanted(float &x0, float &y0, float &x1, float &y1) const
{
	return inst->pt_follow_wanted(x0, y0, x1, y1);
}
void handle::follow_started()
{
	inst->pt_follow_started();
}
bool handle::follow_update(double t, float x0, float y0, float x1, float y1, float score)
{
	return inst->pt_follow_update(t, x0, y0, x1, y1, score);
}
void handle::follow_reset()
{
	inst->pt_follow_reset();
}
bool handle::following() const
{
	return inst->pt_following();
}
bool handle::follow_stop_wanted()
{
	return inst->pt_follow_stop_wanted();
}
int handle::follow_starts() const
{
	return follow_starts_before + inst->pt_follow_starts();
}
int handle::state() const
{
	return inst->pt_state();
}
int handle::people() const
{
	return inst->pt_people();
}
std::string handle::take_event()
{
	std::string e;
	inst->pt_take_event(e);
	return e;
}

bool handle::maybe_swap(double now)
{
	const int g = generation();
	if (g == gen)
		return false;
	const module *m = current();
	if (m == mod) {
		gen = g;
		return false;
	}
	std::lock_guard<std::mutex> lk(mtx);
	// where the presenter is, so the new brain locks on the same person at its first look
	float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
	const bool had = inst->pt_predict(now, x0, y0, x1, y1);
	follow_starts_before += inst->pt_follow_starts();
	instance *old = inst;
	const module *old_mod = mod;
	instance *fresh = m->create();
	if (!fresh)
		return false;
	inst = fresh;
	mod = m;
	gen = g;
	inst->pt_options(manual, lock_hold);
	if (shift)
		inst->pt_cam_shift(shift);
	if (had)
		inst->pt_request_lock(0.5f * (x0 + x1), y0 + 0.25f * (y1 - y0));
	old_mod->destroy(old);
	blog(LOG_INFO, "[face-tracker] tracking switched to %s while running%s", m->name,
	     had ? "; it locks on the same person at its first look" : "");
	return true;
}

// ---------------- the X70 handle

v2_handle::v2_handle(handle &presenter) : h(presenter)
{
	seen = h.inst;
	refresh();
}

void v2_handle::handed_over()
{
	if (applied)
		h.inst->v2_apply(set, width, height);
	h.inst->v2_set_session_dir(session_dir);
	dir_sent = session_dir;
	seen = h.inst;
	refresh();
	// the new tracking's event log starts with what it is, and carries on the recording's subtitles
	const double now = last_now;
	const module *m = h.brain();
	h.inst->note(now, 5, "tracking-update",
		     (std::string("tracking switched to ") + (m ? m->name : "?") + "; the plugin itself is " +
		      builtin()->name)
			     .c_str());
	recording_s r;
	{
		std::lock_guard<std::mutex> lk(rec_mtx);
		r = recording;
	}
	if (r.on) {
		char b[64];
		const double paused = r.paused + (r.paused_at >= 0.0 ? now - r.paused_at : 0.0);
		snprintf(b, sizeof b, "%.6f %.6f ", r.t0, paused);
		h.inst->note(now, 3, "recording-continue", (b + r.path).c_str());
		if (r.paused_at >= 0.0)
			h.inst->note(now, 3, "recording-pause", "");
	}
}

void v2_handle::recording_note(double now, const char *what, const std::string &path)
{
	{
		std::lock_guard<std::mutex> lk(rec_mtx);
		const std::string w = what;
		if (w == "recording-start" || w == "recording-file") {
			recording.on = true;
			recording.t0 = now;
			recording.paused = 0.0;
			recording.paused_at = -1.0;
			recording.path = path;
		} else if (w == "recording-stop") {
			recording.on = false;
		} else if (w == "recording-pause") {
			if (recording.paused_at < 0.0)
				recording.paused_at = now;
		} else if (w == "recording-resume") {
			if (recording.paused_at >= 0.0)
				recording.paused += now - recording.paused_at;
			recording.paused_at = -1.0;
		}
	}
	std::lock_guard<std::mutex> lk(h.mtx);
	h.inst->note(now, 3, what, path.c_str());
}

void v2_handle::note(double t, int who, const char *what, const std::string &detail)
{
	std::lock_guard<std::mutex> lk(h.mtx);
	h.inst->note(t, who, what, detail.c_str());
}

void v2_handle::sync()
{
	if (h.inst != seen)
		handed_over();
}

void v2_handle::refresh()
{
	h.inst->v2_settings(set);
	geom_s g;
	h.inst->v2_geom(g);
	geom.width = g.width;
	geom.height = g.height;
	geom.f_px = g.f_px;
	geom.video_delay = g.video_delay;
	::x70brain::out_s o;
	h.inst->v2_out(o);
	out.active = o.active;
	out.found = o.found;
	out.calibrating = o.calibrating;
	out.held = o.held;
	out.held_reason = o.held_reason;
	out.subj_pan = o.subj_pan;
	out.subj_vpan = o.subj_vpan;
	out.subj_vq = o.subj_vq;
	out.subj_head = o.subj_head;
	out.body_deg = o.body_deg;
	out.cam_pan = o.cam_pan;
	out.cam_tilt = o.cam_tilt;
	out.cam_vpan = o.cam_vpan;
	out.cam_vtilt = o.cam_vtilt;
	out.gm_dx = o.gm_dx;
	out.gm_conf = o.gm_conf;
	out.law.pmode = (x70::pan_mode)o.pmode;
	out.law.tmode = (x70::tilt_mode)o.tmode;
	out.law.vpan = o.vpan;
	out.law.vtilt = o.vtilt;
	out.law.err_pan = o.err_pan;
	out.law.err_tilt = o.err_tilt;
}

void v2_handle::apply(const x70v2_settings &s, uint32_t w, uint32_t ht)
{
	std::lock_guard<std::mutex> lk(h.mtx);
	sync();
	set = s;
	width = w;
	height = ht;
	applied = true;
	h.inst->v2_apply(s, w, ht);
	refresh();
}

void v2_handle::frame(double t_arrival, bool ok, float dx, float dy, float conf)
{
	sync();
	h.inst->v2_frame(t_arrival, ok, dx, dy, conf);
}

bool v2_handle::tick(double now, float second, ptz_backend *dev, handle &pt, bool head_cut, bool following, bool paused,
		     const x70v2_extra &extra, bool &save_calibration)
{
	(void)pt; // the brain's own presenter (the same handle)
	last_now = now;
	sync();
	if (session_dir != dir_sent) {
		h.inst->v2_set_session_dir(session_dir);
		dir_sent = session_dir;
	}
	if (want_calibration) {
		want_calibration = false;
		h.inst->v2_request_calibration();
	}
	const bool drove =
		h.inst->v2_tick(now, second, dev, source_on_air, head_cut, following, paused, extra, save_calibration);
	refresh();
	return drove;
}

bool v2_handle::camera_shift(double t_from, double t_to, float &dx, float &dy) const
{
	return h.inst->v2_camera_shift(t_from, t_to, dx, dy);
}

void v2_handle::get_status(x70::status &st, std::string &headline, std::string &detail, std::string &calibration) const
{
	std::lock_guard<std::mutex> lk(h.mtx);
	h.inst->v2_get_status(st, headline, detail, calibration);
}

void v2_handle::set_filter_on(bool on)
{
	std::lock_guard<std::mutex> lk(h.mtx);
	std::string out;
	h.inst->ext("filter-enabled", on ? "1" : "0",
		    out); // (an older brain without it: the dock still says it is off)
}

std::string v2_handle::status_text() const
{
	std::lock_guard<std::mutex> lk(h.mtx);
	std::string s;
	h.inst->v2_status_text(s);
	return s;
}

bool v2_handle::direction_fine(int axis, bool quiet)
{
	std::lock_guard<std::mutex> lk(h.mtx);
	std::string out;
	return h.inst->ext("direction-fine", std::to_string(axis) + (quiet ? " quiet" : ""), out);
}

bool v2_handle::calibration_answer(int &n, bool &ok, std::string &why) const
{
	std::lock_guard<std::mutex> lk(h.mtx);
	std::string out;
	if (!h.inst->ext("calibration-answer", std::string(), out))
		return false;
	const size_t a = out.find('\t'), b = a == std::string::npos ? a : out.find('\t', a + 1);
	if (b == std::string::npos)
		return false;
	n = atoi(out.substr(0, a).c_str());
	ok = out.compare(a + 1, b - a - 1, "1") == 0;
	why = out.substr(b + 1);
	return true;
}

bool v2_handle::shot(double t, float margin, float weight, float &x, float &y, const double *spot)
{
	std::lock_guard<std::mutex> lk(h.mtx);
	char in[160];
	const int n = snprintf(in, sizeof in, "%.6f %.4f %.3f", t, margin, weight);
	if (spot)
		snprintf(in + n, sizeof in - (size_t)n, " %.6f %.3f %.3f", spot[0], spot[1], spot[2]);
	std::string out;
	x = y = 0.0f;
	return h.inst->ext("shot", in, out) && sscanf(out.c_str(), "%f %f", &x, &y) == 2;
}

bool v2_handle::belongs(float &x, float &y)
{
	std::lock_guard<std::mutex> lk(h.mtx);
	std::string out;
	return h.inst->ext("belongs", "", out) && sscanf(out.c_str(), "%f %f", &x, &y) == 2;
}

std::string v2_handle::calibration_text() const
{
	std::lock_guard<std::mutex> lk(h.mtx);
	std::string s;
	h.inst->v2_calibration_text(s);
	return s;
}

} // namespace x70brain

// obs_module_unload, last: OBS is closing cleanly
extern "C" void x70_brain_clean_exit(void)
{
	x70brain::clean_exit();
}
