# The shot planner's lab

Tools used to search and judge `src/x70-shot-planner` (see `docs/SHOT-PLANNER.md`). Nothing here is needed to build or
run the plugin. The movement recordings the searches ran on are not in the repository.

`./make.sh` builds three programs from this checkout:

- `shotsim`: the closed-loop simulator of `tests/x70-sim.hpp` (the plugin's real law and a simulated head) on a
  movement recording, then the planner on what the plugin would have had. Writes, for every outgoing frame at 60 a
  second: where the person is, where the motor points, where the picture looks. The head of `shotsim.cpp` lists
  its keys (how far the news runs ahead of the frame or how old it is, noise, gaps, clock errors, the law's settings).
- `replay`: the planner on the tracker's own log of a real service (`tests/data/service-*.csv.gz`, unpacked): the motor
  as it really moved that day. `python3 real.py service.csv liveset=1 hold=0.5` prints the measures.
- `testlab`: `tests/test-x70-shot.cpp` with the planner's settings taken from the environment, so that the made-up
  checks can be conditions of a search (`checks.py`).

Python (numpy):

- `felt.py`: the measures, "what a viewer notices".
- `lab.py`: runs `shotsim` over the recordings named in `sets.json` (copy `sets.example.json`) and prints tables,
  motor alone and with the planner.
- `search.py`: the search of the planner's settings (its head says how it is called).

A recording is a csv with the columns `rec,t,pan,body`: which stretch, seconds, the person's place in degrees, their
height in degrees; 15 rows a second. Keep recordings of real people out of the repository.
