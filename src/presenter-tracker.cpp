#include "presenter-tracker.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

// All distances below are measured in "body heights" (the height of the person's box), so the same numbers work
// for a wide shot and a close shot.
static const float GATE_STILL = 0.35f; // how far a detection may be from the prediction straight away
static const float GATE_SPEED = 1.5f;  // and how much further per second without a sighting (a brisk walk)
static const float GATE_MAX = 3.0f;
// Body heights / s: the fastest a look may say somebody moves across the picture (a run is about 1.7). A box that
// jumps between two looks (a person found again a step aside, a box that grows when the legs come into view) gave
// a speed the person did not have, and the next look then fell outside the gate.
static const float LOOK_V_MAX = 2.5f;
static const float ACC = 3.0f;   // body heights / s^2 the motion model allows for
static const float MEAS = 0.03f; // detector box noise, body heights
// Noise of the shoulder/hip middle from the pose model, body heights. Measured on service footage: 0.007 against
// 0.010 for the box centre; 0.03 gave the best balance of steadiness and response (tools/core_compare.py).
static const float CORE_MEAS = 0.03f;
// How fast a look corrects where the body core sits in the follower's box: slowly, now that this box itself goes with the
// core (pose-anchor.hpp) and the rest is noise.
static const float CORE_LEARN = 0.1f;
// ... but two looks in a row this far off to the same side (body heights) are not noise: the follower was started on part
// of a body. (28 Nov service: the presenter came back in at the picture's edge behind a raised hand. The looks had the
// body's middle right once the shoulders were in view; what the camera got was up to 9 % of the picture off for 2 s.)
static const float CORE_OFF = 0.08f, CORE_LEARN_OFF = 0.5f;
static const float MID_TAU =
	3.0f; // s. The visible middle of the body is learned this slowly: a lean is not a new middle
static const float MID_MAX = 0.10f;    // ... and stays this close to the body core, body heights
static const float CORE_KEEP = 0.6f;   // s. The core stands for the body this long after it was last measured
static const float FOL_MEAS = 0.015f;  // follower box noise, body heights (0.3-0.4 % of the width on service footage)
static const float FOL_JUMP = 0.35f;   // body heights: a follower result this far from the prediction is a jump
static const float FOL_FIRST_V = 1.5f; // ... plus this many body heights a second for a follower just started
// A smaller jump in one picture is a slip: the follower's box slid onto a waving arm and back. On the 13 Dec sermon,
// a close shot (the preacher half the picture's width), the box jumped 100-150 pixels (0.15-0.25 body heights) in a
// single picture eleven times a minute and slid back over the next quarter second, while the looks had him standing;
// a person moves 0.03 body heights a picture at walking speed. A slip starts when the box jumps FOL_SLIP body heights
// (plus FOL_SLIP_V per second between the two pictures) from where it was in the picture before, the camera's turn
// taken out, and lands that far from the prediction too; results are then left out until one is within FOL_BACK of the
// prediction again, and a slip longer than FOL_SLIP_MAX s is the follower lost: it is started again at the next look.
// Only a jump in the follower's own boxes, while the camera stands still (turned less than FOL_STILL body heights between
// the two pictures), starts one: when the prediction is what is wrong (the head's reports stopped while the camera
// turned, and on their return the turn landed in a picture or two), the follower is still believed, as before. On the
// sermon 41 of 44 slips came with the camera still.
// Replayed on that sermon (tools/rec_replay.cpp): the largest step handed to the camera 269 -> 79 px, steps over 40 px
// 32 -> 15 a minute, the 99th percentile distance from the body the looks saw 139 -> 96 px.
static const float FOL_SLIP = 0.09f;
static const float FOL_SLIP_V = 0.5f;
static const float FOL_BACK = 0.07f;
static const double FOL_SLIP_MAX = 0.4;
static const float FOL_STILL = 0.02f;
static const double FOL_HIST = 2.0; // s of follower boxes kept, to compare with the older pictures of looks
static const float FORGET = 1.5f;   // s. Other people are forgotten this long after they were last seen
// Clothing colours, 0 = nothing in common, 1 = identical. Measured on stage footage: the same person scores 0.68 or
// more against their running average, other people 0.4 or less.
static const float SIM_SAME = 0.6f;     // this similar: the same person (used to take a lost presenter back)
static const float SIM_NEW_VIEW = 0.7f; // below this against every remembered view: remember this view as well
// Taking a lost presenter back: only someone about his size in the picture (as Trackmind's lock gate, 70-140 %).
static const float SIZE_GATE_LO = 0.7f, SIZE_GATE_HI = 1.4f;
// Manual (LOCK): taking him back after he has been out of sight for coast_time asks for more. On clothing of
// SIM_SAME alone, anywhere, a person in a similar dark suit (0.62) and a screen showing him (0.9) were taken, and the
// camera stayed on them. Now: within NEAR_LOST body heights of where he was lost SIM_SAME is still enough; anywhere
// else his clothing must match at SIM_STRONG; never a person who was seen in the same look as him (somebody else, or
// a picture of him on a screen); and a person already followed as somebody new becomes him only if that person first
// appeared near where he was lost, after he was lost, or after RETAKE_LOOKS looks in a row at SIM_STRONG.
static const float NEAR_LOST = 0.75f;
static const float SIM_STRONG = 0.66f; // under the same person's 0.68: back elsewhere in other light, still him
static const int RETAKE_LOOKS = 2;
// ... but "seen in the same look as him" holds only as well as "him" was known in that look. His box can slide onto
// somebody who crosses in front of him, and then he himself is the one seen beside "him". (27 Dec 2026: a man in black
// crossed in front of the preacher in red. The box went with the man for 3 s, the preacher was marked as somebody else,
// and was not taken back for the minute and a half he then stood in plain view, his clothing matching at 0.85, the
// others' at 0.2.) Beside him for certain (SIM_SURE against the clothing he was LOCKed in; the man in black scored 0.66
// at most) it holds for good: a screen showing him is never him. Otherwise the look counts only when his clothing
// matched better than the other's did, and clothing that then matches his for WITH_UNDO times as many looks in a row
// undoes it.
static const float SIM_SURE = 0.8f;
static const int WITH_UNDO = 2;
// When two people cross, a track can go on with the other one's body. Their clothing tells: a track that was somebody
// else for certain, was at the presenter's place in the last CROSS_S, and since then shows the presenter's clothing
// (SIM_STRONG) better than what that person wore, is no longer that person. How much better (less CHANGED_NOISE) is added
// up over looks in a row until it makes CHANGED: two looks when it is plain, a second when the two are alike. A picture
// of the presenter on a screen matches itself best, and stays barred. And when somebody who was at the presenter's place
// in the last CROSS_S shows the presenter's clothing better than who is followed does (and better than their own), added
// up in the same way, the two have changed places.
static const float CROSS_S = 5.0f, CHANGED = 0.4f, CHANGED_NOISE = 0.05f;
// Fewer certain looks than this do not hold for good: for a moment two boxes can show two parts of the presenter.
static const int SURE_LOOKS = 5;
// One body: this much of the smaller of two boxes of one look lies inside the other (see step 4 of update()).
static const float SAME_BODY = 0.8f;
// ... which leaves the boxes that share less than that and still are one body. Somebody who was first seen on another
// person's body (APART of the smaller box) is perhaps that person's second box until APART_LOOKS looks have found the two
// apart, and until then takes no look the presenter can have, is not held for somebody "seen together with them", and is
// not who a LOCK click means. (29 Nov service, a close shot, one arm moving: two half-body boxes, each 76 % inside the
// other. The second became a person, was nearer to every later look, and the LOCKed presenter was lost for 14 s and
// again for 12 s in plain view.)
static const float APART = 0.5f;
static const int APART_LOOKS = 2;
static const float SITS = 0.5f;      // overlap (of both together) of a box that is where somebody is expected
static const float ELSEWHERE = 0.3f; // this much less overlap than somebody else has: expected mostly elsewhere
static const float SIM_NOT = 0.45f;  // clothing below this is clearly not theirs
// A person's height in the picture is learnt from the boxes they are found by, but a box shows less of a person far more
// often than more (a lectern, the picture's edge, a blurred move, a part of them taken for all of them). So a taller
// box makes them taller as before, while a shorter one makes them shorter by SHRINK_S a second at most, and never one
// the picture's top or bottom edge cuts (within EDGE_TOP or EDGE_BOTTOM of it, EDGE_PX at least: a body the bottom
// edge cuts was boxed up to 30 px short of it). The width is learnt as before, but never made smaller by a box the left
// or right edge cuts. A box around most of the presenter's place (AROUND of his box) is still him up to AROUND_MAX times
// his height: the same body with more of it in view, never a second person. (20 Dec 2026, a close shot, him about 650 px
// of a 720 px picture: a tilt that bounced up and down blurred him and pushed his legs out of the picture, and two
// seconds of short boxes made him 263 px tall. His whole body was then "too big to be him" and started another person
// on him, and he was lost for 15 s in plain view of the detector while the follower sat on him. The shrunken "him" then
// took his hand, and a box cut by the picture's corner, and the camera swung 20 degrees to the wall.)
static const float SHRINK_S = 0.125f;
static const float EDGE_PX = 12.0f, EDGE_TOP = 0.02f, EDGE_BOTTOM = 0.05f, EDGE_SIDE = 0.02f;
static const float AROUND = 0.8f, AROUND_MAX = 3.0f;

