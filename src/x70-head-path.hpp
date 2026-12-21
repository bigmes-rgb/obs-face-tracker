#pragma once
// Where the head is beyond its newest report: the speeds sent to it, rolled through its own motion profile.
//
// The head reports its angles about 40 times a second, but over Wi-Fi the reports stop now and then: 32 times for 0.3
// to 1.1 s in the 20 Dec 2026 sermon while the camera turned. Held at the newest report (carried on at its speed for a
// quarter second at most), the camera's angle stood still for the tracker: it kept asking for the speed that would
// reach him, and at 2:53 PM the camera turned 6.6 degrees in such a spell, ended 4.5 degrees past him and lost him for
// 6.5 s. The head runs the speeds it gets through the same motion profile the plugin has (x70-motion-profile.hpp), a
// lag after they are sent (head_lag_meter measures it). Rolled from the newest report over the speeds sent since, that
// says where it is: over that sermon's spells within 0.2 degrees (median) of where its next report found it, where
// the held angle was 0.44 off (median) and up to 5.2. In some spells the speeds were lost on the way too and the head
// ran on at its last one (until its deadman stops it); what is asked then does not reach the head anyway, and the next
// report puts the path right.
#include "x70-motion-profile.hpp"
#include <cmath>
#include <deque>
#include <vector>

namespace x70 {

class head_path {
public:
	struct point
	{
		double t;
		float pan, tilt;   // the motors' angles, degrees
		float vpan, vtilt; // their speeds, degrees / s
	};
	// A speed sent to the head at time t (the plugin's clock) with the limits it runs it with (the head has one profile
	// for both axes). obeyed: the head is the tracker's (not blocked, no joystick, no preset): it does what is sent.
	void sent(double t, float vpan, float vtilt, const profile_limits &lim, bool obeyed)
	{
		if (!cmds.empty() && t < cmds.back().t)
			cmds.clear();
		cmds.push_back({t, vpan, vtilt, lim, obeyed});
		while (cmds.size() > 2 && t - cmds[1].t > KEEP_S)
			cmds.pop_front();
	}
	// A report: the motors' angles and speeds at time t (the head's clock as plugin time)
	void reported(double t, float pan, float tilt, float vpan, float vtilt)
	{
		if (!reps.empty() && t <= reps.back().t)
			return;
		reps.push_back({t, pan, tilt, vpan, vtilt});
		while (reps.size() > 2 && t - reps[1].t > SETTLE_S + 0.5)
			reps.pop_front();
	}
	// The motors' path from the newest report to t_end, a point every step s and one at t_end (the first point is the
	// report itself). lag: how long after a speed is sent the head acts on it. False before the first report, when the
	// head was not the tracker's in that time (it went its own way: a joystick, a preset), or nothing was sent in it.
	bool path(double t_end, float lag, float step, std::vector<point> &out) const
	{
		out.clear();
		if (reps.empty() || cmds.empty())
			return false;
		const point &r = reps.back();
		// from a report up to SETTLE_S before the newest: the profile's acceleration, which a report does not carry,
		// settles on the way (each report on the way sets the speeds again, and the angles)
		size_t k = reps.size() - 1;
		while (k > 0 && r.t - reps[k - 1].t <= SETTLE_S)
			k--;
		double t = reps[k].t;
		if (cmds.front().t > t - lag)
			return false; // the speeds sent then are not all known
		for (size_t i = 0; i < cmds.size(); i++)
			if (cmds[i].t > r.t - lag - 0.5 && !cmds[i].obeyed)
				return false;
		profile_state sp, st;
		float pan = reps[k].pan, tilt = reps[k].tilt;
		sp.v = reps[k].vpan;
		st.v = reps[k].vtilt;
		size_t ci = 0, ri = k + 1;
		auto roll = [&](double t_to) {
			while (t < t_to - 1e-9) {
				const double h = std::min((double)SUB_S, t_to - t);
				// the speed in effect in the middle of the step: sent lag before (the head stops by itself when none has
				// come for DEADMAN_S)
				const double ts = t + 0.5 * h - lag;
				while (ci + 1 < cmds.size() && cmds[ci + 1].t <= ts)
					ci++;
				const cmd_s &c = cmds[ci];
				const bool dead = ts - c.t > DEADMAN_S;
				const float vp0 = sp.v, vt0 = st.v;
				profile_step(sp, dead ? 0.0f : c.vp, c.lim, (float)h);
				profile_step(st, dead ? 0.0f : c.vt, c.lim, (float)h);
				pan += 0.5f * (vp0 + sp.v) * (float)h;
				tilt += 0.5f * (vt0 + st.v) * (float)h;
				t += h;
			}
		};
		for (; ri < reps.size(); ri++) {
			roll(reps[ri].t);
			pan = reps[ri].pan;
			tilt = reps[ri].tilt;
			sp.v = reps[ri].vpan;
			st.v = reps[ri].vtilt;
		}
		out.push_back({t, pan, tilt, sp.v, st.v});
		while (t < t_end - 1e-9) {
			roll(std::min(t_end, t + (double)step));
			out.push_back({t, pan, tilt, sp.v, st.v});
		}
		return true;
	}
	void reset()
	{
		cmds.clear();
		reps.clear();
	}

	static constexpr double SETTLE_S = 0.3; // the profile's acceleration settles over this before the newest report
	static constexpr double KEEP_S = 3.0;   // speeds sent are kept this long
	static constexpr double DEADMAN_S = 0.6; // the head eases to a stop when no speed has come for this long
	static constexpr float SUB_S = 0.005f;
	static constexpr float LAG_DEFAULT = 0.1f; // until the head's lag is measured, s

private:
	struct cmd_s
	{
		double t;
		float vp, vt;
		profile_limits lim;
		bool obeyed;
	};
	std::deque<cmd_s> cmds;
	std::deque<point> reps;
};

} // namespace x70
