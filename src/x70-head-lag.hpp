#pragma once
// How long the head takes to act on a speed sent to it, measured all the time from its own reports.
//
// The plugin sends a speed; over the link (Wi-Fi) the head gets it a moment later, and its motion profile takes the
// motor there (x70-motion-profile.hpp: the same code runs on the head). The head reports its motor's speed, timed by
// its own clock. Rolling the profile over the speeds sent, shifted by a lag L, gives the speeds the head should have
// reported; the L that fits the reports best is the lag. Only the starts, stops and changes of a move tell it (at a
// steady speed any L fits), so a window counts only when its fit is sharp, and a window where the head was not the
// tracker's (blocked, joystick, calibrating) or its reports stopped (a Wi-Fi spell) is left out. The law was tuned with
// a head that acts LAG_TUNED s after a speed is sent (the tests' simulated head, as this meter measures it); what the
// real head takes beyond that, the law allows for (law_input::head_lag). The simulated head with a link of 0.008 to
// 0.22 s is measured within 0.005 s. Run afterwards over the 20 Dec 2026 sermon's session log (whose rows add about
// 0.02 s), the church's head: 0.08-0.23 s (5-95 %), median 0.13 s, the longest in the minutes the Wi-Fi was worst.
#include "x70-motion-profile.hpp"
#include <algorithm>
#include <cmath>
#include <deque>
#include <vector>

namespace x70 {

class head_lag_meter {
public:
	// A speed sent to the head at time t (the plugin's clock), with the profile limits it runs it with; obeyed: the
	// head is the tracker's (not blocked, no joystick, no preset)
	void sent(double t, float v, const profile_limits &lim, bool obeyed)
	{
		if (!cmds.empty() && t < cmds.back().t)
			cmds.clear();
		cmds.push_back({t, v, lim, obeyed});
		while (!cmds.empty() && t - cmds.front().t > WINDOW_S + L_MAX + 1.0)
			cmds.pop_front();
	}
	// The head's report: its motor's speed at time t (the head's clock, as plugin time)
	void reported(double t, float v)
	{
		if (!reps.empty() && t <= reps.back().t)
			return;
		reps.push_back({t, v});
		while (!reps.empty() && t - reps.front().t > WINDOW_S + 1.0)
			reps.pop_front();
	}
	// Fits now and then. v_low: speeds below this tell little (the head's own start and stop speeds), degrees / s.
	void update(double now, float v_low)
	{
		if (now - last_fit < FIT_EVERY_S)
			return;
		last_fit = now;
		float l = 0.0f;
		if (fit(v_low, l)) {
			fits.push_back(l);
			while (fits.size() > KEEP)
				fits.pop_front();
		}
	}
	// The lag, s: the median of the recent fits; -1 until NEED of them
	float lag() const
	{
		if (fits.size() < NEED)
			return -1.0f;
		std::vector<float> v(fits.begin(), fits.end());
		std::sort(v.begin(), v.end());
		return v[v.size() / 2];
	}
	// ... beyond the lag the law was tuned with (0 until known)
	float extra() const
	{
		const float l = lag();
		return l < 0.0f ? 0.0f : std::max(0.0f, std::min(EXTRA_MAX, l - LAG_TUNED));
	}
	int fits_n() const { return (int)fits.size(); }
	// The speeds that tell little, for a picture width_deg wide, degrees / s: the head starts and stops its motor at one
	// full step a second (V_START in the head's firmware: 0.8 degrees / s at a gear of 2.27, less at a bigger one),
	// and its reported speed jumps there, which the profile alone does not
	static float v_low(float width_deg) { return std::max(1.0f, 0.06f * width_deg); }
	void reset()
	{
		cmds.clear();
		reps.clear();
	}

