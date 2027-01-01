#include "x70-framing-law.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace x70 {

static inline float clampf(float v, float lo, float hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}
static inline int sgn(float v)
{
	return v > 0.0f ? 1 : (v < 0.0f ? -1 : 0);
}

void feel_calm(law_settings &s)
{
	s.accel = 0.45f;
	s.decel = 0.8f;
	s.jerk = 2.5f;
	s.kp = 1.0f;
	s.t_on = 0.18f;
	s.heading_far = 2.0f;
	s.confirm = 0.15f;
	s.reframe_after = 3.5f;
	s.reframe_speed = 0.03f;
	s.tilt_reframe_after = 3.0f;
	s.tilt_reframe_speed = 0.02f;
}

void feel_normal(law_settings &s)
{
	s.accel = 0.7f;
	s.decel = 1.2f;
	s.jerk = 4.0f;
	s.kp = 1.3f;
	s.t_on = 0.12f;
	s.heading_far = 1.5f;
	s.confirm = 0.1f;
	s.reframe_after = 2.5f;
	s.reframe_speed = 0.04f;
	s.tilt_reframe_after = 2.0f;
	s.tilt_reframe_speed = 0.025f;
}

// The operator nobody notices: with him at once, softly, and he stays in the middle. The operator's hand (see
// law_settings), with Normal's limits. (Until 27 Dec 2026 it was Normal with quicker decisions and harder pushes,
// 1.2 / 2.0 / 8.0: still late on a small move, only faster.)
void feel_lively(law_settings &s)
{
	feel_normal(s);
	s.hand_k = 0.9f;
}

void feel_predictive(law_settings &s)
{
	feel_normal(s);
	s.predictive = true;
}

void framing_law::reset()
{
	pm = pan_mode::rest;
	tm = tilt_mode::rest;
	anchor_ok = false;
	on_t = off_t = out_t = 0.0f;
	dir = 0;
	rev_t = 0.0f;
	walk_t = 9.0f;
	drift_out = false;
	catching = false;
	pan_f_ok = false;
	tilt_episode = false;
	tilt_hold_t = 0.0f;
	tilt_together_t = 0.0f;
	tilt_pinned = false;
	cut_ago = 9.0f;
	out_conf = 0.0f;
	lead_now = 0.0f;
	pursue_left = pursue_v = pursue_deg = 0.0f;
	last_pace = 0.0f;
	plan_last_u = 0.0f;
	cmd_prev = 0.0f;
	hand_ok = hand_on = false;
	last_vpan = 0.0f;
	tilt_out_t = tilt_on_t = 0.0f;
	tilt_f_ok = false;
	head_f = 0.0f;
	was_found = false;
	last_err = 0.0f;
	seen_for = 0.0f;
}

// Tilting down to a head that is low waits this much longer than tilting up, and ends this far (share of the band)
// before the head is at its place: a little more room above him costs nothing, going down after a nod cuts his head off.
// (chosen on the head movement of 27 Dec 2026: 45 minutes of three sessions; see tilt_nod_test in tests/test-x70-law.cpp)
static constexpr float TILT_DOWN_WAIT = 3.0f;
static constexpr float TILT_DOWN_STOP = 0.6f;

// The operator's hand with detector looks only (a few a second, no follower): asks for this much less.
static constexpr float HAND_ROUGH = 1.6f;

