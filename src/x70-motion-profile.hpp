#pragma once
// One motion profile for the X70 head's tracking moves: the speed follows the wanted speed with limited acceleration
// and limited jerk (an S-curve), and it may brake harder than it speeds up, as camera operators do.
//
// The head runs exactly this code on its motors (x70-head: x70_head/x70_motion_profile.h is a copy of this file), and
// the plugin runs it to know where the head will be. Keep the two copies identical.
//
// Units are whatever the caller uses (degrees, motor steps): speed in units/s, limits in units/s^2 and units/s^3.

#include <cmath>

namespace x70 {

struct profile_limits
{
	float accel; // speeding up, units/s^2
	float decel; // slowing down (and the first half of a reversal), units/s^2
	float jerk;  // how fast the acceleration itself may change, units/s^3
};

struct profile_state
{
	float v = 0.0f; // speed now
	float a = 0.0f; // acceleration now
};

// Advance the profile by dt toward the wanted speed vt.
inline void profile_step(profile_state &s, float vt, const profile_limits &lim, float dt)
{
	if (dt <= 0.0f)
		return;
	const float dv = vt - s.v;
	const float sgn = dv >= 0.0f ? 1.0f : -1.0f;
	const float j = lim.jerk;
	// Moving away from standstill uses the acceleration limit; anything that brings the speed toward zero (a stop,
	// or the first half of a reversal) uses the braking limit.
	const bool speeding_up = std::fabs(vt) > std::fabs(s.v) && vt * s.v >= 0.0f;
	const float amax = speeding_up ? lim.accel : lim.decel;
	// Speed the present acceleration will still add while it is eased back to zero at the jerk limit (or take away,
	// if it points the other way). While there is speed left to go after that, keep building toward the wanted
	// speed; once there is not, ease off. This lands on the wanted speed with no jerk above the limit.
	const float a = s.a;
	const float ease = a * a / (2.0f * j) * (a * sgn > 0.0f ? 1.0f : -1.0f);
	const float left = std::fabs(dv) - 0.5f * std::fabs(a) * dt - ease;
	float an = (a * sgn <= 0.0f || left > 0.0f) ? a + sgn * j * dt : a - sgn * j * dt;
	if (an > amax)
		an = amax;
	else if (an < -amax)
		an = -amax;
	// never above the curve from which it can still land softly
	const float cap = std::sqrt(2.0f * j * std::fabs(dv));
	if (an * sgn > cap) {
		const float soft = std::fabs(a) - j * dt;
		an = sgn * (cap > soft ? cap : soft);
	}
	float vn = s.v + 0.5f * (a + an) * dt;
	// arrived (or about to pass the wanted speed): sit exactly on it
	if ((dv >= 0.0f && vn >= vt) || (dv <= 0.0f && vn <= vt)) {
		vn = vt;
		an = 0.0f;
	}
	s.v = vn;
	s.a = an;
}

// How far the profile travels from speed v (acceleration a) until it stands still, units. Used to predict where a
// stopping camera will come to rest.
inline float profile_stop_distance(profile_state s, const profile_limits &lim, float dt = 0.005f)
{
	float d = 0.0f;
	for (int i = 0; i < 4000 && (s.v != 0.0f || s.a != 0.0f); i++) {
		profile_step(s, 0.0f, lim, dt);
		d += s.v * dt;
	}
	return d;
}

} // namespace x70