// Do these boxes (x0, y0, x1, y1) lie on one body: most of the smaller one inside the other?
static bool one_body(const float *a, const float *b)
{
	const float ix = std::min(a[2], b[2]) - std::max(a[0], b[0]);
	const float iy = std::min(a[3], b[3]) - std::max(a[1], b[1]);
	return ix > 0.0f && iy > 0.0f &&
	       ix * iy >= APART * std::min((a[2] - a[0]) * (a[3] - a[1]), (b[2] - b[0]) * (b[3] - b[1]));
}

static bool one_body(const pt_det &a, const pt_det &b)
{
	const float p[4] = {a.x0, a.y0, a.x1, a.y1}, q[4] = {b.x0, b.y0, b.x1, b.y1};
	return one_body(p, q);
}

// The picture's top or bottom edge cuts this box: it shows less than the person's height (pic_h 0: not known, the top
// edge only)
static bool cut_tb(const pt_det &d, float pic_h)
{
	return d.y0 <= std::max(EDGE_PX, EDGE_TOP * pic_h) ||
	       (pic_h > 0.0f && d.y1 >= pic_h - std::max(EDGE_PX, EDGE_BOTTOM * pic_h));
}

// ... the left or right edge: less than the person's width
static bool cut_lr(const pt_det &d, float pic_w)
{
	const float m = std::max(EDGE_PX, EDGE_SIDE * pic_w);
	return d.x0 <= m || (pic_w > 0.0f && d.x1 >= pic_w - m);
}

// A person's height after one more box of height seen, dt s after the box before (see SHRINK_S)
static float learn_height(float h, float seen, bool cut, float dt)
{
	const float next = h + 0.3f * (seen - h);
	if (next >= h)
		return next;
	if (cut)
		return h;
	return std::max(next, h * expf(-SHRINK_S * std::min(1.0f, std::max(0.0f, dt))));
}

// ... and width
static float learn_width(float w, float seen, bool cut)
{
	return cut && seen < w ? w : w + 0.3f * (seen - w);
}

void presenter_tracker::take_measurements(std::vector<measurement> &out)
{
	out.swap(meas_q);
	meas_q.clear();
}

float presenter_tracker::head_size(const track_s &tr)
{
	return std::max(8.0f, std::min(tr.h / 7.0f, tr.w * 0.45f));
}

bool presenter_tracker::camera_moved(double t_from, double t_to, float &dx, float &dy) const
{
	dx = dy = 0.0f;
	if (cam_shift && t_to > t_from && cam_shift(t_from, t_to, dx, dy))
		return true;
	dx = dy = 0.0f;
	return false;
}

void presenter_tracker::shift_for_camera(track_s &tr, double t_from, double t_to)
{
	float dx, dy;
	if (!camera_moved(t_from, t_to, dx, dy))
		return;
	tr.cx.p += dx;
	tr.top.p += dy;
	tr.core.p += dx;
	tr.seen_cx += dx;
	tr.seen_top += dy;
	tr.own_cx += dx;
	tr.own_top += dy;
	tr.born_cx += dx;
	tr.born_top += dy;
}

void presenter_tracker::reset()
{
	meas_q.clear();
	tracks.clear();
	next_id = 1;
	presenter_id = 0;
	lost_reported = false;
	have_request = false;
	look_found = false;
	look_t = 0.0;
	look_core_ok = false;
	fol_bad = fol_stop = false;
	fol_slip = false;
	fol_last_t = 0.0;
	req_x = req_y = 0.0f;
	t_look = 0.0;
	misses = 0;
	misses_id = 0;
	odd_clothes = false;
}

void presenter_tracker::ax_init(axis_s &a, float p, float r)
{
	a.p = p;
	a.v = 0.0f;
	a.pp = r * r;
	a.pv = 0.0f;
	a.vv = 0.0f;
}

void presenter_tracker::ax_predict(axis_s &a, float dt, float q)
{
	// constant-velocity model driven by random acceleration of standard deviation q
	a.p += a.v * dt;
	const float dt2 = dt * dt;
	a.pp += dt * (2.0f * a.pv + dt * a.vv) + q * q * dt2 * dt2 * 0.25f;
	a.pv += dt * a.vv + q * q * dt2 * dt * 0.5f;
	a.vv += q * q * dt2;
}

void presenter_tracker::ax_update(axis_s &a, float z, float r)
{
	const float s = a.pp + r * r;
	const float kp = a.pp / s, kv = a.pv / s;
	const float y = z - a.p;
	a.p += kp * y;
	a.v += kv * y;
	const float pp = a.pp, pv = a.pv;
	a.pp = (1.0f - kp) * pp;
	a.pv = (1.0f - kp) * pv;
	a.vv -= kv * pv;
}

float presenter_tracker::similarity(const float *a, const float *b)
{
	float s = 0.0f;
	for (int i = 0; i < PT_SIG; i++)
		s += std::min(a[i], b[i]);
	return s;
}

// How well the clothing of a detection matches a track: the best of the remembered views. 1 when unknown.
float presenter_tracker::track_similarity(const track_s &tr, const pt_det &d)
{
	if (!d.has_sig || tr.n_sig == 0)
		return 1.0f;
	float best = 0.0f;
	for (int i = 0; i < tr.n_sig; i++)
		best = std::max(best, similarity(tr.sig[i], d.sig));
	return best;
}

presenter_tracker::track_s *presenter_tracker::presenter()
{
	for (size_t i = 0; i < tracks.size(); i++)
		if (tracks[i].id == presenter_id)
			return &tracks[i];
	return nullptr;
}

const presenter_tracker::track_s *presenter_tracker::presenter() const
{
	for (size_t i = 0; i < tracks.size(); i++)
		if (tracks[i].id == presenter_id)
			return &tracks[i];
	return nullptr;
}

void presenter_tracker::start_track(const pt_det &d, double t)
{
	track_s tr;
	tr.id = next_id++;
	tr.w = d.x1 - d.x0;
	tr.h = d.y1 - d.y0;
	ax_init(tr.cx, (d.x0 + d.x1) * 0.5f, MEAS * tr.h);
	ax_init(tr.top, d.y0, MEAS * tr.h);
	tr.t_state = tr.t_seen = t;
	tr.hits = 1;
	tr.confirmed = false;
	tr.n_sig = 0;
	tr.next_sig = 1;
	memset(tr.sig, 0, sizeof(tr.sig));
	memset(tr.kp, 0, sizeof(tr.kp));
	tr.t_kp = 0.0;
	tr.head_x = tr.head_y = 0.0f;
	tr.has_head = false;
	tr.face_dir = 0.0f;
	tr.tor_x = 0.0f;
	tr.has_tor = false;
	tr.has_core = false;
	tr.t_core = 0.0;
	tr.hip_off = 0.0f;
	tr.has_hip_off = false;
	tr.fol = false;
	tr.t_fol = 0.0;
	tr.off_cx = tr.off_top = tr.off_core = 0.0f;
	tr.off_ok = tr.core_off_ok = false;
	tr.mid_off = 0.0f;
	tr.has_mid_off = false;
	tr.t_mid = 0.0;
	tr.disagree = 0;
	tr.with_pr = 0;
	tr.part_of = tr.apart = 0;
	tr.with_n = 0;
	tr.with_sure = 0;
	tr.has_with_sig = false;
	memset(tr.with_sig, 0, sizeof(tr.with_sig));
	tr.t_met = -1e9;
	tr.changed = 0.0f;
	tr.swapped = 0.0f;
	tr.own_cx = (d.x0 + d.x1) * 0.5f;
	tr.own_top = d.y0;
	tr.t_own = t;
	tr.doubt = false;
	tr.t_doubt = t;
	tr.pr_like = 0;
	tr.pr_sim = 0.0f;
	tr.seen_cx = tr.born_cx = (d.x0 + d.x1) * 0.5f;
	tr.seen_top = tr.born_top = d.y0;
	tr.t_born = t;
	ax_init(tr.core, (d.x0 + d.x1) * 0.5f, MEAS * tr.h);
	tr.hands_up = false;
	if (d.has_sig) {
		memcpy(tr.sig[0], d.sig, sizeof(tr.sig[0]));
		tr.n_sig = 1;
	}
	tracks.push_back(tr);
}

void presenter_tracker::say(const char *what, const track_s *tr)
{
	char b[200];
	if (tr)
		snprintf(b, sizeof b, "presenter: %s (person %d, %dx%d px at %d,%d; %d people in view)", what, tr->id,
			 (int)tr->w, (int)tr->h, (int)(tr->cx.p - tr->w * 0.5f), (int)tr->top.p, people());
	else
		snprintf(b, sizeof b, "presenter: %s (%d people in view)", what, people());
	event = b;
}

void presenter_tracker::request_lock(float x, float y)
{
	have_request = true;
	req_x = x;
	req_y = y;
}

// Was this person seen together with the presenter (so is not him: WITH_UNDO)?
bool presenter_tracker::somebody_else(const track_s &o) const
{
	return o.with_pr == presenter_id && (o.with_sure >= SURE_LOOKS || o.pr_like <= WITH_UNDO * o.with_n);
}

// This person was found in the same look as the presenter, whose clothing matched by his_sim (sure: him for certain)
void presenter_tracker::seen_with_him(track_s &o, float his_sim, bool sure, const pt_det &d)
{
	if (!sure && o.pr_sim >= his_sim)
		return; // he looks more like the presenter than the one followed does
	if (o.with_pr != presenter_id) {
		o.with_pr = presenter_id;
		o.with_n = 0;
		o.with_sure = 0;
		o.has_with_sig = false;
	}
	o.with_n++;
	o.with_sure += sure;
	if (sure && d.has_sig) {
		if (!o.has_with_sig)
			memcpy(o.with_sig, d.sig, sizeof(o.with_sig));
		else if (similarity(o.with_sig, d.sig) >= SIM_NEW_VIEW)
			for (int i = 0; i < PT_SIG; i++)
				o.with_sig[i] += 0.1f * (d.sig[i] - o.with_sig[i]);
		o.has_with_sig = true;
	}
}

