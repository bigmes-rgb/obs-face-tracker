#pragma once
// Comparing rows of small grey pictures, for body-carry.hpp: with the processor's SSE2 (every 64-bit PC has it) or one
// pixel after the other. Whole numbers all the way, so both give the very same result.

#include <cstddef>
#include <cstdint>

#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
#include <emmintrin.h>
#define X70_SSE2 1
#endif

namespace x70 {

// The sum of the squared differences of n pixels. (simd: false only for the test)
inline unsigned grey_off(const uint8_t *u, const uint8_t *v, int n, bool simd = true)
{
	unsigned s = 0;
	int i = 0;
#ifdef X70_SSE2
	if (simd && n >= 8) {
		const __m128i zero = _mm_setzero_si128();
		__m128i sum = zero;
		for (; i + 8 <= n; i += 8) {
			const __m128i a = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(u + i)), zero);
			const __m128i b = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(v + i)), zero);
			const __m128i d = _mm_sub_epi16(a, b);
			sum = _mm_add_epi32(sum, _mm_madd_epi16(d, d));
		}
		sum = _mm_add_epi32(sum, _mm_shuffle_epi32(sum, _MM_SHUFFLE(1, 0, 3, 2)));
		sum = _mm_add_epi32(sum, _mm_shuffle_epi32(sum, _MM_SHUFFLE(2, 3, 0, 1)));
		s = (unsigned)_mm_cvtsi128_si32(sum);
	}
#endif
	(void)simd;
	for (; i < n; i++) {
		const int d = (int)u[i] - (int)v[i];
		s += (unsigned)(d * d);
	}
	return s;
}

struct grey_slopes
{
	int xx = 0, xy = 0, yy = 0, xe = 0, ye = 0;
};

// What less than a pixel of shift would explain of the difference between u and v, n pixels: the sums of the products of
// v's slopes (x: to the next pixel, y: to the next row, w further on) and of the difference.
inline grey_slopes grey_shift(const uint8_t *u, const uint8_t *v, ptrdiff_t w, int n, bool simd = true)
{
	grey_slopes s;
	int i = 0;
#ifdef X70_SSE2
	if (simd && n >= 8) {
		const __m128i zero = _mm_setzero_si128();
		const auto at = [&](const uint8_t *p) {
			return _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)p), zero);
		};
		__m128i xx = zero, xy = zero, yy = zero, xe = zero, ye = zero;
		for (; i + 8 <= n; i += 8) {
			const __m128i gx = _mm_sub_epi16(at(v + i + 1), at(v + i - 1));
			const __m128i gy = _mm_sub_epi16(at(v + i + w), at(v + i - w));
			const __m128i e = _mm_sub_epi16(at(u + i), at(v + i));
			xx = _mm_add_epi32(xx, _mm_madd_epi16(gx, gx));
			xy = _mm_add_epi32(xy, _mm_madd_epi16(gx, gy));
			yy = _mm_add_epi32(yy, _mm_madd_epi16(gy, gy));
			xe = _mm_add_epi32(xe, _mm_madd_epi16(gx, e));
			ye = _mm_add_epi32(ye, _mm_madd_epi16(gy, e));
		}
		const auto all = [](__m128i q) {
			q = _mm_add_epi32(q, _mm_shuffle_epi32(q, _MM_SHUFFLE(1, 0, 3, 2)));
			q = _mm_add_epi32(q, _mm_shuffle_epi32(q, _MM_SHUFFLE(2, 3, 0, 1)));
			return _mm_cvtsi128_si32(q);
		};
		s.xx = all(xx);
		s.xy = all(xy);
		s.yy = all(yy);
		s.xe = all(xe);
		s.ye = all(ye);
	}
#endif
	(void)simd;
	for (; i < n; i++) {
		const int gx = (int)v[i + 1] - (int)v[i - 1], gy = (int)v[i + w] - (int)v[i - w];
		const int e = (int)u[i] - (int)v[i];
		s.xx += gx * gx;
		s.xy += gx * gy;
		s.yy += gy * gy;
		s.xe += gx * e;
		s.ye += gy * e;
	}
	return s;
}

} // namespace x70
