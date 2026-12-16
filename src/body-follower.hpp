#pragma once
// Follows one person from picture to picture with NanoTrack, a very small tracking network (a few milliseconds a
// picture), so the camera knows where the presenter is on every frame instead of only after each detector look.
// It is told where the person is once (a box from the detector) and from then on looks for that same patch of
// picture near where it last was. The detector stays the referee: it checks a few times a second that the box is
// still on the presenter and puts it back if not.
//
// The tracking method and network are NanoTrack by HonglinChu (https://github.com/HonglinChu/NanoTrack),
// Apache License 2.0; this is a port of its ncnn version without OpenCV. No dependency on OBS.

#include <string>
#include <vector>
#include <net.h>

class body_follower {
public:
	bool load(const std::string &backbone_param, const std::string &backbone_bin, const std::string &head_param,
		  const std::string &head_bin);
	bool loaded() const { return ok; }

	// rgb: packed 8-bit RGB, w x h pixels, stride bytes per row. The box is in the same pixels.
	void start(const unsigned char *rgb, int w, int h, int stride, float x0, float y0, float x1, float y1);
	// Finds the person in the next picture. Returns false if not started. score: 0..1, how sure it is.
	bool follow(const unsigned char *rgb, int w, int h, int stride, float &x0, float &y0, float &x1, float &y1,
		    float &score);
	bool started() const { return running; }
	void stop() { running = false; }

private:
	ncnn::Net backbone, head;
	ncnn::Mat zf; // features of the person as first seen
	bool ok = false, running = false;
	float cx = 0, cy = 0, tw = 0, th = 0; // where the person is and how big (pixels)
	unsigned char mean[3] = {0, 0, 0};    // average colour of the picture, used outside its edges
	int im_w = 0, im_h = 0;
	std::vector<float> window, grid_x, grid_y;
	std::vector<unsigned char> canvas;

	// The square of the picture of side `side` around (px, py), resized to size x size, padded with `mean`.
	ncnn::Mat crop(const unsigned char *rgb, int w, int h, int stride, float px, float py, float side, int size);
};