law_output framing_law::step(const law_input &in, float dt)
{
	law_output o;
	const float W = std::max(0.5f, in.width_deg), H = std::max(0.3f, in.height_deg);
	o.pan_lim = profile_limits{set.accel * W, set.decel * W, set.jerk * W};
	// tilt is the calm axis: gentler limits
	o.tilt_lim = profile_limits{0.6f * set.accel * H, 0.8f * set.decel * H, 0.6f * set.jerk * H};

	o.pace = in.subj_vpan_pace;
	if (!in.obeyed) {
		// The head is not ours (blocked, joystick in hand, motors off, preset): ask nothing, start from rest after.
		reset();
		o.flags |= LF_NOT_OURS;
		o.pmode = pm;
		o.tmode = tm;
		return o;
	}

	// ---------------- pan ----------------
	const float look = set.lookahead;
	const float bh = std::max(0.05f, in.body_deg);
	const float C = set.comfort * W;
	const float far_px = set.far_off * W;
	const float e = (in.subj_pan + in.subj_vpan * look) - (in.cam_pan + in.cam_vpan * look) - in.frame_x_deg;
	const float v = in.subj_vpan;
	o.err_pan = e;
	// where he was measured (not moved forward), averaged over half a second on the stage
	const float pan_meas = in.subj_pan - in.subj_vpan * in.subj_age;
	pan_f = pan_f_ok ? pan_f + (pan_meas - pan_f) * std::min(1.0f, dt / 0.5f) : pan_meas;
	pan_f_ok = in.found;
	const float e_stand = pan_f - in.cam_pan - in.frame_x_deg;

	if (!in.found) {
		// Just lost while following him toward the edge of the picture: keep turning his way for a moment, he is most
		// likely just beyond the edge. Otherwise hold still.
		// Nobody steers this move, so it stays inside what was seen: he was walking that way (his pace over the last
		// second, from his sightings), the camera goes on at that pace and not at the speed it was catching up
		// with, and for PURSUE_W of the picture's width at most: about where he would be had he stopped just past
		// the edge. Not when he is "lost" only because the head's reports stopped (the camera's angle is not known,
		// so neither is his place: that spell is waited out). (At the catch-up speed for 2 s the camera went 10
		// degrees past a man who had stopped at the edge of a picture 9 degrees wide, and stood on nothing for 13 s.)
		const float pace = last_pace;
		if (was_found && pm == pan_mode::follow && set.pursuit > 0.0f && !in.cam_unknown &&
		    std::fabs(last_err) > 0.25f * W && sgn(last_err) == sgn(last_vpan) &&
		    std::fabs(last_vpan) > 0.05f * W && sgn(pace) == sgn(last_vpan) &&
		    std::fabs(pace) > PURSUE_PACE * bh) {
			pm = pan_mode::pursue;
			pursue_left = set.pursuit;
			pursue_v = sgn(last_vpan) * std::min(std::fabs(last_vpan), std::fabs(pace));
			pursue_deg = PURSUE_W * W;
		}
		if (pm == pan_mode::pursue) {
			pursue_left -= dt;
			pursue_deg -= std::fabs(pursue_v) * dt;
			const bool on = pursue_left > 0.0f && pursue_deg > 0.0f && !in.cam_unknown;
			o.vpan = on ? pursue_v : 0.0f;
			if (!on)
				pm = pan_mode::rest;
		} else {
			pm = pan_mode::rest;
		}
		anchor_ok = false;
		on_t = off_t = out_t = 0.0f;
		dir = 0;
		lead_now = 0.0f;
		was_found = false;
		seen_for = 0.0f;
		tm = tilt_mode::rest;
		cut_ago = 9.0f;
		tilt_out_t = tilt_on_t = 0.0f;
		tilt_f_ok = false;
		o.flags |= LF_LOST;
		o.v_rule = o.vpan;
		o.pmode = pm;
		o.tmode = tm;
		last_vpan = o.vpan;
		plan_last_u = o.vpan;
		return o;
	}
	if (pm == pan_mode::pursue)
		pm = pan_mode::follow; // seen again while pursuing: follow him from here

	// His speed for decisions: the more cautious of the smooth and the quick estimate (the smooth one lags when he
	// slows down, so a single step would look like the start of a walk).
	const float vq_in = in.subj_vpan_quick;
	const float vdec = sgn(vq_in) != sgn(v) ? 0.0f : (std::fabs(vq_in) < std::fabs(v) ? vq_in : v);
	// detector looks only (no per-frame follower): the speed is noisier, so ask for more evidence
	const float v_on = set.v_on * bh * (in.precise ? 1.0f : 1.6f);
	const float t_on = set.t_on * (in.precise ? 1.0f : 2.0f);
	// travelling: fast, and the same way for t_on
	const bool fast = std::fabs(vdec) > v_on;
	if (fast && (dir == 0 || sgn(vdec) == dir))
		on_t += dt;
	else if (fast)
		on_t = dt;
	else
		on_t = std::max(0.0f, on_t - 2.0f * dt);
	if (pm == pan_mode::follow) {
		// While following, the direction is held (the camera never swings back on a wobble of the estimate), unless
		// he really turns round and walks the other way.
		rev_t = (fast && dir != 0 && sgn(vdec) == -dir) ? rev_t + dt : 0.0f;
		if (rev_t >= 2.0f * t_on) {
			dir = sgn(vdec);
			rev_t = 0.0f;
		}
	} else if (fast) {
		dir = sgn(vdec);
	} else if (on_t == 0.0f) {
		dir = 0;
	}
	// how long since he last travelled the way the camera follows: the "never swing back" rule covers his walk and
	// the wobble at its end, not a slow turn-round afterwards (the camera froze 44 % off on the real head)
	walk_t = (fast && dir != 0 && sgn(vdec) == dir) ? 0.0f : walk_t + dt;
	const float vstop = std::min(std::fabs(v), std::fabs(in.subj_vpan_quick));
	off_t = vstop < set.v_off * bh ? off_t + dt : 0.0f;

	if (!anchor_ok) {
		anchor = in.subj_pan;
		anchor_ok = true;
	}
	// For deciding, his place is moved forward with the cautious speed as well (moving it forward with the smooth
	// speed overshoots exactly when he is planting his foot at the end of a step).
	const float e_dec = e - (v - vdec) * (in.subj_age + look);
	const float heading = e_dec + vdec * set.horizon;
	// heading out of the comfort box soon, and already well on the way (a single step that ends inside the box does
	// not qualify: it slows down before it gets there)
	// Two ways out: he has reached the edge of the comfort box while travelling, or he is well on the way and heading
	// clearly beyond it. (Measured position and speed carry about 0.3 degrees and 0.4 degrees/s of uncertainty at
	// the end of a step, so a step that stops inside the box must not count.)
	const bool heading_out = fast && sgn(vdec) == sgn(heading) &&
				 (std::fabs(e_dec) >= C ||
				  (std::fabs(e_dec) > set.start_frac * C && std::fabs(heading) > set.heading_far * C));
	const bool moved = std::fabs(in.subj_pan - anchor) > set.disp * bh;
	// the way out must hold for a moment (a noise spike in the estimate lasts a frame or two)
	out_conf = heading_out ? out_conf + dt : 0.0f;
	// A slow, steady drift (too slow for "travelling"): he left the comfort box and kept going the same way, on the
	// stage, for drift_dist body heights. Then the camera goes with him instead of waiting until he is far off (he
	// got 35 % off on the real head). A single step stops just past the edge of the box and is eased back later.
	// (Judged on where he was measured, averaged: his speed is too noisy at these speeds to time it.)
	if (pm != pan_mode::follow && std::fabs(e_stand) > C) {
		if (!drift_out) {
			drift_out = true;
			drift_p0 = pan_f;
			drift_side = sgn(e_stand);
		}
		drift_p0 = drift_side > 0 ? std::min(drift_p0, pan_f) : std::max(drift_p0, pan_f);
	} else {
		drift_out = false;
	}
	const bool drifted = drift_out && sgn(e_stand) == drift_side &&
			     (pan_f - drift_p0) * (float)drift_side > set.drift_dist * bh * (in.precise ? 1.0f : 1.5f);
	const bool start_walk = on_t >= t_on && moved && out_conf >= set.confirm;
	const bool start_far = std::fabs(e) > far_px;
	const bool start = start_walk || start_far || (drifted && moved);
	if (on_t >= t_on)
		o.flags |= LF_FAST;
	if (heading_out)
		o.flags |= LF_HEADING_OUT;
	if (moved)
		o.flags |= LF_MOVED;
	if (drifted)
		o.flags |= LF_DRIFTED;
#ifdef X70_LAW_DEBUG
	if (start && pm != pan_mode::follow)
		fprintf(stderr,
			"start t=%.3f e=%.3f e_dec=%.3f v=%.3f vq=%.3f vdec=%.3f heading=%.3f C=%.3f on=%.3f moved=%d\n",
			in.t, e, e_dec, v, vq_in, vdec, heading, C, on_t, (int)moved);
#endif

	switch (pm) {
	case pan_mode::rest:
	case pan_mode::reframe:
	case pan_mode::hold:
		if (start) {
			pm = pan_mode::follow;
			o.start_why = start_walk ? START_WALK : (start_far ? START_FAR : START_DRIFT);
			out_t = 0.0f;
			// far off: the camera catches up with him, and finishes the move (near the framing point, as a reframe)
			// even if he stands
			catching = std::fabs(e) > far_px;
			gliding = start_walk && !catching && set.glide_v > 0.0f;
			move_p0 = anchor;
		}
		break;
	case pan_mode::follow:
		// He stopped: the move ends near him, or (catching up with him from far off) on him. A catch-up that ran past
		// him ends there too: while following the camera never swings back, so it stood still, following, off him
		// until he moved again (20 Dec 2026: 6 times in 25 minutes, 10-18 % of the picture off him, the worst for
		// 8 s). From the hold the reframe brings him back, as after any move.
		if (off_t >= set.t_off &&
		    (std::fabs(e) < (catching ? 0.3f * C : far_px) || (catching && dir != 0 && e * (float)dir < 0.0f)))
			pm = pan_mode::hold;
		break;
	default:
		break;
	}
	if (pm == pan_mode::hold && std::fabs(in.cam_vpan) < 0.003f * W && off_t > 0.0f) {
		pm = pan_mode::rest;
		anchor = in.subj_pan;
	}
	if (pm == pan_mode::rest) {
		// where he stands, slowly updated, so a sway never adds up to "moved"
		if (on_t == 0.0f)
			anchor += (in.subj_pan - anchor) * std::min(1.0f, dt / 1.5f);
		// (whether he stands outside the comfort box is judged on where he was measured, averaged over half a
		// second, not moved forward with a speed that is mostly noise while he stands: a step that ends just outside
		// the box flickered in and out of it, and the reframe came 5 s late)
		out_t = (std::fabs(e_stand) > C && !fast) ? out_t + dt : std::max(0.0f, out_t - 2.0f * dt);
		if (out_t > 0.0f)
			o.flags |= LF_OUTSIDE;
		if (out_t >= set.reframe_after)
			pm = pan_mode::reframe;
	}
	if (pm == pan_mode::reframe && std::fabs(e) < 0.3f * C) {
		pm = pan_mode::rest;
		out_t = 0.0f;
		anchor = in.subj_pan;
	}

	switch (pm) {
	case pan_mode::follow: {
		// The camera turns at his pace, his speed over the last second, not at the speed of the moment: a walking body
		// speeds up and slows down with every step (1-4 degrees/s within one walk on the 6 Dec sermon, in a picture 9
		// degrees wide), and following that made the picture surge one or two times a second. When he is clearly
		// stopping (his speed over the last quarter second has fallen well below his pace, or turned), the camera
		// slows with him at once instead of a second later, and does not run past him.
		const float vq = in.subj_vpan_quick;
		const float pace = in.subj_vpan_pace;
		const bool stopping = sgn(vq) != sgn(pace) || std::fabs(vq) < set.pace_stop * std::fabs(pace);
		const float vff = stopping ? (sgn(vq) == sgn(pace) ? vq : 0.0f) : pace;
		const float want = set.lead * W * clampf(vff / (0.15f * W), -1.0f, 1.0f);
		lead_now += (want - lead_now) * std::min(1.0f, dt / 0.6f);
		// Catch up with him at most as fast as the head can still brake before the framing point: the trim never
		// asks for a speed the camera cannot stop from in time (the braking curve the head uses at its limits).
		// Aim where the camera can stop with him, not level with him: it learns he stopped only a reaction time later
		// (the picture's age, the time to call him stopped, the head's lookahead), and at his speed it would run past
		// him by that much. (Independent audit, 1 Dec: moves ending more than 3 % past him 27 % -> 10 % on the sermon.)
		// (catching up with someone far off, the move ends on him, as before)
		// A head slower to act than the one this was tuned with (the link and the head itself, measured as it runs)
		// carries the camera on that much longer after he stops: the aim allows for it, and the trim is gentler by as
		// much (a correction that lands later must ask for less, or it overshoots and comes back).
		const float slow = clampf(in.head_lag, 0.0f, HEAD_LAG_MAX);
		const float react = catching ? 0.0f : std::min(0.45f + slow, in.subj_age + set.t_off + look + slow);
		float gap = e + lead_now - vff * react;
		// Small offsets are left alone while following: the trim takes in only what lies beyond trim_dead of the
		// comfort box (his measured place jitters by about 1 % of the width, and a trim on all of it made the speed
		// twitch with it).
		{
			const float dead = set.trim_dead * C;
			gap = std::fabs(gap) <= dead ? 0.0f : gap - (float)sgn(gap) * dead;
		}
		float trim = set.kp * (REACT0 / (REACT0 + slow)) * gap;
		const float brake = 0.7f * o.pan_lim.decel; // a margin for the jerk-limited start of the braking
		const float trim_cap = std::sqrt(2.0f * brake * std::fabs(gap));
		if (std::fabs(trim) > trim_cap) {
			trim = (float)sgn(trim) * trim_cap;
			o.flags |= LF_TRIM_CAPPED;
		}
		o.vpan = vff + trim;
		o.vff = vff;
		o.trim = trim;
		if (stopping)
			o.flags |= LF_STOPPING;
		// An operator following a walk never swings back: at most the camera stops (and a slow reframe follows if
		// he is left outside the comfort box). But once he is no longer walking that way and is far off on the
		// other side, the camera chased a wrong measurement (or he turned round): it goes back to him. (It froze
		// 44 % off for 4 s on the real head.)
		if (dir != 0 && o.vpan * (float)dir < 0.0f) {
			if (walk_t >= set.walk_grace && e * (float)dir < 0.0f && std::fabs(e) > far_px) {
				dir = sgn(o.vpan);
				catching = true;
				o.flags |= LF_TURN_BACK;
			} else {
				o.vpan = 0.0f;
				o.flags |= LF_NO_SWING_BACK;
			}
		}
		if (catching)
			o.flags |= LF_CATCHING;
		break;
	}
	case pan_mode::reframe:
		lead_now = 0.0f;
		o.vpan = (float)sgn(e) * std::min(set.reframe_speed * W, 1.0f * std::fabs(e));
		break;
	default:
		lead_now = 0.0f;
		o.vpan = 0.0f;
		break;
	}
	if (pm != pan_mode::follow)
		gliding = false;
	if (gliding) {
		const float gone =
			(std::fabs(in.subj_pan - move_p0) / bh - set.glide_dist) / (set.walk_dist - set.glide_dist);
		const float far = (std::fabs(e) / W - set.glide_far) / (set.walk_far - set.glide_far);
		const float share = clampf(std::max(gone, far), 0.0f, 1.0f);
		if (share >= 1.0f)
			gliding = false; // a walk: from here on, as quick as it takes
		else
			o.vpan = clampf(o.vpan, -(set.glide_v + share * (set.walk_v - set.glide_v)) * W,
					(set.glide_v + share * (set.walk_v - set.glide_v)) * W);
	}
	o.vpan = clampf(o.vpan, -set.v_max * W, set.v_max * W);
	// Found again (after a loss, a hold by the operator, at the start): the first sightings may be a part of him, a
	// box the picture's edge cuts, or someone else, and his estimate has not settled yet. The camera turns gently
	// until he has been seen for REACQUIRE_S. (20 Dec 2026: one sighting of a box the picture's corner cut, 16 degrees
	// off him, launched a catch-up at 24 degrees a second, and the camera swung 20 degrees to the wall.)
	seen_for += dt;
	const bool reacquiring = seen_for < REACQUIRE_S;
	if (reacquiring && std::fabs(o.vpan) > REACQUIRE_V * W) {
		o.vpan = clampf(o.vpan, -REACQUIRE_V * W, REACQUIRE_V * W);
		o.flags |= LF_REACQUIRE;
	}
	const bool hand = set.hand_k > 0.0f && !catching && !reacquiring;
	if (hand) {
		if (!hand_ok) {
			hand_mid = in.subj_pan;
			hand_his = 0.0f;
			hand_v = cmd_prev;
			hand_a = 0.0f;
			hand_on = cmd_prev != 0.0f;
		}
		const auto smooth = [](float x) {
			x = clampf(x, 0.0f, 1.0f);
			return x * x * (3.0f - 2.0f * x);
		};
		hand_mid += (in.subj_pan - hand_mid) * std::min(1.0f, dt / set.hand_place);
		// (his speed of the moment, cautious; it is believed slowly, and given up quickly)
		const float tau = std::fabs(vdec) < std::fabs(hand_his) ? set.hand_down : set.hand_up;
		hand_his += (vdec - hand_his) * std::min(1.0f, dt / tau);
		const float off = e + lead_now, a = std::fabs(off) / W;
		const float left = std::fabs(in.subj_pan - hand_mid) / bh;
		// a head slower to act than the one this was tuned with: a correction that lands later must ask for less
		const float slow = clampf(in.head_lag, 0.0f, HEAD_LAG_MAX);
		// (the fourth power: next to nothing near the middle, all of it beyond the comfort box. With the square the
		// camera was still creeping 13 % of the time he stood, 28 Nov footage; so 7 %)
		const float c2 = set.comfort * set.comfort, a4 = a * a * a * a;
		float with = set.hand_ff * smooth((left - set.hand_near) / (set.hand_far - set.hand_near)) * hand_his;
		// (detector looks only: he is seen later and less exactly, so less is asked for, and nothing for less)
		const float rough = in.precise ? 1.0f : HAND_ROUGH;
		float pull = set.hand_k * (REACT0 / (REACT0 + slow)) / rough * off * a4 / (a4 + c2 * c2);
		if (off * hand_his < 0.0f) {
			// he is on his way back to the middle: his speed is not taken on until he is nearly there, and the
			// less is left to do the sooner he will be there by himself
			with *= clampf(1.0f - (a - 0.01f) / 0.04f, 0.0f, 1.0f);
			pull *= clampf(1.0f - set.hand_wait * std::fabs(hand_his) / std::max(1e-4f, std::fabs(off)),
				       0.0f, 1.0f);
		}
		float want = with + pull;
		if (std::fabs(want) < rough * set.hand_min * W * (hand_on ? 0.4f : 1.0f))
			want = 0.0f;
		// eased twice (critically damped): soft at the start, in the middle and at the end of every move. In steps
		// of a thirtieth of a second at most: taken in one step, a tick longer than a tenth of a second (OBS held
		// up) overshot, and one of half a second sent the camera off at full speed, the wrong way after a stop.
		const int steps = std::max(1, std::min(64, (int)std::ceil(dt / 0.034f)));
		const float h = std::min(dt, 2.0f) / (float)steps;
		for (int i = 0; i < steps; i++) {
			hand_a += (set.hand_rate * set.hand_rate * (want - hand_v) - 2.0f * set.hand_rate * hand_a) * h;
			hand_v += hand_a * h;
		}
		hand_v = clampf(hand_v, -set.v_max * W, set.v_max * W);
		if (want == 0.0f && std::fabs(hand_v) < 0.002f * W && std::fabs(hand_a) < 0.02f * W)
			hand_v = hand_a = 0.0f;
		if (hand_v != 0.0f && !hand_on)
			o.start_why = START_SOFT;
		hand_on = hand_v != 0.0f;
		o.vpan = clampf(hand_v, -set.v_max * W, set.v_max * W);
		o.vff = with;
		o.trim = pull;
		cmd_prev = o.vpan;
	}
	hand_ok = hand;
	o.v_rule = o.vpan;
	// While following, changes of speed are eased over cmd_tau: what is left of the rhythm of his steps and of the
	// jitter of his measured place does not reach the head. (The head's own S-curve only limits how fast the speed may
	// change; it passes on every change that is slow enough.) Also a false start (a sway read as a walk) stays small.
	// But once the camera is ahead of him by more than the comfort box (it ran past him: he stopped short, or the move
	// started on a false reading), a slow-down is not eased: it brakes at once. (6 Dec replay: with the easing on
	// every slow-down, a false start on a glitch of the measured place ran him out of the picture for a second.)
	if (!hand && pm == pan_mode::follow && set.cmd_tau > 0.0f && cmd_prev != 0.0f) {
		const bool slowing = sgn(o.vpan) != sgn(cmd_prev) || std::fabs(o.vpan) < std::fabs(cmd_prev);
		const bool ahead = e * (float)sgn(cmd_prev) < -C;
		if (!(slowing && ahead)) {
			o.vpan = cmd_prev + (o.vpan - cmd_prev) * std::min(1.0f, dt / set.cmd_tau);
			o.flags |= LF_EASED;
		} else {
			o.flags |= LF_AHEAD_BRAKE;
		}
	}
	cmd_prev = o.vpan;
	last_err = e;
	last_vpan = o.vpan;
	last_pace = in.subj_vpan_pace;
	was_found = true;
	// Predictive feel: the rules above decide when the camera moves (they keep a sway, a box that jumps onto someone
	// else, and the noise of slow detector looks from starting a move); the planner chooses how: the speed, and where
	// the move ends. It carries on until it has brought the camera to rest itself. A reframe of someone standing
	// stays the rules' slow one. When he is lost at the edge of the picture, the turn after him is the rules'.
	bool planned = false;
	if (set.predictive) {
		if (pm == pan_mode::follow || pm == pan_mode::hold || plan_last_u != 0.0f) {
			const float u = plan_pan(in, o.pan_lim, W, dt);
			// when the plan would stop but the rules have not finished the move (bringing him back near the framing
			// point), the rules finish it
			if (u != 0.0f) {
				o.vpan = reacquiring ? clampf(u, -REACQUIRE_V * W, REACQUIRE_V * W) : u;
				planned = true;
				o.flags |= LF_PLANNED;
			}
		} else {
			plan_last_u = 0.0f;
		}
	}

	// ---------------- tilt ----------------
	if (set.pan_only) {
		tm = tilt_mode::rest;
		cut_ago = 9.0f;
		o.vtilt = 0.0f;
	} else {
		const float et =
			(in.subj_head + in.subj_vtilt * look) - (in.cam_tilt + in.cam_vtilt * look) - in.head_y_deg;
		const float B = set.tilt_band * H;
		o.err_tilt = et;
		// Tilt decisions use his measured head height (not moved forward with a vertical speed, which is mostly noise)
		// averaged over about half a second: nods, bows and the noise of the head point average out; only a real
		// change of height stays.
		// (averaged on the stage, so the camera's own tilting never lags behind in it)
		const float head_meas = in.subj_head - in.subj_vtilt * in.subj_age;
		head_f = tilt_f_ok ? head_f + (head_meas - head_f) * std::min(1.0f, dt / 0.5f) : head_meas;
		tilt_f_ok = true;
		const float et_dec = head_meas - in.cam_tilt - in.head_y_deg;
		const float et_f = head_f - in.cam_tilt - in.head_y_deg;
		// The head must stay in the picture: cut at the top (or far too high in the picture), move now.
		// (the room between the head's place and the top edge is 0.5 H - head_y_deg; left again only well inside,
		// so it does not flicker on the edge)
		const float room = 0.5f * H - in.head_y_deg;
		const bool must_enter = in.head_cut || et_dec > 0.75f * room ||
					et_dec < -0.35f * H; // far too low: a zoom
		// The box's top edge flickers on and off the top of the picture from one look to the next (19 Dec 2026, a
		// person close to the camera: head_cut toggled 24 times a minute, and tilt flipped between "at once" and
		// "slowly" 66 times in 6.5 min, its speed jumping between 6-10 % and 2.5 % of the height a second each time). Once
		// moving at once, tilt carries on while the head was cut off within the last CUT_HOLD s and is still above
		// its place; it leaves when the head is back at its place or has stayed in the picture that long.
		static constexpr float CUT_HOLD = 0.5f;
		cut_ago = in.head_cut ? 0.0f : cut_ago + dt;
		const bool cut_recent = cut_ago < CUT_HOLD && et_dec > 0.0f;
		const bool must_stay = in.head_cut || cut_recent || et_dec > 0.5f * room || et_dec < -0.25f * H;
		if (tilt_hold_t > 0.0f)
			tilt_hold_t = std::max(0.0f, tilt_hold_t - dt);
		// (held because the head point stayed pinned at the top edge while tilt went up: held until it is
		// believable again, back inside the picture, or for at most 8 s; then one more try)
		if (tilt_pinned && (!must_stay || tilt_hold_t <= 0.0f)) {
			tilt_pinned = false;
			tilt_hold_t = 0.0f;
		}
		// (holding after a head point that moved with the camera: no tilt until the detector shows him again)
		const bool must = tilt_hold_t <= 0.0f && (tm == tilt_mode::must ? must_stay : must_enter);
		const bool vfast = std::fabs(in.subj_vtilt) > 0.25f * bh * (in.precise ? 1.0f : 1.6f);
		tilt_on_t = vfast ? tilt_on_t + dt : std::max(0.0f, tilt_on_t - 2.0f * dt);
		const float tilt_on_need = in.precise ? 0.3f : 0.6f;
		if (must)
			tm = tilt_mode::must;
		else if (tm == tilt_mode::must)
			// (his head is back in the picture. A little low now is no reason to turn round and go straight down
			// again: that nodded, up at once and slowly down, 20 times in 2 minutes on a tight shot, 27 Dec 2026.
			// It rests; if he stays low, the patient way down below brings the camera there)
			tm = std::fabs(et_f) < 0.3f * B || (must_dir > 0 && et_f < 0.0f) ? tilt_mode::rest
											 : tilt_mode::reframe;
		if (tm != tilt_mode::must && !set.tilt_locked) {
			if (tm == tilt_mode::rest || tm == tilt_mode::reframe) {
				// steps, a platform: he really moves up or down and is leaving the band
				if (tilt_on_t > tilt_on_need && std::fabs(et_f) > B && sgn(in.subj_vtilt) == sgn(et_f))
					tm = tilt_mode::follow;
			} else if (tm == tilt_mode::follow) {
				if (!vfast && tilt_on_t == 0.0f)
					tm = std::fabs(et) > B ? tilt_mode::reframe : tilt_mode::rest;
			}
			if (tm == tilt_mode::rest) {
				tilt_out_t = std::fabs(et_f) > B ? tilt_out_t + dt
								 : std::max(0.0f, tilt_out_t - 2.0f * dt);
				// (down waits longer: he looks down, bows, and is up again, and following him there cuts
				// his head off when he comes up)
				const float wait = set.tilt_reframe_after * (et_f < 0.0f ? TILT_DOWN_WAIT : 1.0f);
				if (tilt_out_t >= wait * (in.precise ? 1.0f : 1.5f))
					tm = tilt_mode::reframe;
			} else if (tm == tilt_mode::reframe &&
				   (std::fabs(et_f) < 0.3f * B || (tilt_dir < 0 && et_f > -TILT_DOWN_STOP * B))) {
				tm = tilt_mode::rest;
				tilt_out_t = 0.0f;
			}
		} else if (tm != tilt_mode::must) {
			tm = tilt_mode::rest;
		}
		if (tilt_hold_t > 0.0f) {
			tm = tilt_mode::rest;
			o.flags |= LF_TILT_HELD;
		}
		if (in.head_cut)
			o.flags |= LF_HEAD_CUT;
		// While tilt brings his head back (must, reframe), the head point must come back with it. If it keeps
		// moving with the camera instead, it is not his head (the follower's box stuck at the edge of the picture,
		// say): moving on would run away (it climbed 6 degrees in 4 s on the real head). Then tilt stops and waits
		// 3 s for the detector to show where he is.
		//  - must: his head "rising" exactly as fast as the camera tilts, for 0.7 s (a real step up lasts under a
		//    second and the camera trails it), or half a picture height of tilt in one go without getting him back;
		//  - reframe (slow, he stands): the head point moved with the camera for a tenth of the picture height.
		bool unsure = false;
		if (tm == tilt_mode::must || tm == tilt_mode::reframe) {
			if (!tilt_episode) {
				tilt_episode = true;
				tilt_cam0 = in.cam_tilt;
				tilt_head0 = head_meas;
				tilt_together_t = 0.0f;
			}
			const float dc = in.cam_tilt - tilt_cam0, dh = head_meas - tilt_head0;
			if (tm == tilt_mode::must) {
				const bool together =
					std::fabs(in.cam_vtilt) > 0.03f * H && in.subj_vtilt * in.cam_vtilt > 0.0f &&
					std::fabs(in.subj_vtilt - in.cam_vtilt) < 0.3f * std::fabs(in.cam_vtilt);
				tilt_together_t = together ? tilt_together_t + dt
							   : std::max(0.0f, tilt_together_t - 2.0f * dt);
				unsure = tilt_together_t >= 0.7f || std::fabs(dc) >= 0.5f * H;
			} else {
				unsure = std::fabs(dc) >= 0.10f * H && dh * dc > 0.0f &&
					 std::fabs(dh) > 0.6f * std::fabs(dc);
			}
		} else {
			tilt_episode = false;
		}
		if (unsure) {
			tilt_pinned = tm == tilt_mode::must;
			tm = tilt_mode::rest;
			tilt_hold_t = tilt_pinned ? 8.0f : 3.0f;
			tilt_episode = false;
			tilt_out_t = 0.0f;
			o.tilt_unsure = true;
		}
		switch (tm) {
		case tilt_mode::must:
			o.vtilt = (float)sgn(et_dec) * std::max(0.06f * H, 1.5f * std::fabs(et_dec));
			if (in.head_cut)
				o.vtilt = std::max(
					o.vtilt,
					0.10f * H); // the head is cut off at the top: up, whatever the estimate says
			break;
		case tilt_mode::follow:
			o.vtilt = in.subj_vtilt + 1.0f * et;
			break;
		case tilt_mode::reframe:
			o.vtilt = (float)sgn(et_f) * std::min(set.tilt_reframe_speed * H, 1.0f * std::fabs(et_f));
			break;
		default:
			o.vtilt = 0.0f;
			break;
		}
		o.vtilt = clampf(o.vtilt, -0.5f * set.v_max * H, 0.5f * set.v_max * H);
		tilt_dir = sgn(o.vtilt);
		if (tm == tilt_mode::must && tilt_dir != 0)
			must_dir = tilt_dir;
	}

	o.pmode = planned || hand ? (o.vpan != 0.0f ? pan_mode::follow : pan_mode::rest) : pm;
	o.tmode = tm;
	// A place or speed that is not a number (it never should be) must not reach the head, where the limit on the
	// speed turns it into full speed, and must not stay in the law's memory: stand, and start afresh.
	if (!std::isfinite(o.vpan) || !std::isfinite(o.vtilt)) {
		reset();
		hand_ok = false;
		hand_v = hand_a = 0.0f;
		cmd_prev = 0.0f;
		o.vpan = o.vtilt = o.v_rule = o.vff = o.trim = 0.0f;
		o.pmode = pan_mode::rest;
		o.tmode = tilt_mode::rest;
	}
	return o;
}

