// Is the X70 on air, and how late is the program picture against its own feed? (src/x70-feed-match.*), on made-up
// pictures: a hall seen by three cameras, the X70 turning; the program fades between them, over another cable.
//   g++ -O2 -std=c++17 tests/test-x70-feed-match.cpp src/x70-feed-match.cpp -o test-x70-feed-match
#include "../src/x70-feed-match.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <random>

static int failures = 0;
static void check(bool ok, const char *what, double value, const char *cond)
{
	printf("  [%s] %-72s %8.4f   (pass: %s)\n", ok ? " ok " : "FAIL", what, value, cond);
	failures += !ok;
}

static constexpr int W = 256, H = 144;

// The hall in front of a camera: soft shapes, different for each camera ('cam'), seen from the angle 'pan' (widths).
struct hall
{
	std::vector<float> a, f, p, g;
	explicit hall(unsigned seed)
	{
		std::mt19937 r(seed);
		std::uniform_real_distribution<float> u(0, 1);
		for (int i = 0; i < 14; i++) {
			a.push_back(11 + 28 * u(r));
			f.push_back(1.5f + 14 * u(r));
			p.push_back(6.3f * u(r));
			g.push_back(1 + 9 * u(r));
		}
	}
	void see(float pan, float person, std::vector<float> &out) const
	{
		out.resize((size_t)W * H);
		std::vector<float> cx((size_t)W * a.size()), cy((size_t)H * a.size());
		for (size_t i = 0; i < a.size(); i++) {
			for (int x = 0; x < W; x++)
				cx[i * W + (size_t)x] = a[i] * std::sin(f[i] * ((float)x / W + pan) * 3.0f + p[i]);
			for (int y = 0; y < H; y++)
				cy[i * H + (size_t)y] = std::cos(g[i] * (float)y / H + 2 * p[i]);
		}
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				float v = 110;
				for (size_t i = 0; i < a.size(); i++)
					v += cx[i * W + (size_t)x] * cy[i * H + (size_t)y];
				const float dx = ((float)x / W - 0.5f - person + pan) / 0.07f,
					    dy = ((float)y / H - 0.6f) / 0.35f;
				if (dx * dx + dy * dy < 1)
					v = 45;
				out[(size_t)(y * W + x)] = v;
			}
	}
};

struct setup
{
	const char *name;
	double late;          // the program against the own feed, s
	double fade;          // how long the switcher takes from one camera to the next, s
	float gain, noise;    // the two cables' pictures differ
	bool moves;           // the X70 turns now and then
	bool stutter = false; // the own feed drops frames
	bool title = false;   // a title and a logo laid over the program
};

static float pan_at(double t, bool moves)
{
	if (!moves)
		return 0.0f;
	const double p = std::fmod(t, 12.0);
	const float k = (float)std::min(1.0, std::max(0.0, (p - 3.0) / 2.5)),
		    b = (float)std::min(1.0, std::max(0.0, (p - 8.0) / 2.5));
	return 0.6f * (k * k * (3 - 2 * k) - b * b * (3 - 2 * b));
}