// The operator LOCKs this person: what they wear in this look is the presenter's clothing. (It was what their track was
// first seen with, perhaps minutes before; and a track can have gone over to somebody else since.) Older views that are
// not like it at all are dropped. And everybody else in the look is somebody else, whose clothing is known from here on.
// (The recorded service: two people who sat so close that no later look was certain; the one LOCKed turned round, and
// the other, in the same dark clothes since the LOCK, was taken for them.)
void presenter_tracker::wears_now(track_s &tr, const std::vector<pt_det> &dets)
{
	const auto box_of = [&](const track_s &o) -> const pt_det * {
		for (const pt_det &d : dets)
			if (d.has_sig && fabsf((d.x0 + d.x1) * 0.5f - o.seen_cx) <= 0.5f &&
			    fabsf(d.y0 - o.seen_top) <= 0.5f)
				return &d;
		return nullptr;
	};
	const pt_det *const d = box_of(tr);
	if (d) {
		int n = 1;
		float sig[PT_GALLERY][PT_SIG] = {};
		memcpy(sig[0], d->sig, sizeof(sig[0]));
		for (int i = 0; i < tr.n_sig && n < PT_GALLERY; i++) {
			const float s = similarity(tr.sig[i], d->sig);
			if (s >= SIM_SAME && s < SIM_NEW_VIEW)
				memcpy(sig[n++], tr.sig[i], sizeof(sig[0]));
		}
		memcpy(tr.sig, sig, sizeof(tr.sig));
		tr.n_sig = n;
		tr.next_sig = n < PT_GALLERY ? n : 1;
	}
	tr.doubt = false;
	tr.own_cx = tr.seen_cx;
	tr.own_top = tr.seen_top;
	tr.t_own = t_look;
	for (track_s &o : tracks) {
		o.t_met = -1e9; // nobody has crossed in front of them yet
		o.changed = o.swapped = 0.0f;
		const pt_det *const od = o.id == tr.id || o.part_of == tr.id ? nullptr : box_of(o);
		if (d && od && !one_body(*d, *od))
			seen_with_him(o, 1.0f, true, *od);
	}
}

// Is this detection another confirmed person, one seen together with the presenter (so not him)?
bool presenter_tracker::on_another(const pt_det &d, int skip) const
{
	const float dcx = (d.x0 + d.x1) * 0.5f, dh = d.y1 - d.y0;
	for (size_t j = 0; j < tracks.size(); j++) {
		const track_s &o = tracks[j];
		if ((int)j == skip || o.id == presenter_id || !o.confirmed || !somebody_else(o))
			continue;
		const float ratio = dh / std::max(1.0f, o.h);
		if (fabsf(dcx - o.cx.p) < GATE_STILL * o.h && fabsf(d.y0 - o.top.p) < GATE_STILL * o.h &&
		    ratio > SIZE_GATE_LO && ratio < SIZE_GATE_HI)
			return true;
	}
	return false;
}

