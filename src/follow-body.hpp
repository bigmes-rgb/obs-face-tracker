#pragma once
// One picture of the follower with the body pose: the pose model run around the follower's box, and the box put on the
// body it finds (pose-anchor.hpp). Used by the plugin (follower-thread.cpp) and by the bench (tools/detect_bench.cpp).

#include <algorithm>
#include "person-detect-core.hpp"
#include "pose-anchor.hpp"

// The follower's box b (pixels of img) put where the body is in that picture, and the body's points kp. False when no pose
// places it there.
static inline bool follow_body(ncnn::Net &pose, const dlib::matrix<dlib::rgb_pixel> &img, pose_anchor &body, float b[4],
			       float kp[PT_KP][3])
{
	float at[4], out[4];
	body.look_at(b, at);
	const bool ok = pd_pose(pose, img, at[0], at[1], at[2], at[3], kp) && body.put(b, kp);
	body.box(b, out);
	std::copy(out, out + 4, b);
	return ok;
}
