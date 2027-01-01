// The shot planner on the tracker's own log of a real service (open loop: the motor as it really moved that day).
//   replay <service.csv> <out.bin> key=value ...
// service.csv: the session log as plain numbers (tests/data/service-*.csv.gz, unpacked).  Keys: hold (s the programme
// picture is held back), news (s his news is older than in the log), camlead (s the head's angle is known ahead at
// hold 0), margin, liveset=1 (the planner's live preset), p.<name> (one planner setting), path=<file> (writes the crop's
// path for a before/after clip: the time and the offset of every outgoing frame).
// Output rows of 6 float32: stretch, t, him, motor, picture, offset (60 a second), for the stretches he was followed.
// Prints stretches, frames, ns_per_frame, body (his height, degrees), over_margin, and W0 W1 ... (each stretch's outgoing
// width, degrees: the measures are taken per stretch with its own width).
#include "x70-shot-planner.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "shotsim-params.inc"

struct row { double t; int found, held; double cam, subj, sv, age; double x0, x1; double fpx, vd, body; };

int main(int argc, char **argv)
{
	if (argc < 3) return 1;
	std::ifstream f(argv[1]);
	std::string line;
	std::vector<row> R;
	std::getline(f, line); // header
	while (std::getline(f, line)) {
		if (line.empty() || line[0] == '#') continue;
		std::vector<double> v; std::stringstream ss(line); std::string c;
		while (std::getline(ss, c, ',')) v.push_back(atof(c.c_str()));
		if (v.size() < 21) continue;
		R.push_back({v[0], (int)v[1], (int)v[2], v[3], v[6], v[7], v[10], v[17], v[19], v[15], v[16], v[9]});
	}
	double hold = 0.0, news = 0.0, camlead = 0.10, margin = 0.08;
	bool liveset = false;
	std::string path_csv; // path=<file>: the crop's path for a clip: t, the offset in degrees and as a share of the outgoing width
	x70::shot_settings ps;
	std::vector<std::pair<std::string, float>> over;
	for (int a = 3; a < argc; a++) {
		const char *eq = strchr(argv[a], '='); if (!eq) continue;
		const std::string k(argv[a], eq - argv[a]); const double val = atof(eq + 1);
		if (k == "hold") hold = val; else if (k == "news") news = val; else if (k == "camlead") camlead = val;
		else if (k == "margin") margin = val; else if (k == "liveset") liveset = val != 0;
		else if (k == "path") path_csv = eq + 1;
		else if (k.rfind("p.", 0) == 0) over.push_back({k.substr(2), (float)val});
	}
	if (liveset) ps = x70::shot_settings::live();
	ps.margin = (float)margin;
	for (auto &o : over) if (!set_shot_param(ps, o.first, o.second)) { printf("unknown %s\n", o.first.c_str()); return 2; }
	const size_t n = R.size();
	auto cam_at = [&](double t) { // the head's angle, between the rows
		size_t lo = 0, hi = n - 1;
		if (t <= R[0].t) return R[0].cam; if (t >= R[hi].t) return R[hi].cam;
		while (hi - lo > 1) { size_t m = (lo + hi) / 2; (R[m].t <= t ? lo : hi) = m; }
		const double u = (t - R[lo].t) / (R[hi].t - R[lo].t); return R[lo].cam + (R[hi].cam - R[lo].cam) * u;
	};
	// His place on the stage as the tracker had it: the estimator's place (the middle of the person), carried back to
	// the moment of the picture it came from (subj_age before the row). It was known at the row's time.
	std::vector<double> ht(n, 0), hv(n, 0); std::vector<char> hok(n, 0);
	double last_tm = -1e18;
	for (size_t i = 0; i < n; i++) {
		if (!(R[i].found == 1 && R[i].held == 0 && R[i].age > 0.0 && R[i].age < 0.6)) continue;
		const double tm = R[i].t - R[i].age;
		if (tm <= last_tm + 0.005) continue; // no newer picture behind this row
		last_tm = tm; ht[i] = tm; hv[i] = R[i].subj - R[i].sv * R[i].age; hok[i] = 1;
	}
	// the truth to judge by: his place smoothed over a quarter second either side (a line through the readings)
	std::vector<size_t> idx; for (size_t i = 0; i < n; i++) if (hok[i]) idx.push_back(i);
	auto him_at = [&](double t, bool &ok) {
		double s0 = 0, s1 = 0, s2 = 0, y0 = 0, y1 = 0; int c = 0; const double r = 0.25;
		auto it = std::lower_bound(idx.begin(), idx.end(), t - r, [&](size_t i, double v) { return ht[i] < v; });
		double ref = 0; for (; it != idx.end() && ht[*it] <= t + r; ++it) { const double d = ht[*it] - t, w = 1.0 - std::fabs(d) / r; if (!c) ref = hv[*it]; const double y = hv[*it] - ref; s0 += w; s1 += w * d; s2 += w * d * d; y0 += w * y; y1 += w * d * y; c++; }
		ok = c >= 4 && s0 > 0.5; if (!ok) return 0.0; const double s2r = s2 + 0.02 * r * r * s0; return ref + (s2r * y0 - s1 * y1) / (s0 * s2r - s1 * s1);
	};
	// the outgoing picture's width at a row (the zoom may change during a service), and for a stretch as a whole
	auto width_at = [&](size_t i) { return 2.0 * std::atan(640.0 / std::max(100.0, R[i].fpx)) * 180.0 / 3.14159265358979 / (1.0 + 2.0 * margin); };
	std::vector<double> seg_w;
	FILE *fo = fopen(argv[2], "wb"); if (!fo) return 3;
	FILE *fp = path_csv.empty() ? nullptr : fopen(path_csv.c_str(), "w");
	if (fp) fprintf(fp, "t,offset_deg,offset_share\n"); // t: the moment the frame shows, on the log's clock
	// followed stretches
	int seg = 0; long frames = 0; double ns = 0, over_m = -1;
	size_t i = 0;
	while (i < n) {
		while (i < n && !(R[i].found == 1 && R[i].held == 0)) i++;
		size_t a = i; while (i < n && R[i].found == 1 && R[i].held == 0) i++;
		size_t b = i; if (b <= a + 1 || R[b - 1].t - R[a].t < 25.0) continue;
		x70::shot_planner pl(ps); pl.reset(R[a].t);
		std::vector<double> ws; for (size_t j = a; j < b; j++) ws.push_back(width_at(j)); std::sort(ws.begin(), ws.end());
		seg_w.push_back(ws[ws.size() / 2]);
		size_t ih = a, ic = a;
		for (double tf = R[a].t + 3.0; tf < R[b - 1].t - 0.5; tf += 1.0 / 60.0) {
			const auto t0 = std::chrono::steady_clock::now();
			// the picture of moment tf goes out at tf + 0.12 + hold: what the tracker had by then (news: that much older still)
			while (ic < b && R[ic].t <= tf + camlead + hold) { pl.camera(R[ic].t, (float)R[ic].cam); ic++; }
			while (ih < b && R[ih].t <= tf + 0.12 + hold - news) { if (hok[ih]) pl.him(ht[ih], (float)hv[ih], 1.0f); ih++; }
			size_t iw = a; { size_t lo = a, hi = b - 1; while (hi - lo > 1) { size_t m = (lo + hi) / 2; (R[m].t <= tf ? lo : hi) = m; } iw = lo; }
			const double W = width_at(iw);
			const float off = pl.at(tf, (float)W);
			ns += (double)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(); frames++;
			if (fp) fprintf(fp, "%.3f,%.4f,%.5f\n", tf, off, off / W);
			bool ok; const double him = him_at(tf, ok); if (!ok) continue;
			const double cam = cam_at(tf); over_m = std::max(over_m, std::fabs(off) / W - margin);
			const float q[6] = {(float)seg, (float)tf, (float)him, (float)cam, (float)(cam + off), off}; fwrite(q, 4, 6, fo);
		}
		seg++;
	}
	fclose(fo);
	if (fp) fclose(fp);
	double body = 0; { std::vector<double> bb; for (auto &r : R) if (r.body > 0.5) bb.push_back(r.body); std::sort(bb.begin(), bb.end()); body = bb.empty() ? 5.0 : bb[bb.size() / 2]; }
	printf("segments %d frames %ld ns_per_frame %.0f body %.3f over_margin %.5f", seg, frames, ns / std::max(1L, frames), body, over_m);
	for (size_t j = 0; j < seg_w.size(); j++) printf(" W%zu %.3f", j, seg_w[j]); // each stretch's outgoing width, degrees
	printf("\n");
	return 0;
}
