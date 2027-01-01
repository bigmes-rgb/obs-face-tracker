#pragma once
// A small grey picture of a video frame, by averaging blocks of 4 x 4 pixels, straight from the frame's brightness
// values. It runs on OBS's video thread for every picture of the programme, so it has to be quick with any compiler: eight
// bytes at a time in one 64-bit number, no library and no compiler settings needed.
// No OBS in here: tests/test-body-carry.cpp checks it.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace x70 {

// The part of a small picture that was made: w x h small pixels from x0, y0 on, of a whole one of full_w x full_h.
struct small_part
{
	int x0 = 0, y0 = 0, w = 0, h = 0, full_w = 0, full_h = 0;
	static small_part whole(int w, int h) { return {0, 0, w, h, w, h}; }
};

// luma: the first brightness value, 'step' bytes apart in a row (1: NV12 and the like, 2: YUY2, UYVY, P010; 4: one
// colour of BGRA), rows 'stride' bytes apart (negative: bottom row first). out: w x h values.
inline void grey_shrink4(const uint8_t *luma, int step, ptrdiff_t stride, int width, int height,
			 std::vector<uint8_t> &out, int &w, int &h)
{
	w = width / 4;
	h = height / 4;
	out.resize((size_t)w * (size_t)h);
	static constexpr uint64_t EVEN = 0x00FF00FF00FF00FFull;
	for (int y = 0; y < h; y++) {
		const uint8_t *r0 = luma + (ptrdiff_t)(4 * y) * stride, *r1 = r0 + stride, *r2 = r1 + stride,
			      *r3 = r2 + stride;
		uint8_t *o = out.data() + (size_t)y * (size_t)w;
		int x = 0;
		if (step == 1) {
			// (the last block by itself: a 64-bit read must not go past the row)
			for (; x + 2 <= w; x += 2) {
				uint64_t a, b, c, d;
				memcpy(&a, r0 + 4 * x, 8);
				memcpy(&b, r1 + 4 * x, 8);
				memcpy(&c, r2 + 4 * x, 8);
				memcpy(&d, r3 + 4 * x, 8);
				// four sums of up to eight values in lanes of 16 bits, then two of sixteen
				uint64_t s = (a & EVEN) + ((a >> 8) & EVEN) + (b & EVEN) + ((b >> 8) & EVEN) +
					     (c & EVEN) + ((c >> 8) & EVEN) + (d & EVEN) + ((d >> 8) & EVEN);
				s += s >> 16;
				o[x] = (uint8_t)(((s & 0xFFFF) + 8) >> 4);
				o[x + 1] = (uint8_t)((((s >> 32) & 0xFFFF) + 8) >> 4);
			}
		} else if (step == 2) {
			for (; x + 1 < w; x++) { // (a 64-bit read from the last value's byte on would go past the row)
				uint64_t a, b, c, d;
				memcpy(&a, r0 + 8 * x, 8);
				memcpy(&b, r1 + 8 * x, 8);
				memcpy(&c, r2 + 8 * x, 8);
				memcpy(&d, r3 + 8 * x, 8);
				uint64_t s = (a & EVEN) + (b & EVEN) + (c & EVEN) + (d & EVEN);
				s += s >> 32;
				s += s >> 16;
				o[x] = (uint8_t)(((s & 0xFFFF) + 8) >> 4);
			}
		}
		for (; x < w; x++) {
			unsigned s = 0;
			for (int i = 0; i < 4; i++) {
				const ptrdiff_t at = (ptrdiff_t)(4 * x + i) * step;
				s += (unsigned)r0[at] + r1[at] + r2[at] + r3[at];
			}
			o[x] = (uint8_t)((s + 8) >> 4);
		}
	}
}

// Only a part of it: the same values as the whole one has there. Nothing when it is not inside the picture.
inline bool grey_part4(const uint8_t *luma, int step, ptrdiff_t stride, int width, int height, const small_part &at,
		       std::vector<uint8_t> &out)
{
	if (at.full_w != width / 4 || at.full_h != height / 4 || at.x0 < 0 || at.y0 < 0 || at.w <= 0 || at.h <= 0 ||
	    at.x0 + at.w > at.full_w || at.y0 + at.h > at.full_h)
		return false;
	int w, h;
	grey_shrink4(luma + (ptrdiff_t)(4 * at.y0) * stride + (ptrdiff_t)(4 * at.x0) * step, step, stride, 4 * at.w,
		     4 * at.h, out, w, h);
	return true;
}

} // namespace x70
