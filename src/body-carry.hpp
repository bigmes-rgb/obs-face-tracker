#pragma once
// Carries the body's place from the picture the pose was made for to the newest picture.
//
// The follower with the pose (follow-body.hpp) says well where the body is, but late: on the church PC one picture takes
// it about 56 ms and it gets 8 to 15 pictures a second, so what it says is 0.1 to 0.2 s old while the camera is steered by
// it. This cuts the head and chest out of the picture the pose was made for (grey and small) and looks for that same
// piece in every newer picture, near where it just was. That takes well under a millisecond, so it is done for every
// picture, and the place is as new as the picture. The pose stays the judge: every new one gives a fresh piece, so nothing
// drifts.
// No dependency on ncnn or OBS, so it can be tested on its own (tests/test-body-carry.cpp).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <vector>
#include "pt-det.hpp"

class body_carry {
public:
	static constexpr int REACH = 6, REACH_Y = 3; // small pixels searched either side of where the piece is expected
	static constexpr float UNLIKE = 1400.0f;     // squared grey levels off on average: that is not the same piece
	static constexpr float ALIKE = 5000.0f;      // the same for a new piece, which may have changed a little
	static constexpr float NOD = 10.0f;          // small pixels the head goes up or down on the chest at most
	static constexpr float CHEST = 0.5f;  // how much of the way from the shoulders to the hips belongs to the piece
	static constexpr float SURE = 0.35f;  // a body point counts from this confidence, as in pose-anchor.hpp
	static constexpr size_t KEEP = 24;    // pictures kept, for the pose that comes later
	static constexpr double SAME_S = 1.0; // s: this long a new piece has to look like the last one
	static constexpr double TOO_OLD = 0.6; // s: no place is carried further than this from its pose

	// The follower was started (again), or nobody is followed.
	void start()
	{
		rows.clear();
		on = false;
	}
	// No pose places the body: nothing is carried until one does, but what the body looks like is kept.
	void stop() { on = false; }
	bool carrying() const { return on; }

	// A new picture, grey, w x h small pixels of k full pixels each. True when the body was found in it: place().
	bool picture(double t, std::vector<uint8_t> &&grey, int w, int h, float k)
	{
		if (!pics.empty() && (t <= pics.back().t || w != pics.back().w || h != pics.back().h)) {
			pics.clear();
			start();
		}
		pics.push_back({t, w, h, k, std::move(grey), 0.0f, 0.0f, 0.0f, false});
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
		if (!find(pics.back(), ex, ey, b->nod)) {
			stop();
			return false;
		}
		return true;
	}

