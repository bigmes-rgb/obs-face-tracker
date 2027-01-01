#include "x70-shot-desk.hpp"
#include <algorithm>
#include <cmath>

namespace x70 {

// Nothing is held back: what is known of him ends before the picture that goes out (shot_settings::for_hold).
shot_desk::shot_desk() : pan(shot_settings::for_hold(0.0f)), tilt(shot_settings::tilt_for_hold(0.0f)) {}

// "Update tracking" brings a new tracking core to a plugin whose filter still holds the picture back: it gets the
// settings made for that.
void shot_desk::settings_for(double hold)
{
	const bool h = hold > (held ? 0.6 : 0.9);
	if (h == held)
		return;
	held = h;
	pan = shot_planner(h ? shot_settings::for_hold(2.0f) : led ? shot_settings::live_led() : shot_settings::live());
	tilt = shot_planner(shot_settings::tilt_for_hold(h ? 2.0f : 0.0f));
}

void shot_desk::leads(bool on)
{
	if (on == led)
		return;
	led = on;
	if (!held)
		pan = shot_planner(led ? shot_settings::live_led() : shot_settings::live());
}

bool shot_desk::planned(double now, double t, float &pan_deg, float &vpan) const
{
	double p = 0.0, v = 0.0;
	if (held || !led || now - asked > 1.0 || !pan.planned(t, p, v) || !std::isfinite(p) || !std::isfinite(v))
		return false;
	pan_deg = (float)p;
	vpan = (float)v;
	return true;
}

void shot_desk::reset()
{
	const bool l = led;
	*this = shot_desk();
	leads(l);
}

void shot_desk::lens(double t, float p, float tl)
{
	pan.camera(t, p);
	tilt.camera(t, tl);
}

void shot_desk::look(double t_arrival, float x, float y)
{
	if (waiting.size() >= 200)
		waiting.pop_front();
	waiting.push_back({t_arrival, x, y});
}

void shot_desk::tick(double now, const head_history &h, const camera_geometry &g, bool ours, bool with_tilt,
		     float frame_x_deg, float head_y_deg)
{
	const float dt = tick_t < 0.0 ? 0.0f : (float)std::min(0.1, std::max(0.0, now - tick_t));
	tick_t = now;
	tilt_too = with_tilt;
	const float want = now - asked < 1.0 ? 1.0f + 2.0f * margin_in_use : 1.0f;
	scale += std::max(-0.1f * dt, std::min(0.1f * dt, want - scale));
	if (!ours) {
		waiting.clear();
		if (now - away_t > 0.05) {
			away_t = now;
			pan.lost(now - g.video_delay);
			tilt.lost(now - g.video_delay);
		}
		return;
	}
	// A place is put on the stage once the head's reports cover the moment of its picture (a few hundredths of a
	// second after it was taken, so long before the picture itself is here: nothing waits for it).
	head_history::sample nr{};
	if (!h.latest(nr))
		return;
	while (!waiting.empty()) {
		const look_s l = waiting.front();
		const double tc = l.t - g.video_delay;
		if (tc > nr.t)
			break;
		waiting.pop_front();
		float hp, ht;
		if (h.spanned(tc) || !h.at(tc, hp, ht))
			continue;
		pan.him(tc, hp + g.pan_of(l.x) - frame_x_deg, 1.0f);
		tilt.him(tc, ht + g.tilt_of(l.y) - head_y_deg, 1.0f);
	}
	while (!waiting.empty() && now - waiting.front().t > 1.5)
		waiting.pop_front();
}

bool shot_desk::ask(double now, double t_arrival, float margin, const head_history &h, const camera_geometry &g,
		    float &x, float &y)
{
	x = y = 0.0f;
	asked = now;
	margin_in_use = margin = std::max(0.0f, std::min(0.2f, margin));
	settings_for(now - t_arrival);
	const double tc = t_arrival - g.video_delay;
	said_t = tc;
	if (!g.valid() || h.empty()) {
		said_x = said_y = 0.0f;
		return false;
	}
	const float w = g.width_deg() / (1.0f + 2.0f * margin), ht = g.height_deg() / (1.0f + 2.0f * margin);
	pan.set.margin = tilt.set.margin = margin;
	// (Pictures from a spell without the head's reports: the planner holds the crop and eases it back.)
	const auto inside = [&](float v) { return std::isfinite(v) ? std::max(-margin, std::min(margin, v)) : 0.0f; };
	said_x = inside(pan.at(tc, w) / w);
	said_y = tilt_too ? inside(tilt.at(tc, ht) / ht) : 0.0f;
	x = said_x;
	y = said_y;
	return true;
}

} // namespace x70
