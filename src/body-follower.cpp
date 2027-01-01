// NanoTrack follower; see body-follower.hpp. Tracking maths ported from the ncnn version of NanoTrack by
// HonglinChu (https://github.com/HonglinChu/NanoTrack), Apache License 2.0.
// ncnn has to come before the OBS and dlib headers on Windows: it needs the complete Windows threading API, which a
// later include would otherwise narrow down (as in face-detector-person.cpp).
#ifdef _WIN32
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif
#include "body-follower.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
const int kExemplar = 127;   // side of the picture of the person as first seen, pixels of the network
const int kInstance = 255;   // side of the search area in each new picture
const int kStride = 16;      // one score per 16 pixels of the search area
const int kScoreSize = 16;   // 16 x 16 scores
const float kContext = 0.5f; // how much surrounding picture goes with the person
// NanoTrack V2 settings (configv2.yaml)
#ifndef NT_PENALTY_K
#define NT_PENALTY_K 0.150f
#define NT_WINDOW_INFLUENCE 0.490f
#define NT_LR 0.385f
#endif
const float kPenaltyK = NT_PENALTY_K;               // dislike for sudden changes of size and shape
const float kWindowInfluence = NT_WINDOW_INFLUENCE; // dislike for big jumps from where the person was
const float kLr = NT_LR;                            // how quickly the size follows the new box

inline float sigmoid(float x)
{
	return 1.0f / (1.0f + std::exp(-x));
}
inline float sz_wh(float w, float h)
{
	const float pad = (w + h) * 0.5f;
	return std::sqrt((w + pad) * (h + pad));
}
} // namespace

bool body_follower::load(const std::string &bp, const std::string &bb, const std::string &hp, const std::string &hb)
{
	backbone.clear();
	head.clear();
	for (ncnn::Net *n : {&backbone, &head}) {
		n->opt.use_vulkan_compute = false;
		n->opt.num_threads = 1;
		n->opt.lightmode = true;
	}
	ok = backbone.load_param(bp.c_str()) == 0 && backbone.load_model(bb.c_str()) == 0 &&
	     head.load_param(hp.c_str()) == 0 && head.load_model(hb.c_str()) == 0;
	running = false;
	window.assign(kScoreSize * kScoreSize, 0.0f);
	grid_x.assign(kScoreSize * kScoreSize, 0.0f);
	grid_y.assign(kScoreSize * kScoreSize, 0.0f);
	std::vector<float> han(kScoreSize);
	for (int i = 0; i < kScoreSize; i++)
		han[i] = 0.5f - 0.5f * std::cos(2.0f * 3.14159265f * (float)i / (float)(kScoreSize - 1));
	for (int i = 0; i < kScoreSize; i++)
		for (int j = 0; j < kScoreSize; j++) {
			window[i * kScoreSize + j] = han[i] * han[j];
			grid_x[i * kScoreSize + j] = (float)(j * kStride);
			grid_y[i * kScoreSize + j] = (float)(i * kStride);
		}
	return ok;
}

ncnn::Mat body_follower::crop(const unsigned char *rgb, int w, int h, int stride, float px, float py, float side,
			      int size)
{
	const int s = std::max(2, (int)side);
	const float c = (float)(s + 1) * 0.5f;
	const int xmin = (int)std::lround(px - c), ymin = (int)std::lround(py - c);
	const int xmax = xmin + s - 1, ymax = ymin + s - 1;
	// the part of the square that lies inside the picture
	const int ix0 = std::max(0, xmin), iy0 = std::max(0, ymin);
	const int ix1 = std::min(w - 1, xmax), iy1 = std::min(h - 1, ymax);
	const float k = (float)size / (float)s;
	if (ix0 == xmin && iy0 == ymin && ix1 == xmax && iy1 == ymax)
		return ncnn::Mat::from_pixels_roi_resize(rgb, ncnn::Mat::PIXEL_RGB, w, h, stride, xmin, ymin, s, s,
							 size, size);
	// partly outside: the outside is the average colour of the picture, the inside is resized into its place
	canvas.resize((size_t)size * size * 3);
	for (size_t i = 0; i < canvas.size(); i += 3) {
		canvas[i] = mean[0];
		canvas[i + 1] = mean[1];
		canvas[i + 2] = mean[2];
	}
	if (ix1 > ix0 && iy1 > iy0) {
		const int dx0 = (int)std::lround((ix0 - xmin) * k), dy0 = (int)std::lround((iy0 - ymin) * k);
		int dw = (int)std::lround((ix1 - ix0 + 1) * k), dh = (int)std::lround((iy1 - iy0 + 1) * k);
		dw = std::min(dw, size - dx0);
		dh = std::min(dh, size - dy0);
		if (dw >= 1 && dh >= 1) {
			std::vector<unsigned char> part((size_t)dw * dh * 3);
			ncnn::Mat m = ncnn::Mat::from_pixels_roi_resize(rgb, ncnn::Mat::PIXEL_RGB, w, h, stride, ix0,
									iy0, ix1 - ix0 + 1, iy1 - iy0 + 1, dw, dh);
			m.to_pixels(part.data(), ncnn::Mat::PIXEL_RGB);
			for (int y = 0; y < dh; y++)
				memcpy(&canvas[((size_t)(dy0 + y) * size + dx0) * 3], &part[(size_t)y * dw * 3],
				       (size_t)dw * 3);
		}
	}
	return ncnn::Mat::from_pixels(canvas.data(), ncnn::Mat::PIXEL_RGB, size, size);
}

