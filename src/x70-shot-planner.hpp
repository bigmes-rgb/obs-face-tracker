#pragma once
// The delayed cameraman: where the outgoing picture looks.
//
// The stream goes out about a second late. The motor head keeps following him roughly; for every frame that goes out,
// a small digital crop puts the picture where an operator who knows the next second would have put it. This class
// decides that crop: given his place on the stage and the head's angle (both as they come in, ahead of the frames that
// go out), it returns the crop's offset from the middle of the camera's picture for the outgoing frame of time t.
//
// How it decides. The picture's path is planned again and again over what is known ahead (and a short guess beyond),
// as the path that costs a viewer least:
//   - being off-centre costs little inside a still zone around the middle and much beyond it, so the picture stays
//     where it is through sway, leans and a step out and back, and is taken along when he really goes;
//   - picture movement has a price while he stands and is free while he walks that way himself, up to a share of his
//     own speed ("move with his move"); slower than a creep nobody sees it is free too, which brings him back to the
//     middle over some seconds once he has settled;
//   - pushes (acceleration) and changes of push (jerk) cost, so a move is one eased motion, begun before it is needed;
//   - the crop has to stay inside the margin around the motor's picture, which is known ahead too.
// Only the first step of each plan is used, and the steps are joined by a smooth curve (a cubic B-spline), so the
// output is smooth at any frame rate.
//
// One object per axis: pan (his place left-right) and tilt (the height of his face), with different settings.
// Degrees and seconds; no dependency on OBS or any other library; no allocation after construction. Not thread-safe:
// call one object from one thread.
//
// What the caller has to get right:
//   - him() carries the angle the picture's MIDDLE should have to frame him as wanted: for pan his place on the stage
//     (less the framing point's angle if that is not the middle), for tilt his head's angle less the angle of the
//     head's place in the picture. The planner knows nothing about headroom.
//   - him(), lost() and camera() are stamped with the time the thing happened, on one clock, and at(t) is asked with
//     the time the outgoing frame was TAKEN on that same clock. An error there adds (error x the motor's speed) to
//     the picture whenever the motor turns under a picture that should stand: 30 ms is harmless, 70 ms shows.
//   - the head's reports for a frame must be in before that frame is asked for. A frame whose reports are missing
//     keeps the last crop; when they are back the crop is eased to where it belongs.
//   - what makes the planner good is what it knows ahead: his readings should run about a second ahead of the frames
//     asked for (0.6 s still works, 1.5 s is a little smoother). known_ahead() says what it has.

#include <cstddef>
#include <cstdint>

