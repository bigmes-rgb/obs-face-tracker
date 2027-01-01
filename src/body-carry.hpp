#pragma once
// Carries the body's place from the picture the pose was made for to the newest picture.
//
// The follower with the pose (follow-body.hpp) says well where the body is, but late: on the church PC one picture takes
// it about 56 ms and it gets 8 to 15 pictures a second, so what it says is 0.1 to 0.2 s old while the camera is steered by
// it. This cuts the head and chest out of the picture the pose was made for (grey and small) and looks for that same
// piece in every newer picture, near where it just was. That takes well under a millisecond, so it is done for every
// picture, and the place is as new as the picture. The pose stays the judge: every new one gives a fresh piece, so nothing
// drifts.
// Of a picture only the part around the body need be there (small_part). Whatever would have to look at a pixel that is not
// there ends without a place: a place found in a part is the one that would have been found in the whole picture.
// No dependency on ncnn or OBS, so it can be tested on its own (tests/test-body-carry.cpp).

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <vector>
#include "pt-det.hpp"
#include "grey-compare.hpp"
#include "grey-shrink.hpp"

class body_carry {
public:
	static constexpr int REACH = 6, REACH_Y = 3; // small pixels searched either side of where the piece is expected
	static constexpr float UNLIKE = 1400.0f;     // squared grey levels off on average: that is not the same piece
	static constexpr float FITS = 500.0f;      // ... and so few: it is right there, nothing else need be looked at
	static constexpr float ALIKE = 5000.0f;    // the same for a new piece, which may have changed a little
	static constexpr float SO_SO = 2800.0f;    // up to here it may still be, if both halves of the piece say so
	static constexpr int APART = 1;            // small pixels they may be from the place of the whole
	static constexpr float TURNED = 4000.0f;   // up to here if there is a witness (find())
	static constexpr float JUST_NOW = 1000.0f; // that is how little they change from one picture to the next
	static constexpr float NOD = 10.0f;        // small pixels the head goes up or down on the chest at most
	static constexpr float CHEST = 0.5f;  // how much of the way from the shoulders to the hips belongs to the piece
	static constexpr float SURE = 0.35f;  // a body point counts from this confidence, as in pose-anchor.hpp
	static constexpr size_t KEEP = 36;    // pictures kept, for the pose that comes later
	static constexpr double SAME_S = 1.0; // s: this long a new piece has to look like the last one
	static constexpr double NEAR_S = 0.02; // s: a picture this near to the pose's shows the same moment
	static constexpr double TOO_OLD = 0.6; // s: no place is carried further than this from its pose

	// The follower was started (again), or nobody is followed.
	void start()
	{
		rows.clear();
		std::fill(room, room + 4, 0.0f);
		on = false;
	}
	// The pictures from now on are another feed's, or another shot's: the ones before are forgotten too.
	void clear()
	{
		pics.clear();
		start();
	}
	// No pose places the body: nothing is carried until one does, but what the body looks like is kept.
	void stop() { on = false; }
	bool carrying() const { return on; }

	// A new picture, grey, w x h small pixels of k full pixels each. True when the body was found in it: place().
	bool picture(double t, std::vector<uint8_t> &&grey, int w, int h, float k)
	{
		return picture(t, std::move(grey), x70::small_part::whole(w, h), k);
	}
	// The same with a part of it only.
	bool picture(double t, std::vector<uint8_t> &&grey, const x70::small_part &at, float k)
	{
		const int w = at.full_w, h = at.full_h;
		if (!pics.empty() && (t <= pics.back().t || w != pics.back().w || h != pics.back().h)) {
			pics.clear();
			start();
		}
		pics.push_back({t, w, h, k, std::move(grey), at, 0.0f, 0.0f, 0.0f, false});
		if (pics.size() > KEEP)
			pics.pop_front();
		if (!carrying())
			return false;
		const size_t n = pics.size();
		// it is expected to go on as it went between the two pictures before
		const pic_s *a = n > 2 && pics[n - 3].found ? &pics[n - 3] : nullptr,
			    *b = n > 1 ? &pics[n - 2] : nullptr;
		if (!b || !b->found || t - piece_t > TOO_OLD) {
			stop();
			return false;
		}
		const float ex = b->x + (a ? b->x - a->x : 0.0f), ey = b->y;
		if (!find(pics.back(), ex, ey, b->nod, UNLIKE, b)) {
			stop();
			return false;
		}
		return true;
	}