static void one(const setup &c)
{
	printf("\n== %s\n", c.name);
	const hall x70cam(1), other(2), third(3);
	std::mt19937 r(7);
	std::normal_distribution<float> nd(0, 1);
	x70::feed_match m;
	std::vector<uint8_t> px((size_t)W * H);
	std::vector<float> a, b;
	const auto send = [&](const std::vector<float> &v, float gain, x70::feed_thumb &out) {
		for (size_t i = 0; i < v.size(); i++)
			px[i] = (uint8_t)std::min(255.0f, std::max(0.0f, 20 + gain * v[i] + c.noise * nd(r)));
		x70::feed_shrink(px.data(), 1, W, W, H, out);
	};
	// on air: the program shows the X70 from .. to (switcher time)
	const double cut[][2] = {{20, 40}, {47, 52}, {60, 75}};
	double wrong_on = 0, wrong_off = 0, own_next = 0, first_known = -1, worst_step = 0, last_w = -1;
	double at_full = 1, at_none = 0;
	int off_cut = 0; // frames on the wrong side of a cut
	int judged = 0;
	std::vector<std::pair<double, double>> got; // program time, weight
	double cost = 0;
	int n = 0;
	for (double t = 0; t < 82; t += 1.0 / 60) {
		if (t >= own_next) {
			own_next += 1.0 / 30;
			if (!c.stutter || std::fmod(t, 5.0) > 0.4) {
				x70cam.see(pan_at(t - 0.18, c.moves), 0.03f * (float)std::sin(t), a);
				x70::feed_thumb f;
				f.t = t;
				send(a, 1.0f, f);
				m.own(std::move(f));
			}
		}
		const double lens = t - 0.18 - c.late; // the moment the program shows now
		double w = 0;
		for (const auto &q : cut) {
			const double up = c.fade > 0 ? (lens - q[0]) / c.fade : lens >= q[0],
				     dn = c.fade > 0 ? (q[1] - lens) / c.fade : lens < q[1];
			w = std::max(w, std::min(1.0, std::max(0.0, std::min(up, dn))));
		}
		x70cam.see(pan_at(lens, c.moves), 0.03f * (float)std::sin(lens + 0.18), a);
		(lens < 50 ? other : third).see(0.0f, 0.1f * (float)std::sin(0.4 * lens), b);
		for (size_t i = 0; i < a.size(); i++)
			a[i] = (float)(w * a[i] + (1 - w) * b[i]);
		if (c.title && std::fmod(t, 11.0) < 8.0)
			for (int y = 10; y < H; y++)
				for (int x = 0; x < W; x++)
					if ((y < 45 && x > 170 && x < 245) || (y > 88 && y < 120 && x > 20 && x < 150))
						a[(size_t)(y * W + x)] = (x / 9 + y / 7) % 3 ? 235.0f : 30.0f;
		x70::feed_thumb f;
		f.t = t;
		send(a, c.gain, f);
		const auto c0 = std::chrono::steady_clock::now();
		m.program(std::move(f));
		m.work(t);
		cost += std::chrono::duration<double>(std::chrono::steady_clock::now() - c0).count();
		n++;
		if (m.offset_known() && first_known < 0)
			first_known = t;
		const double tp = t - 1.0;
		if (tp < 1)
			continue;
		const double g = m.weight(tp), l = tp - 0.18 - c.late;
		if (last_w >= 0)
			worst_step = std::max(worst_step, std::fabs(g - last_w));
		last_w = g;
		judged++;
		if (c.fade == 0.0) {
			bool air = false;
			for (const auto &q : cut)
				air = air || (l + 1e-6 >= q[0] && l + 1e-6 < q[1]);
			off_cut += (g > 0.5) != air || (g > 0.001 && g < 0.999);
		}
		bool in = false, out = true;
		for (const auto &q : cut) {
			in = in || (l > q[0] + c.fade + 0.75 && l < q[1] - c.fade - 0.5);
			// (a change while the own feed has a gap is only seen after it)
			out = out && (l < q[0] - 0.35 || l > q[1] + (c.stutter ? 0.75 : 0.35));
		}
		if (in) {
			at_full = std::min(at_full, g);
			wrong_off += g < 0.99;
		}
		if (out) {
			at_none = std::max(at_none, g);
			wrong_on += g > 0.01;
		}
	}
	check(at_full >= 0.99, "well inside the X70's time: the crop is fully the X70's (least)", at_full, ">= 0.99");
	check(at_none <= 0.01, "another camera on air: no crop offset (most)", at_none, "<= 0.01");
	if (c.fade == 0.0)
		check(off_cut <= 1, "hard cuts: frames on the wrong side of one, or in between", off_cut, "<= 1");
	else
		check(worst_step <= 0.12, "fades: never a jump, biggest change from frame to frame", worst_step,
		      "<= 0.12");
	if (c.moves) {
		check(m.offset_known(), "how late the program is: known", m.offset_known(), "1");
		check(std::fabs(m.offset() - c.late) <= 0.012, "...off by (s)", m.offset() - c.late, "within 0.012");
		printf("   (known after %.0f s of the programme)\n", first_known);
	} else
		check(!m.offset_known() || std::fabs(m.offset() - c.late) <= 0.012,
		      "only the presenter moves: the offset not known, or right (s)",
		      m.offset_known() ? m.offset() - c.late : 0.0, "within 0.012");
	check(cost / n < 0.0005, "time per frame (ms)", 1000 * cost / n, "< 0.5");
}