void presenter_tracker::update(const std::vector<pt_det> &dets, double t)
{
	look_found = false;
	t_look = std::max(t_look, t);
	// 1. move every track forward to the time of this picture
	for (size_t i = 0; i < tracks.size(); i++) {
		track_s &tr = tracks[i];
		float dt = (float)(t - tr.t_state);
		if (dt > 0.0f) {
			if (dt > 1.0f)
				dt = 1.0f;
			if (tr.fol && t - tr.t_fol > 0.5) // the follower has gone quiet: back to the detector alone
				tr.fol = false;
			// a track that has not been seen for a while stops where it is
			if (t - tr.t_seen > coast_time)
				tr.cx.v = tr.top.v = 0.0f;
			shift_for_camera(tr, tr.t_state, t);
			ax_predict(tr.cx, dt, ACC * tr.h);
			ax_predict(tr.top, dt, ACC * tr.h);
			if (tr.has_core) {
				if (t - tr.t_core > CORE_KEEP)
					tr.has_core =
						false; // not measured for too long: start again from the next pose
				else
					ax_predict(tr.core, dt, ACC * tr.h);
			}
			tr.t_state = t;
		}
	}

	// 2. give each detection to the track it fits best (cheapest pairs first)
	struct pair_s
	{
		float cost;
		int ti, di;
		float iou, sim;
	};
	std::vector<pair_s> pairs;
	for (size_t ti = 0; ti < tracks.size(); ti++) {
		const track_s &tr = tracks[ti];
		const float since = std::max(0.0f, (float)(t - tr.t_seen));
		const float gate = std::min(GATE_MAX, GATE_STILL + GATE_SPEED * since);
		// where this person was when this picture was taken: for a followed presenter the follower knows (its
		// state is already newer than the picture)
		float rcx = tr.cx.p, rtop = tr.top.p;
		bool by_fol = false;
		if (tr.fol && tr.off_ok) {
			float fcx, ftop;
			if (fol_at(tr, t, fcx, ftop)) {
				rcx = fcx + tr.off_cx;
				rtop = ftop + tr.off_top;
				by_fol = true;
			}
		}
		const float px0 = rcx - tr.w * 0.5f, px1 = rcx + tr.w * 0.5f;
		const float py0 = rtop, py1 = rtop + tr.h;
		for (size_t di = 0; di < dets.size(); di++) {
			const pt_det &d = dets[di];
			if (d.score < conf_keep)
				continue;
			const float dh = d.y1 - d.y0, dw = d.x1 - d.x0;
			if (dh <= 1.0f || dw <= 1.0f)
				continue;
			const float ex = ((d.x0 + d.x1) * 0.5f - rcx) / tr.h;
			const float ey = (d.y0 - rtop) / tr.h;
			const float dist = sqrtf(ex * ex + ey * ey);
			if (dist > gate)
				continue;
			const float ix = std::min(px1, d.x1) - std::max(px0, d.x0);
			const float iy = std::min(py1, d.y1) - std::max(py0, d.y0);
			const float inter = (ix > 0 && iy > 0) ? ix * iy : 0.0f;
			// a lectern may hide the legs; another person is another size (but a box around most of the
			// presenter's place is him with more of him in view: AROUND)
			const float ratio = dh / tr.h;
			const bool around = tr.id == presenter_id && inter >= AROUND * tr.w * tr.h;
			if (ratio < 0.45f || ratio > (around ? AROUND_MAX : 1.8f))
				continue;
			pair_s p;
			p.iou = inter / (tr.w * tr.h + dw * dh - inter);
			p.sim = track_similarity(tr, d);
			// A LOCKed presenter is never won on position alone. Once a look has missed him, clothing that is
			// clearly someone else's (the follower's own limit, below) cannot take his track; once he has been
			// gone for coast_time, only his own clothing can (as step 3 asks to take him back). Before this, a
			// newcomer near where he was became "him" while every place still said LOCKED.
			// Nor can it when the follower has the presenter beside this box, a quarter of their height or more:
			// a box that was left over when somebody close by got theirs.
			if (manual && tr.id == presenter_id && tr.n_sig > 0 && d.has_sig) {
				const bool beside = by_fol && fabsf(ex) > 0.25f;
				const float need = since > coast_time ? SIM_SAME
								      : (misses >= 1 || beside ? 0.45f : 0.0f);
				if (p.sim < need)
					continue;
			}
			if (manual && tr.id == presenter_id && since > coast_time) {
				// near where he was lost: where the track coasted to, or where a look last saw him
				const float lx = ((d.x0 + d.x1) * 0.5f - tr.seen_cx) / tr.h,
					    ly = (d.y0 - tr.seen_top) / tr.h;
				const bool near = std::min(dist, sqrtf(lx * lx + ly * ly)) <= NEAR_LOST;
				if (!near && tr.n_sig > 0 && d.has_sig && p.sim < SIM_STRONG)
					continue;
				if (on_another(d, (int)ti))
					continue;
			}
			p.cost = 0.5f * dist / gate + 0.5f * (1.0f - p.sim);
			p.ti = (int)ti;
			p.di = (int)di;
			pairs.push_back(p);
		}
	}
	std::sort(pairs.begin(), pairs.end(), [](const pair_s &a, const pair_s &b) { return a.cost < b.cost; });
	std::vector<char> track_used(tracks.size(), 0), det_used(dets.size(), 0);
	std::vector<int> track_det(tracks.size(), -1); // the box each of them was found by
	const track_s *const pr0 = presenter();        // (the tracks do not move until step 3)
	// Who is perhaps only the presenter's second box comes after everybody else, unless what would be left to the
	// presenter does not look like them.
	if (pr0) {
		const auto twin = [&](const pair_s &p) { return tracks[p.ti].part_of == presenter_id; };
		std::vector<char> tu(tracks.size(), 0), du(dets.size(), 0);
		float sim = -1.0f;
		for (const pair_s &p : pairs) {
			if (twin(p) || tu[p.ti] || du[p.di])
				continue;
			tu[p.ti] = du[p.di] = 1;
			if (tracks[p.ti].id == presenter_id)
				sim = p.sim;
		}
		if (sim >= SIM_SAME)
			std::stable_partition(pairs.begin(), pairs.end(), [&](const pair_s &p) { return !twin(p); });
	}
	// A presenter the last look saw, and a box that is where they are (SITS): somebody no look has seen since cannot have
	// it, however well the clothing fits, nor can somebody who is expected mostly elsewhere, unless the clothing is
	// clearly not the presenter's. (29 Nov service: a passer-by went out of sight behind the presenter and was carried
	// on there unseen; the clothing of the presenter, now seen from the side, matched that one a little better, and they
	// got the presenter's box. With looks a little faster the same passer-by, seen in part one look earlier, took it with
	// a third of the overlap the presenter had.)
	if (pr0 && misses == 0) {
		const pair_s *own = NULL;
		for (const pair_s &p : pairs)
			if (tracks[p.ti].id == presenter_id) {
				own = p.iou >= SITS ? &p : NULL;
				break;
			}
		if (own) {
			const pair_s pr = *own;
			std::stable_partition(pairs.begin(), pairs.end(), [&](const pair_s &p) {
				return p.di != pr.di || p.ti == pr.ti ||
				       (tracks[p.ti].t_seen >= pr0->t_seen &&
					(p.iou > pr.iou - ELSEWHERE || pr.sim < SIM_NOT));
			});
		}
	}
	float pr_look_sim = -1.0f; // how well the presenter's clothing matched where this look found him
	bool pr_sure = false;      // ... and him for certain: SIM_SURE against his first view
	for (size_t k = 0; k < pairs.size(); k++) {
		const pair_s &p = pairs[k];
		if (track_used[p.ti] || det_used[p.di])
			continue;
		track_used[p.ti] = det_used[p.di] = 1;
		track_det[p.ti] = p.di;
		track_s &tr = tracks[p.ti];
		const pt_det &d = dets[p.di];
		if (tr.id == presenter_id) {
			pr_look_sim = p.sim;
			pr_sure = !d.has_sig || tr.n_sig == 0 ||
				  (!tr.doubt && similarity(tr.sig[0], d.sig) >= SIM_SURE);
		} else if (pr0) {
			tr.pr_sim = d.has_sig && pr0->n_sig > 0 ? track_similarity(*pr0, d) : 0.0f;
			// (Who still wears what they wore beside the presenter is no more like the presenter for that: the
			// recorded songs, 0.70 against 0.97. Unless it is the presenter's own clothing: then the two boxes
			// were one body, or see with_sure.)
			const bool own = tr.with_pr == presenter_id && tr.has_with_sig && d.has_sig &&
					 tr.pr_sim < SIM_SURE && similarity(tr.with_sig, d.sig) >= tr.pr_sim;
			tr.pr_like = tr.pr_sim >= SIM_STRONG && !own ? tr.pr_like + 1 : 0;
		}
		const float dcx = (d.x0 + d.x1) * 0.5f;
		// A followed presenter: the follower moves the track, and this look (of an older picture) teaches how its
		// box sits on the person, and checks that it is still on them.
		// A follower restarted on this presenter that has had no result accepted yet knows nothing newer than
		// this look: the look places the person. (Before, such a look moved nothing: every follower result was
		// then judged against the old place and rejected as a jump, which restarted the follower at the next look,
		// for good, while every screen said following.)
		bool by_follower = tr.fol && !tr.fh.empty() && t <= tr.t_state;
		float fcx = 0.0f, ftop = 0.0f;
		bool have_f = by_follower && fol_at(tr, t, fcx, ftop);
		// Found again after more than coast_time unseen, and not where a follower still has them: the look
		// places them afresh, with no speed (it was stopped while unseen). A filter update against the long-unseen
		// place gave the track a speed of several body heights a second, and the follower's results were then
		// rejected as jumps. A follower that kept running (on the pulpit he went behind) is started again.
		const bool again = t - tr.t_seen > coast_time &&
				   !(have_f && tr.off_ok && fabsf(dcx - (fcx + tr.off_cx)) <= 0.25f * tr.h);
		if (again)
			by_follower = have_f = false;
		if (by_follower) {
			if (have_f) {
				if (tr.off_ok && fabsf(dcx - (fcx + tr.off_cx)) > 0.25f * tr.h)
					tr.disagree++;
				else
					tr.disagree = 0;
				if (!tr.off_ok) {
					tr.off_cx = dcx - fcx;
					tr.off_top = d.y0 - ftop;
					tr.off_ok = true;
				} else {
					tr.off_cx += 0.3f * ((dcx - fcx) - tr.off_cx);
					tr.off_top += 0.3f * ((d.y0 - ftop) - tr.off_top);
				}
			}
			// clothing that is clearly not the presenter's: the follower has slid onto someone else. Started again
			// once, on this look's box; not at every look for as long as the clothing looks different (29 Nov
			// service, the presenter in half shadow: a start a look for 4 s, on the same box each time)
			if (tr.id == presenter_id && tr.n_sig > 0) {
				if (p.sim < 0.45f && !odd_clothes)
					fol_stop = true;
				odd_clothes = p.sim < 0.45f;
			}
		} else if (again) {
			ax_init(tr.cx, dcx, MEAS * tr.h);
			ax_init(tr.top, d.y0, MEAS * tr.h);
			tr.t_state = t;
			tr.has_core = false;
			if (tr.fol && tr.id == presenter_id)
				fol_bad = true;
		} else {
			ax_update(tr.cx, dcx, MEAS * tr.h);
			ax_update(tr.top, d.y0, MEAS * tr.h);
			tr.cx.v = std::max(-LOOK_V_MAX * tr.h, std::min(LOOK_V_MAX * tr.h, tr.cx.v));
		}
		tr.seen_cx = dcx;
		tr.seen_top = d.y0;
		if (tr.id == presenter_id) {
			look_found = true;
			look_box[0] = d.x0;
			look_box[1] = d.y0;
			look_box[2] = d.x1;
			look_box[3] = d.y1;
			look_t = t;
			look_core_ok = false;
		}
		tr.w = learn_width(tr.w, d.x1 - d.x0, cut_lr(d, pic_w));
		tr.h = learn_height(tr.h, d.y1 - d.y0, cut_tb(d, pic_h), (float)(t - tr.t_seen));
		tr.t_seen = std::max(tr.t_seen, t);
		if (!tr.confirmed && ++tr.hits >= confirm_hits)
			tr.confirmed = true;

		// Body pose (when the pose model was run on this person): remember it relative to the box. The head is
		// the middle of the nose, eyes and ears that were found with confidence.
		if (d.has_kp) {
			const float bw = d.x1 - d.x0, bh = d.y1 - d.y0, bcx = (d.x0 + d.x1) * 0.5f;
			for (int k = 0; k < PT_KP; k++) {
				tr.kp[k][0] = (d.kp[k][0] - bcx) / bw;
				tr.kp[k][1] = (d.kp[k][1] - d.y0) / bh;
				tr.kp[k][2] = d.kp[k][2];
			}
			tr.t_kp = t;
			// The body core, in picture pixels: the middle of the shoulders, averaged with the middle of the hips
			// when they are in view.
			{
				const auto &k = d.kp;
				if (k[5][2] >= 0.35f && k[6][2] >= 0.35f) {
					// Shoulders and hips together when both are seen. When the hips are not (a lectern, the
					// picture edge), the shoulders stand in with the hips' last known offset, so the point
					// does not jump each time the hips come and go.
					const float sx = (k[5][0] + k[6][0]) * 0.5f;
					float cx;
					if (k[11][2] >= 0.35f && k[12][2] >= 0.35f && k[11][1] < d.y1 &&
					    k[12][1] < d.y1) {
						const float off = (k[11][0] + k[12][0]) * 0.5f - sx;
						tr.hip_off = tr.has_hip_off ? tr.hip_off + 0.3f * (off - tr.hip_off)
									    : off;
						tr.has_hip_off = true;
						cx = sx + 0.5f * off;
					} else {
						cx = sx + (tr.has_hip_off ? 0.5f * tr.hip_off : 0.0f);
					}
					if (cx > d.x0 && cx < d.x1) {
						const float hips = sx + (tr.has_hip_off ? tr.hip_off : 0.0f);
						// the head: eyes, ears and nose, in the upper half of the box
						float hs = 0.0f;
						int hn = 0;
						for (int q = 0; q < 5; q++)
							if (k[q][2] >= 0.35f && k[q][0] > d.x0 && k[q][0] < d.x1 &&
							    k[q][1] < d.y0 + 0.5f * (d.y1 - d.y0)) {
								hs += k[q][0];
								hn++;
							}
						if (hn >= 3) {
							const float lim = MID_MAX * tr.h;
							const float o = std::max(
								-lim,
								std::min(lim, 0.5f * (hs / (float)hn + hips) - cx));
							const float a = std::min(
								1.0f, (float)std::max(0.0, t - tr.t_mid) / MID_TAU);
							tr.mid_off = tr.has_mid_off ? tr.mid_off + a * (o - tr.mid_off)
										    : o;
							tr.has_mid_off = true;
							tr.t_mid = t;
						}
						if (tr.id == presenter_id) {
							look_core = cx;
							look_core_ok = true;
						}
						if (by_follower) {
							if (have_f) {
								const float o = cx - fcx;
								const float err = tr.core_off_ok ? o - tr.off_core
												 : 0.0f;
								const float both =
									std::min(fabsf(err), fabsf(tr.core_err));
								const bool off = err * tr.core_err > 0.0f &&
										 both > CORE_OFF * tr.h;
								if (tr.core_off_ok)
									tr.off_core +=
										(off ? CORE_LEARN_OFF : CORE_LEARN) *
										err;
								else
									tr.off_core = o;
								tr.core_err = o - tr.off_core;
								tr.core_off_ok = true;
							}
						} else {
							if (!tr.has_core) {
								ax_init(tr.core, cx, CORE_MEAS * tr.h);
								tr.has_core = true;
							} else {
								ax_update(tr.core, cx, CORE_MEAS * tr.h);
							}
							tr.t_core = t;
						}
					}
				}
			}
			// the torso: both shoulders, and both hips when they are in view (behind a lectern or below the
			// picture they are not, and the shoulders stand in)
			if (tr.kp[5][2] >= 0.35f && tr.kp[6][2] >= 0.35f) {
				float tx = (tr.kp[5][0] + tr.kp[6][0]) * 0.5f;
				if (tr.kp[11][2] >= 0.35f && tr.kp[12][2] >= 0.35f && tr.kp[11][1] < 1.0f &&
				    tr.kp[12][1] < 1.0f)
					tx = (tx + (tr.kp[11][0] + tr.kp[12][0]) * 0.5f) * 0.5f;
				if (fabsf(tx) < 0.6f) {
					if (!tr.has_tor) {
						tr.tor_x = tx;
						tr.has_tor = true;
					} else {
						tr.tor_x += 0.4f * (tx - tr.tor_x);
					}
				}
			}
			float sx = 0.0f, sy = 0.0f;
			int n = 0;
			for (int k = 0; k < 5; k++) {
				if (tr.kp[k][2] >= 0.35f && tr.kp[k][1] > -0.1f && tr.kp[k][1] < 0.5f &&
				    fabsf(tr.kp[k][0]) < 0.6f) {
					sx += tr.kp[k][0];
					sy += tr.kp[k][1];
					n++;
				}
			}
			if (n >= 3) {
				const float hx = sx / (float)n, hy = sy / (float)n;
				if (!tr.has_head) {
					tr.head_x = hx;
					tr.head_y = hy;
					tr.has_head = true;
				} else {
					tr.head_x += 0.4f * (hx - tr.head_x);
					tr.head_y += 0.4f * (hy - tr.head_y);
				}
				// A hand above the head makes the box taller than the person.
				tr.hands_up = false;
				for (int k = 9; k <= 10; k++)
					if (tr.kp[k][2] >= 0.35f && tr.kp[k][1] < hy)
						tr.hands_up = true;
				// Facing, from the face itself: seen from the front the nose is midway between the
				// ears; turned to a side it moves towards, and then past, the ear on that side.
				const bool el = tr.kp[3][2] >= 0.35f, er = tr.kp[4][2] >= 0.35f;
				if (tr.kp[0][2] >= 0.35f && (el || er)) {
					float f;
					if (el && er) {
						const float mid = (tr.kp[3][0] + tr.kp[4][0]) * 0.5f;
						const float half =
							std::max(0.01f, fabsf(tr.kp[3][0] - tr.kp[4][0]) * 0.5f);
						f = (tr.kp[0][0] - mid) / half;
					} else {
						f = tr.kp[0][0] > tr.kp[el ? 3 : 4][0] ? 1.0f : -1.0f;
					}
					f = std::max(-1.0f, std::min(1.0f, f));
					tr.face_dir += 0.25f * (f - tr.face_dir);
				}
			}
		}

		// Clothing: follow slow changes of the best-matching view, and remember a new view when the person has
		// turned. Only while nobody else is close, so that somebody passing in front is never learned.
		// the presenter's raw place in this picture, for the stage estimator (a look of an older picture than the
		// follower's is not passed on: the follower's own results carry the place then)
		if (tr.id == presenter_id && !by_follower) {
			measurement m;
			m.t = t;
			m.x = dcx;
			m.y_head = d.y0 + 0.5f * head_size(tr);
			m.body_h = tr.h; // his height, not this box's (as the follower's results give it)
			m.precise = false;
			if (d.has_kp) {
				const auto &k = d.kp;
				if (k[5][2] >= 0.35f && k[6][2] >= 0.35f) {
					const float sx = (k[5][0] + k[6][0]) * 0.5f;
					if (k[11][2] >= 0.35f && k[12][2] >= 0.35f && k[11][1] < d.y1 &&
					    k[12][1] < d.y1)
						m.x = 0.5f * (sx + (k[11][0] + k[12][0]) * 0.5f);
					else
						m.x = sx + (tr.has_hip_off ? 0.5f * tr.hip_off : 0.0f);
					if (tr.has_mid_off)
						m.x += tr.mid_off;
					if (m.x <= d.x0 || m.x >= d.x1)
						m.x = dcx;
				}
				float sy = 0.0f;
				int n = 0;
				for (int q = 0; q < 5; q++)
					if (k[q][2] >= 0.35f && k[q][1] > d.y0 - 0.1f * (d.y1 - d.y0) &&
					    k[q][1] < d.y0 + 0.5f * (d.y1 - d.y0)) {
						sy += k[q][1];
						n++;
					}
				if (n >= 3)
					m.y_head = sy / (float)n;
			}
			meas_q.push_back(m);
			if (meas_q.size() > 256)
				meas_q.erase(meas_q.begin());
		}

		if (d.has_sig && p.iou > 0.5f) {
			bool alone = !(manual && tr.id == presenter_id && tr.doubt);
			for (size_t j = 0; j < tracks.size() && alone; j++) {
				if ((int)j == p.ti)
					continue;
				alone = fabsf(tracks[j].cx.p - tr.cx.p) > (tracks[j].w + tr.w) * 0.75f;
			}
			if (tr.n_sig == 0) {
				memcpy(tr.sig[0], d.sig, sizeof(tr.sig[0]));
				tr.n_sig = 1;
			} else if (alone) {
				int best = 0;
				float best_sim = -1.0f;
				for (int i = 0; i < tr.n_sig; i++) {
					const float s = similarity(tr.sig[i], d.sig);
					if (s > best_sim) {
						best_sim = s;
						best = i;
					}
				}
				if (best_sim < SIM_NEW_VIEW) {
					const int slot = tr.n_sig < PT_GALLERY ? tr.n_sig++ : tr.next_sig;
					memcpy(tr.sig[slot], d.sig, sizeof(tr.sig[slot]));
					tr.next_sig = 1 + (tr.next_sig % (PT_GALLERY - 1)); // the first view is kept
				} else {
					for (int i = 0; i < PT_SIG; i++)
						tr.sig[best][i] += 0.1f * (d.sig[i] - tr.sig[best][i]);
				}
			}
		}
	}

	for (size_t j = 0; j < tracks.size(); j++)
		if (!track_used[j])
			tracks[j].pr_like = 0; // looks in a row

	// 2b. the follower sits on somebody else: another person this look found is where the follower puts the
	// presenter (it slid onto someone who crossed in front). Stop it; the looks place the presenter again. (Before,
	// the camera swung about 2 degrees towards the passer-by and back while every screen said LOCKED.) Not when the same
	// look found the presenter nearer to the follower's place: then it is on them, and the other person stands behind.
	// (29 Nov service, singers in a row behind the presenter: the follower was started again up to 4 times a second.)
	{
		const track_s *pf = presenter();
		float fcx, ftop;
		if (pf && pf->fol && !pf->fh.empty() && fol_at(*pf, t, fcx, ftop)) {
			const float px = fcx + (pf->off_ok ? pf->off_cx : 0.0f);
			const float py = ftop + (pf->off_ok ? pf->off_top : 0.0f);
			const float own =
				look_found ? fabsf(0.5f * (look_box[0] + look_box[2]) - px) + fabsf(look_box[1] - py)
					   : 1e9f;
			for (size_t j = 0; j < tracks.size(); j++) {
				const track_s &o = tracks[j];
				const float ratio = o.h / std::max(1.0f, pf->h);
				if (o.id != presenter_id && o.part_of != presenter_id && track_used[j] && o.confirmed &&
				    fabsf(o.cx.p - px) < 0.25f * pf->h && fabsf(o.top.p - py) < 0.25f * pf->h &&
				    fabsf(o.cx.p - px) + fabsf(o.top.p - py) < own && ratio > SIZE_GATE_LO &&
				    ratio < SIZE_GATE_HI)
					fol_stop = fol_bad = true;
			}
		}
	}

	// 3. a lost presenter who is back somewhere else: recognised by the clothing. (Manual: in step 2 near where he
	// was lost, else as a new person below.)
	track_s *pr = presenter();
	// ... that track becomes the presenter's
	const auto becomes = [&](int i) {
		const track_s o = tracks[i];
		pr->cx = o.cx;
		pr->top = o.top;
		pr->w = o.w;
		pr->h = std::max(pr->h, o.h); // (o's boxes may have shown less of him: see SHRINK_S)
		pr->t_state = o.t_state;
		pr->t_seen = o.t_seen;
		pr->seen_cx = o.seen_cx;
		pr->seen_top = o.seen_top;
		pr->own_cx = o.seen_cx;
		pr->own_top = o.seen_top;
		pr->t_own = t;
		pr->fol = false;
		fol_stop = true;
		tracks.erase(tracks.begin() + i);
		track_det.erase(track_det.begin() + i);
	};
	// Two who crossed and changed tracks (see CHANGED).
	if (pr && manual && pr->n_sig > 0) {
		const size_t pi = (size_t)(pr - &tracks[0]);
		const float his = track_det[pi] >= 0 && dets[track_det[pi]].has_sig
					  ? similarity(pr->sig[0], dets[track_det[pi]].sig)
					  : 1.0f;
		if (track_det[pi] >= 0 && !pr->doubt && his >= SIM_STRONG) {
			pr->own_cx = pr->seen_cx;
			pr->own_top = pr->seen_top;
			pr->t_own = t;
		}
		bool met = false, rival = false; // rival: somebody else who could be the presenter
		int now_him = -1;
		for (size_t i = 0; i < tracks.size(); i++) {
			track_s &o = tracks[i];
			if (i == pi || track_det[i] < 0 || !dets[track_det[i]].has_sig) {
				o.changed = 0.0f;
				o.swapped = 0.0f;
				continue;
			}
			const pt_det &d = dets[track_det[i]];
			const auto touches = [&](float cx, float top) {
				return fabsf(o.cx.p - cx) < 0.5f * (o.w + pr->w) && o.top.p < top + pr->h &&
				       o.top.p + o.h > top;
			};
			if (touches(pr->own_cx, pr->own_top) || touches(pr->cx.p, pr->top.p)) {
				o.t_met = t;
				met = met || o.top.p + o.h >= pr->own_top + 0.9f * pr->h; // (not who stands behind)
			}
			const float him = similarity(pr->sig[0], d.sig);
			rival = rival || him >= SIM_SAME;
			const float own = o.with_pr == presenter_id && o.has_with_sig ? similarity(o.with_sig, d.sig)
										      : 0.0f;
			const bool crossed = t - o.t_met < CROSS_S;
			o.changed = crossed && him >= SIM_STRONG && him > own + CHANGED_NOISE
					    ? o.changed + him - own - CHANGED_NOISE
					    : 0.0f;
			if (o.changed >= CHANGED && o.with_pr == presenter_id && o.has_with_sig) {
				o.with_pr = o.with_n = o.with_sure = 0;
				o.has_with_sig = false;
				memcpy(o.sig[0], d.sig, sizeof(o.sig[0]));
				o.n_sig = o.next_sig = 1;
				o.t_born = t; // (somebody new, from here on)
				o.born_cx = o.seen_cx;
				o.born_top = o.seen_top;
			}
			const float ratio = o.h / std::max(1.0f, pr->h);
			const float more = him - std::max(his, own) - CHANGED_NOISE;
			// (who was there before, and was never seen well enough to know what they wear, may have looked like
			// this all along)
			const bool can = own > 0.0f || o.t_born > pr->t_own;
			o.swapped = crossed && can && him >= SIM_SAME && his < SIM_SURE && more > 0.0f &&
						    ratio > SIZE_GATE_LO && ratio < SIZE_GATE_HI
					    ? o.swapped + more
					    : 0.0f;
			if (o.swapped >= CHANGED && (now_him < 0 || o.swapped > tracks[now_him].swapped))
				now_him = (int)i;
		}
		if (met || track_det[pi] < 0) {
			pr->doubt = true;
			pr->t_doubt = t;
		} else if (pr_look_sim >= SIM_SURE ||
			   (t - pr->t_doubt > CROSS_S && !rival && pr_look_sim >= SIM_SAME)) {
			pr->doubt = false; // (the second: they may have turned round, or the light may have changed)
		}
		if (now_him >= 0) {
			// the follower starts on their box in this look, and the body it knew was the other's
			const int di = track_det[now_him];
			const pt_det &d = dets[di];
			becomes(now_him);
			pr = presenter();
			track_det[pr - &tracks[0]] = di;
			look_found = true;
			look_box[0] = d.x0;
			look_box[1] = d.y0;
			look_box[2] = d.x1;
			look_box[3] = d.y1;
			look_t = t;
			look_core_ok = false;
			pr->has_core = pr->has_tor = pr->off_ok = pr->core_off_ok = false;
			pr->t_kp = 0.0;
			pr_look_sim = -1.0f; // (who stood in for him until now is judged from the next look on)
		}
	}
	if (pr && !manual && t - pr->t_seen > coast_time && pr->n_sig > 0) {
		int back = -1;
		float back_sim = SIM_SAME;
		for (size_t di = 0; di < dets.size(); di++) {
			if (det_used[di] || dets[di].score < conf_new || !dets[di].has_sig)
				continue;
			// about his size in the picture: someone much nearer or further away is someone else
			const float ratio = (dets[di].y1 - dets[di].y0) / std::max(1.0f, pr->h);
			if (ratio < SIZE_GATE_LO || ratio > SIZE_GATE_HI)
				continue;
			const float sim = track_similarity(*pr, dets[di]);
			if (sim > back_sim) {
				back_sim = sim;
				back = (int)di;
			}
		}
		if (back >= 0) {
			const pt_det &d = dets[back];
			det_used[back] = 1;
			pr_look_sim = back_sim;
			pr->w = learn_width(pr->w, d.x1 - d.x0, cut_lr(d, pic_w));
			pr->h = learn_height(pr->h, d.y1 - d.y0, cut_tb(d, pic_h), (float)(t - pr->t_seen));
			ax_init(pr->cx, (d.x0 + d.x1) * 0.5f, MEAS * pr->h);
			ax_init(pr->top, d.y0, MEAS * pr->h);
			pr->seen_cx = (d.x0 + d.x1) * 0.5f;
			pr->seen_top = d.y0;
			pr->t_state = pr->t_seen = t;
			pr->fol = false;
			fol_stop = true;
			look_found = true;
			look_box[0] = d.x0;
			look_box[1] = d.y0;
			look_box[2] = d.x1;
			look_box[3] = d.y1;
			look_t = t;
			look_core_ok = false;
		}
	}

	// ...or who has already been picked up as a "new" person: that track becomes the presenter's
	pr = presenter();
	if (pr && t - pr->t_seen > coast_time && pr->n_sig > 0) {
		int back = -1;
		float back_sim = SIM_SAME;
		for (size_t i = 0; i < tracks.size(); i++) {
			const track_s &o = tracks[i];
			if (o.id == presenter_id || o.n_sig == 0 || t - o.t_seen > 0.3)
				continue;
			if (manual) {
				if (somebody_else(o))
					continue;
				const float bx = (o.born_cx - pr->seen_cx) / pr->h,
					    by = (o.born_top - pr->seen_top) / pr->h;
				const bool born_near = o.t_born > pr->t_seen && sqrtf(bx * bx + by * by) <= NEAR_LOST;
				if (!born_near && o.pr_like < RETAKE_LOOKS)
					continue;
			}
			if (o.h / std::max(1.0f, pr->h) < SIZE_GATE_LO || o.h / std::max(1.0f, pr->h) > SIZE_GATE_HI)
				continue;
			float sim = 0.0f;
			for (int a = 0; a < pr->n_sig; a++)
				for (int b = 0; b < o.n_sig; b++)
					sim = std::max(sim, similarity(pr->sig[a], o.sig[b]));
			if (sim > back_sim) {
				back_sim = sim;
				back = (int)i;
			}
		}
		if (back >= 0) {
			becomes(back);
			pr_look_sim = back_sim;
		}
	}

	// Found as two bodies often enough: somebody of their own (see APART).
	for (size_t i = 0; i < tracks.size(); i++)
		if (tracks[i].part_of && track_det[i] >= 0)
			for (size_t j = 0; j < tracks.size(); j++)
				if (tracks[j].id == tracks[i].part_of && track_det[j] >= 0 &&
				    !one_body(dets[track_det[i]], dets[track_det[j]]) &&
				    ++tracks[i].apart >= APART_LOOKS)
					tracks[i].part_of = 0;
	// Whoever this look found together with the presenter, while his own clothing confirmed him, is somebody else
	// (an interpreter, a picture of him on a screen): in manual mode never taken for him later. Not when the two boxes
	// can be one body: with an arm out they were, now one and now the other, and what "the other" wore was theirs.
	pr = presenter();
	const bool pr_here = pr && pr->t_seen >= t && pr_look_sim >= SIM_SAME;
	const int here = pr_here ? track_det[pr - &tracks[0]] : -1;
	if (pr_here)
		for (size_t i = 0; i < tracks.size(); i++)
			if (tracks[i].id != presenter_id && tracks[i].part_of != presenter_id && track_det[i] >= 0 &&
			    (here < 0 || !one_body(dets[track_det[i]], dets[here])))
				seen_with_him(tracks[i], pr_look_sim, pr_sure, dets[track_det[i]]);

	// 4. detections nobody claimed are new people. One body, one person: a box that lies inside a bigger box of the
	// same look is a part of that body (the detector's second answer for his upper body, a hand, a head), and a box
	// around the box somebody was just found by is that same body drawn wider. Neither starts a person. (A second
	// "person" born on the presenter took every sighting away from him: he was "lost" for 15 s in plain sight of the
	// detector, the camera turned on by itself, and in manual mode the twin, "seen together with him", could never
	// be taken back as him. A LOCK click landed on such a part-box and followed a patch of his jacket.)
	// The same goes for the presenter's own place while he is not lost, when no box of this look found him: a box
	// around most of it is him with more of him in view (one step 2 did not give him: its clothing, or its middle, said
	// otherwise), and a box inside it under half his height is a part of him. (20 Dec 2026: his whole body, boxed again
	// after two seconds of boxes that showed less of him, was "too big to be him" and started a person on him.)
	float qx0 = 0.0f, qy0 = 0.0f, qx1 = 0.0f, qy1 = 0.0f, qh = 0.0f;
	{
		const track_s *q = presenter();
		if (q && q->t_seen < t && (t - q->t_seen <= coast_time || q->fol)) {
			float rcx = q->cx.p, rtop = q->top.p, fcx, ftop;
			if (q->fol && q->off_ok && fol_at(*q, t, fcx, ftop)) {
				rcx = fcx + q->off_cx;
				rtop = ftop + q->off_top;
			}
			qx0 = rcx - 0.5f * q->w;
			qx1 = rcx + 0.5f * q->w;
			qy0 = rtop;
			qy1 = rtop + q->h;
			qh = q->h;
		}
	}
	const size_t known = tracks.size(); // (those after them were born in this look)
	for (size_t di = 0; di < dets.size(); di++) {
		if (!det_used[di] && dets[di].score >= conf_new) {
			bool same_body = false;
			if (qh > 0.0f) {
				const pt_det &a = dets[di];
				const float ix = std::min(a.x1, qx1) - std::max(a.x0, qx0);
				const float iy = std::min(a.y1, qy1) - std::max(a.y0, qy0);
				const float inter = (ix > 0.0f && iy > 0.0f) ? ix * iy : 0.0f;
				const float ah = a.y1 - a.y0;
				same_body = (inter >= AROUND * (qx1 - qx0) * qh && ah <= AROUND_MAX * qh) ||
					    (inter >= SAME_BODY * (a.x1 - a.x0) * ah && ah < 0.45f * qh);
			}
			for (size_t dj = 0; dj < dets.size() && !same_body; dj++) {
				if (dj == di || dets[dj].score < conf_keep)
					continue;
				const pt_det &a = dets[di], &o = dets[dj];
				const float ix = std::min(a.x1, o.x1) - std::max(a.x0, o.x0);
				const float iy = std::min(a.y1, o.y1) - std::max(a.y0, o.y0);
				if (ix <= 0.0f || iy <= 0.0f)
					continue;
				const float aa = (a.x1 - a.x0) * (a.y1 - a.y0), ao = (o.x1 - o.x0) * (o.y1 - o.y0);
				if (aa <= 1.0f || ao <= 1.0f)
					continue;
				if (aa < ao) // inside a bigger box
					same_body = ix * iy >= SAME_BODY * aa;
				else // around a box that was somebody's sighting in this look, of a size that can be all of them
					same_body = det_used[dj] && ix * iy >= SAME_BODY * ao &&
						    (o.y1 - o.y0) >= 0.45f * (a.y1 - a.y0);
			}
			if (same_body)
				continue;
			const track_s *q = presenter();
			const float like = q && q->n_sig > 0 && dets[di].has_sig ? track_similarity(*q, dets[di])
										 : 0.0f;
			// on whose body (the presenter's first)?
			int on = 0;
			const float box[4] = {dets[di].x0, dets[di].y0, dets[di].x1, dets[di].y1},
				    qb[4] = {qx0, qy0, qx1, qy1};
			if (qh > 0.0f && one_body(box, qb))
				on = presenter_id;
			for (size_t j = 0; j < known; j++)
				if (track_det[j] >= 0 && one_body(dets[di], dets[track_det[j]]) &&
				    (on == 0 || tracks[j].id == presenter_id))
					on = tracks[j].part_of ? tracks[j].part_of : tracks[j].id;
			start_track(dets[di], t);
			tracks.back().part_of = on;
			tracks.back().pr_sim = like;
			tracks.back().pr_like = like >= SIM_STRONG ? 1 : 0;
			if (pr_here && on != presenter_id)
				seen_with_him(tracks.back(), pr_look_sim, pr_sure, dets[di]);
		}
	}

	// 5. forget people who have gone. The presenter is kept: for lock_hold seconds in automatic mode, and until
	// the operator says otherwise in manual mode.
	for (size_t i = 0; i < tracks.size();) {
		const track_s &tr = tracks[i];
		const float since = (float)(t - tr.t_seen);
		bool drop = since > FORGET || (!tr.confirmed && since > 0.5f);
		if (tr.id == presenter_id)
			drop = !manual && since > lock_hold;
		if (drop) {
			const bool was_presenter = tr.id == presenter_id;
			tracks.erase(tracks.begin() + i);
			if (was_presenter) {
				presenter_id = 0;
				say("gone, looking for a new one", nullptr);
			}
		} else {
			i++;
		}
	}

	// 6. who is the presenter?
	if (have_request) {
		have_request = false;
		const track_s *best = nullptr;
		float best_d = 1e18f;
		for (size_t i = 0; i < tracks.size(); i++) {
			const track_s &tr = tracks[i];
			if (t - tr.t_seen > 0.5)
				continue;
			// distance from the requested point to the person's upper body
			const float dx = tr.cx.p - req_x, dy = (tr.top.p + 0.25f * tr.h) - req_y;
			const float d2 = dx * dx + dy * dy;
			if (d2 < best_d) {
				best_d = d2;
				best = &tr;
			}
		}
		lock_answers++;
		lock_found = best != nullptr;
		const int on = best ? best->part_of : 0; // a second box on somebody's body: that person
		for (size_t i = 0; i < tracks.size() && on; i++)
			if (tracks[i].id == on && t - tracks[i].t_seen <= 0.5)
				best = &tracks[i];
		if (best) {
			presenter_id = best->id;
			lost_reported = false;
			wears_now(*presenter(), dets);
			say("locked by the operator", best);
		} else {
			say("lock requested, but nobody is in view", nullptr);
		}
	} else if (presenter_id == 0 && !manual) {
		const track_s *best = nullptr;
		float best_h = 0.0f;
		for (size_t i = 0; i < tracks.size(); i++) {
			const track_s &tr = tracks[i];
			if (!tr.confirmed || t - tr.t_seen > 0.3)
				continue;
			if (tr.h > best_h) {
				best_h = tr.h;
				best = &tr;
			}
		}
		if (best) {
			presenter_id = best->id;
			lost_reported = false;
			say("locked on", best);
		}
	}

	// 7. count the looks in a row that missed the presenter, and report losing and finding him
	pr = presenter();
	if (pr) {
		if (pr->id != misses_id) {
			misses_id = pr->id;
			misses = 0;
		}
		misses = pr->t_seen >= t - 1e-6 ? 0 : misses + 1;
		const bool lost = lost_now(*pr);
		if (lost && !lost_reported)
			say("not seen, camera holds", pr);
		else if (!lost && lost_reported)
			say("seen again, following", pr);
		lost_reported = lost;
	}
}

