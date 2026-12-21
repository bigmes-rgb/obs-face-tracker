#pragma once
#include <obs-module.h>
#include <util/threading.h>
#include <vector>
#include <dlib/array2d/array2d_kernel.h>
#include "plugin-macros.generated.h"

class texture_object {
	struct texture_object_private_s *data;

public:
	texture_object();
	~texture_object();

	void set_texture_obsframe(const struct obs_source_frame *frame, int scale);
	bool get_dlib_rgb_image(dlib::matrix<dlib::rgb_pixel> &img) const;
	// A small grey copy (about target_w pixels wide) for measuring the background's movement. 'factor' is how many
	// pixels of the stored picture make one of the grey one.
	bool get_grey(std::vector<uint8_t> &grey, int &w, int &h, int &factor, int target_w) const;

public:
	int tick;
	float scale;
	double t = 0.0; // when the picture arrived in the plugin (s, plugin clock); 0 = not known
};