// Live: the stream is not held back, so each program picture is judged as it comes. Cuts every few seconds, 'half' of them
// with one picture in between that is half of each; the X70 turns; the program comes 'early' seconds before the own feed.
static void live(const char *name, double early, bool half, bool stutter, double fade)
{
	printf("\n== live: %s\n", name);
	const hall x70cam(1), other(2), third(3);
	std::mt19937 r(5);
	std::normal_distribution<float> nd(0, 1);
	x70::feed_match m;
	std::vector<uint8_t> px((size_t)W * H);
	std::vector<float> a, b;
	const auto send = [&](const std::vector<float> &v, float gain, x70::feed_thumb &out) {
		for (size_t i = 0; i < v.size(); i++)
			px[i] = (uint8_t)std::min(255.0f, std::max(0.0f, 20 + gain * v[i] + 2.0f * nd(r)));
		x70::feed_shrink(px.data(), 1, W, W, H, out);
	};
	int cuts = 0, late = 0, wrong = 0, missed = 0, air = 0;
	double own_next = 0, cost = 0, most = 0.0;
	double since = -1.0;
	int shots = 0;
	static constexpr int PICTURES = 60 * 36;
	float last_w = 0.0f, jump = 0.0f;
	for (int i = 0; i < PICTURES; i++) {
		const double t = i / 60.0;
		if (t >= own_next) {
			own_next += 1.0 / 30;
			if (!stutter || std::fmod(t, 5.0) > 0.4) {
				x70cam.see(pan_at(t - 0.18, true), 0.03f * (float)std::sin(t), a);
				x70::feed_thumb f;
				f.t = t;
				send(a, 1.0f, f);
				m.own(std::move(f));
			}
		}
		// the X70 for 12 s, then another camera for 1.5 s and the X70 for 2 s in turns
		const int at = i < 720 ? i : (i - 720) % 210;
		const bool on = i < 720 || at >= 90;
		const int in = i < 720 || at < 90 ? at : at - 90; // pictures since the cut
		double u = on ? 1.0 : 0.0;
		if (i >= 720 && half && in == 0)
			u = 0.5;
		if (i >= 720 && fade > 0.0)
			u = on ? std::min(1.0, in / 60.0 / fade) : std::max(0.0, 1.0 - in / 60.0 / fade);
		x70cam.see(pan_at(t - 0.18 + early, true), 0.03f * (float)std::sin(t + early), a);
		((i / 210) % 2 ? other : third).see(0.0f, 0.1f * (float)std::sin(0.4 * t), b);
		for (size_t k = 0; k < a.size(); k++)
			a[k] = (float)(u * a[k] + (1 - u) * b[k]);
		x70::feed_thumb f;
		f.t = t;
		send(a, 0.9f, f);
		const auto c0 = std::chrono::steady_clock::now();
		m.program(std::move(f));
		const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - c0).count();
		cost += took;
		m.work(t);
		if (i > 30)
			jump = std::max(jump, std::fabs(m.live_weight() - last_w));
		last_w = m.live_weight();
		if (m.live_since() != since) {
			since = m.live_since();
			shots++;
		}
		if (i < 720)
			continue;
		const int first = half ? 1 : 0;
		if (in == first && fade <= 0.0) {
			cuts++;
			late += on && !m.live();
		}
		if (on && u >= 1.0 && in >= fade * 60 + 12) {
			air++;
			missed += !m.live();
		}
		if (!on && u <= 0.0 && in >= first + (fade > 0.0 ? fade * 60 + 9 : 0) && m.live())
			wrong++;
		if (!on && fade > 0.0 && m.live())
			most = std::max(most, in / 60.0);
	}
	check(wrong == 0, "pictures of another camera taken for the X70's", wrong, "0");
	if (fade <= 0.0) {
		check(late == 0, "cuts to the X70 not known on their first picture", late, "0");
		printf("   (%d cuts, %d shots told apart)\n", cuts, shots);
	} else {
		check(most <= fade + 0.1, "a fade away: taken for the X70's until (s)", most, "<= the fade + 0.1");
		check(jump <= 0.08f, "...and a crop does not jump in it (change a picture)", jump, "<= 0.08");
	}
	// (also over a short gap in the own feed, while the pictures go on from each other)
	check(missed == 0, "the X70 on air, and not known (share)", (double)missed / air, "0");
	check(m.offset_known() && std::fabs(m.offset() + early) <= 0.012, "the offset off by (s)", m.offset() + early,
	      "within 0.012");
	check(cost / PICTURES < 0.0002, "time per picture (ms)", 1000 * cost / PICTURES, "< 0.2");
}