	// The pose kp made for the picture of time t (full pixels), and the place x, y the follower gives for it.
	// False when the body cannot be carried from there: what the follower says is then all there is.
	// known: that this pose is the same person's was just found in the other feed's pictures.
	bool pose(double t, const float kp[PT_KP][3], float x, float y, bool known = false)
	{
		// (the pictures may be another feed's: then the nearest in time is taken, and what the body moved in the few
		// milliseconds between is put right below)
		size_t i = pics.size();
		for (size_t j = 0; j < pics.size(); j++)
			if (std::fabs(pics[j].t - t) < (i < pics.size() ? std::fabs(pics[i].t - t) : NEAR_S))
				i = j;
		if (i == pics.size()) {
			start();
			return false;
		}
		const bool carried = carrying() && pics[i].found;
		const float cx = pics[i].x, cy = pics[i].y;
		// Somebody who walks past in front gets the pose for a moment: what is there now has to look like the body
		// did. (Else the place went along with them.) After a while it may look different: turned round, other light.
		if (!known && !rows.empty() && t - piece_t < SAME_S) {
			const float ex = (x - off_x) / pics[i].k, ey = (y - off_y) / pics[i].k;
			const bool agree = carried && std::fabs(cx - ex) <= (float)REACH;
			if (!agree &&
			    (!find(pics[i], ex, ey, 0.0f, ALIKE) || std::fabs(pics[i].x - ex) > (float)REACH + 1.0f)) {
				stop();
				return false;
			}
		}
		if (!cut(pics[i], kp)) {
			stop();
			return false;
		}
		on = true;
		piece_t = t;
		const float nod = pics[i].nod;                        // (as the piece before had the head there)
		const float dx = (float)px - cx, dy = (float)py - cy; // (from the corner of the piece before)
		float vx = 0.0f, vy = 0.0f;                           // how far it went to the next picture
		if (carried && i + 1 < pics.size()) {
			vx = pics[i + 1].x - cx;
			vy = pics[i + 1].y + pics[i + 1].nod - cy - nod;
		}
		for (size_t j = 0; j < i; j++) { // (the ones before it: the next picture is looked for as it went)
			pics[j].found = pics[j].found && carried;
			pics[j].x += dx;
			pics[j].y += dy;
			pics[j].nod -= nod;
		}
		pics[i].x = (float)px;
		pics[i].y = (float)py;
		pics[i].nod = 0.0f;
		pics[i].found = true;
		if (carried) {
			// The piece before knows the way to the newest picture: the new one is looked for there alone.
			pic_s &p = pics.back();
			if (i + 1 < pics.size()) {
				const float ox = p.x, oy = p.y;
				if (!find(p, ox + dx, oy + dy, p.nod - nod, UNLIKE, nullptr, true)) {
					stop();
					return false;
				}
				for (size_t j = i + 1; j + 1 < pics.size(); j++) {
					pics[j].x += p.x - ox;
					pics[j].y += p.y - oy;
					pics[j].nod -= nod;
				}
			}
		} else {
			// through the pictures that came since, one after the other
			for (size_t j = i + 1; j < pics.size(); j++) {
				const float sx = j > i + 1 ? pics[j - 1].x - pics[j - 2].x : 0.0f;
				if (!find(pics[j], pics[j - 1].x + sx, pics[j - 1].y, pics[j - 1].nod, UNLIKE,
					  &pics[j - 1])) {
					stop();
					return false;
				}
			}
			if (i + 1 < pics.size()) {
				vx = pics[i + 1].x - pics[i].x;
				vy = pics[i + 1].y + pics[i + 1].nod - pics[i].y;
			}
		}
		const float part = i + 1 < pics.size() ? (float)((t - pics[i].t) / (pics[i + 1].t - pics[i].t)) : 0.0f;
		off_x = x - ((float)px + part * vx) * pics[i].k;
		off_y = y - ((float)py + part * vy) * pics[i].k;
		// (the pictures end a whole picture before the pose, as when the carrying is switched off: its own place is newer)
		return pics.back().t > t - 0.5 * NEAR_S;
	}

	// Where the body is in the newest picture (full pixels).
	bool place(double &t, float &x, float &y) const
	{
		if (!carrying() || pics.empty() || !pics.back().found)
			return false;
		t = pics.back().t;
		x = pics.back().x * pics.back().k + off_x;
		y = (pics.back().y + pics.back().nod) * pics.back().k + off_y;
		return true;
	}