namespace x70 {

constexpr int SHOT_PLAN_MAX = 96; // plan steps at most

struct shot_settings
{
	float margin = 0.06f; // each side, share of the outgoing width: the crop never leaves it
	// The planner keeps this share of the margin for itself; the rest is where the crop is eased against the limit.
	float margin_plan = 0.85f;
	// The values below were searched on recordings of one service (and the same movement in a wider shot) and
	// checked on four others. They are pan(1); see pan() for the other balances.
	float slack = 0.053f;      // the still zone: share of the width he may be off-centre before it counts much
	float centre = 0.50f;      // the gentle pull to the middle inside the zone, against 1 beyond it
	float still_price = 0.22f; // price of moving while he stands, per width moved
	float ride_price = 0.004f; // price of moving with him, per width moved
	float stand = 0.054f;      // widths / s taken off his own speed before it frees anything (sway, drift, a lean)
	float ride = 0.56f;        // share of his own speed the picture may take for the ride price
	// widths / s: slower than this is free (nobody sees it). Above about 0.005 it shows as restlessness in a wide
	// shot, where he is small in the picture.
	float creep = 0.0044f;
	float push = 0.023f;       // price of acceleration squared, (widths / s2)^2
	float push_l1 = 0.0008f;   // price of acceleration, per width / s2
	float push_hard = 0.30f;   // widths / s2: acceleration beyond this costs hard_price more
	float hard_price = 0.365f; // per width / s2 beyond push_hard
	float jerk = 0.00045f;     // price of jerk squared, (widths / s3)^2
	float jerk_l1 = 0.00032f;  // price of jerk, per width / s3
	float smooth = 0.20f;      // s: his place is averaged over this long either side
	float speed_span = 0.305f; // s: his speed is taken over this long either side
	float span = 2.4f;         // s a plan covers: what is known ahead, then a guess (he slows down and stands)
	float tail = 0.4f;         // s of guess at least
	float tail_fade = 0.04f;   // s over which his speed is taken to fade beyond what is known
	float tail_weight = 1.64f; // weight of being off-centre beyond what is known
	float gap_bridge = 1.0f;   // s: a gap in his readings up to this long is bridged with a straight line
	float lost_after = 0.8f;   // s without a reading before he counts as not seen
	float lost_pull =
		0.05f; // while he is not seen: the pull of the crop back to the middle of the camera's picture
	float lost_speed = 0.03f; // ... at about this many widths / s
	float horizon = 2.5f;     // s: what is known further ahead than this is not used
	int iterations = 3;       // rounds of the solver per plan step
	// Pan. A picture that stands and a person in its middle cannot both be had: he steps out and comes back, and
	// with a second known ahead nobody can tell which step stays. Four balances, each searched the same way:
	//   0  stands most: fewest moves out and back, he is furthest from the middle on average
	//   1  the default: the only one better than the motor alone in every measure on the held-out recordings
	//   2  closer
	//   3  closest to the middle: about half as many moves out and back again as the default, more than the motor alone
	static shot_settings pan(int closeness = 1);
	// The height of his face: calmer (a nod or a bow is no reason to move), slower.
	static shot_settings tilt();
};

class shot_planner {
public:
	explicit shot_planner(const shot_settings &s = {});
	// A cut to this camera at time t: the picture may start anywhere.
	void reset(double t);
	// Where he was on the stage at time t, degrees (the head's angle then + his angle in the picture); oldest first.
	// conf: 0..1, how much the reading is trusted.
	void him(double t, float deg, float conf);
	// He was not seen at time t.
	void lost(double t);
	// Where the motor pointed at time t, degrees.
	void camera(double t, float deg);
	// For the outgoing frame of time t (rising): the crop's offset from the middle of the camera's picture, degrees.
	// width_deg: the outgoing picture's width, degrees (for tilt: its height). Always within margin * width_deg.
	float at(double t, float width_deg);

	shot_settings set;

	// For tests and the status display: the picture's middle on the stage at the last at(), degrees; whether he was
	// seen there; plan steps made; how far his readings ran ahead of the last frame asked for, s.
	double middle() const { return last_mid; }
	bool seen() const { return last_seen; }
	long plans() const { return n_plans; }
	double known_ahead() const { return hn ? hb[hn - 1].t - last_t : 0.0; }

private:
	static constexpr int NH = 512; // his readings kept (some seconds of them, however often they come)
	static constexpr int NC = 512; // camera reports kept
	static constexpr int NMAX = SHOT_PLAN_MAX;
	static constexpr int NBACK = 8;       // his places kept behind the plan, for his speed
	static constexpr double STEP = 0.05;  // s between plan steps
	static constexpr double EASE_S = 0.8; // s to ease the crop back after the head's reports were missing
	static constexpr double HOLE_S =
		0.3; // s between two reports from which the head's place between them is unknown

	struct reading
	{
		double t;
		double v;
		float conf;
		bool lost;
	};
	reading hb[NH];
	int hn = 0;
	struct report
	{
		double t;
		double v;
	};
	report cb[NC];
	int cn = 0;

	bool started = false; // a plan exists
	bool cut = false;     // from cut_t on the path starts anywhere
	double cut_t = 0.0;
	int64_t next = 0;       // index of the next plan step to fix
	double pts[4] = {};     // the last four fixed steps: next-4 .. next-1, degrees
	double plan[NMAX] = {}; // the rest of the last plan, widths from 'origin'
	int plan_n = 0;
	int64_t plan_first = 0; // the step plan[0] is for
	bool plan_seen = false; // he was seen at that step
	double last_t = 0.0, last_mid = 0.0, last_w = 0.0;
	// the head's reports were missing for the last frames: the crop is held, then eased back
	double last_raw = 0.0, last_rate = 0.0; // the crop at the last frame before the margin bends it, and its speed
	bool blind = false;
	double ease = 0.0, ease_v = 0.0, ease_t0 = -1e18;
	bool last_seen = false;
	long n_plans = 0;

	void add_reading(const reading &r);
	bool camera_at(double t, double &deg, double *speed = nullptr) const;
	int his_place(double t, int &lo, double &deg) const;
	void solve(int64_t first, const double *past_deg, bool free, double w);
	void step(double w);
	void begin(double t, double w);
};

} // namespace x70
