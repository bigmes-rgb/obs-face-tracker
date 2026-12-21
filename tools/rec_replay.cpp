// Replays a flight recording (the "Record 5 minutes for analysis" button) through the presenter tracker: every look
// and every follower box from <base>.det.csv, in the order they arrived, with the camera's turn taken from <base>.csv.
// Prints how steady the presenter's place is between looks and how far it is from the body the looks saw.
// Build: g++ -O2 -std=c++17 -Isrc tools/rec_replay.cpp src/presenter-tracker.cpp -o rec_replay
// Use:   rec_replay "<path>/x70-rec-20261213-135901"           (summary lines)
//        rec_replay "<path>/x70-rec-20261213-135901" trace    (also every place handed on, as CSV)
//        rec_replay "<path>/x70-rec-20261213-135901" looks    (also every look: the tracker's state, people, his box)
// The picture's size and the follow mode (automatic or LOCK) are taken from the recording, as they were on the day.
//
// When the tracker asks for the follower to be started again, the recorded follower boxes are moved so that they sit on
// the look's box from then on: the real follower would have been started on that box (an approximation: the
// recording only has the boxes of the follower as it ran on the day).
#include "presenter-tracker.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

static std::vector<std::string> split(const std::string &l)
{
	std::vector<std::string> v;
	std::stringstream s(l);
	std::string x;
	while (std::getline(s, x, ','))
		v.push_back(x);
	return v;
}