	// Where the head and chest are in the newest picture, and how fast they go (full pixels, a second). Room for them as they
	// are seen from the front, however narrow the piece is now: they may turn round before the next pose.
	struct area_s
	{
		double t = -1e9;
		float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f, vx = 0.0f, vy = 0.0f;
	};
	bool area(area_s &a) const
	{
		if (!carrying() || pics.empty() || !pics.back().found)
			return false;
		const pic_s &p = pics.back();
		a.t = p.t;
		a.x0 = (p.x + mid_x - room[0]) * p.k;
		a.x1 = (p.x + mid_x + room[2]) * p.k;
		a.y0 = (p.y + mid_y - room[1] + std::min(0.0f, p.nod)) * p.k;
		a.y1 = (p.y + mid_y + room[3] + std::max(0.0f, p.nod)) * p.k;
		a.vx = a.vy = 0.0f;
		for (size_t n = pics.size() - 1; n-- > 0 && pics[n].found && p.t - pics[n].t < 0.1;) {
			const double dt = p.t - pics[n].t;
			if (dt < 0.03 && n > 0)
				continue; // (over so short a time it is mostly noise)
			a.vx = (float)((p.x - pics[n].x) * p.k / dt);
			a.vy = (float)((p.y - pics[n].y) * p.k / dt);
			break;
		}
		return true;
	}

	// The part of a picture at time t worth making, when the body was in 'a': with room for what is searched, and for
	// what they and the camera may do in the meantime. False: that is too long ago.
	static constexpr double RECENT = 0.3;                  // s
	static constexpr float ROOM_X = 17.0f, ROOM_Y = 12.0f; // small pixels either side ...
	static constexpr float FASTER = 130.0f;                // ... and so many more a second
	static bool part_for(const area_s &a, double t, int full_w, int full_h, float k, x70::small_part &out)
	{
		const double dt = t - a.t;
		for (const float v : {a.x0, a.y0, a.x1, a.y1, a.vx, a.vy})
			if (!(std::fabs(v) < 1e5f)) // (nor a number that is none)
				return false;
		if (!(dt < RECENT) || !(dt > -RECENT) || !(k > 0.0f))
			return false;
		const float d = (float)dt, more = FASTER * std::fabs(d), q = 1.0f / k;
		out.full_w = full_w;
		out.full_h = full_h;
		out.x0 = std::max(0, (int)std::floor((a.x0 + d * a.vx) * q - ROOM_X - more));
		out.y0 = std::max(0, (int)std::floor((a.y0 + d * a.vy) * q - ROOM_Y - 0.5f * more));
		out.w = std::min(full_w, (int)std::ceil((a.x1 + d * a.vx) * q + ROOM_X + more)) - out.x0;
		out.h = std::min(full_h, (int)std::ceil((a.y1 + d * a.vy) * q + ROOM_Y + 0.5f * more)) - out.y0;
		return out.w >= 16 && out.h >= 16;
	}

private:
	struct pic_s
	{
		double t;
		int w, h; // the whole picture
		float k;
		std::vector<uint8_t> v; // the part of it that is there
		x70::small_part at;
		float x, y; // where the piece's corner is in it (small pixels)
		float nod;  // how much lower the head is on the chest than in the piece
		bool found;
		// n pixels from x, y on: are they there?
		bool there(int xx, int yy, int n) const
		{
			return yy >= at.y0 && yy < at.y0 + at.h && xx >= at.x0 && xx + n <= at.x0 + at.w;
		}
		const uint8_t *px(int xx, int yy) const
		{
			return v.data() + (ptrdiff_t)(yy - at.y0) * at.w + (xx - at.x0);
		}
	};
	struct row_s
	{
		int x, y, n; // from the piece's corner
		size_t at;   // its pixels in piece
	};
	std::deque<pic_s> pics;
	std::vector<uint8_t> piece; // the head and chest, row by row
	std::vector<row_s> rows;    // empty: nobody known
	bool on = false;            // it is being carried
	size_t n_head = 0;          // the first rows are the head's alone
	int px = 0, py = 0;
	float mid_x = 0.0f, mid_y = 0.0f; // the shoulders' middle from the piece's corner
	float room[4] = {};               // left, up, right and down from there: what the next piece may take in
	double piece_t = 0.0;
	float off_x = 0.0f, off_y = 0.0f; // the body's place from the piece's corner (full pixels)
	mutable bool missing = false;     // something looked at a pixel that is not there