presenter_tracker::state_e presenter_tracker::state() const
{
	const track_s *pr = presenter();
	if (!pr)
		return st_search;
	// Judged by the looks, not by the clock: a look takes 0.25-0.9 s on the church PC (more while it streams),
	// and the follower or the prediction carries him in between. Locked while the looks find him; coasting when
	// two looks in a row missed him; lost when they have missed him for coast_time. (Timed from his last
	// sighting, it said "lost sight of him" twice a second, just before each slow look came back.)
	if (lost_now(*pr))
		return st_lost;
	return misses >= 2 || pr->t_state - pr->t_seen > coast_time + LOOK_STALL_S * 0.5 ? st_coast : st_locked;
}

// The looks have missed him for coast_time (twice at least), or no look has come back for a long while (the
// detector stalled: the follower alone carries him only so long).
bool presenter_tracker::lost_now(const track_s &pr) const
{
	return (misses >= 2 && t_look - pr.t_seen > coast_time) || pr.t_state - pr.t_seen > coast_time + LOOK_STALL_S;
}

int presenter_tracker::people() const
{
	int n = 0;
	for (size_t i = 0; i < tracks.size(); i++)
		if (tracks[i].confirmed)
			n++;
	return n;
}

bool presenter_tracker::predict(double t, float &x0, float &y0, float &x1, float &y1) const
{
	const track_s *pr = presenter();
	if (!pr || lost_now(*pr))
		return false;
	// Look ahead from the last filter state, but never far: a wrong guess must not swing the camera.
	float dt = (float)(t - pr->t_state);
	if (dt < 0.0f)
		dt = 0.0f;
	if (dt > 0.4f)
		dt = 0.4f;
	// the body moves as its core does; an arm going out is not the person moving
	const float vx = pr->has_core ? pr->core.v : pr->cx.v;
	const float c = pr->cx.p + vx * dt;
	const float ty = pr->top.p + pr->top.v * dt;
	x0 = c - pr->w * 0.5f;
	x1 = c + pr->w * 0.5f;
	y0 = ty;
	y1 = ty + pr->h;
	return true;
}

