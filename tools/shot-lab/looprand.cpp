// The plugin's own loop (the real tracking core and law, the loop test's simulated head) on a made-up movement drawn
// from a seed, in the style of tests/test-x70-v2.cpp "smooth-shot": swaying, a lean and back, a step, a walk (2.5 to
// 10 degrees at 0.9 to 2.6 degrees a second), in some a turn back after it, a walk back. For choosing settings on
// many movements and judging them on others.
//   looprand <seed> <out.bin> [led=1] [room=0.08] [hfov=13] [lead_<name>=<value> ...]
// Output rows of 6 float32: 0, t, him, lens, picture middle, offset (60 a second). Prints the moments of the parts:
//   lean a b  step a b  walk a b  back a b  (seconds: from one second before to four seconds after each)
#define main x70_test_main
#include "../../tests/test-x70-v2.cpp"
#undef main
#include <map>
int main(int argc, char **argv)
{
	if (argc < 3)
		return 2;
	const unsigned seed = (unsigned)atoi(argv[1]);
	bool led = false;
	float room = 0.08f, hfov = 13.0f;
	const double late = -0.055;
	std::map<std::string, float> leadset;
	for (int a = 3; a < argc; a++) {
		const char *eq = strchr(argv[a], '=');
		if (!eq)
			continue;
		const std::string k(argv[a], eq - argv[a]);
		if (k == "led")
			led = atoi(eq + 1) != 0;
		else if (k == "room")
			room = (float)atof(eq + 1);
		else if (k == "hfov")
			hfov = (float)atof(eq + 1);
		else if (k.rfind("lead_", 0) == 0)
			leadset[k] = (float)atof(eq + 1);
	}
	const float out_w = hfov / (1.0f + 2.0f * room);
	std::mt19937 g(seed * 7919u + 13u);
	auto U = [&](double a, double b) { return a + (b - a) * std::uniform_real_distribution<double>(0.0, 1.0)(g); };
	const auto ease = [](double t, double a, double b) {
		const double x = std::min(1.0, std::max(0.0, (t - a) / (b - a)));
		return (float)(x * x * x * (10 - 15 * x + 6 * x * x));
	};
	// the movement, in degrees (the picture is 13 degrees wide unless said)
	const double sway_a = U(0.02, 0.09), sway_w = U(2.0, 4.0), sway_p = U(0.0, 6.28);
	const double lean_t = 12.0, lean_d = U(0.6, 1.2) * (U(0, 1) < 0.5 ? -1 : 1), lean_out = U(0.4, 0.8),
		     lean_hold = U(0.0, 0.6), lean_back = U(0.5, 0.9);
	const double step_t = 19.0, step_d = U(0.8, 1.8) * (U(0, 1) < 0.5 ? -1 : 1), step_len = U(0.6, 1.2);
	const double walk_t = 26.0, walk_d = U(2.5, 10.0) * (U(0, 1) < 0.5 ? -1 : 1), walk_v = U(0.9, 2.6),
		     walk_len = std::fabs(walk_d) * 1.875 / walk_v; // (the eased move's top speed is 1.875 times its mean)
	const bool turns = U(0, 1) < 0.4;
	const double turn_t = walk_t + walk_len + U(0.4, 2.0), turn_d = -walk_d * U(0.15, 0.5), turn_len = U(0.8, 2.0);
	const double back_t = walk_t + walk_len + 9.0, back_d = -(walk_d + (turns ? turn_d : 0.0)) * U(0.6, 1.0),
		     back_len = std::fabs(back_d) * 1.875 / U(0.9, 2.6);
	const double T = back_t + back_len + 6.0;
	const auto him = [&](double t) {
		double s = 0.5 + sway_a * std::sin(sway_w * t + sway_p);
		s += lean_d * (ease(t, lean_t, lean_t + lean_out) -
			       ease(t, lean_t + lean_out + lean_hold, lean_t + lean_out + lean_hold + lean_back));
		s += step_d * ease(t, step_t, step_t + step_len);
		s += walk_d * ease(t, walk_t, walk_t + walk_len);
		if (turns)
			s += turn_d * ease(t, turn_t, turn_t + turn_len);
		s += back_d * ease(t, back_t, back_t + back_len);
		return (float)s;
	};
	char dir[512];
	snprintf(dir, sizeof dir, "%s.d", argv[2]);
	one_person_rig r(dir, hfov);
	r.tilt_k_true = 1.0f;
	{
		x70v2_settings set = r.v2.set;
		set.feel = "lively";
		set.session_log = false;
		r.v2.apply(set, (uint32_t)W, (uint32_t)H);
	}
	r.v2.shot_leads = led;
	r.v2.auto_cal = false;
	for (auto &ls : leadset) {
		if (ls.first == "lead_pull") r.v2.lead_pull = ls.second;
		else if (ls.first == "lead_ahead") r.v2.lead_ahead = ls.second;
		else if (ls.first == "lead_ease") r.v2.lead_ease = ls.second;
		else if (ls.first == "lead_start_w") r.v2.lead_start_w = ls.second;
		else if (ls.first == "lead_start_v") r.v2.lead_start_v = ls.second;
		else if (ls.first == "lead_far_w") r.v2.lead_far_w = ls.second;
	}
	FILE *fo = fopen(argv[2], "wb");
	std::vector<float> lens, sub;
	double next_out = 6.0;
	long unanswered = 0, not_followed = 0;
	float most = 0.0f;
	for (double t = 0.0; t < T; t += 0.001) {
		const float s = him(t), phys = r.head.cam_p;
		lens.push_back(phys);
		sub.push_back(s);
		r.step(t, phys, s, true);
		if (t > 8.0 && r.pt.state() != presenter_tracker::st_locked && r.pt.state() != presenter_tracker::st_coast)
			not_followed++;
		if (t < next_out)
			continue;
		next_out += 1.0 / 60.0;
		float x = 0.0f, y = 0.0f;
		unanswered += !r.v2.shot_ask(t - late, room, 1.0f, x, y);
		const size_t i = (size_t)((t - late - DELAY) * 1000.0 + 0.5);
		if (i >= lens.size())
			continue;
		most = std::max(most, std::fabs(x));
		const float q[6] = {0.0f, (float)(t - late - DELAY), sub[i], lens[i], lens[i] + x * out_w, x * out_w};
		fwrite(q, 4, 6, fo);
	}
	r.finish();
	fclose(fo);
	printf("hfov %.2f out_w %.4f unanswered %ld not_followed_ms %ld most %.4f lean %.2f %.2f step %.2f %.2f walk %.2f %.2f "
	       "back %.2f %.2f all 8 %.2f walk_deg %.2f walk_v %.2f turns %d\n",
	       hfov, out_w, unanswered, not_followed, most, lean_t - 1.0, lean_t + lean_out + lean_hold + lean_back + 4.0,
	       step_t - 1.0, step_t + step_len + 4.0, walk_t - 1.0, std::min(back_t - 0.5, walk_t + walk_len + 5.0),
	       back_t - 1.0, back_t + back_len + 4.0, T - 0.5, walk_d, walk_v, (int)turns);
	return 0;
}