	// Cuts the piece: the head, and the upper half of the torso, a little narrower than the shoulders (no background). Not
	// the lower half: a pulpit in front of it stands still, and held the piece back (0.03 s behind a walking body).
	bool cut(const pic_s &p, const float kp[PT_KP][3])
	{
		if (kp[5][2] < SURE || kp[6][2] < SURE)
			return false;
		const float q = 1.0f / p.k;
		const float sx = 0.5f * (kp[5][0] + kp[6][0]) * q, sy = 0.5f * (kp[5][1] + kp[6][1]) * q;
		const bool hips = kp[11][2] >= SURE && kp[12][2] >= SURE;
		float fx = 0.0f, fy = 0.0f;
		int n = 0;
		for (int i = 0; i < 5; i++)
			if (kp[i][2] >= SURE) {
				fx += kp[i][0] * q;
				fy += kp[i][1] * q;
				n++;
			}
		const bool head = n >= 3;
		const float neck = head ? std::max(3.0f, std::hypot(sx - fx / (float)n, sy - fy / (float)n)) : 0.0f;
		float hx = 0.5f * (kp[11][0] + kp[12][0]) * q, hy = 0.5f * (kp[11][1] + kp[12][1]) * q;
		if (!hips || hy < sy + 6.0f) {
			hx = sx;
			hy = sy + (head ? 1.8f * neck : std::fabs(kp[5][0] - kp[6][0]) * q);
		}
		const float half = 0.4f * std::max(std::fabs(kp[5][0] - kp[6][0]) * q, 0.45f * (hy - sy));
		const int top = (int)std::floor(head ? fy / (float)n - 0.55f * neck : sy);
		const int bottom = std::min(p.h, (int)std::ceil(sy + CHEST * (hy - sy)));
		rows.clear();
		piece.clear();
		int x0 = p.w, x1 = 0;
		std::vector<row_s> r;
		for (int y = std::max(0, top); y < bottom; y++) {
			float a = 1e9f, b = -1e9f;
			if (head) {
				const float d = ((float)y + 0.5f - fy / (float)n) / (0.55f * neck);
				if (std::fabs(d) < 1.0f) {
					const float e = 0.44f * neck * std::sqrt(1.0f - d * d);
					a = fx / (float)n - e;
					b = fx / (float)n + e;
				}
			}
			if ((float)y >= sy - 1.0f) {
				const float u =
					std::min(1.0f, std::max(0.0f, ((float)y - sy) / std::max(1.0f, hy - sy)));
				const float c = sx + u * (hx - sx);
				a = std::min(a, c - half);
				b = std::max(b, c + half);
			}
			const int i0 = std::max(0, (int)std::lround(a < 1e8f ? a : 0.0f)),
				  i1 = std::min(p.w, (int)std::lround(b > -1e8f ? b : 0.0f));
			if (i1 - i0 < 2)
				continue;
			if (!p.there(i0, y, i1 - i0))
				return false;
			r.push_back({i0, y, i1 - i0, 0});
			x0 = std::min(x0, i0);
			x1 = std::max(x1, i1);
		}
		if (r.size() < 8)
			return false;
		px = x0;
		py = r.front().y;
		const float torso = std::max(hy - sy, 1.3f * std::fabs(kp[5][0] - kp[6][0]) * q);
		const float need[4] = {std::max(sx - (float)x0, 0.34f * torso), std::max(sy - (float)py, 0.7f * torso),
				       std::max((float)x1 - sx, 0.34f * torso),
				       std::max((float)(r.back().y + 1) - sy, CHEST * torso)};
		for (int i = 0; i < 4; i++) // (one pose says more, one less: the most counts for a while)
			room[i] = std::max(need[i], 0.95f * room[i]);
		mid_x = sx - (float)px;
		mid_y = sy - (float)py;
		for (row_s &s : r) {
			s.at = piece.size();
			const uint8_t *from = p.px(s.x, s.y);
			piece.insert(piece.end(), from, from + s.n);
			s.x -= px;
			s.y -= py;
		}
		if (piece.size() < 120)
			return false;
		n_head = 0;
		while (n_head < r.size() && (float)(r[n_head].y + py) < sy - 1.0f)
			n_head++;
		rows.swap(r);
		return true;
	}

