# The shot planner

`src/x70-shot-planner.hpp/.cpp`, tests in `tests/test-x70-shot.cpp`.

> **Being rewritten (1 January, later).** Holding back is off the table, at any length. The planner on this branch now
> goes *with* the person from the start of a move (`shot_settings::live()`, `for_hold(0)`), and `./test-x70-shot live`
> checks that. The section below still describes the earlier, lazier live settings and short holds; its numbers are
> being replaced.

## Verdict, 1 January: the crop with the stream NOT held back

**A live crop alone gets about a third of what the 2 s shot gave. Holding the picture back a quarter to half a second,
instead of two, gets nearly all of it.**

Live, the crop takes out the hard pushes and the steps, leaves small leans alone and hardly ever rests off to the
side. It cannot move *with* the person: the news of where they are is 0.12 s old when the picture goes out, and anything
smooth made from old news arrives late. That is not a matter of tuning: late travel is about (age of the news +
smoothing time) x their speed x how often they stop, so "with them" and "soft" cannot both be had without knowing a
little ahead. Three kinds of design were tried and searched; they end in the same place.

Held out (the other half of the tuning service and four other services), the released Lively motor, room 8 % each
side, 30 readings a second. Smaller is better everywhere.

| programme picture held | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| Lively motor alone | 5.1 | 9.0 | 48 | 9.1 | 3.7 | 2.7 | 0.1 | 22.3 |
| **not held (live)** | 4.8 | 7.1 | 33 | 6.8 | 0.1 | 2.1 | 0.1 | 15.5 |
| 0.10 s | 4.7 | 5.7 | 28 | 6.5 | 0.1 | 2.0 | 0.1 | 14.7 |
| **0.25 s** | 4.5 | 3.8 | 21 | 6.2 | 0.1 | 2.1 | 0.0 | 13.4 |
| **0.50 s** | 4.4 | 3.0 | 14 | 5.6 | 0.0 | 2.0 | 0.0 | 11.3 |
| 0.75 s | 4.1 | 2.1 | 12 | 5.6 | 0.0 | 2.1 | 0.0 | 13.5 |
| 1.00 s | 3.8 | 2.1 | 13 | 5.3 | 0.0 | 2.2 | 0.0 | 12.7 |
| 1.50 s | 3.5 | 2.1 | 15 | 5.2 | 0.0 | 2.1 | 0.1 | 12.6 |
| 2.00 s (as released) | 3.3 | 2.1 | 16 | 5.0 | 0.0 | 2.1 | 0.2 | 12.8 |

(Up to 0.5 s with `shot_settings::live()`, from 0.75 s with the released `pan()`: `shot_settings::for_hold(seconds)`
picks.) Of the late travel, the part more than 0.4 s away from the person's own movement is 22 for the motor alone,
10 live, 3 at a quarter second, 2.5 at half a second, 3.5 at 2 s.

The same on the tracker's own log of a real service (22 minutes followed, the motor as it really moved that day, an
older and lazier setting than Lively; `tests/data/service-2026-12-27.csv.gz` on the plugin's branch):

| programme picture held | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| the camera alone | 6.5 | 14.9 | 90 | 17.5 | 14.5 | 1.1 | 19.1 | 9.1 |
| not held (live) | 6.0 | 13.6 | 62 | 9.4 | 0.7 | 2.2 | 2.1 | 18.0 |
| 0.25 s | 5.5 | 10.1 | 46 | 8.7 | 0.3 | 1.9 | 1.8 | 14.7 |
| 0.50 s | 5.4 | 8.4 | 38 | 8.3 | 0.4 | 1.8 | 1.9 | 12.3 |
| 0.75 s | 5.2 | 7.4 | 34 | 8.1 | 0.3 | 1.8 | 1.6 | 13.6 |
| 1.00 s | 4.9 | 6.9 | 36 | 8.3 | 0.5 | 2.0 | 1.7 | 13.1 |
| 2.00 s | 4.4 | 6.5 | 39 | 8.3 | 0.5 | 1.9 | 1.8 | 13.2 |

On the real log half a second equals the 2 s shot in travel, pushes and calm; 2 s keeps an edge in centring (4.4
against 5.4). Against that day's lazy motor the crop makes more out-and-back moves and moves more while the person
stands (as against the Normal and Calm feels in the simulator): it goes with small moves that motor ignored.

What is lost without holding back, plainly:

- **Moving with them.** Live, a move of the picture starts when the person has left the still zone and is known to
  have (about half a second into a step), and ends after them. On a short move most of the picture's travel comes
  after theirs. Walks are followed about as the Lively motor follows them now, only softer.
