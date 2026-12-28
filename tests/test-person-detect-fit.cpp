// The person detector's picture always goes into its network whole, in its own shape and with some grey beside it, for
// every search area it can be given. (Without the grey the network missed one small person in four, and a LOCK on
// somebody far away let go again.)
//
//   g++ -O2 -std=c++17 -Wall -Wextra -Isrc tests/test-person-detect-fit.cpp -o tpf && ./tpf
#include "person-detect-fit.hpp"
#include <cmath>
#include <cstdio>

static int bad = 0;
static void ok(bool good, const char *what, int cw, int ch, const pd_fit &f)
{
	if (good)
		return;
	if (bad++ < 10)
		printf("  FAILED: %s: search area %d x %d -> %d x %d in %d x %d\n", what, cw, ch, f.tw, f.th, f.iw,
		       f.ih);
}

int main()
{
	int n = 0;
	for (int cw = 32; cw <= 1920; cw += cw < 700 ? 1 : 8)
		for (int ch = 32; ch <= 1080; ch += ch < 400 ? 1 : 8) {
			const pd_fit f = pd_fit_area(cw, ch);
			n++;
			ok(f.iw % 32 == 0 && f.ih % 32 == 0 && f.iw > 0 && f.ih > 0, "a size the network takes", cw, ch,
			   f);
			ok(f.iw <= PD_INPUT_SIZE && f.ih <= PD_INPUT_SIZE, "never larger than the input", cw, ch, f);
			ok(f.tw <= f.iw && f.th <= f.ih, "nothing of the picture is cut off", cw, ch, f);
			ok(std::fabs(f.tw - cw * f.r) <= 1.0f && std::fabs(f.th - ch * f.r) <= 1.0f,
			   "its shape is kept", cw, ch, f);
			// the long side fills the input; the short one has its grey, as far as there is room
			const int shorter = std::min(f.tw, f.th), grey = f.tw < f.th ? f.iw - f.tw : f.ih - f.th;
			ok(std::max(f.tw, f.th) >= PD_INPUT_SIZE - 1, "as large as it can be", cw, ch, f);
			ok(grey >= std::min(PD_GREY, PD_INPUT_SIZE - shorter), "some grey beside it", cw, ch, f);
			ok(grey < PD_GREY + 32, "no more grey than needed", cw, ch, f);
		}
	const pd_fit hd = pd_fit_area(640, 360), low = pd_fit_area(640, 296);
	printf("16:9 goes in as %d x %d with %d rows of grey; 640 x 296 with %d\n", hd.iw, hd.ih, hd.ih - hd.th,
	       low.ih - low.th);
	ok(hd.iw == 416 && hd.ih == 256, "a 16:9 picture costs 416 x 256, not 416 x 416", 640, 360, hd);
	printf("%d search areas: %s\n", n, bad ? "FAILED" : "PASSED");
	return bad ? 1 : 0;
}
