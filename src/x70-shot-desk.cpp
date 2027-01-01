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
	pan = shot_planner(shot_settings::for_hold(h ? 2.0f : 0.0f));
	tilt = shot_planner(shot_settings::tilt_for_hold(h ? 2.0f : 0.0f));
}

void shot_desk::reset()
{
	*this = shot_desk();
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
	// (found on the spot in that picture, or a newer one, already: the same place once more)
	if (t_arrival > spot_t + 1e-4)
		waiting.push_back({t_arrival, x, y});
	if (told.size() >= 8)
		told.pop_front();
	told.push_back({t_arrival, x, y});
}

void shot_desk::tick(double now, const head_history &h, const camera_geometry &g, bool ours, bool with_tilt,
		     float frame_x_deg, float head_y_deg)
{
	const float dt = tick_t < 0.0 ? 0.0f : (float)std::min(0.1, std::max(0.0, now - tick_t));
	tick_t = now;
	tilt_too = with_tilt;
	const float want = now - asked < 1.0 ? 1.0f + 2.0f * margin_in_use : 1.0f;
	scale += std::max(-0.1f * dt, std::min(0.1f * dt, want - scale));
	is_ours = ours;
	belongs_x = frame_x_deg;
	belongs_y = head_y_deg;
	if (!ours) {
		waiting.clear();
		told.clear();
		if (now - away_t > 0.05) {
			away_t = now;
			pan.lost(now - g.video_delay);
			tilt.lost(now - g.video_delay);
		}
		return;
	}
	place_looks(h, g);
	while (!waiting.empty() && now - waiting.front().t > 1.5)
		waiting.pop_front();
}

// A place is put on the stage once the head's reports cover the moment of its picture (a few hundredths of a second after
// it was taken, so long before the picture itself is here: nothing waits for it).
void shot_desk::place_looks(const head_history &h, const camera_geometry &g)
{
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
		pan.him(tc, hp + g.pan_of(l.x) - belongs_x, 1.0f);
		tilt.him(tc, ht + g.tilt_of(l.y) - belongs_y, 1.0f);
	}
}

bool shot_desk::ask(double now, double t_arrival, float margin, const head_history &h, const camera_geometry &g,
		    float &x, float &y, const spot_s *spot)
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
	// (only from a place the tracker itself has taken: what it refuses is not told here, and nothing counts from it)
	if (spot && is_ours && t_arrival > spot_t + 1e-4)
		for (const look_s &l : told)
			if (std::fabs(l.t - spot->from) < 1e-4) {
				spot_t = t_arrival;
				waiting.push_back({t_arrival, l.x + spot->dx, l.y + spot->dy});
				place_looks(h, g);
				break;
			}
	// (Pictures from a spell without the head's reports: the planner holds the crop and eases it back.)
	const auto inside = [&](float v) { return std::isfinite(v) ? std::max(-margin, std::min(margin, v)) : 0.0f; };
	said_x = inside(pan.at(tc, w) / w);
	said_y = tilt_too ? inside(tilt.at(tc, ht) / ht) : 0.0f;
	x = said_x;
	y = said_y;
	return true;
}

} // namespace x70