bool presenter_tracker::head_point(double t, float &x, float &y) const
{
	const track_s *pr = presenter();
	float x0, y0, x1, y1;
	if (!pr || !pr->has_head || t - pr->t_kp > 1.5 || !predict(t, x0, y0, x1, y1))
		return false;
	x = (x0 + x1) * 0.5f + pr->head_x * (x1 - x0);
	y = y0 + pr->head_y * (y1 - y0);
	return true;
}

bool presenter_tracker::torso_x(double t, float &x) const
{
	const track_s *pr = presenter();
	float x0, y0, x1, y1;
	if (pr && pr->has_core && !lost_now(*pr)) {
		float dt = (float)(t - pr->t_state);
		dt = std::max(0.0f, std::min(0.4f, dt));
		x = pr->core.p + pr->core.v * dt;
		return true;
	}
	if (!pr || !pr->has_tor || t - pr->t_kp > 1.5 || !predict(t, x0, y0, x1, y1))
		return false;
	x = (x0 + x1) * 0.5f + pr->tor_x * (x1 - x0);
	return true;
}

bool presenter_tracker::pose(double t, float kp[PT_KP][3]) const
{
	const track_s *pr = presenter();
	float x0, y0, x1, y1;
	if (!pr || pr->t_kp == 0.0 || t - pr->t_kp > 1.0 || !predict(t, x0, y0, x1, y1))
		return false;
	for (int k = 0; k < PT_KP; k++) {
		kp[k][0] = (x0 + x1) * 0.5f + pr->kp[k][0] * (x1 - x0);
		kp[k][1] = y0 + pr->kp[k][1] * (y1 - y0);
		kp[k][2] = pr->kp[k][2];
	}
	return true;
}