float framing_law::plan_pan(const law_input &in, const profile_limits &lim, float W, float dt)
{
	const float v = in.subj_vpan, vq = in.subj_vpan_quick;
	// his speed for the plan: the cautious one (the quick estimate when he slows, none while the two disagree)
	const float vdec = (v * vq <= 0.0f) ? 0.0f : (std::fabs(vq) < std::fabs(v) ? vq : v);
	const float p0 = in.subj_pan - in.frame_x_deg; // where the camera should point for him now
	const float z = set.comfort;                   // the comfort box half-width, share of the width
	const float vmax = set.v_max * W;
	const int N = 24;          // speeds tried each way
	const float hstep = 0.05f; // s, steps of the roll-forward
	float best = 1e30f, bu = 0.0f;
	for (int k = -N; k <= N; k++) {
		// (evenly spaced: the smallest step, 4 % of the top speed, keeps it from creeping at the end of a move)
		const float u = vmax * (float)k / (float)N;
		profile_state hs;
		hs.v = in.cam_vpan;
		hs.a = 0.0f;
		float c = in.cam_pan, cost = 0.0f;
		// a command reaches the head after the link and its reaction (lookahead): until then it keeps its speed
		float t = 0.0f;
		for (; t < set.lookahead; t += hstep)
			c += hs.v * hstep;
		float e = 0.0f;
		for (; t <= set.plan_horizon; t += hstep) {
			profile_step(hs, u, lim, hstep);
			c += hs.v * hstep;
			const float p = p0 + vdec * set.plan_tau * (1.0f - std::exp(-t / set.plan_tau));
			e = (p - c) / W;
			const float out = std::max(0.0f, std::fabs(e) - z);
			cost += (out * out + set.plan_centre * e * e) * hstep;
		}
		// where the move ends: near the framing point (a camera that is still moving there is fine)
		const float end_off = std::max(0.0f, std::fabs(e) - 0.3f * z);
		cost += set.plan_end * end_off * end_off;
		const float un = u / W, lu = plan_last_u / W;
		cost += set.plan_effort * un * un + set.plan_change * (un - lu) * (un - lu) * dt;
		if (std::fabs(u) > 1e-4f && std::fabs(plan_last_u) < 1e-4f)
			cost += set.plan_start;
		if (cost < best) {
			best = cost;
			bu = u;
		}
	}
	plan_last_u = bu;
	return bu;
}

} // namespace x70
