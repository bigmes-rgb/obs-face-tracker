#pragma once
// The delayed cameraman: where the outgoing picture looks.
//
// The stream goes out about two seconds late. The motor head keeps following him roughly; for every frame that goes out,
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
//   - (the stream need not be held back: see shot_settings::live() and for_hold(). Then the news of him is older
//     than the frame asked for, and known_ahead() is below zero.)
//   - what makes the planner good is what it knows ahead: his readings should run about two seconds ahead of the
//     frames asked for (one still works, less close or less still: whether a step out stays or comes back is mostly
//     known after one and a half). known_ahead() says what it has.

#include <cstddef>
#include <cstdint>

namespace x70 {

constexpr int SHOT_PLAN_MAX = 96; // plan steps at most

struct shot_settings
{
	float margin = 0.08f; // each side, share of the outgoing width: the crop never leaves it
	// The planner keeps this share of the margin for itself; the rest is where the crop is eased against the limit.
	float margin_plan = 0.85f;
	// The values below (pan) were searched for two seconds ahead on recordings of one service, the same movement in a
	// closer and a wider shot, and made-up movement, with every check of tests/test-x70-shot.cpp and of
	// tests/test-x70-v2.cpp smooth-shot as a condition; the mean of the eight best was taken and judged on four
	// services the search had not seen.
	float slack = 0.019f;       // the still zone: share of the width he may be off-centre before it counts much
	float centre = 0.396f;      // the gentle pull to the middle inside the zone, against 1 beyond it
	float still_price = 0.176f; // price of moving while he stands, per width moved
	float ride_price = 0.0019f; // price of moving with him, per width moved
	float stand = 0.131f;       // widths / s taken off his own speed before it frees anything (sway, drift, a lean)
	float ride = 1.04f;         // share of his own speed the picture may take for the ride price
	// widths / s: slower than this is free (nobody sees it). Above about 0.005 it shows as restlessness in a wide
	// shot, where he is small in the picture.
	float creep = 0.00398f;
	float push = 0.023f;        // price of acceleration squared, (widths / s2)^2
	float push_l1 = 0.000945f;  // price of acceleration, per width / s2
	float push_hard = 0.30f;    // widths / s2: acceleration beyond this costs hard_price more
	float hard_price = 0.205f;  // per width / s2 beyond push_hard
	float jerk = 0.000344f;     // price of jerk squared, (widths / s3)^2
	float jerk_l1 = 0.000353f;  // price of jerk, per width / s3
	float smooth = 0.119f;      // s: his place is averaged over this long either side
	float speed_span = 0.36f;   // s: his speed is taken over this long either side
	float span = 2.4f;          // s a plan covers: what is known ahead, then a guess (he slows down and stands)
	float tail = 0.4f;          // s of guess at least
	float tail_fade = 0.072f;   // s over which his speed is taken to fade beyond what is known
	float tail_weight = 0.455f; // weight of being off-centre beyond what is known
	float gap_bridge = 1.0f;    // s: a gap in his readings up to this long is bridged with a straight line
	float lost_after = 0.8f;    // s without a reading before he counts as not seen
	float lost_pull =
		0.05f; // while he is not seen: the pull of the crop back to the middle of the camera's picture
	float lost_speed = 0.03f; // ... at about this many widths / s
	float horizon = 2.5f;     // s: what is known further ahead than this is not used
	int iterations = 3;       // rounds of the solver per plan step
	// ms between plan steps. Two steps ahead of each frame have to be settled for the curve through them: 0.1 s at
	// 50, which costs nothing with the stream held back, and is too much without (25 there).
	int step_ms = 50;
	// s beyond the head's newest report over which the head is taken to go on as it went, so that the plan sees
	// the margin coming. For little or no hold (the reports then end a tenth of a second ahead); 0: not used.
	float cam_guess = 0.0f;
	// widths / s taken off his speed at the end of what is known before the guess goes on from it (the jitter of
	// his readings looks like a slow move). For little or no hold, where every plan rests on that speed; 0: not used.
	float guess_dead = 0.0f;
	// Live: the jitter of his speed that is put up with, widths / s. His readings are smoothed over as long as their
	// own jitter (measured as they come) asks for to stay under it, never less than 'smooth' and 'speed_span': rough
	// news is smoothed longer, steady news is used as fresh as it comes. 0: not used.
	float speed_noise = 0.0f;
	float beyond = 1.0f; // weight of being off-centre beyond the still zone (against 'centre' inside it)
	// With him (for no hold): the price of the picture's speed differing from his own, per (width / s)^2, where "his
	// own" is what 'stand' leaves of his speed, times 'ride', times with_share. 0: not used.
	float with_him = 0.0f;
	float with_share = 1.0f;
	float go_speed = 0.12f; // widths / s he is taken to reach once word comes that he goes (see sure())
	float told_dead =
		0.0f; // how much of guess_dead word that he goes takes away (1: all of it at p = 1; see sure())
	// A walk (for no hold; optional, see docs/SHOT-PLANNER.md for what each buys and costs). Once he has kept going
	// one way (from walk_from s on, fully walk_over s later), the picture is asked for at least the motor's own
	// speed his way, up to his own ('walk' of it; what 'stand', 'ride', with_share and guess_dead take off his
	// speed is for the first moment of a move, when it may still be a lean). And it closes what it is behind him: by
	// the distance over close_s seconds, never faster than close_share of the speed it is asked for anyway, so not
	// while he stands. walk 0 / close_s 0: not used.
	float walk = 0.0f;
	float close_s = 0.0f;
	float close_share = 0.33f;
	float walk_from = 0.2f; // s he has to have kept going before any of that, and over how long it comes in
	float walk_over = 0.3f;
	float walk_after = 0.0f; // ... and how far he has to have gone that way (widths) before 'walk'
	// In a walk the motor is taken to keep following him (0 .. 1: its speed goes towards this much of his own, slowly
	// from standing) where the plan looks beyond the head's newest report (cam_guess), and not to stop there.
	float cam_follows = 0.0f;
	// Going on to him (for no hold): when he stops and the picture is still behind him, it keeps what it has of its own
	// speed, fading over land_fade seconds, and comes to him over land_s seconds: it arrives on him instead of
	// stopping short. It never speeds up for this, so a picture that stands stays. land_s 0: not used.
	float land_s = 0.0f;
	float land_fade = 0.5f;
	float land_after = 0.10f; // ... only after he has gone this far one way (widths) for walk_from + walk_over s
	float land_to = 0.0f;     // ... and it comes to within this of him (widths), not all the way
	// Letting him come (for no hold): while he moves back TOWARDS the middle of the picture it does not go with him
	// (1: not at all, until he is within a hundredth of the width of the middle). 0: not used.
	float come = 0.0f;
	// Off the middle and still going away (for no hold): from away_from off the middle of the picture (in full
	// away_over further) the picture takes 'away' of his whole speed, however slow he is. A walk that begins as a
	// slow drift is then not taken for swaying until he is far off. 0: not used.
	float away = 0.0f;
	float away_from = 0.04f, away_over = 0.03f;
	// After a spell without the head's reports (for no hold): 1: the plan takes the picture up where it is and at the
	// speed it has, and goes on from there; 0: the crop is eased from where it was held to where the plan has gone
	// meanwhile (the difference in speed is then a push at the moment the reports return).
	float resume = 0.0f;
	// Never behind the camera (for no hold): the price, per width squared and second, of the picture looking to the
	// far side of the camera's middle from him, where the crop shows him further off than no crop would. 0: not used.
	float not_behind = 0.0f;
	// The motor follows the picture (for no hold; see x70v2_state::shot_leads): where the plan looks beyond the head's
	// newest report, the head is taken to go where the plan before this one went, and in a walk the picture takes
	// his whole speed whatever the motor does ('walk' of it). 0: the motor does its own thing.
	float led = 0.0f;
	static shot_settings pan() { return shot_settings(); }
	// The stream NOT held back: the picture goes out as it comes in, and the news of him is older than the frame asked
	// for (about 0.12 s today). The plan is then made on a guess of where he goes from his newest reading, and the
	// picture goes with him from the start of a move ('with_him') instead of waiting until he has left the still
	// zone: it sets off half as late as the motor alone, as softly, and stands while he stands. Searched on one
	// service with the checks of tests/test-x70-shot.cpp ("live") as conditions, judged on five others and on two
	// real logs: docs/SHOT-PLANNER.md.
	static shot_settings live();
	// ... with the motor following the picture (led): see docs/SHOT-PLANNER.md
	static shot_settings live_led();
	static shot_settings live_tilt();
	// The settings for a programme picture held back this long, s: 0 gives live() and live_tilt(), 2 the released
	// pan() and tilt(). (Anything under 0.65 gives the live ones; short holds are no longer measured or checked.)
	static shot_settings for_hold(float seconds);
	static shot_settings tilt_for_hold(float seconds);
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
	// Optional, for no hold: word from another part of the tracker, at time t, on whether he is setting off for good:
	// p = 1 sure that he goes, 0 sure that it is only a lean, 0.5 no idea (the same as no word). dir: +1 / -1 when the
	// way he goes is known too (the angle rising or falling), 0 when not. A word that comes before his place shows
	// the move starts the picture very softly at once; the full move follows his place as always. Word older than
	// 0.4 s is not used: give it with every reading while it holds.
	void sure(double t, float p, int dir = 0);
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
	// Where the picture is planned to look at time t, at or after the frame last asked for (degrees on the stage), and
	// its speed there: from the steps already fixed and, beyond them, the plan as it stands now (what comes to be
	// known will change it). For a motor that is to follow the picture. false: nothing is planned for that time.
	bool planned(double t, double &deg, double &speed) const;

private:
	static constexpr int NH = 256; // his readings kept
	static constexpr int NC = 512; // camera reports kept
	static constexpr int NMAX = SHOT_PLAN_MAX;
	static constexpr int NBACK =
		32; // his places kept behind the plan: for his speed, and for news of him that is old
	double step_s() const { return (set.step_ms > 0 ? set.step_ms : 50) / 1000.0; }
	int step_used = 50;
	static constexpr double EASE_S = 1.5; // s to ease the crop back after the head's reports were missing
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
	double sure_t = -1e18; // the last word on whether he is setting off
	float sure_p = 0.0f;
	int sure_dir = 0;
	double sure_since = -1e18; // since when the word has been "he goes", that way
	double jit_deg = 0.0; // the jitter of his readings lately: how far one lies off the line through the two before
	int jit_n = 0;
	double reach_s = 0.0; // s his readings are smoothed over at least (from their jitter; see speed_noise)
	int walk_dir = 0;     // he keeps going this way (0: he stands) ...
	double walk_time = 0.0, walk_dist = 0.0, still_time = 0.0, walk_here = 0.0; // ... for so long, so far (widths)
	double land_allow = 0.0;                // widths / s the picture may keep to go on to him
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
