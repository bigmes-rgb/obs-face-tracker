#pragma once
// How far the background slid between two pictures (the camera's own movement, seen in the picture).
//
// Method: integral projections. The picture (small and grey) is summed down its columns and along its rows; the
// slope of each profile is compared with the previous picture's at every shift in a window, and the best match (with
// a sub-pixel refinement) is the shift. The presenter and any other areas given are left out of both pictures alike.
// It takes well under a millisecond on a 240x135 picture, and works on any stage with some texture behind the
// speaker. Used by the camera calibration and to check that the picture follows the head (another camera on air).
// No dependency on OBS.

#include <cstdint>
#include <vector>

namespace x70 {

struct gm_rect
{
	int x0, y0, x1, y1; // pixels of the small picture, x1/y1 exclusive
};

// Shrink a BGRX/BGRA picture by 'factor' in each direction into grey (box average).
void gm_shrink_bgrx(const uint8_t *bgrx, int w, int h, int stride, int factor, std::vector<uint8_t> &grey, int &gw,
		    int &gh);
// The same for packed RGB (3 bytes per pixel).
void gm_shrink_rgb(const uint8_t *rgb, int w, int h, int stride, int factor, std::vector<uint8_t> &grey, int &gw,
		   int &gh);

class global_motion {
public:
	struct result
	{
		bool ok = false;
		float dx = 0.0f, dy = 0.0f;         // background shift, pixels of the small picture (+ = right / down)
		float conf_x = 0.0f, conf_y = 0.0f; // match quality 0..1
	};
	int max_shift = 24; // pixels of the small picture searched each way
	void reset() { prev.clear(); }
	// grey: the new small picture. ignore: areas to leave out (the presenter, a banner); prev_ignore are kept from
	// the previous call automatically.
	result update(const std::vector<uint8_t> &grey, int w, int h, const std::vector<gm_rect> &ignore);

private:
	std::vector<uint8_t> prev;
	std::vector<gm_rect> prev_ignore;
	int pw = 0, ph = 0;
};

} // namespace x70
