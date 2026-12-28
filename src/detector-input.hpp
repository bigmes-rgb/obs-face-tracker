#pragma once
// The size of the person detector's input for a picture. Used by person-detect-core.hpp.
// No dependency on ncnn or OBS, so it can be tested on its own (tests/test-detector-input.cpp).

#include <algorithm>

#define PD_INPUT_SIZE 416 // the longer side of the network's input, pixels
#define PD_GREY 16        // at least this much grey under or beside the picture (when there is room)

struct pd_input
{
	float r;    // input pixels per picture pixel
	int tw, th; // the picture in the input, at its top left
	int iw, ih; // the input; what the picture does not fill is grey

	// The network takes any size that is a multiple of 32: only as much grey as that needs is added. (A 16:9 picture
	// in a square input was 44 % grey, and the network works as hard on grey as on the picture.) But some grey always:
	// it was trained with it, and without any it found 45 people of under 90 px where it finds 59 with 32 rows of it
	// (pictures of 640 x 296; for 16:9 it is 22 or 23 rows).
	static int side(int pixels) { return std::min(PD_INPUT_SIZE, (pixels + PD_GREY + 31) / 32 * 32); }

	// For a search area of cw x ch pixels, keeping its shape
	static pd_input fit(int cw, int ch)
	{
		pd_input f;
		f.r = std::min((float)PD_INPUT_SIZE / (float)cw, (float)PD_INPUT_SIZE / (float)ch);
		f.tw = std::max(1, (int)((float)cw * f.r));
		f.th = std::max(1, (int)((float)ch * f.r));
		f.iw = side(f.tw);
		f.ih = side(f.th);
		return f;
	}
};