// The own feed stalls for two seconds (a busy USB bus), once while the X70 turns on air, once with a cut away in it and back.
static void stall()
{
	printf("\n== live: the own feed stalls for two seconds\n");
	const hall x70cam(1), other(2);
	std::mt19937 r(7);
	std::normal_distribution<float> nd(0, 1);
	x70::feed_match m;
	std::vector<uint8_t> px((size_t)W * H);
	std::vector<float> a;
	const auto send = [&](double t) {
		x70::feed_thumb f;
		for (size_t i = 0; i < a.size(); i++)
			px[i] = (uint8_t)std::min(255.0f, std::max(0.0f, 20 + a[i] + 2.0f * nd(r)));
		x70::feed_shrink(px.data(), 1, W, W, H, f);
		f.t = t;
		return f;
	};
	int off = 0, wrong = 0, missing = 0;
	float least = 1.0f;
	for (int i = 0; i < 60 * 26; i++) {
		const double t = i / 60.0;
		const bool stalls = (t >= 15.0 && t < 17.0) || (t >= 20.0 && t < 22.0);
		if (i % 2 == 0 && !stalls) {
			x70cam.see(pan_at(t - 0.18, true), 0.03f * (float)std::sin(t), a);
			m.own(send(t));
		}
		const bool on = t < 21.0 || t >= 21.5;
		if (on)
			x70cam.see(pan_at(t - 0.12, true), 0.03f * (float)std::sin(t + 0.06), a);
		else
			other.see(0.0f, 0.1f * (float)std::sin(0.4 * t), a);
		m.program(send(t));
		m.work(t);
		if (t > 5.0 && t < 21.0) {
			off += !m.live();
			least = std::min(least, m.live_weight());
		}
		wrong += !on && (m.live() || m.live_weight() > 0.0f);
		missing += t >= 22.2 && !m.live();
	}
	check(off == 0, "the X70 on air and turning: pictures it went off for", off, "0");
	check(least >= 1.0f, "...and a crop stays as it is (least weight)", least, "1");
	check(wrong == 0, "a cut away in it: pictures of the other camera taken for the X70's", wrong, "0");
	check(missing == 0, "a cut back in it: known 0.2 s after the own feed is back", missing, "0");
}

// A camera swung round fast, 30 pictures a second: one picture is little like the next, and that is no cut.
static void swing()
{
	printf("\n== live: swung round fast, 30 pictures a second\n");
	const hall cam(1);
	x70::feed_match m;
	std::vector<uint8_t> px((size_t)W * H);
	std::vector<float> a;
	const auto at = [](double t) { // stands, and every 3 s it is swung round for a third of a second
		const double p = std::fmod(t, 6.0), k = std::min(1.0, std::max(0.0, (p - 2.0) / 0.33)),
			     b = std::min(1.0, std::max(0.0, (p - 5.0) / 0.33));
		return 0.26f * (float)(k - b);
	};
	const auto see = [&](double t, double shown) {
		x70::feed_thumb f;
		cam.see(at(shown), 0.0f, a);
		for (size_t i = 0; i < a.size(); i++)
			px[i] = (uint8_t)std::min(255.0f, std::max(0.0f, 20 + a[i]));
		x70::feed_shrink(px.data(), 1, W, W, H, f);
		f.t = t;
		return f;
	};
	x70::feed_patches now, last;
	float least = 1.0f;
	int off = 0;
	for (int i = 0; i < 30 * 30; i++) {
		const double t = i / 30.0;
		m.own(see(t, t - 0.18));
		x70::feed_thumb f = see(t, t - 0.18 + 2.0 / 30);
		x70::feed_cut(f, now);
		if (i)
			least = std::min(least, x70::feed_alike(last, now));
		last = now;
		m.program(std::move(f));
		m.work(t);
		off += t > 1.0 && !m.live();
	}
	check(least < 0.5f && least > 0.4f, "one picture like the next, the least", least, "0.4 to 0.5, else no test");
	check(off == 0, "pictures it went off for", off, "0");
}