	// How unlike the picture is with the piece's corner at x, y (squared grey levels a pixel); only the piece's rows and columns
	// inside the picture count, and at least two thirds of it have to be.
	// Only the first 'count' rows.
	// part: all of each row (0), or its left (-1) or right (1) half
	// best: another place is this unlike: as soon as this one cannot be less, it is not looked at any further (1e9)
	// (then it does not matter either what is missing of the picture there)
	float unlike(const pic_s &p, int x, int y, size_t count, float best, int part = 0) const
	{
		unsigned sum = 0, n = 0, all = 0;
		const float enough = 1.001f * best * (float)(count < rows.size() ? rows[count].at : piece.size());
		for (size_t q = 0; q < count; q++) {
			const row_s r = half(rows[q], part);
			all += (unsigned)r.n;
			const int yy = y + r.y;
			if (yy < 0 || yy >= p.h)
				continue;
			const int a = std::max(0, -(x + r.x)), b = std::min(r.n, p.w - (x + r.x));
			if (b <= a)
				continue;
			if (!p.there(x + r.x + a, yy, b - a)) {
				missing = true;
				return 1e9f;
			}
			const uint8_t *u = piece.data() + r.at, *v = p.px(x + r.x, yy);
			sum += x70::grey_off(u + a, v + a, b - a);
			if ((float)sum > enough)
				return 1e9f;
			n += (unsigned)(b - a);
		}
		return n == 0 || 3 * n < 2 * all ? 1e9f : (float)sum / (float)n;
	}

	// The rest of the way, less than a pixel: the shift that explains best, by the picture's slopes, what is left of the
	// difference (least squares). Nothing when the piece fits exactly, whatever it shows.
	void between(const pic_s &p, int x, int y, size_t count, float &dx, float &dy) const
	{
		double xx = 0.0, xy = 0.0, yy = 0.0, xe = 0.0, ye = 0.0;
		for (size_t q = 0; q < count; q++) {
			const row_s &r = rows[q];
			const int py = y + r.y;
			if (py < 1 || py >= p.h - 1)
				continue;
			const int a = std::max(0, 1 - (x + r.x)), b = std::min(r.n, p.w - 1 - (x + r.x));
			if (b <= a)
				continue;
			if (!p.there(x + r.x + a - 1, py - 1, b - a + 2) ||
			    !p.there(x + r.x + a - 1, py + 1, b - a + 2)) {
				missing = true;
				break;
			}
			const uint8_t *u = piece.data() + r.at, *v = p.px(x + r.x, py);
			const x70::grey_slopes g = x70::grey_shift(u + a, v + a, p.at.w, b - a);
			xx += g.xx;
			xy += g.xy;
			yy += g.yy;
			xe += g.xe;
			ye += g.ye;
		}
		dx = dy = 0.0f;
		const double det = xx * yy - xy * xy;
		if (!(det > 1e-3 * xx * yy) || !(xx > 0.0) || !(yy > 0.0))
			return;
		dx = std::max(-0.6f, std::min(0.6f, (float)(2.0 * (xe * yy - ye * xy) / det)));
		dy = std::max(-0.6f, std::min(0.6f, (float)(2.0 * (ye * xx - xe * xy) / det)));
	}

	// The left and the right half of the piece, each looked for by itself, are both where the whole was found: the body has
	// turned a little, or an arm is up. Somebody who walks past in front covers one side first, and that half goes along.
	bool halves_agree(const pic_s &p, int x, int y) const
	{
		for (int part = -1; part <= 1; part += 2) {
			float best = unlike(p, x, y, rows.size(), 1e9f, part);
			int at = 0;
			for (int dy = -2; dy <= 2; dy++)
				for (int dx = -4; dx <= 4; dx++) {
					const float u = unlike(p, x + dx, y + dy, rows.size(), best, part);
					if (u < best) {
						best = u;
						at = std::max(std::abs(dx), std::abs(dy));
					}
				}
			if (at > APART)
				return false;
		}
		return true;
	}

	// The rows, or (part) their left (-1) or right (1) halves only.
	row_s half(row_s r, int part) const
	{
		if (part != 0) {
			const int h = r.n / 2;
			if (part > 0) {
				r.x += h;
				r.at += (size_t)h;
				r.n -= h;
			} else {
				r.n = h;
			}
		}
		return r;
	}

