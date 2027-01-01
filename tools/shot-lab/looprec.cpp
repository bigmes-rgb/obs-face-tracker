// The plugin's own loop (the real tracking core and law, the loop test's simulated head) on a recorded movement, with
// the live crop asked for every outgoing frame: what the picture does on real movement, in a closed loop.
//   looprec <stage.csv> <outgoing width, degrees> <out.bin> [led=1] [room=0.08] [late=-0.055] [lead_<name>=<value> ...]
// led=1: the motor follows the picture (x70v2_state::shot_leads); lead_pull, lead_ahead, ...: the servo's numbers.
// stage.csv: rec,t,pan,body (15 rows a second). Output rows of 6 float32: rec, t, him, lens, picture middle, offset
// (60 a second), as replay.cpp and shotsim.cpp write them. Built like tests/test-x70-v2.cpp (see make-loop.sh).
#define main x70_test_main
#include "../../tests/test-x70-v2.cpp"
#undef main
#include <map>
int main(int argc, char **argv)
{
	if (argc < 4)
		return 2;
	const float out_w = (float)atof(argv[2]);
	bool led = false;
	float room = 0.08f;
	double late = -0.055;
	std::map<std::string, float> leadset;
	for (int a = 4; a < argc; a++) {
		const char *eq = strchr(argv[a], '=');
		if (!eq)
			continue;
		const std::string k(argv[a], eq - argv[a]);
		if (k == "led") led = atoi(eq + 1) != 0;
		else if (k == "room") room = (float)atof(eq + 1);
		else if (k == "late") late = atof(eq + 1);
		else if (k.rfind("lead_", 0) == 0) leadset[k] = (float)atof(eq + 1);
	}
	const float hfov = out_w * (1.0f + 2.0f * room);
	std::map<int, std::vector<std::pair<double, float>>> R;
	FILE *f = fopen(argv[1], "r");
	if (!f)
		return 3;
	char line[256];
	while (fgets(line, sizeof line, f)) {
		int rec;
		double t;
		float pan, body;
		if (sscanf(line, "%d,%lf,%f,%f", &rec, &t, &pan, &body) == 4)
			R[rec].push_back({t, pan});
	}
	fclose(f);
	FILE *fo = fopen(argv[3], "wb");
	long frames = 0, unanswered = 0, lost_frames = 0;
	float most = 0.0f;
	int seg = 0;
	for (auto &kv : R) {
		const auto &P = kv.second;
		if (P.size() < 150)
			continue;
		const double T0 = P.front().first, T = P.back().first - T0;
		const float p0 = P.front().second;
		size_t ip = 0;
		auto him = [&](double t) { // 6 s standing where the recording starts, then the recording
			const double tr = t - 6.0;
			if (tr <= 0.0)
				return 0.5f;
			while (ip + 2 < P.size() && P[ip + 1].first - T0 <= tr)
				ip++;
			const double a = P[ip].first - T0, b = P[ip + 1].first - T0;
			const double u = std::min(1.0, std::max(0.0, (tr - a) / std::max(1e-6, b - a)));
			return 0.5f + (float)(P[ip].second + (P[ip + 1].second - P[ip].second) * u) - p0;
		};
		char dir[512];
		snprintf(dir, sizeof dir, "%s.d%d", argv[3], seg);
		one_person_rig r(dir, hfov);
		r.tilt_k_true = 1.0f;
		{
			x70v2_settings set = r.v2.set;
			set.feel = "lively";
			set.session_log = false;
			r.v2.apply(set, (uint32_t)W, (uint32_t)H);
		}
		r.v2.shot_leads = led;
		for (auto &ls : leadset) {
			if (ls.first == "lead_pull") r.v2.lead_pull = ls.second;
			else if (ls.first == "lead_ahead") r.v2.lead_ahead = ls.second;
			else if (ls.first == "lead_ease") r.v2.lead_ease = ls.second;
			else if (ls.first == "lead_start_w") r.v2.lead_start_w = ls.second;
			else if (ls.first == "lead_start_v") r.v2.lead_start_v = ls.second;
			else if (ls.first == "lead_rest_w") r.v2.lead_rest_w = ls.second;
			else if (ls.first == "lead_rest_v") r.v2.lead_rest_v = ls.second;
			else if (ls.first == "lead_far_w") r.v2.lead_far_w = ls.second;
		}
		r.v2.auto_cal = false; // (its solver runs on a real thread: the same run twice must give the same)
		std::vector<float> lens, sub;
		double next_out = 6.0;
		for (double t = 0.0; t < T + 6.0; t += 0.001) {
			const float s = him(t), phys = r.head.cam_p;
			lens.push_back(phys);
			sub.push_back(s);
			r.step(t, phys, s, true);
			if (t < next_out)
				continue;
			next_out += 1.0 / 60.0;
			float x = 0.0f, y = 0.0f;
			unanswered += !r.v2.shot_ask(t - late, room, 1.0f, x, y);
			const size_t i = (size_t)((t - late - DELAY) * 1000.0 + 0.5);
			if (i >= lens.size())
				continue;
			most = std::max(most, std::fabs(x));
			lost_frames += !r.pt.following();
			const float q[6] = {(float)seg, (float)(t - late - DELAY), sub[i], lens[i], lens[i] + x * out_w, x * out_w};
			fwrite(q, 4, 6, fo);
			frames++;
		}
		r.finish();
		seg++;
	}
	fclose(fo);
	printf("segments %d frames %ld unanswered %ld not_followed %ld most %.4f\n", seg, frames, unanswered, lost_frames, most);
	return 0;
}
