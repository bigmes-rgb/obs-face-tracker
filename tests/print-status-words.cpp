// Prints the status words of src/x70-status.cpp for every status, as JSON lines, for tools/check_status_words.py
// (which compares them with the head's phone pages).
#include "../src/x70-status.hpp"
#include <cstdio>
#include <string>

static void json(const std::string &s)
{
	putchar('"');
	for (char c : s) {
		if (c == '"' || c == '\\')
			putchar('\\');
		putchar(c);
	}
	putchar('"');
}

int main()
{
	const int ids[] = {1, 2, 3, 4, 5, 6, 10, 11, 12, 13, 14, 20, 21, 22, 30, 31, 32, 33, 40, 41, 50};
	for (int id : ids)
		for (int dir : {-1, 1})
			for (int cd : {-1, 7})
				for (int flags : {0, 9, 15}) {
					x70::status st;
					st.id = (x70::status_id)id;
					st.dir = dir;
					st.countdown = (id == 21 || id == 32) ? cd : -1;
					st.progress = id == 5 ? 42 : -1;
					st.cal_flags = (uint8_t)flags;
					st.width_deg = 13.1f;
					st.delay_s = 0.12f;
					st.play_deg = 0.30f;
					std::string h, d, c;
					x70::status_words(st, h, d, c);
					printf("{\"id\":%d,\"dir\":%d,\"cd\":%d,\"flags\":%d,\"h\":", id, dir,
					       st.countdown, flags);
					json(h);
					printf(",\"d\":");
					json(d);
					printf(",\"c\":");
					json(c);
					printf("}\n");
				}
	return 0;
}