- **Centring.** 4.8 against 3.3 at 2 s (the motor alone 5.1): little is gained live.
- **Telling a lean from a step.** Only the still zone protects against a lean.

What is kept live: hard pushes 3.7 a minute to 0.1, push 9.1 to 6.8, out-and-back 2.7 to 2.1, calm 22 to 15.5, and on
every one of the five services every measure is better than or equal to the motor alone's but "rests off" (0.1 to 0.3 %
against 0.0 to 0.2 %).

### Using it

```cpp
x70::shot_planner pan(x70::shot_settings::for_hold(hold_s));        // 0: not held; 0.25; 0.5; ... 2
x70::shot_planner tilt(x70::shot_settings::tilt_for_hold(hold_s));
```

and `at(t)` for every frame as it goes out, with the time it was taken, as before. Nothing else changes in the
interface. The planner as released took the person for not seen whenever the newest news of them was older than
the frame asked for; now the plan may start beyond the newest reading and is made on a guess of where they go from
there. With the stream held back 0.75 s or more (the released settings) the output is the same as before, bit for bit.
What is new in the live settings: plan steps of 25 ms (`step_ms`; two steps ahead of each frame have to be settled
for the curve through them), the head taken to go on as it went for half a second beyond its newest report so that
the plan sees the margin coming (`cam_guess`), a wider soft edge at the margin (`margin_plan` 0.70), a firmer pull
back to the middle while the person is not seen, and the jitter of their readings kept out of the guess
(`guess_dead`). Cost: about 15 microseconds a frame for one axis, 0.2 % of a core for both at 60 frames a second.

### Live under stress (held out)

| | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| live, as above | 4.8 | 7.1 | 33 | 6.8 | 0.1 | 2.1 | 0.1 | 15.5 |
| the news 0.20 s old | 5.0 | 8.2 | 38 | 7.1 | 0.1 | 2.1 | 0.2 | 16.1 |
| the news 0.1 s older for a second every 10 s | 4.9 | 7.2 | 34 | 6.8 | 0.1 | 2.1 | 0.1 | 15.6 |
| room 6 % | 4.9 | 7.6 | 34 | 6.5 | 0.2 | 2.0 | 0.1 | 15.7 |
| room 5 % | 5.0 | 7.9 | 35 | 6.4 | 0.2 | 2.0 | 0.1 | 15.9 |
| 17 readings a second, twice the jitter | 4.8 | 7.6 | 36 | 6.7 | 0.1 | 2.3 | 0.1 | 20.2 |
| 9 readings a second | 4.8 | 7.5 | 36 | 6.9 | 0.2 | 2.2 | 0.1 | 16.6 |
| the head's reports missing 0.5 s every 20 s | 4.8 | 7.1 | 34 | 6.9 | 0.3 | 2.1 | 0.1 | 16.1 |
| no news of the person 0.5 s every 20 s, not told | 4.8 | 7.2 | 34 | 6.8 | 0.1 | 2.1 | 0.1 | 15.5 |
| ... told (`lost()`) | 4.9 | 7.4 | 34 | 6.9 | 0.2 | 2.1 | 0.2 | 15.6 |
| frames believed 50 ms earlier than they were | 4.8 | 6.3 | 32 | 8.0 | 1.3 | 2.1 | 0.1 | 15.0 |
| ... 30 ms earlier | 4.8 | 6.6 | 32 | 7.6 | 0.3 | 2.1 | 0.2 | 14.9 |
| ... exact | 4.8 | 7.0 | 32 | 7.0 | 0.1 | 2.1 | 0.2 | 15.2 |
| ... 30 ms later | 4.9 | 7.3 | 33 | 6.6 | 0.1 | 2.1 | 0.2 | 16.0 |
| ... 50 ms later | 4.9 | 7.6 | 34 | 6.5 | 0.2 | 2.1 | 0.2 | 16.7 |

- Room matters little live: 5 % is nearly as good as 8 %. The crop's news is only a little fresher than the motor's, so
  the two stay close and the margin is seldom reached.
- Rough readings (17 a second with twice the jitter) cost calm; nothing else.
- The frames' times: a frame believed **earlier** than it was is the side that hurts live (the motor's own starts show
  as pushes): from 50 ms it brings hard pushes back. If in doubt, take the programme picture to be a little later.
- One or two frames of holding back buy little by themselves (0.10 s: late travel 33 to 28); the steep part is the
  first quarter to half second.

### The motor's settings that go with it

The live picture hardly depends on the motor: it is planned on the stage, and the motor only has to keep the person
within the crop's reach. Held out, frame times exact, motor alone / with the live crop:

| | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| Lively as released | 5.2 / 4.8 | 9.1 / 7.0 | 47 / 32 | 9.2 / 7.0 | 3.7 / 0.1 | 2.7 / 2.1 | 0.1 / 0.2 | 22.1 / 15.2 |
| Lively, `hand_ff` 0.1 | 5.5 / 4.9 | 10.2 / 7.3 | 40 / 31 | 7.7 / 6.7 | 2.1 / 0.1 | 2.5 / 2.1 | 0.1 / 0.2 | 22.5 / 15.5 |
| Lively, softer head (`accel` 0.45, `decel` 0.8, `jerk` 2.5) | 5.2 / 4.9 | 9.3 / 7.1 | 50 / 33 | 9.0 / 7.0 | 3.4 / 0.2 | 2.6 / 2.1 | 0.1 / 0.2 | 21.9 / 15.3 |
| Lively, `hand_k` 0.6 | 5.9 / 5.0 | 11.3 / 7.9 | 38 / 31 | 7.1 / 6.5 | 1.5 / 0.1 | 2.2 / 2.1 | 0.8 / 0.2 | 22.3 / 15.9 |
| Normal | 5.3 / 4.8 | 9.1 / 7.1 | 65 / 35 | 12.9 / 7.3 | 10.4 / 0.3 | 2.3 / 2.0 | 10.0 / 1.0 | 10.7 / 14.9 |
| Calm | 5.7 / 5.0 | 11.4 / 7.9 | 61 / 33 | 11.3 / 6.9 | 9.0 / 0.2 | 1.7 / 1.9 | 11.7 / 1.5 | 10.6 / 15.0 |