	// What they looked like in the picture before, b, looked for in this one around x, y: is it there too, the left half and
	// the right half alike? Then they have only turned a little more, or moved an arm. Somebody who walks past in front has
	// one half go along.
	bool as_just_now(const pic_s &b, const pic_s &p, int x, int y) const
	{
		const int ux = (int)std::lround(b.x), uy = (int)std::lround(b.y);
		for (int part = -1; part <= 1; part += 2) {
			unsigned all = 0;
			for (const row_s &r : rows)
				all += (unsigned)half(r, part).n;
			float best = 1e9f;
			int at = APART + 1;
			for (int dy = -2; dy <= 2; dy++)
				for (int dx = -4; dx <= 4; dx++) {
					const float enough = 1.001f * best * (float)all;
					unsigned sum = 0, n = 0;
					for (const row_s &q : rows) {
						const row_s r = half(q, part);
						const int yb = uy + r.y, yp = y + dy + r.y, xb = ux + r.x,
							  xp = x + dx + r.x;
						const int a = std::max(0, std::max(-xb, -xp)),
							  e = std::min(r.n, p.w - std::max(xb, xp));
						if (std::min(yb, yp) < 0 || std::max(yb, yp) >= p.h || e <= a)
							continue;
						if (!b.there(xb + a, yb, e - a) || !p.there(xp + a, yp, e - a)) {
							missing = true;
							return false;
						}
						sum += x70::grey_off(b.px(xb, yb) + a, p.px(xp, yp) + a, e - a);
						if ((float)sum > enough)
							break;
						n += (unsigned)(e - a);
					}
					if ((float)sum > enough || 3 * n < 2 * all)
						continue;
					const float u = (float)sum / (float)n;
					if (u < best) {
						best = u;
						at = std::max(std::abs(dx), std::abs(dy));
					}
				}
			if (!(best < JUST_NOW) || at > APART)
				return false;
		}
		return true;
	}

	// Around ex, ey; the head 'nod' lower on the chest than in the piece, about.
	// The piece need not fit as well when something else says that it is there: the picture before (before), or, way, ex and
	// ey themselves, when another piece has already gone all the way to this picture.
	bool find(pic_s &p, float ex, float ey, float nod, float limit = UNLIKE, const pic_s *before = nullptr,
		  bool way = false) const
	{
		p.found = missing = false;
		const int cx = (int)std::lround(ex), cy = (int)std::lround(ey);
		int bx = cx, by = cy;
		float best = unlike(p, bx, by, rows.size(), 1e9f);
		const auto downhill = [&](int steps, bool outside) {
			for (int i = 0; i < steps && best < 1e8f; i++) {
				const int ox = bx, oy = by;
				for (int y = oy - 1; y <= oy + 1; y++)
					for (int x = ox - 1; x <= ox + 1; x++) {
						if (outside && std::abs(x - cx) <= REACH && std::abs(y - cy) <= REACH_Y)
							continue;
						const float u = (x == ox && y == oy)
									? best
									: unlike(p, x, y, rows.size(), best);
						if (u < best) {
							best = u;
							bx = x;
							by = y;
						}
					}
				if (bx == ox && by == oy)
					break;
			}
		};
		// Mostly it is next to where it is expected, and fits well there. Otherwise everywhere around.
		downhill(REACH_Y, false);
		if (!(best < FITS)) {
			for (int y = cy - REACH_Y; y <= cy + REACH_Y; y++)
				for (int x = cx - REACH; x <= cx + REACH; x++) {
					const float u = unlike(p, x, y, rows.size(), best);
					if (u < best) {
						best = u;
						bx = x;
						by = y;
					}
				}
			downhill(12, true); // at the edge of what was searched: a few steps further
		}
		const bool on_the_way = way && std::fabs((float)bx - ex) <= 0.5f + (float)APART &&
					std::fabs((float)by - ey) <= 0.5f + (float)APART;
		if (!(best < limit) &&
		    !(best < TURNED && (on_the_way || (before && as_just_now(*before, p, bx, by)))) &&
		    !(best < SO_SO && halves_agree(p, bx, by)))
			return false;
		float dx, dy;
		between(p, bx, by, rows.size(), dx, dy);
		p.x = (float)bx + dx;
		p.y = (float)by + dy;
		p.nod = nod;
		// the head again, by itself: it goes up and down on the shoulders, and the height is the face's
		if (n_head >= 8) {
			const int hx = (int)std::lround(p.x), hy = (int)std::lround(p.y + nod);
			int ax = hx, ay = hy;
			best = 1e9f;
			for (int y = hy - 2; y <= hy + 2; y++)
				for (int x = hx - 2; x <= hx + 2; x++) {
					const float u = unlike(p, x, y, n_head, best);
					if (u < best) {
						best = u;
						ax = x;
						ay = y;
					}
				}
			if (best < UNLIKE) {
				between(p, ax, ay, n_head, dx, dy);
				p.nod = std::max(-NOD, std::min(NOD, (float)ay + dy - p.y));
			}
		}
		// (somewhere it would have had to look further than the picture goes: who knows what is there)
		p.found = !missing;
		return p.found;
	}
};