struct cam_row
{
	double t;
	float pan, tilt, f_px, delay;
};

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "use: rec_replay <recording without extension> [trace]\n");
		return 2;
	}
	const std::string base = argv[1];
	const bool trace = argc > 2 && !strcmp(argv[2], "trace");
	const bool list_looks = argc > 2 && !strcmp(argv[2], "looks");

	// the camera's angle over time (from the session columns), for the turn between two pictures
	std::vector<cam_row> cam;
	// ... and the picture's size and the follow mode
	struct mode_row
	{
		double t;
		float w, h;
		bool manual, found;
		float bx, by; // the presenter's box on the day: middle, and a quarter down from its top
	};
	std::vector<mode_row> modes;
	{
		std::ifstream f(base + ".csv");
		std::string l;
		std::vector<std::string> hdr;
		int it = -1, ip = -1, iy = -1, ifp = -1, id = -1, iw = -1, ih = -1, im = -1, ifd = -1, ib = -1;
		while (std::getline(f, l)) {
			if (l.empty() || l[0] == '#')
				continue;
			auto v = split(l);
			if (hdr.empty()) {
				hdr = v;
				for (size_t i = 0; i < v.size(); i++) {
					if (v[i] == "t")
						it = (int)i;
					else if (v[i] == "cam_pan")
						ip = (int)i;
					else if (v[i] == "cam_tilt")
						iy = (int)i;
					else if (v[i] == "f_px")
						ifp = (int)i;
					else if (v[i] == "video_delay")
						id = (int)i;
					else if (v[i] == "pic_w")
						iw = (int)i;
					else if (v[i] == "pic_h")
						ih = (int)i;
					else if (v[i] == "manual")
						im = (int)i;
					else if (v[i] == "found")
						ifd = (int)i;
					else if (v[i] == "box_x0")
						ib = (int)i;
				}
				continue;
			}
			if (it >= 0 && iw >= 0 && ih >= 0 && im >= 0 && ifd >= 0 && ib >= 0 &&
			    (int)v.size() > std::max(std::max(std::max(it, iw), std::max(ih, im)), std::max(ifd, ib + 3))) {
				const float x0 = (float)atof(v[ib].c_str()), y0 = (float)atof(v[ib + 1].c_str());
				const float x1 = (float)atof(v[ib + 2].c_str()), y1 = (float)atof(v[ib + 3].c_str());
				modes.push_back({atof(v[it].c_str()), (float)atof(v[iw].c_str()), (float)atof(v[ih].c_str()),
						 v[im] == "1", v[ifd] == "1", 0.5f * (x0 + x1), y0 + 0.25f * (y1 - y0)});
			}
			const int need = std::max(std::max(it, ip), std::max(std::max(iy, ifp), id));
			if (it < 0 || ip < 0 || iy < 0 || ifp < 0 || id < 0 || (int)v.size() <= need)
				continue;
			cam_row c{atof(v[it].c_str()), (float)atof(v[ip].c_str()), (float)atof(v[iy].c_str()),
				  (float)atof(v[ifp].c_str()), (float)atof(v[id].c_str())};
			if (std::isfinite(c.pan) && std::isfinite(c.f_px) && c.f_px > 0.0f)
				cam.push_back(c);
		}
	}
	auto cam_at = [&](double t, float &p, float &y, float &f) {
		if (cam.empty() || t < cam.front().t || t > cam.back().t)
			return false;
		auto it =
			std::lower_bound(cam.begin(), cam.end(), t, [](const cam_row &c, double v) { return c.t < v; });
		if (it == cam.begin())
			it++;
		const cam_row &a = *(it - 1), &b = *it;
		const double u = b.t > a.t ? (t - a.t) / (b.t - a.t) : 0.0;
		p = (float)(a.pan + u * (b.pan - a.pan));
		y = (float)(a.tilt + u * (b.tilt - a.tilt));
		f = b.f_px;
		return true;
	};

	// Where the head's reports had stopped for a spell and came back: the recorded angle stands still and then steps
	// further in one row than the head can turn (15 degrees a second and more). As in the plugin (camera_shift), the
	// camera's movement across such a spell is not known.
	std::vector<double> gaps;
	for (size_t i = 1; i < cam.size(); i++) {
		const double dt = cam[i].t - cam[i - 1].t;
		if (dt > 0.0 && dt < 0.5 && fabs(cam[i].pan - cam[i - 1].pan) > 15.0 * dt + 0.05)
			gaps.push_back(cam[i].t);
	}
	presenter_tracker pt;
	const float RAD = 3.14159265f / 180.0f;
	pt.cam_shift = [&](double a, double b, float &dx, float &dy) {
		const float delay = cam.empty() ? 0.0f : cam.front().delay;
		float p1, y1, f1, p2, y2, f2;
		const auto g = std::lower_bound(gaps.begin(), gaps.end(), a - delay - 0.05);
		if (g != gaps.end() && *g <= b - delay + 0.05)
			return false;
		if (!cam_at(a - delay, p1, y1, f1) || !cam_at(b - delay, p2, y2, f2))
			return false;
		dx = -f2 * std::tan((p2 - p1) * RAD);
		dy = f2 * std::tan((y2 - y1) * RAD);
		return true;
	};

	struct out_s
	{
		double t;
		float x;
		bool precise;
	};
	std::vector<out_s> out;                        // every place handed on to the stage estimator
	std::vector<std::pair<double, float>> fol_raw; // recorded follower box middles, to move them onto a new start
	struct look_s
	{
		double t;
		float core; // middle of the shoulders and hips the look saw (the box middle without a pose)
	};
	std::vector<look_s> looks;
	float shift_x = 0.0f, shift_y = 0.0f;
	bool shifted = false;
	int n_fol = 0, n_rej = 0, n_starts = 0;

	std::ifstream f(base + ".det.csv");
	std::string l;
	std::vector<pt_det> persons;
	double look_t = -1.0;
	bool header = false;
	auto take = [&]() {
		std::vector<presenter_tracker::measurement> m;
		pt.take_measurements(m);
		for (const auto &x : m)
			out.push_back({x.t, x.x, x.precise});
	};
	// the looks that found a person while the tracker had nobody (lost, or not chosen yet), and that found one person
	// while the tracker counted more: seconds, up to the next look
	double lost_seen = 0.0, twin_s = 0.0, prev_look = -1.0;
	bool prev_lost_seen = false, prev_twin = false;
	std::vector<std::pair<double, double>> spells; // lost while seen: start, length
	auto finish_look = [&]() {
		if (look_t < 0.0)
			return;
		if (!modes.empty()) {
			auto m = std::lower_bound(modes.begin(), modes.end(), look_t,
						  [](const mode_row &r, double v) { return r.t < v; });
			if (m == modes.end())
				m--;
			pt.pic_w = m->w;
			pt.pic_h = m->h;
			pt.manual = m->manual;
			// LOCK: the operator had chosen him before the recording began (in that mode nobody else does)
			if (m->manual && m->found && pt.state() == presenter_tracker::st_search)
				pt.request_lock(m->bx, m->by);
		}
		pt.update(persons, look_t);
		take();
		{
			if (prev_look >= 0.0 && look_t - prev_look < 2.0) {
				const double dt = look_t - prev_look;
				if (prev_lost_seen) {
					lost_seen += dt;
					spells.back().second += dt;
				}
				if (prev_twin)
					twin_s += dt;
			}
			int confident = 0;
			for (const auto &d : persons)
				if (d.score >= 0.5f)
					confident++;
			const int st = (int)pt.state();
			const bool ls = confident > 0 && (st == (int)presenter_tracker::st_lost ||
							  st == (int)presenter_tracker::st_search);
			if (ls && !prev_lost_seen)
				spells.push_back({look_t, 0.0});
			prev_lost_seen = ls;
			prev_twin = confident == 1 && pt.people() > 1;
			prev_look = look_t;
			if (list_looks) {
				float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
				const bool have = pt.predict(look_t, x0, y0, x1, y1);
				printf("look %.3f state %d people %d dets %d him %s %.0f,%.0f-%.0f,%.0f h %.0f\n", look_t, st,
				       pt.people(), (int)persons.size(), have ? "yes" : "no", x0, y0, x1, y1, y1 - y0);
			}
		}
		float fx0, fy0, fx1, fy1;
		if (pt.follow_wanted(fx0, fy0, fx1, fy1)) {
			// the recorded follower's box at the look's picture (the middle of its boxes within a tenth of a
			// second, so that one stray box does not move all the later ones), moved onto the look's box
			std::vector<float> near;
			for (auto it = fol_raw.rbegin(); it != fol_raw.rend() && it->first > look_t - 1.0; ++it)
				if (fabs(it->first - look_t) <= 0.1)
					near.push_back(it->second);
			float rec = NAN;
			if (!near.empty()) {
				std::sort(near.begin(), near.end());
				rec = near[near.size() / 2];
			}
			if (std::isfinite(rec)) {
				shift_x = (fx0 + fx1) * 0.5f - rec;
				shift_y = 0.0f;
				shifted = true;
				pt.follow_started();
				n_starts++;
			}
		}
		const pt_det *best = nullptr;
		for (const auto &d : persons)
			if (!best || (d.y1 - d.y0) > (best->y1 - best->y0))
				best = &d;
		if (best) {
			float core = (best->x0 + best->x1) * 0.5f;
			// shoulders 5, 6 and hips 11, 12
			if (best->has_kp && best->kp[5][2] > 0.3f && best->kp[6][2] > 0.3f && best->kp[11][2] > 0.3f &&
			    best->kp[12][2] > 0.3f)
				core = (best->kp[5][0] + best->kp[6][0] + best->kp[11][0] + best->kp[12][0]) * 0.25f;
			looks.push_back({look_t, core});
		}
		persons.clear();
		look_t = -1.0;
	};
	while (std::getline(f, l)) {
		if (l.empty() || l[0] == '#')
			continue;
		if (!header) {
			header = true;
			continue;
		}
		auto v = split(l);
		if (v.size() < 13)
			continue;
		const double t = atof(v[1].c_str());
		const int n = atoi(v[4].c_str()), i = atoi(v[5].c_str());
		if (i == -2) {
			finish_look();
			const float x0 = (float)atof(v[6].c_str()), y0 = (float)atof(v[7].c_str());
			const float x1 = (float)atof(v[8].c_str()), y1 = (float)atof(v[9].c_str());
			fol_raw.push_back({t, (x0 + x1) * 0.5f});
			if (!shifted)
				continue; // not started by this replay yet
			n_fol++;
			if (!pt.follow_update(t, x0 + shift_x, y0 + shift_y, x1 + shift_x, y1 + shift_y,
					      (float)atof(v[10].c_str())))
				n_rej++;
			take();
			continue;
		}
		if (look_t >= 0.0 && fabs(t - look_t) > 1e-6)
			finish_look();
		look_t = t;
		if (i >= 0 && n > 0) {
			pt_det d{};
			d.x0 = (float)atof(v[6].c_str());
			d.y0 = (float)atof(v[7].c_str());
			d.x1 = (float)atof(v[8].c_str());
			d.y1 = (float)atof(v[9].c_str());
			d.score = (float)atof(v[10].c_str());
			d.has_kp = v[11] == "1" && v.size() >= 13 + 3 * PT_KP;
			if (d.has_kp)
				for (int k = 0; k < PT_KP; k++)
					for (int j = 0; j < 3; j++)
						d.kp[k][j] = (float)atof(v[13 + 3 * k + j].c_str());
			d.has_sig = false;
			persons.push_back(d);
		}
	}
	finish_look();

	// steadiness: how far the place handed on moves from one follower result to the next (the person moves a few
	// pixels a frame); and how far it is, at each look's picture, from the body that look saw
	std::vector<float> step, err;
	int big = 0;
	const out_s *prev = nullptr;
	for (const auto &o : out) {
		if (!o.precise) {
			prev = nullptr;
			continue;
		}
		if (prev && o.t - prev->t < 0.1) {
			const float s = fabsf(o.x - prev->x);
			step.push_back(s);
			if (s > 40.0f)
				big++;
		}
		prev = &o;
	}
	for (const auto &lk : looks) {
		const out_s *last = nullptr;
		for (const auto &o : out)
			if (o.t <= lk.t)
				last = &o;
		if (last && lk.t - last->t < 0.2)
			err.push_back(fabsf(last->x - lk.core));
	}
	auto pct = [](std::vector<float> v, float p) {
		if (v.empty())
			return 0.0f;
		std::sort(v.begin(), v.end());
		return v[std::min(v.size() - 1, (size_t)(p * v.size()))];
	};
	const double dur = out.empty() ? 0.0 : out.back().t - out.front().t;
	printf("follower results %d, rejected %d, starts %d | steps p50 %.0f p99 %.0f max %.0f px, over 40 px: %d "
	       "(%.1f/min) | from the looks' body p50 %.0f p90 %.0f p99 %.0f px\n",
	       n_fol, n_rej, n_starts, pct(step, 0.5f), pct(step, 0.99f), pct(step, 1.0f), big,
	       dur > 0 ? 60.0 * big / dur : 0.0, pct(err, 0.5f), pct(err, 0.9f), pct(err, 0.99f));
	printf("lost while the looks found a person: %.1f s in %d spells", lost_seen, (int)spells.size());
	for (const auto &sp : spells)
		if (sp.second >= 0.5)
			printf(" | %.2f for %.1f s", sp.first, sp.second);
	printf("\none person found but more counted: %.1f s\n", twin_s);
	if (trace) {
		printf("t,x,precise\n");
		for (const auto &o : out)
			printf("%.4f,%.1f,%d\n", o.t, o.x, o.precise ? 1 : 0);
	}
	return 0;
}