- Keep Lively as released. Nothing in the law's settings changes the live picture by more than a few tenths.
- The one change that helps a little in every case, with frame times exact or 30 ms off either way and with 5 % or
  8 % room: `hand_ff` 0.1 instead of 0.4 (the motor takes on less of the person's speed directly). Push with the crop
  7.0 to 6.7, and the motor by itself is calmer (push 9.2 to 7.7, hard pushes 3.7 to 2.1) at the price of centring
  when the crop is off (5.2 to 5.5).
- A lazier motor (Normal, Calm, a softer pull) gives the same picture until the person is out of the crop's reach:
  then "rests off" rises (1.0 to 1.5 %), and by themselves those motors are rougher. No reason to go there.
- A search of sixteen of the law's settings under the live crop was started and stopped after 128 candidates: its
  best was the `hand_ff` 0.1 row again within a tenth.

### Other live designs tried

- No plan at all: the picture's speed is the person's own speed, let through by where they are in a still zone, eased
  and limited in push. Centres best (2.4 to 3.2 % off on the tuning recordings) and pushes harder than the motor alone
  (9 to 11), with two to five out-and-back moves a minute. Dropped.
- "Taken to be walking": the further the person has got from the picture's middle, the longer their speed is expected
  to last and the more freely the picture goes with them. Better centred (3.2 against 3.6 on the tuning recordings),
  hard pushes back (1.7 a minute). The search with the made-up checks as conditions switched it off. Taken out.
- A straight line through the newest readings for the person's place and speed at the newest one: no better than
  what was there. Taken out.

### Tests

`tests/test-x70-shot.cpp` has a second set of checks for the stream not held back (and the same held a quarter and
half a second): the conditions of a soft, quick hand. No push for a lean, nothing for a sway, back to the middle after
a small step, no turning back, a walk followed no worse than the motor alone and softly, found again without a jump,
the head's reports lost, a cut, the frames' clock 30 ms off, old and rough news, the margin, tilt, smoothness, cost.

```
./test-x70-shot live          # not held: every check passes
./test-x70-shot live motor    # the crop left in the middle: 7 of them fail
./test-x70-shot live 0.25     # held a quarter second
./test-x70-shot live 0.5      # held half a second
```

On clean made-up movement the live crop is only a little better than the Lively motor in a walk (worst off-centre
15 against 17 % of the width, about the same push), which is honest: what it adds live shows on real movement, where the
motor is restless and jerky and the crop is not.

### Not proven

- Everything is the simulator's picture and the tracker's log: no live crop has been looked at. The real-log replay
  uses the tracker's own estimate of the person's place as the news, which is smoother than single readings.
- Tilt live has its settings checked on made-up nods, bows and sitting down only.
- The settings were searched on one service (and the same movement in a wider shot) with the made-up checks as
  conditions, and judged on four others.

`tools/shot-lab/` has the tools all this was made with (no recordings).

Everything below describes the planner with the stream held back, as first searched for one second ahead. (The
release took the planner with one set of pan settings searched for two seconds ahead; the four balances `pan(0..3)`
described below are not in it.)

# The delayed cameraman

The motor head always learns late where the presenter went (about half a second), so a motor alone cannot be both
centred and unnoticed. With the stream held back about a second, a small digital crop can put every outgoing picture
where an operator who already knows the next second would have put it. The planner is the part that decides where
that crop looks. It does not delay anything, draw anything or talk to OBS: it is given numbers and returns a number.

## Using it

One object for pan, one for tilt.

```cpp
x70::shot_planner pan(x70::shot_settings::pan());   // or pan(0..3), see "Four balances"
x70::shot_planner tilt(x70::shot_settings::tilt());
pan.set.margin = 0.08f;                              // the crop's room each side, share of the outgoing width

// as they come in, each stamped with the time it happened:
pan.him(t, degrees, confidence);   // where the picture's middle should be to frame them as wanted
pan.lost(t);                       // not seen at t
pan.camera(t, degrees);            // where the motor pointed at t
// for every outgoing frame, with the time the frame was TAKEN:
float offset_deg = pan.at(t_frame, outgoing_width_deg);   // the crop's offset from the camera's middle
// a cut to this camera: the picture may start anywhere
pan.reset(t);
```

What the caller has to get right:

- `him()` carries the angle the picture's **middle** should have. For pan that is the person's place on the stage (less
  the framing point's angle if it is not the middle); for tilt it is the head's angle less the angle of the head's
  place in the picture. The planner knows nothing about headroom.
- All times are on one clock, and `at()` is asked with the time the frame was taken. If the frame is believed to be
  later or earlier than it was, the motor's own motion leaks into a picture that should stand (error x motor speed).
  See "Timing" below: within 30 ms is harmless.
- The head's reports for a frame have to be in before `at()` is called for it. If they are missing, the crop keeps
  going as it went, ever more slowly, and is eased back when the reports return.
- Readings should run about a second ahead of the frames asked for. `known_ahead()` says how far they do.
- The margin is each side, as a share of the **outgoing** width: with 0.08 the camera's picture has to be 1.16 times
  as wide as what goes out.

## How it decides

The picture's path is planned again twenty times a second over what is known ahead (plus a short guess beyond), as the
path that costs a viewer least, and only the next step of each plan is used:

- being off-centre costs little inside a still zone around the middle and much beyond it. The picture stays where it
  is through sway, a lean, a step out and back, and is taken along when the person really goes;
- picture movement has a price while they stand and is free while they walk that way themselves, up to a share of
  their own speed. Slower than a creep nobody sees (under half a percent of the width a second) it is free too, which
  brings them back to the middle over some seconds once they have settled;
- pushes and changes of push cost, so a move is one eased motion that begins with theirs;
- the crop has to stay inside the margin around the motor's picture, which is known ahead as well.

The steps are joined by a smooth curve, so the output is smooth at any frame rate. Not seen: the crop goes back to the
middle of the camera's picture, slowly. Seen again: eased in.

## What was measured

Movement recordings of five services, as numbers. Settings were searched on one half of one service and a set of
drills in the same shot (and the same movement in a wider shot); everything below is on what was **not** used for
that: the other half of that service (A) and four other services (B to E). The motor is the present Lively feel in the closed-loop simulator of
`tests/x70-sim.hpp`, the planner is fed what the plugin would have. Unless said otherwise: 1.0 s known ahead, margin
0.08, default settings, and the frames' times 20 ms off (the simulator's usual error of the video delay).

The measures, all "smaller is better":

| | |
|---|---|
| off | how far from the middle on average, % of the width |
| >12 % | share of the time more than 12 % off, % |
| late travel | picture travel beyond the person's own, % of the width a minute |
| push | how hard the picture accelerates (rms, % of the width / s2) |
| hard | pushes over 0.35 widths / s2, a minute |
| out-and-back | a picture move of 2 % or more followed within 2.5 s by one the other way, a minute |
| rests off | share of the time the picture stands with the person more than 8 % off, % |
| calm | share of the time the person stands during which the picture moves, % |

### Motor alone and with the planner

| | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| Lively motor alone | 5.2 | 9.1 | 48 | 9.1 | 3.7 | 2.7 | 0.1 | 22.4 |
| with the planner, margin 0.08 | 3.6 | 2.2 | 15 | 5.2 | 0.0 | 2.2 | 0.0 | 11.9 |
| ... lens zoomed out so that the outgoing shot is the same | 3.7 | 2.6 | 15 | 5.2 | 0.0 | 2.2 | 0.0 | 11.9 |
| ... frames' times exact | 3.6 | 2.1 | 14 | 5.1 | 0.0 | 2.2 | 0.0 | 10.4 |
| with the planner, margin 0.06 | 3.9 | 3.5 | 19 | 5.2 | 0.1 | 2.2 | 0.1 | 12.7 |
| Normal motor alone | 5.3 | 8.9 | 67 | 13.1 | 11.0 | 2.3 | 8.5 | 10.9 |
| Normal motor with the planner | 3.6 | 1.8 | 16 | 5.9 | 0.1 | 2.2 | 0.5 | 12.1 |
| Calm motor alone | 5.8 | 11.5 | 63 | 11.4 | 9.3 | 1.6 | 11.4 | 10.4 |
| Calm motor with the planner | 3.8 | 3.1 | 20 | 6.0 | 0.0 | 2.1 | 0.9 | 12.1 |

Each service by itself (motor alone / with the planner):

| | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| A | 4.6 / 3.4 | 7.3 / 1.6 | 42 / 11 | 9.8 / 4.9 | 5.1 / 0.0 | 2.4 / 1.7 | 0.1 / 0.0 | 18.9 / 8.8 |
| B | 6.1 / 4.2 | 13.1 / 3.4 | 59 / 22 | 8.9 / 6.1 | 1.4 / 0.2 | 3.4 / 3.2 | 0.2 / 0.0 | 27.2 / 12.1 |
| C | 5.8 / 4.1 | 9.6 / 2.5 | 59 / 17 | 10.4 / 5.8 | 5.1 / 0.0 | 3.5 / 3.0 | 0.1 / 0.0 | 30.9 / 14.3 |
| D | 6.2 / 4.4 | 15.6 / 3.9 | 72 / 23 | 11.2 / 6.7 | 4.3 / 0.0 | 4.0 / 3.2 | 0.0 / 0.1 | 31.7 / 22.1 |
| E | 3.5 / 2.3 | 1.0 / 0.0 | 13 / 1 | 5.1 / 2.7 | 1.6 / 0.0 | 0.2 / 0.2 | 0.0 / 0.0 | 5.6 / 3.9 |

### Four balances

A picture that stands and a person in its middle cannot both be had with a second known ahead: they step out and come
back, and nobody can tell which step stays. `shot_settings::pan(0..3)` are four balances, each searched the same way.

| | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| `pan(0)` stands most | 4.1 | 2.2 | 12 | 5.2 | 0.0 | 1.8 | 0.3 | 9.9 |
| `pan(1)` the default | 3.6 | 2.2 | 15 | 5.2 | 0.0 | 2.2 | 0.0 | 11.9 |
| `pan(2)` closer | 3.3 | 2.2 | 15 | 5.1 | 0.0 | 2.5 | 0.0 | 14.6 |
| `pan(3)` closest | 3.0 | 2.2 | 16 | 5.2 | 0.0 | 3.3 | 0.0 | 15.0 |
| motor alone | 5.2 | 9.1 | 48 | 9.1 | 3.7 | 2.7 | 0.1 | 22.4 |

Only the default is better than the motor alone in every measure. `pan(3)` centres to 3.0 % but makes more out-and-back
moves than the motor alone; `pan(0)` leaves a little more time resting off to the side than the motor alone.

### How much is known ahead, and the margin

Default settings (searched at 1.0 s) at every look-ahead.

| known ahead | margin | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|---|
| 0.6 s | 0.04 | 4.1 | 5.1 | 27 | 5.9 | 0.1 | 2.3 | 0.0 | 15.4 |
| | 0.05 | 4.0 | 4.2 | 23 | 5.8 | 0.1 | 2.3 | 0.0 | 15.0 |
| | 0.06 | 3.9 | 3.4 | 21 | 5.8 | 0.1 | 2.3 | 0.0 | 14.6 |
| | 0.08 | 3.7 | 2.1 | 16 | 5.9 | 0.0 | 2.3 | 0.0 | 14.1 |
| | 0.10 | 3.6 | 1.3 | 12 | 5.9 | 0.0 | 2.4 | 0.0 | 13.9 |
| 0.8 s | 0.04 | 4.1 | 5.1 | 26 | 5.6 | 0.1 | 2.3 | 0.0 | 14.3 |
| | 0.05 | 4.0 | 4.2 | 22 | 5.5 | 0.1 | 2.3 | 0.0 | 13.7 |
| | 0.06 | 3.9 | 3.5 | 19 | 5.5 | 0.1 | 2.3 | 0.0 | 13.3 |
| | 0.08 | 3.6 | 2.2 | 15 | 5.5 | 0.0 | 2.3 | 0.0 | 12.6 |
| | 0.10 | 3.5 | 1.3 | 11 | 5.6 | 0.0 | 2.3 | 0.0 | 12.1 |
| 1.0 s | 0.04 | 4.2 | 5.1 | 25 | 5.4 | 0.1 | 2.1 | 0.0 | 13.8 |
| | 0.05 | 4.0 | 4.3 | 22 | 5.3 | 0.1 | 2.1 | 0.0 | 13.2 |
| | 0.06 | 3.9 | 3.5 | 19 | 5.2 | 0.1 | 2.2 | 0.1 | 12.7 |
| | 0.08 | 3.6 | 2.2 | 15 | 5.2 | 0.0 | 2.2 | 0.0 | 11.9 |
| | 0.10 | 3.4 | 1.4 | 11 | 5.2 | 0.0 | 2.2 | 0.0 | 11.3 |
| 1.5 s | 0.04 | 4.2 | 5.1 | 24 | 5.2 | 0.1 | 1.7 | 0.6 | 13.1 |
| | 0.05 | 4.1 | 4.3 | 20 | 5.0 | 0.1 | 1.8 | 0.7 | 12.6 |
| | 0.06 | 3.9 | 3.5 | 18 | 4.9 | 0.1 | 1.8 | 0.6 | 12.4 |
| | 0.08 | 3.7 | 2.2 | 14 | 4.7 | 0.0 | 1.9 | 0.5 | 11.8 |
| | 0.10 | 3.5 | 1.4 | 11 | 4.6 | 0.0 | 1.9 | 0.3 | 11.6 |
| 2.0 s | 0.04 | 4.3 | 5.1 | 23 | 5.2 | 0.1 | 1.6 | 1.4 | 12.2 |
| | 0.05 | 4.2 | 4.3 | 19 | 4.9 | 0.1 | 1.5 | 1.6 | 11.9 |
| | 0.06 | 4.1 | 3.5 | 17 | 4.8 | 0.1 | 1.6 | 1.7 | 11.6 |
| | 0.08 | 3.8 | 2.2 | 13 | 4.5 | 0.0 | 1.6 | 1.5 | 11.4 |
| | 0.10 | 3.6 | 1.4 | 11 | 4.4 | 0.0 | 1.7 | 1.4 | 11.4 |

- The margin decides the time far off-centre and the late travel, and nothing else: both come from the motor lagging in
  a quick walk, when the crop sits at its limit. 0.08 is clearly better than 0.06; 0.10 is better still.
- More look-ahead buys smoothness (push 5.9 at 0.6 s, 5.2 at 1.0 s, 4.5 at 2.0 s) and fewer out-and-back moves. From
  1.5 s on the planner sits out more leans that it sees coming back, and "rests off" rises above the motor alone's:
  at those look-aheads the settings should be searched again. With `pan(3)` and 2.0 s: 3.3 / 2.2 / 12 / 4.8 / 0.0 /
  2.4 / 0.5 / 10.7.

### Stress

| | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| as above | 3.6 | 2.2 | 15 | 5.2 | 0.0 | 2.2 | 0.0 | 11.9 |
| twice the jitter in the readings | 3.6 | 2.3 | 15 | 5.2 | 0.0 | 2.2 | 0.1 | 12.2 |
| 9 readings a second | 3.6 | 2.2 | 15 | 5.2 | 0.0 | 2.2 | 0.0 | 12.0 |
| a third of the readings dropped | 3.6 | 2.2 | 15 | 5.2 | 0.0 | 2.2 | 0.0 | 11.9 |
| no readings for 0.5 s every 20 s, not told | 3.6 | 2.2 | 15 | 5.2 | 0.0 | 2.2 | 0.0 | 11.8 |
| ... told (`lost()`) | 3.6 | 2.3 | 15 | 5.3 | 0.0 | 2.2 | 0.0 | 13.3 |
| no readings for 1.5 s every 30 s, told | 3.7 | 2.5 | 15 | 5.3 | 0.0 | 2.2 | 0.2 | 12.8 |

In all runs the crop stayed inside its margin, and the largest change between two frames at 60 a second was 0.5 to 0.8
widths / s2 (a path made of 15 or 20 steps a second would show as jolts many times that).

### Timing

The frames' times against the clock of the head's reports (+: the frame is believed to be later than it was). The video
delay otherwise right.

| | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| -80 ms | 3.6 | 2.1 | 16 | 6.3 | 0.8 | 2.3 | 0.0 | 13.4 |
| -50 ms | 3.6 | 2.1 | 15 | 5.6 | 0.3 | 2.2 | 0.0 | 11.7 |
| -30 ms | 3.6 | 2.1 | 14 | 5.3 | 0.1 | 2.2 | 0.0 | 10.8 |
| exact | 3.6 | 2.1 | 14 | 5.1 | 0.0 | 2.2 | 0.0 | 10.4 |
| +30 ms | 3.6 | 2.1 | 14 | 5.2 | 0.1 | 2.2 | 0.1 | 13.0 |
| +50 ms | 3.6 | 2.2 | 14 | 5.5 | 0.1 | 2.2 | 0.1 | 14.9 |
| +80 ms | 3.7 | 2.2 | 15 | 6.1 | 0.5 | 2.2 | 0.1 | 17.0 |

Where the person is in the picture is not affected: only the stillness is. A frame believed later than it was is the
worse side, so a video delay taken a little too long is safer than one too short. Readings of the person that are
stamped 50 ms wrong do no harm as long as the frames carry the right time.

## Other designs, tuned to the same goals

| | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| the planner (one cost on where the person is) | 3.6 | 2.2 | 15 | 5.2 | 0.0 | 2.2 | 0.0 | 11.9 |
| a still zone decides a target, the plan smooths it | 3.9 | 2.2 | 13 | 5.1 | 0.0 | 2.0 | 0.6 | 11.5 |
| hold / go with them / hold, with a look-ahead trigger, tuned | 3.7 | 2.2 | 13 | 5.1 | 0.0 | 2.3 | 0.0 | 12.2 |
| hold / go with them and arrive centred / hold, by hand | 2.3 | 2.1 | 27 | 7.0 | 0.1 | 5.5 | 0.0 | 18.8 |

Three kinds of design end on the same numbers once they are tuned to the same goals: what limits them is the person's
own stepping out and back, the motor and the measures, not the logic. A design that always arrives centred centres
best and makes twice the out-and-back moves of the motor alone. A first attempt at eased fifth-order moves to where
the person will be swung the wrong way before a quick start and was dropped.

## Motor settings that suit it (proposals; the law is unchanged)

With the crop on top, the motor matters only by how far behind it gets in a walk.

| | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| Lively as it is | 3.6 | 2.2 | 15 | 5.2 | 0.0 | 2.2 | 0.0 | 11.9 |
| softer (`hand_k` 0.5) | 4.0 | 4.9 | 17 | 4.9 | 0.0 | 2.2 | 0.0 | 12.9 |
| firmer (`hand_k` 1.5) | 3.4 | 0.8 | 15 | 5.7 | 0.1 | 2.2 | 0.0 | 11.9 |
| `hand_ff` 0.1, `lead` 0.055, `lookahead` 0.15, `hand_rate` 13 | 3.5 | 1.5 | 12 | 5.1 | 0.0 | 2.2 | 0.0 | 12.0 |
| ... and `comfort` 0.06 | 3.4 | 1.1 | 10 | 5.0 | 0.0 | 2.1 | 0.0 | 12.6 |

- A softer motor is worse: the crop runs out of margin more often.
- The fourth row is the result of a search of the law's settings under the planner. The motor alone stays about as
  it is with them (5.0 / 8.3 / 45 / 9.5 / 4.8 / 2.5 / 0.1 / 20.2).
- The last row is better still under the planner, but the motor alone gets restless with it (out-and-back 4.2,
  calm 28.9): only for when the crop is on air.

The proposed values, by the law's names (Lively has 0.4 / 0 / 0.10 / 9): `hand_ff` 0.1, `lead` 0.055, `lookahead` 0.15,
`hand_rate` 13. Each held-out service with them, motor alone / with the planner (1.0 s known ahead, margin 0.08):

| | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| A | 4.5 / 3.3 | 6.6 / 1.2 | 41 / 10 | 10.6 / 4.9 | 6.6 / 0.0 | 2.5 / 1.7 | 0.1 / 0.0 | 17.6 / 9.2 |
| B | 5.8 / 4.0 | 11.5 / 2.0 | 53 / 16 | 9.0 / 5.9 | 2.0 / 0.1 | 3.3 / 3.1 | 0.1 / 0.0 | 24.8 / 12.0 |
| C | 5.6 / 4.0 | 8.8 / 1.7 | 54 / 13 | 11.0 / 5.7 | 7.0 / 0.0 | 3.2 / 2.9 | 0.2 / 0.0 | 28.6 / 14.5 |
| D | 6.0 / 4.2 | 14.8 / 2.8 | 65 / 18 | 11.0 / 6.4 | 5.1 / 0.0 | 3.4 / 3.1 | 0.0 / 0.1 | 26.4 / 22.1 |
| E | 3.6 / 2.3 | 0.9 / 0.0 | 12 / 1 | 5.3 / 2.8 | 1.8 / 0.0 | 0.2 / 0.2 | 0.0 / 0.0 | 5.3 / 4.0 |

With 2.0 s known ahead (default settings, not searched for 2 s): Lively as it is 3.8 / 2.2 / 13 / 4.5 / 0.0 / 1.6 /
1.5 / 11.4; with the proposed values 3.7 / 1.5 / 10 / 4.4 / 0.0 / 1.6 / 1.5 / 11.5.

## The best combinations found

| | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| wanted | 3 | 2 | under 33 | 5 | 0.3 | 2 | about 0 | 11 |
| motor alone | 5.2 | 9.1 | 48 | 9.1 | 3.7 | 2.7 | 0.1 | 22.4 |
| as it is: 1.0 s, margin 0.08, Lively as it is | 3.6 | 2.2 | 15 | 5.2 | 0.0 | 2.2 | 0.0 | 11.9 |
| ... with the proposed motor settings (fourth row above) | 3.5 | 1.5 | 12 | 5.1 | 0.0 | 2.2 | 0.0 | 12.0 |
| ... and the frames' times exact | 3.5 | 1.4 | 11 | 5.0 | 0.0 | 2.1 | 0.0 | 10.1 |
| ... and margin 0.10 instead (times 20 ms off) | 3.4 | 0.8 | 9 | 5.2 | 0.0 | 2.2 | 0.0 | 11.4 |
| 1.5 s, proposed motor settings, times exact | 3.6 | 1.5 | 11 | 4.5 | 0.0 | 1.9 | 0.5 | 10.1 |

With the proposed motor settings and the frames' times right, every wanted value is reached but two: off-centre (3.5
against 3) and, by a hair, out-and-back moves (2.1 against 2). Off-centre 3 is reached by `pan(3)`, at 3.3 out-and-back
moves a minute.