	// The pose kp made for the picture of time t (full pixels), and the place x, y the follower gives for it.
	// False when the body cannot be carried from there: what the follower says is then all there is.
	bool pose(double t, const float kp[PT_KP][3], float x, float y)
	{
		size_t i = 0;
		while (i < pics.size() && std::fabs(pics[i].t - t) > 1e-4)
			i++;
		if (i == pics.size()) {
			start();
			return false;
		}
		const bool carried = carrying() && pics[i].found;
		const float cx = pics[i].x, cy = pics[i].y;
		// Somebody who walks past in front gets the pose for a moment: what is there now has to look like the body
		// did. (Else the place went along with them.) After a while it may look different: turned round, other light.
		if (!rows.empty() && t - piece_t < SAME_S) {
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
		// through the pictures that came since, each looked at again around where the piece before was found
		float ox = cx, oy = cy; // as the piece before had it in the picture before
		bool known = carried;
		pics[i].x = (float)px;
		pics[i].y = (float)py;
		pics[i].nod = 0.0f;
		pics[i].found = true;
		off_x = x - pics[i].x * pics[i].k;
		off_y = y - pics[i].y * pics[i].k;
		for (size_t j = i + 1; j < pics.size(); j++) {
			pic_s &p = pics[j];
			known = known && p.found;
			const float sx = known ? p.x - ox : 0.0f, sy = known ? p.y - oy : 0.0f;
			ox = p.x;
			oy = p.y;
			if (!find(p, pics[j - 1].x + sx, pics[j - 1].y + sy, pics[j - 1].nod)) {
				stop();
				return false;
			}
		}
		return true;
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

private:
	struct pic_s
	{
		double t;
		int w, h;
		float k;
		std::vector<uint8_t> v;
		float x, y; // where the piece's corner is in it (small pixels)
		float nod;  // how much lower the head is on the chest than in the piece
		bool found;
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
	int px = 0, py = 0, pw = 0, ph = 0;
	double piece_t = 0.0;
	float off_x = 0.0f, off_y = 0.0f; // the body's place from the piece's corner (full pixels)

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
			r.push_back({i0, y, i1 - i0, 0});
			x0 = std::min(x0, i0);
			x1 = std::max(x1, i1);
		}
		if (r.size() < 8)
			return false;
		px = x0;
		py = r.front().y;
		pw = x1 - x0;
		ph = r.back().y + 1 - py;
		for (row_s &s : r) {
			s.at = piece.size();
			const uint8_t *from = &p.v[(size_t)s.y * p.w + s.x];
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
	float unlike(const pic_s &p, int x, int y, size_t count) const
	{
		unsigned sum = 0, n = 0, all = 0;
		for (size_t q = 0; q < count; q++) {
			const row_s &r = rows[q];
			all += (unsigned)r.n;
			const int yy = y + r.y;
			if (yy < 0 || yy >= p.h)
				continue;
			const int a = std::max(0, -(x + r.x)), b = std::min(r.n, p.w - (x + r.x));
			if (b <= a)
				continue;
			const uint8_t *u = piece.data() + r.at, *v = p.v.data() + (size_t)yy * p.w + (x + r.x);
			unsigned s = 0;
			for (int i = a; i < b; i++) {
				const int d = (int)u[i] - (int)v[i];
				s += (unsigned)(d * d);
			}
			sum += s;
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
			const uint8_t *u = piece.data() + r.at, *v = p.v.data() + (size_t)py * p.w + (x + r.x);
			int sxx = 0, sxy = 0, syy = 0, sxe = 0, sye = 0;
			for (int i = a; i < b; i++) {
				const int gx = (int)v[i + 1] - (int)v[i - 1], gy = (int)v[i + p.w] - (int)v[i - p.w];
				const int e = (int)u[i] - (int)v[i];
				sxx += gx * gx;
				sxy += gx * gy;
				syy += gy * gy;
				sxe += gx * e;
				sye += gy * e;
			}
			xx += sxx;
			xy += sxy;
			yy += syy;
			xe += sxe;
			ye += sye;
		}
		dx = dy = 0.0f;
		const double det = xx * yy - xy * xy;
		if (!(det > 1e-3 * xx * yy) || !(xx > 0.0) || !(yy > 0.0))
			return;
		dx = std::max(-0.6f, std::min(0.6f, (float)(2.0 * (xe * yy - ye * xy) / det)));
		dy = std::max(-0.6f, std::min(0.6f, (float)(2.0 * (ye * xx - xe * xy) / det)));
	}

	// Around ex, ey; the head 'nod' lower on the chest than in the piece, about.
	bool find(pic_s &p, float ex, float ey, float nod, float limit = UNLIKE) const
	{
		p.found = false;
		int bx = (int)std::lround(ex), by = (int)std::lround(ey);
		float best = 1e9f;
		const int cx = bx, cy = by;
		for (int y = cy - REACH_Y; y <= cy + REACH_Y; y++)
			for (int x = cx - REACH; x <= cx + REACH; x++) {
				const float u = unlike(p, x, y, rows.size());
				if (u < best) {
					best = u;
					bx = x;
					by = y;
				}
			}
		// at the edge of what was searched: a few steps further, downhill
		for (int i = 0; i < 12 && best < 1e8f; i++) {
			const int ox = bx, oy = by;
			for (int y = oy - 1; y <= oy + 1; y++)
				for (int x = ox - 1; x <= ox + 1; x++)
					if (std::abs(x - cx) > REACH || std::abs(y - cy) > REACH_Y) {
						const float u = unlike(p, x, y, rows.size());
						if (u < best) {
							best = u;
							bx = x;
							by = y;
						}
					}
			if (bx == ox && by == oy)
				break;
		}
		if (!(best < limit))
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
					const float u = unlike(p, x, y, n_head);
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
		p.found = true;
		return true;
	}
};