float presenter_tracker::facing(double t) const
{
	const track_s *pr = presenter();
	if (!pr || !pr->has_head || t - pr->t_kp > 1.5)
		return 0.0f;
	return pr->face_dir;
}

bool presenter_tracker::arms_up(double t) const
{
	const track_s *pr = presenter();
	return pr && pr->has_head && t - pr->t_kp < 1.5 && pr->hands_up;
}

void presenter_tracker::velocity(float &vx, float &vy) const
{
	const track_s *pr = presenter();
	if (pr && !lost_now(*pr)) {
		vx = pr->has_core ? pr->core.v : pr->cx.v;
		vy = pr->top.v;
	} else {
		vx = vy = 0.0f;
	}
}

std::string presenter_tracker::take_event()
{
	std::string e;
	e.swap(event);
	return e;
}

// ---- follower

bool presenter_tracker::fol_at(const track_s &tr, double t, float &cx, float &top)
{
	const auto &h = tr.fh;
	if (h.empty() || t < h.front().t - 0.05 || t > h.back().t + 0.15)
		return false;
	if (t <= h.front().t) {
		cx = h.front().cx;
		top = h.front().top;
		return true;
	}
	for (size_t i = 1; i < h.size(); i++) {
		if (h[i].t >= t) {
			const double a = (t - h[i - 1].t) / std::max(1e-6, h[i].t - h[i - 1].t);
			cx = (float)(h[i - 1].cx + a * (h[i].cx - h[i - 1].cx));
			top = (float)(h[i - 1].top + a * (h[i].top - h[i - 1].top));
			return true;
		}
	}
	cx = h.back().cx;
	top = h.back().top;
	return true;
}