## Where it is worse than the motor alone

- The stream is a second late, and the picture is cropped: 86 % of the camera's pixels across at margin 0.08 (or the
  lens a little wider for the same shot).
- A wrong frame time puts the motor's own motion into a picture that should stand; the motor alone has no such fault.
  With the frame believed 80 ms later than it was, calm is 17.0 and push 6.1: still better than the motor alone
  (22.4 and 9.1), but half of what was gained in calm is gone (table above).
- Against the Normal and Calm motors, which hardly move while the person stands, the planner's picture moves more
  while they stand (calm 12.1 against 10.9 and 10.4), because it goes with small moves those motors ignore. Against
  the Calm motor it also makes more out-and-back moves (2.1 against 1.6).
- When the head's reports are lost in the middle of a walk, the picture goes with the motor until they are back: a
  harder push than the motor alone in that moment (0.35 against 0.22 widths / s2 in the test).
- A step of 9 % or more that stays for longer than the look-ahead and then comes back: the picture goes part of the
  way and drifts back, where the Lively motor may not have moved.
- In a quick walk the crop reaches its margin and the picture is the motor's again, 7 % ahead of it.
- While the person is not seen, the crop drifts back to the middle: a slow move the motor alone does not make.
- With 1.5 s or more known ahead and the settings as they are: more time resting off to the side than the motor alone.