int main(int argc, char **argv)
{ // a number: only that case

	const setup s[] = {
		{"fades of half a second, the program 50 ms later", 0.050, 0.5, 0.92f, 2.0f, true},
		{"hard cuts, the program 70 ms earlier (a slow own feed)", -0.070, 0.0, 1.08f, 2.0f, true},
		{"slow fades of 1.2 s", 0.020, 1.2, 1.0f, 2.0f, true},
		{"a noisy own feed that drops 0.4 s every 5 s", 0.050, 0.5, 0.8f, 6.0f, true, true},
		{"a title and a logo over a fifth of the program", 0.050, 0.5, 0.92f, 2.0f, true, false, true},
		{"the X70 stands still", 0.050, 0.5, 0.92f, 2.0f, false},
	};
	for (const setup &q : s)
		if (argc < 2 || &q - s == atoi(argv[1]))
			one(q);
	if (argc < 2) {
		live("hard cuts, the program 60 ms earlier", 0.06, false, false, 0.0);
		live("...90 ms earlier, a picture half of each in the cut", 0.09, true, false, 0.0);
		live("...the own feed drops 0.4 s every 5 s", 0.06, false, true, 0.0);
		live("fades of half a second", 0.06, false, false, 0.5);
		stall();
		swing();
	}
	{
		printf("\n== odd pictures\n");
		x70::feed_match m;
		std::vector<uint8_t> black((size_t)W * H, 16);
		for (int i = 0; i < 200; i++) {
			x70::feed_thumb a, b;
			a.t = b.t = i / 60.0;
			x70::feed_shrink(black.data(), 1, W, W, H, a);
			x70::feed_shrink(black.data(), 1, W, W, H, b);
			m.own(std::move(a));
			m.program(std::move(b));
			m.work(i / 60.0);
		}
		check(!m.on_air(), "both black: not taken for the X70 on air", m.on_air(), "0");
		check(!m.live(), "...nor live", m.live(), "0");
		x70::feed_thumb z;
		x70::feed_shrink(nullptr, 1, 0, 0, 0, z);
		x70::feed_shrink(black.data(), 1, 8, 8, 8, z);
		check(z.contrast == 0.0f, "no picture, a tiny picture: nothing", z.contrast, "0");
	}
	{
		// A frame stored bottom row first (some capture cards give RGB so): read from its last row upwards it is the
		// same picture. (Read as it lies it is upside down, and the X70 was never found on air.)
		std::vector<uint8_t> up((size_t)W * H), down((size_t)W * H);
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++)
				up[(size_t)y * W + x] =
					(uint8_t)(40 + (x * 3 + y * 5) % 160 + ((x / 16 + y / 9) % 2) * 40);
		for (int y = 0; y < H; y++)
			memcpy(&down[(size_t)(H - 1 - y) * W], &up[(size_t)y * W], (size_t)W);
		x70::feed_thumb a, b, c;
		x70::feed_shrink(up.data(), 1, W, W, H, a);
		x70::feed_shrink(down.data() + (size_t)(H - 1) * W, 1, -W, W, H, b);
		x70::feed_shrink(down.data(), 1, W, W, H, c);
		x70::feed_patches pa, pb, pc;
		x70::feed_cut(a, pa);
		x70::feed_cut(b, pb);
		x70::feed_cut(c, pc);
		float apart = 0.0f;
		for (size_t i = 0; i < a.v.size(); i++)
			apart = std::max(apart, std::fabs(a.v[i] - b.v[i]));
		check(apart == 0.0f && x70::feed_alike(pa, pb) >= x70::feed_alike(pa, pa),
		      "a frame stored bottom row first, read upwards: the same picture (largest difference)", apart,
		      "0");
		check(x70::feed_alike(pa, pc) < 0.7f, "...read as it lies: not the same", x70::feed_alike(pa, pc),
		      "< 0.7");
	}
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}
