#include "x70-shot-desk.hpp"
#include <algorithm>
#include <cmath>

namespace x70 {

shot_desk::shot_desk() : pan(shot_settings::pan()), tilt(shot_settings::tilt()) {}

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
	// second later): the picture goes out a second after it came in, there is time to do it right.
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
	const float dt = ask_t < 0.0 ? 0.0f : (float)std::min(0.1, std::max(0.0, now - ask_t));
	ask_t = now;
	const double tc = t_arrival - g.video_delay;
	said_t = tc;
	if (!g.valid() || h.empty()) {
		said_x = said_y = sure = 0.0f;
		stay[0] = stay[1] = stay_v[0] = stay_v[1] = 0.0f;
		return false;
	}
	const float w = g.width_deg() / (1.0f + 2.0f * margin), ht = g.height_deg() / (1.0f + 2.0f * margin);
	pan.set.margin = tilt.set.margin = margin;
	const float to[2] = {pan.at(tc, w) / w, tilt_too ? tilt.at(tc, ht) / ht : 0.0f};
	// Where the lens pointed has to be known. Over a spell without reports (Wi-Fi) that outlasts the second the
	// pictures wait, the crop stays where it is, running out softly, and the picture moves as the camera does; then it
	// goes over to the plan again, in 1.5 s along a curve that starts and ends without a push. (Back to the middle
	// instead, the picture jolted in mid-walk; within a second, the way back alone could push twice as hard as a
	// good start of the camera.)
	const bool known = h.known(tc - 0.1, tc + 0.1);
	sure = known ? std::min(1.0f, sure + dt / 1.5f) : 0.0f;
	const float k = sure * sure * sure * (10.0f - 15.0f * sure + 6.0f * sure * sure);
	float *said[2] = {&said_x, &said_y};
	for (int i = 0; i < 2; i++) {
		const float was = *said[i];
		stay[i] = std::max(-margin, std::min(margin, stay[i] + stay_v[i] * dt));
		stay_v[i] *= std::exp(-dt / 0.25f);
		const float plan = std::isfinite(to[i]) ? std::max(-margin, std::min(margin, to[i])) : 0.0f;
		*said[i] = known ? stay[i] + k * (plan - stay[i]) : stay[i];
		if (sure >= 1.0f) { // (from here it would go on, should the reports stop now)
			stay[i] = *said[i];
			if (dt > 1e-4f)
				stay_v[i] += std::min(1.0f, dt / 0.05f) * ((*said[i] - was) / dt - stay_v[i]);
		}
	}
	x = said_x;
	y = said_y;
	return true;
}

} // namespace x70