## What the measures do and do not say

- "Calm" counts a picture that starts a moment before the person does and ends a moment after. Of the planner's 11.9,
  1.6 is while they have been standing and go on standing for 0.7 s either side; the rest is the eased start and end
  of going with them. For the motor alone the same split is 4.2 of 22.4.
- "Late travel" the same: taking the person's own speed as the most they do within 0.4 s either side, the planner's
  15 becomes 2.6 and the motor's 48 becomes 22.
- "Calm" judges slow picture movement by the person's size, not the picture's. The drift to the middle therefore has
  to stay under about 0.5 % of the width a second, or it counts as restlessness in a wide shot.
- The numbers move by at most 0.2 with the simulator's random seed (late travel by 0.4).

## Not proven

- Tilt has no recordings: its settings are checked on made-up nods, bows and sitting down only.
- Everything is the simulator's motor and the simulator's picture: no real crop has been looked at. Lens distortion
  and motion blur under a standing crop are not modelled.
- The cost was measured on another processor than the target: 5.5 microseconds a frame for one axis with the feeding
  (a 2.1 GHz Xeon), 0.1 ms worst single call. Two axes at 60 frames a second are then under 0.1 % of one core.

## Tests

```
g++ -O2 -std=c++17 -Wall -Wextra -Werror tests/test-x70-shot.cpp src/x70-shot-planner.cpp src/x70-framing-law.cpp src/x70-stage-estimator.cpp -o test-x70-shot
./test-x70-shot          # the planner: every check passes
./test-x70-shot motor    # the crop left in the middle: 20 checks fail (the workflow requires that it fails)
```

Made-up movement only: a lean, a step out and back, a small step, a walk, swaying, a stop in the middle of a walk, not
seen and found again, readings missing, the head's reports lost, a cut, the frames' clock 50 ms off either way, fewer
and rougher readings, a walk too quick for the motor (the margin), the height of the head (a nod, a bow, sitting
down), smoothness between frames at 60 a second, no memory asked for while running, and the cost.
