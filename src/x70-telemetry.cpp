#include "x70-telemetry.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace x70 {

const char *actor_name(int who)
{
	switch (who) {
	case by_tracker:
		return "tracker";
	case by_person:
		return "person";
	case by_head:
		return "head";
	case by_obs:
		return "obs";
	case by_link:
		return "link";
	case by_plugin:
		return "plugin";
	default:
		return "?";
	}
}

const char *actor_label(int who)
{
	switch (who) {
	case by_tracker:
		return "TRACKER";
	case by_person:
		return "OPERATOR";
	case by_head:
		return "HEAD";
	case by_obs:
		return "OBS";
	case by_link:
		return "LINK";
	case by_plugin:
		return "PLUGIN";
	default:
		return "?";
	}
}

void event_inbox::push(const tel_event &e)
{
	std::lock_guard<std::mutex> lk(m);
	if (q.size() < 10000) // nobody takes them (no X70 tick): never grows without end
		q.push_back(e);
}

void event_inbox::take(std::vector<tel_event> &out)
{
	std::lock_guard<std::mutex> lk(m);
	out.swap(q);
	q.clear();
}

std::string csv_field(const std::string &s)
{
	bool quote = false;
	for (char c : s)
		if (c == ',' || c == '"' || c == '\n' || c == '\r') {
			quote = true;
			break;
		}
	if (!quote)
		return s;
	std::string o = "\"";
	for (char c : s) {
		if (c == '"')
			o += "\"\"";
		else if (c == '\n' || c == '\r')
			o += ' ';
		else
			o += c;
	}
	o += '"';
	return o;
}

std::string srt_time(double s)
{
	if (s < 0.0)
		s = 0.0;
	const long long ms = (long long)std::llround(s * 1000.0);
	char b[32];
	snprintf(b, sizeof b, "%02lld:%02lld:%02lld,%03lld", ms / 3600000, (ms / 60000) % 60, (ms / 1000) % 60,
		 ms % 1000);
	return b;
}

void subtitle_track::start(double t, double paused, long first_no, double from)
{
	running = true;
	paused_now = false;
	t0 = t;
	paused_total = paused;
	next_no = std::max(1L, first_no);
	from_t = from;
	sec = -1;
	sec_state.clear();
	recent.clear();
}

double subtitle_track::file_time(double t) const
{
	const double p = paused_total + (paused_now ? t - paused_at : 0.0);
	return t - t0 - p;
}

void subtitle_track::pause(double t)
{
	if (!running || paused_now)
		return;
	paused_now = true;
	paused_at = t;
}

void subtitle_track::resume(double t)
{
	if (!running || !paused_now)
		return;
	paused_total += t - paused_at;
	paused_now = false;
}

void subtitle_track::event(const tel_event &e)
{
	if (!running)
		return;
	tel_event f = e;
	f.t = file_time(e.t);
	recent.push_back(f);
}

std::string subtitle_track::cue(double from, double to)
{
	// the events still on show in this second (an event shows in the cue of its second and the show_s - 1 after):
	// people's (and OBS's, the head's, the link's) first, then the tracker's; the newest first within each
	std::vector<const tel_event *> ev;
	for (const auto &e : recent)
		if (e.t < to && e.t >= std::floor(from) - (show_s - 1.0f))
			ev.push_back(&e);
	std::stable_sort(ev.begin(), ev.end(), [](const tel_event *a, const tel_event *b) {
		const bool pa = a->who != by_tracker, pb = b->who != by_tracker;
		if (pa != pb)
			return pa;
		return a->t > b->t;
	});
	std::string text = sec_state;
	int n = 0;
	for (const tel_event *e : ev) {
		if (n >= max_lines)
			break;
		if (!text.empty())
			text += '\n';
		text += std::string(actor_label(e->who)) + ": " + e->detail;
		n++;
	}
	if (text.empty() || to <= from)
		return std::string();
	return std::to_string(next_no++) + "\n" + srt_time(from) + " --> " + srt_time(to) + "\n" + text + "\n\n";
}

std::string subtitle_track::tick(double t, const std::string &state)
{
	if (!running || paused_now)
		return std::string();
	const double ft = file_time(t);
	const long k = (long)std::floor(ft);
	std::string out;
	if (sec >= 0 && k != sec)
		out = cue(sec_from, (double)sec + 1.0);
	if (k != sec) {
		// (the first cue of a track carried on starts where the earlier tracking's last one ended)
		sec_from = sec < 0 && from_t >= 0.0 ? std::max((double)k, file_time(from_t)) : (double)k;
		sec = k;
		// forget what can no longer show
		recent.erase(std::remove_if(recent.begin(), recent.end(),
					    [&](const tel_event &e) { return e.t < (double)k - show_s - 1.0; }),
			     recent.end());
	}
	sec_state = state;
	return out;
}

std::string subtitle_track::stop(double t)
{
	if (!running)
		return std::string();
	std::string out;
	if (sec >= 0) {
		const double end = std::max(sec_from + 0.04, file_time(t));
		out = cue(sec_from, std::min((double)sec + 1.0, end));
	}
	running = false;
	paused_now = false;
	sec = -1;
	recent.clear();
	return out;
}

} // namespace x70