bool presenter_tracker::follow_wanted(float &x0, float &y0, float &x1, float &y1) const
{
	const track_s *pr = presenter();
	if (!pr || !pr->confirmed || !look_found)
		return false;
	if (pr->fol && !fol_bad && pr->disagree < 2)
		return false;
	x0 = look_box[0];
	y0 = look_box[1];
	x1 = look_box[2];
	y1 = look_box[3];
	return true;
}

void presenter_tracker::follow_started()
{
	track_s *pr = presenter();
	if (!pr)
		return;
	// The follower starts on the look's box, so its box is that box: no offset to begin with. The body core sits
	// where that look's pose has it in the box, or else where the track has it.
	const float lcx = (look_box[0] + look_box[2]) * 0.5f;
	if (pr->fol && look_t > 0.0) {
		// Started again because the follower went wrong (it stayed on the stage behind him, or jumped): the track
		// goes on from the look it is started on, not from where the follower had it. (13 Dec: found again at
		// the picture's edge, the follower kept to the spot where he had stood while he walked half a picture
		// away. Started again on him, its results were judged against that spot and rejected as jumps for 1.2 s,
		// and the body core's offset was taken from that spot: every place handed on was 380 px off him. The
		// camera turned 4 degrees toward the empty spot and swung back.)
		ax_init(pr->cx, lcx, MEAS * pr->h);
		ax_init(pr->top, look_box[1], MEAS * pr->h);
		if (look_core_ok) {
			ax_init(pr->core, look_core, CORE_MEAS * pr->h);
			pr->has_core = true;
			pr->t_core = look_t;
		}
		pr->t_state = look_t;
	}
	// A body core from before that is not in the middle of this box is where the follower, or a track that ran on
	// without looks, had it: not theirs. (29 Nov service: after a stop it was kept, 100 of 640 px beside the box, and
	// every place handed on was that far off for a second.)
	if (!look_core_ok && pr->has_core && fabsf(pr->core.p - lcx) > 0.25f * (look_box[2] - look_box[0]))
		pr->has_core = false;
	pr->fol = true;
	pr->fh.clear();
	pr->t_fol = pr->t_state;
	pr->off_cx = pr->off_top = 0.0f;
	pr->off_ok = true;
	pr->core_off_ok = look_core_ok || pr->has_core;
	pr->off_core = look_core_ok ? look_core - lcx : (pr->has_core ? pr->core.p - lcx : 0.0f);
	pr->core_err = 0.0f;
	pr->disagree = 0;
	fol_bad = false;
	fol_stop = false;
	fol_slip = false;
	fol_last_t = 0.0;
	n_follow_starts++;
}

bool presenter_tracker::follow_update(double t, float x0, float y0, float x1, float y1, float score)
{
	track_s *pr = presenter();
	if (!pr || !pr->fol)
		return true;
	if (t <= pr->t_state)
		return true; // not newer than what is known: nothing to add
	(void)y1;            // the height comes from the looks: the follower's box size drifts
	if (score < 0.3f) {
		fol_bad = true;
		return false;
	}
	const float fcx = (x0 + x1) * 0.5f;
	const float zc = fcx + pr->off_cx, zt = y0 + pr->off_top;
	float dt = (float)(t - pr->t_state);
	if (dt > 0.5f)
		dt = 0.5f;
	// The camera's turn since the track's state is applied to a copy first: a rejected result leaves the track as it
	// was. (Shifted in place, each rejected result moved it by the whole turn since t_state again.)
	float sdx, sdy;
	camera_moved(pr->t_state, t, sdx, sdy);
	axis_s cx = pr->cx;
	cx.p += sdx;
	ax_predict(cx, dt, ACC * pr->h);
	const float off = fabsf(zc - cx.p);
	// (the first results of a follower just started: the track stands where a look saw him, a few tenths of a second
	// earlier, with no speed yet; he may have walked on since)
	if (off > (FOL_JUMP + (pr->fh.empty() ? FOL_FIRST_V * dt : 0.0f)) * pr->h) {
		fol_bad = true; // a jump the person cannot have made: the next look puts it right
		return false;
	}
	// how far the box jumped since the follower's previous picture, the camera's turn between the two taken out
	float step = 0.0f, step_dt = 0.0f;
	bool still = false; // the camera stood still between the two pictures
	if (fol_last_t > 0.0 && t > fol_last_t) {
		float ldx, ldy;
		camera_moved(fol_last_t, t, ldx, ldy);
		step = fabsf(fcx - (fol_last_x + ldx));
		step_dt = (float)std::min(0.5, t - fol_last_t);
		still = fabsf(ldx) < FOL_STILL * pr->h;
	}
	fol_last_x = fcx;
	fol_last_t = t;
	if (fol_slip) {
		// left out until it is back on the person; one that stays away is started again on the next look (which
		// places the person meanwhile: the track has no newer result than that picture)
		if (off > FOL_BACK * pr->h) {
			if (t - fol_slip_t > FOL_SLIP_MAX)
				fol_bad = true;
			return false;
		}
		fol_slip = false;
	} else if (still && step > (FOL_SLIP + FOL_SLIP_V * step_dt) * pr->h &&
		   off > (FOL_SLIP + FOL_SLIP_V * dt) * pr->h) {
		fol_slip = true;
		fol_slip_t = t;
		n_follow_slips++;
		return false;
	}
	pr->cx = cx;
	pr->top.p += sdy;
	pr->core.p += sdx;
	ax_predict(pr->top, dt, ACC * pr->h);
	ax_update(pr->cx, zc, FOL_MEAS * pr->h);
	ax_update(pr->top, zt, FOL_MEAS * pr->h);
	if (pr->core_off_ok) {
		if (!pr->has_core) {
			ax_init(pr->core, fcx + pr->off_core, FOL_MEAS * pr->h);
			pr->has_core = true;
		} else {
			ax_predict(pr->core, dt, ACC * pr->h);
			ax_update(pr->core, fcx + pr->off_core, FOL_MEAS * pr->h);
		}
		pr->t_core = t;
	}
	pr->t_state = t;
	pr->t_fol = t;
	{
		measurement m;
		m.t = t;
		m.x = fcx + (pr->core_off_ok ? pr->off_core + (pr->has_mid_off ? pr->mid_off : 0.0f) : pr->off_cx);
		m.y_head = zt + (pr->has_head ? pr->head_y * pr->h : 0.5f * head_size(*pr));
		m.body_h = pr->h;
		m.precise = true;
		m.crown = m.y_head - zt;
		meas_q.push_back(m);
		if (meas_q.size() > 256)
			meas_q.erase(meas_q.begin());
	}
	pr->fh.push_back({t, fcx, y0});
	while (!pr->fh.empty() && t - pr->fh.front().t > FOL_HIST)
		pr->fh.erase(pr->fh.begin());
	return true;
}

void presenter_tracker::follow_reset()
{
	for (auto &tr : tracks)
		tr.fol = false;
	fol_bad = false;
	fol_slip = false;
	fol_last_t = 0.0;
}

bool presenter_tracker::following() const
{
	const track_s *pr = presenter();
	return pr && pr->fol;
}

bool presenter_tracker::follow_stop_wanted()
{
	bool any = false;
	for (const auto &tr : tracks)
		any = any || tr.fol;
	const bool r = fol_stop || (any && !presenter());
	if (r)
		follow_reset();
	fol_stop = false;
	return r;
}
