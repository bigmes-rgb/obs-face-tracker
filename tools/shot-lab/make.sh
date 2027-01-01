#!/bin/sh
# Builds the lab's three programs from the checkout this folder is in: shotsim (closed loop on a recording), replay
# (a real service log) and testlab (the repository's test with the planner's settings taken from the environment:
# SHOT_SET="name=value,..." for pan, SHOT_TILT for tilt, SHOT_LOOK for the news' lead in the live checks).
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
cd "$(dirname "$0")"
python3 genparams.py "$R/src/x70-shot-planner.hpp" > /dev/null
g++ -O2 -std=c++17 -I"$R/src" -I"$R/tests" -I. -o shotsim shotsim.cpp "$R/src/x70-shot-planner.cpp" "$R/src/x70-framing-law.cpp" "$R/src/x70-stage-estimator.cpp"
g++ -O2 -std=c++17 -I"$R/src" -I. -o replay replay.cpp "$R/src/x70-shot-planner.cpp"
python3 - "$R" <<'PY'
import sys
R = sys.argv[1]
s = open(R + '/tests/test-x70-shot.cpp').read()
def rep(a, b):
    global s
    assert a in s, a
    s = s.replace(a, b, 1)
rep('#include "x70-sim.hpp"', '#include "' + R + '/tests/x70-sim.hpp"')
rep('#include "../src/x70-shot-planner.hpp"', '#include "' + R + '''/src/x70-shot-planner.hpp"
#include <string>
#include "shotsim-params.inc"
static void apply_env(x70::shot_settings &ps, const char *var = "SHOT_SET")
{
	const char *e = getenv(var);
	if (!e)
		return;
	const std::string s(e);
	for (size_t i = 0; i < s.size();) {
		size_t j = s.find(',', i);
		if (j == std::string::npos)
			j = s.size();
		const std::string kv = s.substr(i, j - i);
		const size_t q = kv.find('=');
		if (q != std::string::npos)
			set_shot_param(ps, kv.substr(0, q), (float)atof(kv.c_str() + q + 1));
		i = j + 1;
	}
}''')
rep('	normal.look = hold - 0.12;', '	normal.look = getenv("SHOT_LOOK") ? atof(getenv("SHOT_LOOK")) : hold - 0.12;')
rep('	ps.margin = f.margin;', '	ps.margin = f.margin;\n	apply_env(ps, f.tilt ? "SHOT_TILT" : "SHOT_SET");')
rep('''	if (!ok)
		failures++;''', '''	printf("#C %d %g %s | %s\\n", ok ? 1 : 0, value, cond, what);
	if (!ok)
		failures++;''')
open('testlab.cpp', 'w').write(s)
PY
g++ -O2 -std=c++17 -I. -o testlab testlab.cpp "$R/src/x70-shot-planner.cpp" "$R/src/x70-framing-law.cpp" "$R/src/x70-stage-estimator.cpp"
echo built shotsim, replay, testlab
