#pragma once
// How the person detector's search area goes into its network (free of OBS and of the network's library, so that it can
// be tested on its own: tests/test-person-detect-fit.cpp).
#include <algorithm>

#define PD_INPUT_SIZE 416 // the longer side of the network's input, pixels
#define PD_GREY 16        // at least this much grey under or beside the picture (when there is room)

struct pd_fit
{
	float r;    // the network's pixels per pixel of the search area
	int tw, th; // the search area in the network's input: its shape is kept
	int iw, ih; // the network's input: with grey to the right and below
};

// The network takes any size that is a multiple of 32: only as much grey as that needs is added. (A 16:9 picture in a
// square input was 44 % grey, and the network works as hard on grey as on the picture.) But some grey always: it was
// trained with it, and without any it found 45 people of under 90 px where it finds 59 with 32 rows of it (pictures of
// 640 x 296; for 16:9 it is 22 rows).
static inline pd_fit pd_fit_area(int cw, int ch)
{
	pd_fit f;
	f.r = std::min((float)PD_INPUT_SIZE / (float)cw, (float)PD_INPUT_SIZE / (float)ch);
	f.tw = std::max(1, (int)(cw * f.r));
	f.th = std::max(1, (int)(ch * f.r));
	f.iw = std::min(PD_INPUT_SIZE, (f.tw + PD_GREY + 31) / 32 * 32);
	f.ih = std::min(PD_INPUT_SIZE, (f.th + PD_GREY + 31) / 32 * 32);
	return f;
}