void body_follower::start(const unsigned char *rgb, int w, int h, int stride, float x0, float y0, float x1, float y1)
{
	if (!ok)
		return;
	im_w = w;
	im_h = h;
	cx = (x0 + x1) * 0.5f;
	cy = (y0 + y1) * 0.5f;
	tw = std::max(10.0f, x1 - x0);
	th = std::max(10.0f, y1 - y0);
	// average colour, from a coarse grid of the picture
	double sum[3] = {0, 0, 0};
	long n = 0;
	for (int y = 0; y < h; y += 8)
		for (int x = 0; x < w; x += 8) {
			const unsigned char *p = rgb + (size_t)y * stride + (size_t)x * 3;
			sum[0] += p[0];
			sum[1] += p[1];
			sum[2] += p[2];
			n++;
		}
	for (int i = 0; i < 3; i++)
		mean[i] = (unsigned char)(n ? sum[i] / n : 0);
	const float wc = tw + kContext * (tw + th), hc = th + kContext * (tw + th);
	const float s_z = std::round(std::sqrt(wc * hc));
	ncnn::Mat z = crop(rgb, w, h, stride, cx, cy, s_z, kExemplar);
	ncnn::Extractor ex = backbone.create_extractor();
	ex.set_light_mode(true);
	ex.input("input", z);
	ex.extract("output", zf);
	running = !zf.empty();
}

bool body_follower::follow(const unsigned char *rgb, int w, int h, int stride, float &x0, float &y0, float &x1,
			   float &y1, float &score)
{
	if (!ok || !running)
		return false;
	const float wc = tw + kContext * (tw + th), hc = th + kContext * (tw + th);
	const float s_z = std::sqrt(wc * hc);
	const float scale_z = (float)kExemplar / s_z;
	const float pad = (float)(kInstance - kExemplar) * 0.5f / scale_z;
	const float s_x = s_z + 2.0f * pad;
	ncnn::Mat x = crop(rgb, w, h, stride, cx, cy, s_x, kInstance);

	ncnn::Mat xf, cls, box;
	{
		ncnn::Extractor ex = backbone.create_extractor();
		ex.set_light_mode(true);
		ex.input("input", x);
		ex.extract("output", xf);
	}
	{
		ncnn::Extractor ex = head.create_extractor();
		ex.set_light_mode(true);
		ex.input("input1", zf);
		ex.input("input2", xf);
		ex.extract("output1", cls);
		ex.extract("output2", box);
	}
	const int cols = cls.w, rows = cls.h, n = cols * rows;
	if (cls.c < 2 || box.c < 4 || n != kScoreSize * kScoreSize)
		return false;
	const float *sc = cls.channel(1);
	const float *b0 = box.channel(0), *b1 = box.channel(1), *b2 = box.channel(2), *b3 = box.channel(3);
	// the target size in network pixels
	const float tws = tw * scale_z, ths = th * scale_z;
	const float sz0 = sz_wh(tws, ths), ratio0 = tws / ths;
	int best = 0;
	float best_p = -1.0f, best_pen = 1.0f, best_s = 0.0f;
	float bx1 = 0, by1 = 0, bx2 = 0, by2 = 0;
	for (int i = 0; i < n; i++) {
		const float s = sigmoid(sc[i]);
		const float px1 = grid_x[i] - b0[i], py1 = grid_y[i] - b1[i];
		const float px2 = grid_x[i] + b2[i], py2 = grid_y[i] + b3[i];
		const float pw = std::max(1e-3f, px2 - px1), ph = std::max(1e-3f, py2 - py1);
		float sch = sz_wh(pw, ph) / sz0;
		sch = std::max(sch, 1.0f / sch);
		float rch = ratio0 / (pw / ph);
		rch = std::max(rch, 1.0f / rch);
		const float pen = std::exp(-(sch * rch - 1.0f) * kPenaltyK);
		const float p = pen * s * (1.0f - kWindowInfluence) + window[i] * kWindowInfluence;
		if (p > best_p) {
			best_p = p;
			best = i;
			best_pen = pen;
			best_s = s;
			bx1 = px1;
			by1 = py1;
			bx2 = px2;
			by2 = py2;
		}
	}
	(void)best;
	const float dx = ((bx1 + bx2) * 0.5f - kInstance * 0.5f) / scale_z;
	const float dy = ((by1 + by2) * 0.5f - kInstance * 0.5f) / scale_z;
	const float pw = (bx2 - bx1) / scale_z, ph = (by2 - by1) / scale_z;
	// as in NanoTrack: the size eases in at the square of this rate
	const float lr0 = best_pen * best_s * kLr, lr = lr0 * lr0;
	cx = std::max(0.0f, std::min((float)w, cx + dx));
	cy = std::max(0.0f, std::min((float)h, cy + dy));
	tw = std::max(10.0f, std::min((float)w, tw * (1.0f - lr) + pw * lr));
	th = std::max(10.0f, std::min((float)h, th * (1.0f - lr) + ph * lr));
	x0 = cx - tw * 0.5f;
	x1 = cx + tw * 0.5f;
	y0 = cy - th * 0.5f;
	y1 = cy + th * 0.5f;
	score = best_s;
	return true;
}
