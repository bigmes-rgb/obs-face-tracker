# The shot planner

`src/x70-shot-planner.hpp/.cpp`, tests in `tests/test-x70-shot.cpp`.

## Verdict, 1 January: the crop with the stream NOT held back

**A live crop gets about a third to a half of what the 2 s shot gave.** It takes out the hard pushes and the steps,
leaves small leans alone and never rests off to the side. It cannot move *with* the person: the news of where they are
is 0.12 s old when the picture goes out, and anything smooth made from old news arrives late. A quarter to half a
second of holding back brings most of that back.

Held out (the other half of the tuning service and four other services), released Lively motor, room 8 % each side,
30 readings a second. Smaller is better everywhere. The live settings are a first search (`shot_settings::live()`).

| | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| Lively motor alone | 5.1 | 9.0 | 48 | 9.1 | 3.7 | 2.7 | 0.1 | 22.3 |
| **live crop, news 0.12 s old** | 4.6 | 6.4 | 38 | 7.5 | 0.1 | 2.3 | 0.0 | 16.7 |
| live crop, news 0.20 s old | 4.8 | 7.9 | 43 | 7.7 | 0.2 | 2.3 | 0.0 | 17.3 |
| the 2 s shot (released settings) | 3.3 | 2.1 | 16 | 5.0 | 0.0 | 2.1 | 0.2 | 13.1 |

What each bit of holding back buys (the same live settings, not searched again for each):

| programme picture held | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| not at all | 4.6 | 6.4 | 38 | 7.5 | 0.1 | 2.3 | 0.0 | 16.7 |
| 0.10 s | 4.4 | 4.7 | 32 | 7.3 | 0.2 | 2.2 | 0.0 | 15.8 |
| 0.25 s | 4.2 | 2.6 | 23 | 7.0 | 0.2 | 2.2 | 0.0 | 14.7 |
| 0.50 s | 4.0 | 2.1 | 15 | 6.3 | 0.1 | 2.1 | 0.0 | 12.3 |
| 0.75 s | 4.0 | 2.1 | 13 | 5.5 | 0.1 | 2.0 | 0.0 | 10.7 |
| 1.00 s | 4.1 | 2.1 | 13 | 5.1 | 0.0 | 1.9 | 0.1 | 10.8 |

Under stress, live (news 0.12 s old):

| | off | >12 % | late travel | push | hard | out-and-back | rests off | calm |
|---|---|---|---|---|---|---|---|---|
| room 5 % instead of 8 % | 4.6 | 6.7 | 39 | 7.4 | 0.2 | 2.3 | 0.0 | 16.7 |
| 17 readings a second, twice the jitter | 4.5 | 6.9 | 40 | 7.5 | 0.2 | 2.4 | 0.0 | 19.8 |
| the head's reports missing 0.5 s every 20 s | 4.6 | 6.4 | 39 | 7.6 | 0.3 | 2.3 | 0.0 | 17.2 |
| no news of the person for 0.5 s every 20 s | 4.6 | 6.6 | 38 | 7.5 | 0.1 | 2.3 | 0.0 | 16.6 |
| the frames believed 30 ms later than they were | 4.6 | 6.7 | 37 | 7.3 | 0.2 | 2.2 | 0.0 | 17.2 |
| ... 30 ms earlier | 4.5 | 5.8 | 37 | 8.4 | 1.0 | 2.2 | 0.0 | 16.1 |

What is lost without the future, plainly:

- **Moving with them.** The 2 s shot starts and ends its move with the person (late travel 16, of which only 4 is more
  than 0.4 s off their own movement). Live it is 38 (11), the motor alone 48 (22).
- **Centring.** 4.6 against 3.3: the picture sets off late and gently, so the person gets ahead at the start of a walk.
- **Telling a lean from a step.** Live, only the still zone protects against a lean; the out-and-back moves are about
  the same (2.3 against 2.1), the calm is not (16.7 against 13.1).

What was found on the way:

- Live, the crop hardly ever reaches its margin: the numbers are the same with 5 % and with 8 % room. The crop's news is
  only a little fresher than the motor's, so the two stay close. The motor is not what limits the picture any more,
  and it may be calmer; 5 % room is enough.
- One or two frames of holding back buy little (late travel 38 to about 36). The steep part of the gain is the first
  quarter to half second.
- A design made for the live case without a plan (the picture's speed is the person's own, let through by a still
  zone) was tried on the tuning recordings: it centres better (about 3 % off) but pushes as hard as the motor alone.
  The planner working from a guess of where the person goes is the smoother of the two at the same lateness.
- The planner as released cannot be used live as it is: with news older than the frame it takes the person for not
  seen. That is changed here; with the stream held back it behaves exactly as before (the same output, bit for bit).

Not done yet: the motor's settings that go with it, the made-up checks for the live case, tilt live, the real-service
log, and a proper search (this one is a first pass on one service).

To try it: `x70::shot_planner pan(x70::shot_settings::live());` and ask `at()` for each frame as it goes out. Cost:
13 microseconds a frame for one axis (plan steps of 25 ms), under 0.2 % of a core for both at 60 frames a second.

Everything below describes the planner with the stream held back, as first searched for one second ahead.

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
