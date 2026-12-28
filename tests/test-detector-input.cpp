// The size of the person detector's input (src/detector-input.hpp).
//   g++ -O2 -std=c++17 -Wall -Wextra -Werror tests/test-detector-input.cpp -o test-detector-input && ./test-detector-input
#include "../src/detector-input.hpp"
#include <cstdio>

static int failures = 0;

static void check(bool ok, const char *what, int got)
{
	printf("  [%s] %-88s %d\n", ok ? " ok " : "FAIL", what, got);
	if (!ok)
		failures++;
}

int main()
{
	printf("== Known pictures\n");
	{
		const pd_input w = pd_input::fit(1280, 720), c = pd_input::fit(640, 296), s = pd_input::fit(500, 500);
		check(w.iw == 416 && w.ih == 256, "16:9: 416 x 256, not a square (that takes twice as long)", w.ih);
		check(w.ih - w.th == 22 || w.ih - w.th == 23, "... of which 22 or 23 rows are grey", w.ih - w.th);
		// 28 Dec 2026: 640 x 296 is 192 rows, a multiple of 32, and got none. LOCK on 58 people of under 90 px took
		// somebody else 16 times, with grey 2 times.
		check(c.th == 192 && c.ih == 224, "640 x 296: 192 rows, and 32 rows of grey under them", c.ih - c.th);
		check(s.iw == 416 && s.ih == 416, "a square fills the input: there is no room for grey", s.ih);
	}
	printf("== Every shape of a search area\n");
	{
		int no_grey = 0, too_much = 0, uneven = 0, outside = 0, n = 0;
		for (int cw = 40; cw <= 1920; cw += 7) {
			for (int ch = 40; ch <= 1080; ch += 7, n++) {
				const pd_input f = pd_input::fit(cw, ch);
				const int shorter = std::min(f.tw, f.th), side = shorter == f.tw ? f.iw : f.ih;
				const int grey = side - shorter;
				no_grey += grey < std::min(PD_GREY, PD_INPUT_SIZE - shorter);
				too_much += grey >= PD_GREY + 32;
				uneven += f.iw % 32 != 0 || f.ih % 32 != 0;
				outside += f.tw > f.iw || f.th > f.ih || f.iw > PD_INPUT_SIZE || f.ih > PD_INPUT_SIZE;
			}
		}
		check(n > 10000 && no_grey == 0, "too little grey although there is room", no_grey);
		check(too_much == 0, "more grey than it needs (time for nothing)", too_much);
		check(uneven == 0, "a side that the network does not take", uneven);
		check(outside == 0, "the picture does not fit into the input", outside);
	}
	printf("\n%s: %d check(s) failed\n", failures ? "FAILED" : "PASSED", failures);
	return failures;
}
