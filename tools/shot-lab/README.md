# The shot planner's lab

Tools used to search and judge `src/x70-shot-planner` (see `docs/SHOT-PLANNER.md`). Nothing here is needed to build or
run the plugin. The movement recordings the searches ran on are not in the repository.

`./make.sh` builds three programs from this checkout:

- `shotsim`: the closed-loop simulator of `tests/x70-sim.hpp` (the plugin's real law and a simulated head) on a
  movement recording, then the planner on what the plugin would have had. Writes, for every outgoing frame at 60 a
  second: where the person is, where the motor points, where the picture looks. The head of `shotsim.cpp` lists
  its keys (how far the news runs ahead of the frame or how old it is, noise, gaps, clock errors, the law's settings).
- `replay`: the planner on the tracker's own log of a real service (`tests/data/service-*.csv.gz`, unpacked): the motor
  as it really moved that day. `python3 real.py service.csv liveset=1` prints the measures; with `path=crop.csv` it also
  writes the crop's path for a before/after clip: for every outgoing frame (60 a second, the stretches the person was
  followed) the moment it shows on the log's clock, and the crop's offset from the middle of the camera's picture in
  degrees and as a share of the outgoing width. `set=<name>` picks a candidate of `candidates.json` (`as-set`: the
  live preset as it is; the others are earlier settings and variants, each written as changes to the preset).
- `testlab`: `tests/test-x70-shot.cpp` with the planner's settings taken from the environment, so that the made-up
  checks can be conditions of a search (`checks.py`).

Python (numpy):

- `felt.py`: the measures, "what a viewer notices".
- `looprec.cpp` (`make-loop.sh`) and `loop.py`: the plugin's own loop (the real core and law, the loop test's simulated
  head) on a recorded movement, with the crop asked for every frame; `led=1` lets the motor follow the picture. The
  closed-loop judge for anything that changes what the motor does.
- `centring.py`: where the person is in the picture and how much of its room the crop uses, on a real service log, one
  row per candidate of `candidates.json`; `hard.py`: what the hard pushes on a log are.
- `lag.py`: the measures for a picture that is not held back: how long after the person the picture sets off, hard
  pushes split by what the person does at that moment, how fast the picture drifts while they stand.
- `lab.py`: runs `shotsim` over the recordings named in `sets.json` (copy `sets.example.json`) and prints tables,
  motor alone and with the planner.
- `search.py`: the search of the planner's settings (its head says how it is called).

A recording is a csv with the columns `rec,t,pan,body`: which stretch, seconds, the person's place in degrees, their
height in degrees; 15 rows a second. Keep recordings of real people out of the repository.