	static constexpr double WINDOW_S = 6.0, FIT_EVERY_S = 3.0;
	static constexpr float L_MAX = 0.40f, L_STEP = 0.01f, SUB_S = 0.005f;
	static constexpr size_t KEEP = 15, NEED = 3; // about a minute of fits (half the windows give one)
	static constexpr float SE_MAX = 0.02f;       // a fit sharper than this, s
	static constexpr int N_MIN = 30;             // reports that tell something
	static constexpr float LAG_TUNED = 0.009f;   // tests/x70-sim.hpp's head, Wi-Fi 0.008 s: measured 0.009 s
	static constexpr float EXTRA_MAX = 0.25f;

private:
	struct cmd_s
	{
		double t;
		float v;
		profile_limits lim;
		bool obeyed;
	};
	struct rep_s
	{
		double t;
		float v;
	};
	std::deque<cmd_s> cmds;
	std::deque<rep_s> reps;
	std::deque<float> fits;
	double last_fit = -1e18;

	bool fit(float v_low, float &l_best)
	{
		if (reps.size() < 2 || cmds.empty())
			return false;
		const double t1 = reps.back().t, t0 = t1 - WINDOW_S;
		if (reps.front().t > t0 || cmds.front().t > t0 - L_MAX)
			return false; // not a whole window yet
		// the head the tracker's throughout, speeds sent without a break, reports without a spell
		size_t c0 = 0;
		while (c0 + 1 < cmds.size() && cmds[c0 + 1].t <= t0 - L_MAX)
			c0++;
		for (size_t i = c0; i < cmds.size() && cmds[i].t <= t1; i++)
			if (!cmds[i].obeyed || (i > c0 && cmds[i].t - cmds[i - 1].t > 0.25))
				return false;
		size_t r0 = 0;
		while (r0 + 1 < reps.size() && reps[r0 + 1].t <= t0)
			r0++;
		for (size_t i = r0 + 1; i < reps.size(); i++)
			if (reps[i].t - reps[i - 1].t > 0.25)
				return false;
		const int NL = (int)std::lround(L_MAX / L_STEP) + 1;
		std::vector<double> sse(NL, 0.0);
		int n_used = 0;
		for (int k = 0; k < NL; k++) {
			const double L = k * (double)L_STEP;
			profile_state s;
			s.v = reps[r0].v;
			s.a = 0.0f;
			double t = reps[r0].t;
			size_t ci = c0;
			int n = 0;
			for (size_t i = r0 + 1; i < reps.size(); i++) {
				const double tr = reps[i].t;
				while (t < tr - 1e-9) {
					const double h = std::min((double)SUB_S, tr - t);
					while (ci + 1 < cmds.size() && cmds[ci + 1].t <= t + 0.5 * h - L)
						ci++; // (the speed in effect in the middle of the step)
					profile_step(s, cmds[ci].v, cmds[ci].lim, (float)h);
					t += h;
				}
				// (the first half second settles the profile's acceleration, unknown at the start)
				if (tr - reps[r0].t < 0.5 || (std::fabs(reps[i].v) < v_low && std::fabs(s.v) < v_low))
					continue;
				const double d = (double)s.v - reps[i].v;
				sse[k] += d * d;
				n++;
			}
			n_used = std::max(n_used, n);
		}
		if (n_used < N_MIN)
			return false;
		int kb = 0;
		for (int k = 1; k < NL; k++)
			if (sse[k] < sse[kb])
				kb = k;
		if (kb == 0 || kb == NL - 1)
			return false; // at the edge of what is tried: not a measurement
		const double a = sse[kb - 1], b = sse[kb], c = sse[kb + 1];
		const double curv = (a - 2.0 * b + c) / ((double)L_STEP * L_STEP);
		if (curv <= 0.0)
			return false;
		const double shift = 0.5 * (a - c) / (a - 2.0 * b + c);
		const double l = (kb + std::max(-0.5, std::min(0.5, shift))) * (double)L_STEP;
		// how sharp: the noise of one report against how fast the misfit grows away from the best lag
		const double var = b / std::max(1, n_used - 1);
		const double se = std::sqrt(2.0 * var / curv);
		if (!(se < SE_MAX))
			return false;
		l_best = (float)l;
		return true;
	}
};

} // namespace x70
