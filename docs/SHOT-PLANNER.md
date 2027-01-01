# The shot planner

`src/x70-shot-planner.hpp/.cpp`, tests in `tests/test-x70-shot.cpp`.

## The motor following the picture (for after Sunday; off unless switched on)

**It works, it is bounded, and on movement its settings were not chosen on it brings the walk and the worst moment
of a walk down by a third and a fifth, as soft in the loop test's terms. It does not bring the out-and-back moves
down, and on the real recordings its gain is smaller and costs a little push.** The live settings for Sunday are
not touched by any of this: with the switch off every check gives the same values as before.

What it is. The smooth shot plans where the outgoing picture looks, and so far the motor did its own thing under it
(the framing law, which sets off about a second after the person) while the crop bridged the two. With
`x70v2_state::shot_leads` on (from the plugin: the core's `ext("shot-leads", "1")`), the head is turned after the
*picture*: the pan speed sent is the planned picture's own speed plus a pull towards where it looks (`lead_pull`,
eased over `lead_ease`; it sets off for 3 % of the width or a picture faster than 1 % a second and rests within
0.4 %). The crop then stays in the middle of its room (never more than 5 % out in the loop test) instead of waiting
at its end for the motor. Pan only; tilt is the law's as before.

It leads only while a live crop is being asked for, the person is seen and the head's reports come in. In every
other case the framing law turns the head as always: nobody asks for the crop (within a second), the person is not
seen, the head is held, and **whenever the head's reports are missing** (a place that is only carried forward is not
chased). The law runs alongside all the time, so it is ready, and while the motor leads it is never slower towards
the person than the law would be once they are more than 15 % off the camera's middle.

### Many movements, some held back

`tools/shot-lab/looprand.cpp` draws a movement from a seed in the style of the loop test (swaying, a lean and back,
a step, a walk of 2.5 to 10 degrees at 0.9 to 2.6 degrees a second, in four of ten a turn back after it, a walk
back) and runs the plugin's loop on it. **Seeds 1 to 40 were used to choose the settings** (with two tuning services
and one 13-minute piece of the late part of 31 December); **seeds 101 to 130 were held back** and are the table:

| 30 held-back movements, means | walk | worst in the walk | step | lean | walk back | all | sets off after | push lean / step / walk | out-and-back / min | moving while they stand |
|---|---|---|---|---|---|---|---|---|---|---|
| the law's motor alone | 6.1 | 13.6 | 5.1 | 3.2 | 6.0 | 5.1 | 0.70 s | 0.40 / 0.45 / 0.48 | 0.0 | 8 % |
| the live crop as set for Sunday | 5.5 | 12.7 | 3.4 | 1.4 | 5.5 | 3.9 | 0.33 s | 0.37 / 0.36 / 0.27 | 1.1 | 9 % |
| **the motor follows the picture** | **3.5** | **10.1** | 3.0 | 1.5 | 3.0 | **2.6** | 0.35 s | 0.36 / 0.33 / 0.27 | 1.2 | 7 % |
| the led motor alone, no crop | 3.6 | 11.4 | 3.0 | 1.9 | 3.1 | 2.7 | 0.66 s | 0.51 / 0.45 / 0.50 | 0.7 | 14 % |

(% of the width off the middle; pushes as the loop test measures them, widths/s2 over a fifth of a second.)

The plugin's own loop test with it (`./test-x70-v2 <dir> smooth-shot-led`):

| | the law alone | the live crop, as set for Sunday | the motor follows the picture |
|---|---|---|---|
| a walk of half a picture, then standing | 6.4 | 5.5 | **3.1** |
| ... at the worst | 18.1 | 15.8 | 13.0 |
| a step | 4.3 | 2.6 | 2.3 |
| a lean and back | 2.6 | 1.3 | 1.6 |
| a walk with the head's reports missing for 1.2 s | 6.5 | 7.5 | **5.3** |
| ... at the worst | 23.8 | 25.8 | 17.1 |
| all of it | 4.7 | 3.8 | **2.6** |
| sets off after them | 0.60 s | 0.35 s | 0.35 s |
| hardest push: lean, step, walk | 0.66 | 0.33 | 0.33 |
| ... with the reports missing | 0.68 | 0.72 | 0.56 |
| the crop at most out of the middle | | 6.7 % | under 5 % |

The same loop on recorded movement the settings have not seen (`tools/shot-lab/looprec.cpp`; columns as in
"Centring" below, "late" = late travel):

| | off | >12 % | walking | lag all / small | begun after | late | hard | standing | moves | push | back |
|---|---|---|---|---|---|---|---|---|---|---|---|
| five held-out services: the law alone | 5.63 | 8.4 | 7.1 | 0.72 / 0.72 | 1.40 | 49 | 7.4 | 17 %, 1.06 / 3.01 | 11 | 10.1 | 1.8 |
| ... the live crop as set | 3.98 | 3.6 | 5.6 | 0.38 / 0.36 | 0.37 | 37 | 2.6 | 18 %, 1.11 / 3.07 | 17 | 9.8 | 3.5 |
| ... **the motor follows the picture** | 3.52 | 1.9 | 5.0 | 0.38 / 0.36 | 0.35 | 43 | 3.2 | 18 %, 1.11 / 3.01 | 19 | 10.2 | 3.7 |
| 31 Dec, first part: the law alone | 4.93 | 4.5 | 5.4 | 0.79 / 0.78 | 1.73 | 30 | 4.8 | 16 %, 0.91 / 2.61 | 8 | 8.0 | 1.8 |
| ... the live crop as set | 3.35 | 0.9 | 4.3 | 0.41 / 0.40 | 0.43 | 16 | 0.4 | 16 %, 0.81 / 2.32 | 14 | 6.7 | 3.7 |
| ... **the motor follows the picture** | 3.13 | 0.8 | 4.1 | 0.43 / 0.40 | 0.43 | 23 | 0.3 | 18 %, 0.91 / 2.38 | 16 | 7.5 | 3.8 |
| 31 Dec, late part (without the piece chosen on): the live crop as set | 2.92 | 1.8 | 5.2 | 0.41 / 0.42 | 0.46 | 17 | 0.2 | 9 %, 0.59 / 1.45 | 8 | 5.6 | 1.8 |
| ... **the motor follows the picture** | 2.62 | 0.9 | 4.8 | 0.40 / 0.41 | 0.48 | 23 | 0.6 | 9 %, 0.61 / 1.45 | 9 | 6.3 | 2.0 |

- **On the made-up movements held back:** a walk 3.5 % off against 5.5 (the law alone 6.1), the worst moment of a
  walk 10.1 against 12.7, all of it 2.6 against 3.9, pushes and the start of a move the same.
- **On the real recordings:** 0.2 to 0.5 % of the width nearer on average, the time beyond 12 % off about halved on
  two of the three. It costs a little softness there: rms push 0.4 to 0.8 higher, 0.2 to 0.6 more hard pushes a
  minute on two of the three, late travel 6 higher. The start of a move is the same (0.35 / 0.43 / 0.48 s against
  0.37 / 0.43 / 0.46).
- **Out-and-back moves** stay where they are (1.2 against 1.1 a minute on the made-up movements, 0.1 to 0.2 more on
  the recordings). They are the plan's policy, not the motor's: going with a move from its first moment means going
  back when it was a lean.

### The two things the plugin session pointed at

- **"With the motor led, the crop no longer brings the picture nearer."** In shares of their own widths, yes (a walk
  3.5 % for the picture, 3.6 % for the led camera). In degrees the picture is still the nearer one (by a seventh in a
  walk; the outgoing picture is narrower, so the same distance is a larger share of it). But the room cannot be
  spent on centring any more, and should not be: the motor now goes where the picture goes, so the two are one path.
  What the crop does in this mode is take the motor's lateness and pushes out (sets off 0.35 s after the person
  against 0.66 s, pushes 0.27 to 0.36 against 0.45 to 0.51). To be nearer, the *plan* has to be nearer, which is the
  next point.
- **"The worst moment in a walk is still the start."** It is not the motor any more, and it was not only the start.
  On the held-back movements the worst moment came 3.2 s into the walk (median), at the person's top speed, with
  the picture 0.83 s of that speed behind, in both modes. Traced: these made-up walks begin as a slow drift (under
  5 % of the width a second for the first two seconds), which the planner took for swaying; it waited until they
  were 9 % off and then had to catch up. Now, **off the middle and still going away, the picture goes with them
  however slow they are** (`away`; around the middle a sway is still left alone): the worst moment 10.1 instead of
  12.7, a walk 3.5 instead of 4.1. What is left of the worst moment is speed times the 0.35 s until the picture sets
  off, plus what a soft start loses: for a walk at a quarter of the width a second, about 8 + 8 % of the width. That
  part only comes down with a harder push or with knowing sooner that it is a walk.

What else was learnt on the way:

- **The plan must keep its wariness of the camera.** Freed from the motor altogether (the head taken to go where the
  plan went, the person's whole speed in a walk whatever the motor does) the picture got rougher (rms push 14 to 17
  against 10.6) and no nearer. The settings for this mode (`shot_settings::live_led()`) are the live ones with some
  numbers changed, not a different plan.
- **What it buys is closing while moving:** with the motor coming along, the picture can close what it is behind
  fast (over 0.6 s, up to three quarters of its speed again), where the live settings must go easy on the room.
- **When the head's reports come back after a spell, the plan now takes the picture up where it is and at the speed
  it has** (`resume`), instead of blending the held crop into a plan that has run on. The blend cost a push of four
  times the difference in speed over its 1.5 s, at that very moment (0.70 with the new rule; 0.56 now; the live crop
  as set for Sunday has 0.72 there).

Not proven, and what the plugin has to do:

- Nothing of this has turned a real head. The loop's head is the test's simulation; gear play, the real head's
  answer time and Wi-Fi are as that simulation has them.
- The plugin has to call `ext("shot-leads", "1")` for a setting of its own, and should say in the session log when
  the head is led. Switching it starts the picture afresh (one cut of the crop).
- Tilt is not led. The servo's numbers were chosen with the Lively feel only.
- The made-up movements, held back or not, are of one kind (eased moves on a swaying stand, a picture 13 degrees
  wide). The recordings are the other kind, and there the gain is the smaller one above.
- One run in many, with the automatic calibration answering at an unlucky moment (its solver is on a thread of its
  own), had the person leave the picture on a violent swing in a close shot before the safety net was in. With the
  net, and the law no longer reset when the lead ends, no run has lost them; the loop test checks that they are
  followed all the way, also when the crop stops being asked for in mid-walk (`smooth-shot-handover`).

## Quicker only while it is likely a step (the aim of a 0.10 s delay): does not hold with the checks as they are

Asked: settings that are quicker only while another part of the tracker says that the person is setting off and not
leaning (`sure()`), the released ones otherwise, with every check unchanged and passing.

**With the checks as they are there is no room for it.** The planner already takes such word (it lets go of `stand`,
takes all of the person's speed and expects it to last), and that is exactly as far as the existing check on a
wrongly told lean allows: its hardest push is 0.298 against a limit of 0.30. Letting the word also take away the dead
zone at the start of a move (`told_dead`, new, off) is what makes it quicker, and fails that check at once:

| `told_dead` | wrongly told lean: hardest push (limit 0.30) |
|---|---|
| 0 (as it is) | 0.298 |
| 0.25 | 0.307 |
| 0.5 | 0.325 |
| 1 | 0.400 |

It is the same softness limit that stopped the quicker settings for everybody (`stand` 0.045, `guess_dead` 0.028): a
picture that starts sooner is going faster when a lean turns back, and brakes harder.

What the word would bring if that one limit were given up, on the five held-out services in the simulator, news
0.05 s old, with a stand-in for the detector at the quality measured in `docs/FORESIGHT.md` (7 of 10 goes told 0.06 s
after they show, with the way; 1 lean in 10 told wrongly; nothing said otherwise; leans counted from 3 % of the
width: that is 5.6 right and 0.3 wrong calls a minute):

| | lag all / small | begun after | off | hard / min | push | out-and-back / min | moving while they stand |
|---|---|---|---|---|---|---|---|
| no word | 0.58 / 0.54 | 0.57 | 3.8 | 1.2 | 8.4 | 3.4 | 17 % |
| word, as the planner takes it today (passes every check) | 0.57 / 0.53 | 0.51 | 3.3 | 1.6 | 8.6 | 4.4 | 20 % |
| ... and the dead zone goes too (`told_dead` 1; fails the check above) | 0.53 / 0.49 | 0.48 | 3.2 | 1.9 | 9.1 | 4.4 | 19 % |
| the same with 9 of 10 goes told and 1 lean in 20 | 0.52 / 0.47 | 0.42 | 3.1 | 2.5 | 9.5 | 4.6 | 19 % |
| every go told, no lean ever (the most such word can bring) | 0.50 / 0.45 | 0.37 | 2.9 | 3.0 | 10.0 | 4.7 | 19 % |

- Within the checks: the word as it is taken today brings 0.01 s on the lag measure, 0.06 s on when the picture has
  begun, and half a percent of centring, and costs one more out-and-back move a minute and more motion while they
  stand. The 0.02 s that are wanted are not in it.
- Outside them: with `told_dead` 1 the lag for small moves is 0.05 s less, at 0.7 more hard pushes a minute and the
  same extra out-and-back moves. A better detector helps less than one would hope: even one that is never wrong
  ends at 0.09 s less, because it speaks 0.06 s after the move shows.
- These lags are this simulator's (its readings are rougher than the real ones); the 0.12 s on the real picture is
  another measure. The differences between the rows are what to read.

`tools/shot-lab/shotsim.cpp` has the stand-in (`sure=2 sure_hit=0.7 sure_false=0.1 sure_lead=-0.06 sure_dir=1`).

## The live settings as set for Sunday (2 January)

**Changed after this was written:** `margin_plan` 0.78 (here 0.93), `hard_price` 0.5 (0.6), `land_fade` 0.45 s (0.4).
In the real picture of 31 December (the wall in the recording plus the crop's path, three stretches of 25 s) the
settings below gave 16 hard pushes and an rms push of 11.2, where the camera alone had 21 and 16.2: the crop ran to
the end of its room and then had to copy the motor's hard start. With the change it is 10 and 9.9, and the person is
as well centred (6.3 % off against 6.2). On the judge: off 3.4 %, lag 0.48 / 0.48, hard 0.9 a minute, push 7.0,
out-and-back 4.3. The plugin's loop test and this branch's checks pass with it. The tables below are of the settings
before the change; `set=as-set` gives the changed ones.

**The live settings now pass the plugin's loop test** (`tests/test-x70-v2.cpp`, "smooth-shot", on the plugin's
branch: the real law, a simulated head, a lean, a step, a walk of half a picture, a walk with the head's reports
missing, Release), **all eleven conditions, and all of this branch's own checks. They centre better than the
"with-them" settings of 1 January and pay for it with more out-and-back moves, more motion while the person stands
and a little more push. Several conditions are met by a hair.**

That test showed what the logs had not: in a long walk "with-them" left the person further off than the camera alone
(9.4 % against 6.4 %), and after the head's reports had dropped out the picture sat on the far side of the camera
from them for seconds. What changed in `shot_settings::live()`:

- **Never behind the camera** (`not_behind`): a picture that looks to the far side of the camera's middle from the
  person is drawn back to the camera's middle. The crop can then not show them further off than no crop would, apart
  from a moment.
- **In a real walk the picture is not slower than the motor** (`walk`, after they have gone 15 % of the width one
  way), and the plan takes the motor to keep following them instead of stopping (`cam_follows`).
- **It closes what it is behind while it moves** (`close_s`) **and goes on to them when they stop** (`land_s`,
  `land_fade` 0.4 s), only after a real walk or step (half a second and a tenth of the width one way), not after a
  lean.
- More of the room in the plan (`margin_plan` 0.93) and a higher price on hard pushes (`hard_price` 0.6).
- When nobody is followed any more the crop now comes all the way back to the middle (it used to stall within a
  few hundredths of it).
- The soft start on word that they are going (`sure`, not used by the plugin yet) is gentler (`go_speed` 0.09), so
  that a wrong word costs less.

The loop test (off the middle in % of the width; the camera alone in brackets):

| | "with-them" | as set | wanted |
|---|---|---|---|
| a walk of half a picture, then standing | 9.4 (6.4) | 5.4 (6.4) | under 0.85 of the camera's: 0.83 |
| ... at the worst | 19.3 (18.1) | 15.5 (18.1) | under 0.9: 0.85 |
| a step | 4.3 (4.3) | 2.7 (4.3) | under 0.9: 0.64 |
| a lean and back | 1.4 (2.6) | 1.3 (2.6) | |
| all of it | 6.1 (4.7) | 3.9 (4.7) | under 0.85: 0.83 |
| sets off after them | 0.33 s (0.60) | 0.35 s | under 0.36 |
| hardest push: lean, step, walk | 0.37 | 0.32 | under 0.35 |
| a walk with the head's reports missing | 9.7 (6.5) | 7.8 (6.5) | (only its push is checked) |

The real logs and the simulator (columns as in "Centring" below):

| | off | >12 % | after a stop | lag all / small | begun after | hard | standing | moves | push | back |
|---|---|---|---|---|---|---|---|---|---|---|
| late 31 Dec (tuning), news 0.06: camera alone | 4.65 | 6.1 | 5.2 | 0.95 / 0.95 | 1.38 | 3.8 | 10 %, 0.66 / 1.94 | 7 | 5.7 | 1.1 |
| ... "with-them" | 3.26 | 3.6 | 5.7 | 0.34 / 0.38 | 0.43 | 0.9 | 9 %, 0.50 / 1.14 | 12 | 6.0 | 1.7 |
| ... **as set** | 2.75 | 2.5 | 4.2 | 0.38 / 0.42 | 0.40 | 1.5 | 10 %, 0.60 / 1.49 | 12 | 7.0 | 2.2 |
| 31 Dec (the judge), news as logged: camera alone | 5.11 | 6.1 | 7.5 | 0.96 / 0.93 | 1.52 | 3.2 | 20 %, 1.05 / 3.42 | 12 | 6.9 | 2.2 |
| ... "with-them" | 3.75 | 2.5 | 7.8 | 0.44 / 0.43 | 0.50 | 0.7 | 17 %, 0.79 / 2.06 | 21 | 6.5 | 3.1 |
| ... **as set** | 3.34 | 1.3 | 4.6 | 0.51 / 0.48 | 0.50 | 1.0 | 21 %, 1.06 / 3.10 | 21 | 7.3 | 4.4 |
| ... as set, news 0.06 | 3.26 | 1.1 | 5.0 | 0.41 / 0.41 | 0.43 | 1.4 | 20 %, 0.94 / 2.69 | 21 | 7.4 | 4.5 |
| 27 Dec: "with-them" | 5.71 | 13.1 | 4.2 | 0.47 / 0.44 | 0.47 | 5.9 | 21 %, 1.41 / 3.39 | 27 | 11.7 | 2.9 |
| ... **as set** | 4.79 | 9.6 | 2.7 | 0.50 / 0.47 | 0.47 | 4.8 | 26 %, 1.59 / 4.23 | 28 | 11.8 | 3.9 |
| the simulator, held out, news 0.12: motor alone | 5.2 | 9.2 | | 0.88 / 0.88 | | 3.8 | 21 %, 1.14 / 3.27 | 13 | 9.1 | 2.6 |
| ... "with-them" | 4.7 | 7.2 | | 0.59 / 0.56 | | 1.5 | 15 %, 0.85 / 1.98 | 17 | 8.3 | 2.9 |
| ... **as set** | 3.8 | 3.9 | | 0.63 / 0.60 | | 1.3 | 18 %, 1.06 / 2.83 | 17 | 9.0 | 3.4 |

What it costs against "with-them", plainly:

- **Out-and-back moves:** 4.4 a minute against 3.1 on the judge (the camera alone 2.2), 2.2 against 1.7 on the
  tuning log. Going on to the person only after a real walk, and riding the motor's speed only after 15 % of the
  width, brought this down from 6.9 and 7.2 for the first versions; it did not bring it to where it was.
- **Motion while they stand:** as much as the camera alone has (21 % of the time on the judge, drift 1.06 / 3.10 %
  of the width a second), where "with-them" had less (17 %, 0.79 / 2.06).
- **Push:** rms 7.3 against 6.5 on the judge, a little above the camera alone (6.9); hard pushes 1.0 a minute against
  0.7 (the camera alone 3.2), still none while they stand.
- **The lag measure** is 0.04 to 0.07 s higher. The start of a move is not later (begun after 0.50 s on the judge in
  both, 0.40 against 0.43 on the tuning log); what the measure counts is the picture's travel after they stop.
- Late travel on the judge 23 against 12 (the camera alone 31).

What is met only just, and what is not:

- The loop test's lag is 0.350 s and the limit 0.36: one frame. A higher price on hard pushes (0.7) makes it 0.367.
- This branch's check "wrong word on a lean: softly" is at 0.296 of 0.30, and needed the gentler `go_speed`.
- The loop's "all of it" 0.833 and walk 0.832 against 0.85. With `land_fade` 0.35 instead of 0.4 both fail.
- So softness (hardest push under 0.35), lag (under 0.36) and centring in a walk (under 0.85 of the camera's) can
  just be had together here, with nothing to spare. If one has to give, I would give the lag: it is one frame of a
  measure that counts following through as lateness.
- **Not met, and not asked by a condition:** in the walk with the head's reports missing the picture is still further
  off than the camera alone (7.8 % against 6.5 %, at the worst 26.0 against 23.8). While the reports are missing
  the crop is held, on purpose; it is not set against a guess of where the head points.
- The aims of the message before (over 12 % off under 1 %, walking error down by a third) are not met on the logs:
  over 12 % off is 2.5 % on the tuning log (1.3 on the judge); walking error 5.7 from 6.3.

`tools/shot-lab/candidates.json` has "as-set" (nothing changed), "with-them" (1 January), "waits", "lands",
"lands-fully" and "looks-ahead" for clips: `tools/shot-lab/real.py <log> set=<name> path=crop.csv`.

The sections below are the account of 1 January and of the "with-them" settings; their tables are of those settings.

## Verdict, 1 January: the live crop, nothing held back

**With no delay at all, the crop takes the lateness down by half and keeps the softness: on the real logs the picture
sets off 0.45 s after the person instead of 0.9 s (0.55 s in the simulator, which gives the readings more jitter),
late travel goes down by 40 to 60 %, there are fewer hard pushes than with the motor alone and none while they stand.
With the fresher news of a follower on the programme picture it is 0.31 to 0.37 s. The aim "under 0.3 s for small
moves, as soft as today's Lively" is not reached with today's news and only just touched with news that is not old;
centring stays short of the spring's.**

What was changed for that: the live settings now put a price on the picture's speed differing from the person's own
(`with_him`), so the picture goes *with* them from the start of a move instead of waiting until they have left a
still zone. While they stand or sway the same price holds the picture back. Their readings are smoothed only as long
as their own measured jitter asks for (`speed_noise`), so steady news is used as fresh as it comes and rough news
does not make the picture restless.

### Centring: why the crop's room is not used up (added 1 January, late)

The plugin session found that on longer walks the picture rides behind the person and leaves the crop's room unused.
That is so, and I looked for a fault. There is one small one; the rest is two things the room is needed for. **With
nothing else allowed to get worse, centring cannot be improved by more than about 0.15 % of the width. Beyond that
every tenth is paid in out-and-back moves and motion while they stand, and the far end of that road is the spring.
At that point the settings were left unchanged and the new behaviours were options; the plugin's loop test then
decided for some of them, see the section above.**

Where the mean of 3.26 % comes from (the late part of 31 December, 61 minutes followed, news 0.06 s old; this is the
tuning log, `service-2026-12-31-late`): while they move (26 % of the time) they are 5.7 % off and that makes 1.50 of
the 3.26; in the first 0.7 s after they stop 0.69; 0.7 to 2 s after 0.48; 2 to 5 s after 0.35; standing longer than
that (35 % of the time) they are 0.7 % off, 0.24. So as much is lost after a walk as in it.

1. **In a walk the room goes to the motor's late, hard start.** One of the long walks named (evening clock 9611),
   traced with the picture asked for their whole speed: they set off at 28 % of the width a second; the picture
   starts 0.2 s later; the motor stands for a full second and then goes from nothing to 27 % a second in 0.4 s. By
   then the picture has used its room and is nearly standing at the margin (1.4 % a second); it takes the motor's
   start softly, and while it does the motor runs under it and the room is given back (7.4 % to 3.1 % in half a
   second; with the settings as they are 6.4 % to nothing in a second). From there the motor catches up at 25 % a second while they
   walk at 18: to win the room back the picture would have to go faster than the motor, half again as fast as they
   do. A picture that kept its room through this would copy the motor's start, which is the hard push the crop is
   there to take out. (With 8 % of room used at once and with no regard for smoothness, walking error could be 2.5 %
   instead of 6.3 %, and the time beyond 12 % off 1.4 % instead of 3.6 %: "under 1 %" is out of reach on this log for
   any crop.)
   *The fault:* beyond the head's newest report the plan took the camera to slow down and stop within a third of a
   second, also in a steady walk, and braked the picture for a wall that was not coming. `cam_follows` 1 takes the
   motor to keep following them; `walk` 1 asks the picture, once they have kept going, for at least the motor's own
   speed their way (candidate "rides"). Going at their whole speed as soon as they have kept going was tried first
   and is wrong: the motor has not started yet, the picture runs into the margin and stops (1.5 to 3.8 hard pushes a
   minute instead of 0.9).
2. **After a stop the picture waits, on purpose.** The motor arrives a second later and leaves them about 4 % off (its
   own comfort zone); the picture stands meanwhile, and they stay 4 to 6 % off until the slow drift has closed it.
   Going on to them instead (`land_s`, `land_fade`: the picture keeps what it has of its own speed, fading, and
   arrives on them; candidate "lands") centres them, and is a move after they have stopped. When they step back, as
   people do, it has to come back too.

The curve, on the tuning log (news 0.06 s). "After a stop" = off-centre 1.5 s after they have stopped, if they still
stand. "Begun after" = from the start of a move from standing until the picture moves (52 such moves, median):

| | off | >12 % | walking | after a stop | lag all / small | begun after | hard | standing | moves | push | back |
|---|---|---|---|---|---|---|---|---|---|---|---|
| the camera alone | 4.65 | 6.1 | 7.6 | 5.2 | 0.95 / 0.95 | 1.38 | 3.8 | 10 %, 0.66 / 1.94 | 7 | 5.7 | 1.1 |
| **as it is ("with-them")** | 3.26 | 3.6 | 6.3 | 5.7 | 0.34 / 0.38 | 0.43 | 0.9 | 9 %, 0.50 / 1.14 | 12 | 6.0 | 1.7 |
| rides | 3.12 | 3.3 | 6.1 | 5.5 | 0.35 / 0.38 | 0.42 | 0.9 | 9 %, 0.53 / 1.16 | 12 | 6.2 | 2.0 |
| rides and closes (`close_s` 2) | 3.07 | 3.1 | 6.0 | 5.3 | 0.35 / 0.38 | 0.42 | 1.1 | 9 %, 0.52 / 1.12 | 13 | 6.4 | 2.1 |
| ... and lands, fading over 0.25 s | 2.88 | 3.0 | 5.9 | 4.7 | 0.37 / 0.41 | 0.40 | 1.1 | 11 %, 0.60 / 1.50 | 12 | 6.6 | 2.5 |
| ... over 0.5 s ("lands") | 2.72 | 2.9 | 5.8 | 3.8 | 0.39 / 0.43 | 0.40 | 1.2 | 14 %, 0.69 / 1.89 | 12 | 6.6 | 3.0 |
| ... over 1 s | 2.57 | 2.9 | 5.9 | 2.4 | 0.41 / 0.45 | 0.40 | 1.4 | 16 %, 0.80 / 2.33 | 12 | 6.6 | 3.5 |
| ... over 2 s ("lands-fully") | 2.50 | 2.9 | 5.9 | 1.7 | 0.43 / 0.46 | 0.38 | 1.6 | 18 %, 0.88 / 2.65 | 11 | 6.7 | 3.7 |

The judge (31 December, the first part; not tuned on, only reported; news as logged, 0.13 s):

| | off | >12 % | walking | after a stop | lag all / small | begun after | hard | standing | moves | push | back |
|---|---|---|---|---|---|---|---|---|---|---|---|
| the camera alone | 5.11 | 6.1 | 5.8 | 7.5 | 0.96 / 0.93 | 1.52 | 3.2 | 20 %, 1.05 / 3.42 | 12 | 6.9 | 2.2 |
| **as it is ("with-them")** | 3.75 | 2.5 | 4.8 | 7.8 | 0.44 / 0.43 | 0.50 | 0.7 | 17 %, 0.79 / 2.06 | 21 | 6.5 | 3.1 |
| rides | 3.53 | 2.3 | 4.7 | 7.3 | 0.44 / 0.44 | 0.50 | 0.7 | 18 %, 0.87 / 2.33 | 22 | 6.9 | 4.6 |
| lands | 3.18 | 2.0 | 4.6 | 5.1 | 0.51 / 0.51 | 0.47 | 1.6 | 29 %, 1.29 / 3.51 | 20 | 7.6 | 6.9 |
| lands-fully | 3.01 | 2.0 | 4.8 | 1.9 | 0.54 / 0.54 | 0.47 | 2.1 | 37 %, 1.72 / 4.60 | 19 | 8.0 | 9.0 |

(With news 0.06 s old the same rows read 3.71 / 3.49 / 3.11 / 2.92 % off and 0.37 / 0.38 / 0.44 / 0.48 s for small
moves.) The simulator, held out, news 0.12 s: off 4.7 / 4.2 / 3.5 / 3.3, out-and-back 2.9 / 3.8 / 5.2 / 6.1 a minute,
moving while they stand 15 / 16 / 26 / 32 % of the time, late travel 26 / 30 / 43 / 54.

- The start of a move does not change in any of them (0.40 to 0.43 s on the tuning log). What the lag measure loses
  with landing (0.38 to 0.43 s) is the picture's travel after they have stopped, which it counts as late.
- The walks themselves gain little in every variant (6.3 to 5.8): see 1. above.
- On the judge, where they move about more, landing is expensive: 6.9 out-and-back moves a minute against 3.1, moving
  29 % of the time they stand against 17 %. Landing fully is the spring again (the spring there: 2.6 % off, 42 %,
  10.5 a minute).
- Also tried on the tuning log, and no better: closing faster while they walk (up to their whole speed on top:
  3.0 % off, hard pushes 1.5); more of the room in the plan (`margin_plan` 0.85: 2.6 % with landing, hard pushes
  1.7); a slow drift towards them whenever they stand (0.8 to 1 % of the width a second: 3.05 to 3.09 % off, and
  nothing after a stop); the plan looking a whole second beyond the head's reports (fewer hard pushes, 0.4 a minute,
  and no use of the room at all); a motor that starts sooner or pulls harder under the crop (the simulator: no change).
- A search of all of these with "nothing worse than now" as conditions was stopped after 64 candidates: none met the
  conditions with less than 3.68 % off on its first half hour, where the settings as they are give 3.68.

**What I would do:** leave it as it is, and let the eye decide between "with-them" and "lands" on a clip
(`tools/shot-lab/real.py <log> set=lands path=crop.csv`). If a picture that arrives on the person is liked in spite of
the extra moves, "lands" with a fade of a quarter to half a second is the place on the curve to take. Not "rides" by
itself: it buys 0.2 % for 1.5 more out-and-back moves a minute on the judge.

**The hard pushes of 27 December** (5.9 a minute with the crop, 14.9 for the camera alone; `tools/shot-lab/hard.py`):
1.5 a minute go the way the person is going at more than 8 % of the width a second (they move fast that day, up to
40 % a second); 1.5 are at moments when their recorded place moves more than 1.2 % of the width between two frames;
1.5 have the crop at its margin; 0.5 are the camera jolting with the crop already out; 0.4 fall while they stand by
the looser count used here (the picture still moving with the motor's catch-up after a walk); 0.5 other. Ours are the
ones at the margin, and they belong to that day's lazier motor, which left the person more than 12 % off a seventh
of the time. Less of the room in the plan (`margin_plan` 0.6) takes few of them out (1.2 a minute at the margin, 5.6
in all). The plan looking a whole second beyond the head's reports instead of half (`cam_guess` 1, candidate
"looks-ahead") takes most hard pushes out: 2.0 a minute in all on 27 December, 0.1 on the judge (from 0.7), push 5.6
(from 6.5). Its price is the room it then keeps free: on the judge 3.9 % off instead of 3.7 and 3.3 % of the time
beyond 12 % instead of 2.5, with the same lag for small moves; on 27 December 0.07 s more lag. Centring was asked
for first, so the settings stay; it is the softer choice if that is wanted.

**News that is now fresher, now older.** The age of the news switching between 0.05 and 0.14 s for two seconds at a
time shows no bump: on made-up movement the picture stands through it while the person stands (push 0.002
widths/s2), a walk is as soft as with steady news (hardest push 0.18 against 0.17), nothing turns back (a check in
`./test-x70-shot live`); on the held-out recordings a switch every 10 s leaves every measure where it is with
steady news 0.05 s old.

### The numbers

Columns: **lag** = how long after the person's speed the picture's speed comes (where the two go together best), all
moves / small moves (under 12 % of the width) by themselves, seconds. **off** = mean distance from the middle, % of the
width; **>12 %** = share of the time further off than that. **late** = picture travel beyond their own, % of the width a
minute. **hard** = pushes over 0.35 widths/s2 a minute, split: the way they are going + against it + while they
stand. **standing** = while they stand: share of the time the picture moves faster than 1 % of the width a second,
and how fast it drifts (mean / 90th percentile, % of the width a second). **moves** = picture moves begun a minute.
**push** = rms acceleration, % of the width/s2. **back** = out-and-back moves a minute. Smaller is better everywhere.

The real service of 31 December (16 minutes followed, today's Lively motor as it really moved; never used in any
search, but looked at while designs were compared, see "Not proven"; `tools/shot-lab/real.py`):

| | lag | off | >12 % | late | hard | standing | moves | push | back |
|---|---|---|---|---|---|---|---|---|---|
| the camera alone | 0.96 / 0.93 | 5.1 | 6.1 | 31 | 3.2 = 2.0 + 1.1 + 0.2 | 20 %, 1.05 / 3.42 | 12 | 6.9 | 2.2 |
| the spring, news 0.12 s old | 0.58 / 0.60 | 2.6 | 1.3 | 60 | 6.3 = 3.9 + 2.3 + 0.2 | 42 %, 2.01 / 5.24 | 20 | 10.6 | 10.5 |
| the spring, news 0.05 | 0.53 / 0.53 | 2.4 | 0.9 | 53 | 7.2 = 4.3 + 2.7 + 0.1 | 41 %, 1.86 / 4.85 | 21 | 10.9 | 10.3 |
| the spring, news 0.00 | 0.47 / 0.48 | 2.3 | 0.6 | 47 | 7.5 = 4.4 + 3.0 + 0.1 | 40 %, 1.76 / 4.55 | 21 | 11.1 | 10.3 |
| **the planner, news as logged (0.13)** | **0.44 / 0.43** | 3.7 | 2.5 | 12 | 0.7 = 0.5 + 0.2 + 0.0 | 17 %, 0.79 / 2.05 | 21 | 6.5 | 3.1 |
| **the planner, news 0.06** | **0.34 / 0.37** | 3.7 | 2.3 | 9 | 0.7 = 0.6 + 0.2 + 0.0 | 16 %, 0.71 / 1.84 | 21 | 6.4 | 3.1 |
| **the planner, news 0.01** | **0.31 / 0.31** | 3.7 | 2.2 | 7 | 0.7 = 0.5 + 0.2 + 0.0 | 15 %, 0.66 / 1.70 | 21 | 6.4 | 3.1 |
| the planner, room 5 % | 0.43 / 0.43 | 3.9 | 3.0 | 10 | 0.3 = 0.1 + 0.2 + 0.0 | 16 %, 0.74 / 1.96 | 20 | 5.4 | 2.4 |
| the earlier live settings ("waits") | 0.69 / 0.63 | 4.1 | 3.4 | 22 | 0.1 = 0.0 + 0.1 + 0.0 | 18 %, 1.01 / 3.04 | 12 | 5.4 | 2.4 |

The service of 27 December (22 minutes, an older and lazier motor setting, the crop often at its margin):

| | lag | off | >12 % | late | hard | standing | moves | push | back |
|---|---|---|---|---|---|---|---|---|---|
| the camera alone | 0.86 / 0.93 | 6.5 | 14.7 | 92 | 14.9 = 7.0 + 7.1 + 0.7 | 8 %, 1.28 / 0.02 | 7 | 17.4 | 1.1 |
| the spring, news 0.12 | 0.62 / 0.59 | 3.8 | 6.6 | 85 | 11.5 = 6.3 + 5.0 + 0.1 | 36 %, 2.09 / 6.23 | 21 | 14.3 | 7.6 |
| the spring, news 0.00 | 0.55 / 0.48 | 3.4 | 4.9 | 75 | 14.4 = 7.2 + 7.2 + 0.0 | 34 %, 1.83 / 5.30 | 21 | 15.5 | 7.6 |
| the planner, news as logged | 0.47 / 0.44 | 5.7 | 13.1 | 56 | 5.9 = 3.5 + 2.4 + 0.0 | 21 %, 1.41 / 3.39 | 27 | 11.6 | 2.9 |
| the planner, news 0.06 | 0.40 / 0.37 | 5.6 | 12.6 | 52 | 5.7 = 3.4 + 2.3 + 0.0 | 20 %, 1.31 / 3.02 | 27 | 11.4 | 2.9 |
| the planner, news 0.01 | 0.34 / 0.31 | 5.6 | 12.2 | 48 | 5.5 = 3.4 + 2.0 + 0.0 | 19 %, 1.25 / 2.82 | 26 | 11.4 | 2.9 |
| the earlier live settings ("waits") | 0.79 / 0.90 | 6.0 | 13.5 | 64 | 1.0 = 0.4 + 0.6 + 0.0 | 17 %, 1.45 / 3.33 | 14 | 9.3 | 2.2 |

The simulator (the released Lively law and a simulated head on movement recordings of five services the search has
not seen; readings 30 a second with more jitter than the real logs show; room 8 %):

| | lag | off | >12 % | late | hard | standing | moves | push | back |
|---|---|---|---|---|---|---|---|---|---|
| Lively motor alone | 0.88 / 0.88 | 5.2 | 9.2 | 48 | 3.8 = 2.0 + 1.6 + 0.2 | 21 %, 1.14 / 3.27 | 13 | 9.1 | 2.6 |
| the spring, news 0.12 | 0.63 / 0.65 | 2.9 | 1.8 | 47 | 1.3 = 0.7 + 0.6 + 0.0 | 36 %, 1.53 / 4.21 | 16 | 8.2 | 6.0 |
| the spring, news 0.05 | 0.57 / 0.58 | 2.7 | 1.5 | 43 | 1.9 = 0.9 + 1.0 + 0.0 | 34 %, 1.42 / 3.83 | 16 | 8.6 | 5.9 |
| the spring, news 0.00 | 0.54 / 0.53 | 2.6 | 1.5 | 40 | 2.5 = 1.0 + 1.5 + 0.0 | 33 %, 1.35 / 3.55 | 16 | 8.8 | 6.0 |
| **the planner, news 0.12** | **0.59 / 0.56** | 4.7 | 7.2 | 26 | 1.5 = 1.0 + 0.4 + 0.0 | 15 %, 0.85 / 1.98 | 17 | 8.3 | 2.9 |
| **the planner, news 0.05** | **0.54 / 0.50** | 4.7 | 6.9 | 21 | 1.3 = 1.0 + 0.3 + 0.0 | 15 %, 0.79 / 1.87 | 18 | 8.0 | 2.8 |
| the planner, news 0.02 | 0.51 / 0.47 | 4.7 | 6.7 | 19 | 1.3 = 0.9 + 0.3 + 0.0 | 15 %, 0.76 / 1.83 | 18 | 7.9 | 2.8 |
| **the planner, news 0.00** | **0.48 / 0.45** | 4.7 | 6.7 | 18 | 1.3 = 0.9 + 0.3 + 0.0 | 14 %, 0.75 / 1.79 | 18 | 7.9 | 2.7 |
| the earlier live settings ("waits") | 0.75 / 0.70 | 4.8 | 7.1 | 34 | 0.2 | 14 %, 0.95 / 2.19 | 11 | 6.8 | 2.1 |
| (yardstick: the shot held back 2 s) | 0.40 / 0.20 | 3.3 | 2.1 | 16 | 0.1 | 10 %, 0.66 / 1.07 | 8 | 5.0 | 2.1 |

("The spring" is `tools/live_spring.cpp` on the plugin's branch with `4 4 .02 .1 0 .08`, on the same traces.)

### What it says

- **Lateness.** Half of it is gone with the news as it is today, two thirds with news that is not old. On the real
  service the picture's speed follows the person's by 0.43 s instead of 0.93 s; with news 0.06 s old 0.34 to 0.37 s,
  with 0.01 s 0.31 s. Every 0.05 s of fresher news is worth about 0.05 s: the follower on the programme picture pays
  in full.
- **Why not under 0.3 s.** This measure is the gap between the middle of their move and the middle of the picture's.
  A step of a tenth of the width taken with pushes under 0.3 widths/s2 lasts 1.3 s; their own step lasts 0.7 s. Even a
  picture that starts at the same instant then comes 0.3 s "late". So "as soft as Lively" and "under 0.3 s" meet only
  when the picture starts with them, which needs news that is not old, or word ahead (below). Anything quicker is a
  harder push. (Followed as tightly as the 0.12 s old news allows: 0.43 s for small moves, with 14 hard pushes a
  minute.)
- **Softness.** Softer than the motor alone on every log: rms push 6.5 against 6.9 on 31 December, 11.6 against 17.4
  on 27 December, 8.3 against 9.1 in the simulator. Hard pushes 0.7 a minute against 3.2, and the ones left go the way
  the person goes (0.5 of the 0.7). None while they stand, on any log.
- **While they stand.** The picture moves faster than 1 % of the width a second for 15 to 17 % of that time (the
  motor alone 20 %, the spring 36 to 42 %), and drifts at 0.8 % of the width a second on average, 2.0 at the 90th
  percentile (the motor alone 1.05 / 3.4, the spring 2.0 / 5.2). In the made-up sway of 2.5 % either side the picture's
  top speed is 1.1 % of the width a second.
- **Centring.** Better than the motor alone (3.7 against 5.1 on 31 December; more than 12 % off 2.5 % of the time
  against 6.1 %), short of the spring (2.6). The spring buys that with a picture that is never at rest: twice the
  standing motion, three times the out-and-back moves, late travel 60 against 12, and on the real logs harder pushes
  than the motor. Pulling the planner harder to the middle was tried in four ways (a stronger pull outside the still
  zone, one only beyond 6 or 8 % off, more of their speed, a longer ride): on the tuning recordings, getting from 4.0
  to 3.5 % off doubled the hard pushes (2.9 to 6.1 a minute) and made the picture push harder than the motor alone
  (11.2 against 10.0). Left where it is.
- **The spring and the planner.** The spring never waits and never rests; the earlier planner rested and waited. This
  one goes with them like the spring (lag 0.43 against 0.60 s, because it takes their speed and not only their
  distance) and rests like the planner.

### Where it is worse than the motor alone

- More moves: 17 to 21 begun a minute against 12 to 13. They are soft ones, and they are the price of setting off
  sooner: a move begun on the first sign is sometimes for a lean.
- A few more out-and-back moves on the real logs: 3.1 a minute against 2.2 (31 December), 2.9 against 1.1
  (27 December). The simulator: 2.9 against 2.6.
- If the outgoing frames are believed to be **earlier** than they were, the motor's own starts show in the picture as
  pushes: 30 ms wrong brings 3.0 hard pushes a minute, 50 ms 4.7 (exact: 1.7). Believed later is harmless. If in
  doubt, take the programme picture to be a little later than measured.
- If losses are reported with `lost()` for gaps of half a second, the picture is more restless (29 moves a minute,
  standing motion 20 %): for gaps that short it is better not to report them.

### Using it

```cpp
x70::shot_planner pan(x70::shot_settings::for_hold(0));        // = shot_settings::live()
x70::shot_planner tilt(x70::shot_settings::tilt_for_hold(0));  // = shot_settings::live_tilt()
pan.him(t, deg, conf);   pan.lost(t);   pan.camera(t, deg);    // as before, each with the moment it is of
float offset = pan.at(t, width_deg);                           // for the frame going out, with the time it shows
```

Nothing is assumed about how old the news is: the planner takes it from the times it is given (the newest reading
against the frame asked for) and plans from there on a guess of where the person goes. Fresher news needs no
setting; it just arrives. With the stream held back 0.75 s or more (`for_hold(2)`, the released settings) the output
is the same as the released planner's, byte for byte.

Optional, `pan.sure(t, p, dir)`: word from another part of the tracker on whether the person is setting off for
good (p = 1), only leaning (p = 0) or unknown (0.5, the same as no word), and which way (dir +1 / -1, 0 unknown).
Word that comes before their place shows the move starts the picture very softly at once; the full move follows
their place as always.

Cost: 18 microseconds a frame for one axis with the feeding, 0.2 % of one core for both axes at 60 frames a second.
No memory is asked for while it runs (the live checks count it).

### Would word that they are going pay? (the `sure` input)

Held out, news 0.12 s old; the word made from the truth: during each of their moves, "goes" if it takes them 6 % or
more and does not bring them back within 1.5 s, "a lean" otherwise.

| word | lag small | off | >12 % | late | hard | push |
|---|---|---|---|---|---|---|
| none | 0.56 | 4.7 | 7.2 | 26 | 1.5 | 8.3 |
| always right, with the way, 0.3 s before their place shows it | **0.35** | 3.6 | 3.9 | 28 | 1.3 | 7.5 |
| always right, with the way, 0.15 s before | 0.44 | 3.5 | 3.9 | 34 | 1.4 | 7.6 |
| right 9 times in 10, with the way, 0.3 s before | 0.46 | 3.8 | 4.8 | 28 | 1.2 | 7.5 |
| right 8 times in 10, with the way, 0.3 s before | 0.53 | 4.2 | 5.8 | 27 | 1.2 | 7.8 |
| always right, no way given (early or not) | 0.54 | 4.3 | 5.5 | 26 | 1.7 | 8.4 |
| right 8 times in 10, no way given | 0.56 | 4.6 | 6.6 | 26 | 1.5 | 8.3 |

It pays only if it comes early, says which way, and is right about nine times in ten: always right, it takes the
small-move lag from 0.56 to 0.35 s (news that is not old at all: 0.45 s). Right 8 times in 10 it brings a little
centring and nothing for the lateness. Without the way it cannot start the picture, it can only keep it from going after leans.

### Live under stress (the simulator, held out, news 0.12 s old unless said)

| | lag | off | >12 % | late | hard | standing | moves | push | back |
|---|---|---|---|---|---|---|---|---|---|
| as above | 0.59 / 0.56 | 4.7 | 7.2 | 26 | 1.5 = 1.0 + 0.4 + 0.0 | 15 %, 0.85 / 1.98 | 17 | 8.3 | 2.9 |
| the news 0.20 s old | 0.67 / 0.63 | 4.7 | 7.7 | 32 | 1.9 = 1.3 + 0.6 + 0.0 | 16 %, 0.96 / 2.26 | 17 | 8.9 | 2.9 |
| the news 0.1 s older for a second every 10 s | 0.60 / 0.57 | 4.7 | 7.3 | 26 | 1.5 = 1.0 + 0.4 + 0.0 | 15 %, 0.87 / 2.01 | 17 | 8.4 | 2.9 |
| twice the jitter | 0.64 / 0.61 | 4.8 | 7.5 | 29 | 1.3 = 0.8 + 0.5 + 0.0 | 15 %, 0.89 / 2.01 | 15 | 8.3 | 2.7 |
| 17 readings a second | 0.60 / 0.56 | 4.7 | 7.2 | 26 | 2.0 = 1.5 + 0.5 + 0.0 | 16 %, 0.88 / 2.13 | 20 | 8.5 | 3.0 |
| 17 readings a second, twice the jitter | 0.65 / 0.63 | 4.8 | 7.6 | 29 | 1.6 = 1.1 + 0.5 + 0.0 | 16 %, 0.92 / 2.19 | 17 | 8.4 | 2.8 |
| 9 readings a second | 0.62 / 0.59 | 4.6 | 7.2 | 29 | 1.9 = 1.4 + 0.5 + 0.0 | 16 %, 0.92 / 2.21 | 19 | 8.6 | 2.9 |
| the head's reports missing 0.5 s every 20 s | 0.60 / 0.56 | 4.7 | 7.2 | 26 | 1.6 = 1.1 + 0.5 + 0.0 | 16 %, 0.88 / 2.06 | 18 | 8.4 | 3.0 |
| no news of the person 0.5 s every 20 s, not told | 0.60 / 0.56 | 4.7 | 7.2 | 26 | 1.4 = 1.0 + 0.4 + 0.1 | 15 %, 0.86 / 2.00 | 17 | 8.3 | 2.9 |
| ... told (`lost()`) | 0.55 / 0.51 | 4.5 | 7.1 | 23 | 2.5 = 1.7 + 0.7 + 0.1 | 20 %, 0.93 / 2.30 | 29 | 8.6 | 3.3 |
| frames believed 50 ms earlier than they were | 0.54 / 0.53 | 4.7 | 6.6 | 26 | 4.7 = 1.8 + 2.9 + 0.1 | 15 %, 0.79 / 1.83 | 20 | 9.8 | 3.0 |
| ... 30 ms earlier | 0.57 / 0.53 | 4.7 | 6.8 | 25 | 3.0 = 1.3 + 1.7 + 0.1 | 15 %, 0.80 / 1.87 | 19 | 9.4 | 3.0 |
| ... exact | 0.57 / 0.55 | 4.7 | 7.1 | 25 | 1.7 = 1.1 + 0.5 + 0.0 | 15 %, 0.83 / 1.93 | 18 | 8.7 | 2.8 |
| ... 30 ms later | 0.60 / 0.56 | 4.7 | 7.4 | 25 | 1.4 = 1.0 + 0.4 + 0.0 | 16 %, 0.86 / 2.00 | 17 | 8.1 | 2.8 |
| ... 50 ms later | 0.61 / 0.57 | 4.8 | 7.7 | 26 | 1.3 = 0.9 + 0.4 + 0.0 | 16 %, 0.89 / 2.09 | 17 | 7.8 | 2.8 |
| room 5 % | 0.64 / 0.58 | 4.9 | 8.4 | 26 | 0.9 = 0.5 + 0.3 + 0.0 | 16 %, 0.89 / 2.17 | 17 | 7.3 | 2.7 |
| room 6 % | 0.61 / 0.57 | 4.9 | 8.0 | 26 | 1.0 = 0.7 + 0.3 + 0.0 | 16 %, 0.87 / 2.09 | 17 | 7.7 | 2.8 |
| room 10 % | 0.58 / 0.55 | 4.6 | 6.5 | 26 | 2.0 = 1.5 + 0.5 + 0.0 | 15 %, 0.84 / 1.91 | 17 | 8.8 | 3.0 |

The real logs have readings about 15 a second (31 December) and 27 a second (27 December) with about half the jitter
the simulator gives them; the planner measures the jitter as the readings come and smooths accordingly. A fixed,
longer smoothing made the real picture a tenth of a second later for nothing (0.53 against 0.43 s), and none at all
made it restless on rough news.

### The motor under it, and the room

The simulator, held out, the motor alone / with the live crop:

| | lag small | off | >12 % | late | hard | push |
|---|---|---|---|---|---|---|
| Lively as released | 0.88 / 0.56 | 5.2 / 4.7 | 9.2 / 7.2 | 48 / 26 | 3.8 / 1.5 | 9.1 / 8.3 |
| Lively, `hand_ff` 0.1 | - / 0.55 | - / 4.7 | - / 7.4 | - / 24 | - / 1.3 | - / 8.2 |
| Normal | 0.96 / 0.58 | 5.3 / 4.6 | 9.2 / 7.0 | 67 / 30 | 10.9 / 2.0 | 12.7 / 8.6 |
| Calm | 1.04 / 0.58 | 5.8 / 4.8 | 11.6 / 8.3 | 63 / 29 | 9.4 / 1.9 | 11.2 / 8.7 |
| Lively, `hand_ff` 0.1, room 5 % | - / 0.56 | - / 5.0 | - / 8.7 | - / 23 | - / 0.6 | - / 7.1 |
| Calm, room 5 % | - / 0.62 | - / 5.1 | - / 9.4 | - / 34 | - / 1.7 | - / 8.3 |

- **Keep Lively as released.** A calmer motor does not make the live picture calmer (the crop already takes the
  motor's pushes out); it only lets the person get further off, and the picture sets off a little later.
- **5 % of room is enough.** Against 8 % it costs 0.2 of centring and a point of the time beyond 12 %, and the picture
  is softer (hard pushes 0.3 against 0.7 on the real service, push 5.4 against 6.5).
- `hand_ff` 0.1 instead of 0.4 is the one change in the law that helps a little in every case (late travel 26 to 24,
  with 5 % room hard pushes 0.6); not needed.

### A clip for the eye

`tools/shot-lab/real.py <service.csv> set=with-them path=crop.csv` writes the crop's path for a service log: for every
outgoing frame (60 a second, the stretches the person was followed) the moment it shows on the log's clock and the
crop's offset from the middle of the camera's picture, in degrees and as a share of the outgoing width.
`set=as-set` is what `live()` gives now, `set=with-them` the settings of 1 January; `set=waits` the earlier live
settings, which wait until the person has left the still zone (later, fewest moves, softest); `set=lands` and
`set=lands-fully` the first pictures that went on to the person when they stop (see "Centring" above);
`set=looks-ahead` the softer one. With the camera alone these are the pictures to compare.

### Other live designs tried

- The earlier live settings ("waits", above): softest and latest.
- No plan at all: the picture's speed is the person's own speed, let through by where they are in a still zone, eased
  and limited in push. Centres best (2.4 to 3.2 % off on the tuning recordings) and pushes harder than the motor alone
  (9 to 11), with two to five out-and-back moves a minute. Dropped.
- "Taken to be walking": the further the person has got from the picture's middle, the longer their speed is expected
  to last. Better centred, hard pushes back. Taken out.
- A fixed smoothing of three reading intervals: calm on rough news, a tenth of a second later on the real logs.
  Replaced by the smoothing that follows the measured jitter.
- A second search with that smoothing and the made-up checks as conditions moved towards calm and not towards
  earliness (lag unchanged within 0.01 s); stopped, settings kept.

### Tests

`tests/test-x70-shot.cpp` has a set of checks for the stream not held back, on made-up movement: the picture sets
off soon after the person on a quick step and on a walk, sooner with news that is not old and almost with them when
told ahead; softly; hardly goes after a lean; drifts so slowly in a sway that nobody sees it; never turns back;
found again without a jump; the head's reports lost; a cut; the frames' clock 30 ms off; news now 0.05 s old, now
0.14 s; old and rough news; the margin; tilt; smoothness; no memory; cost.

```
./test-x70-shot               # the released checks, held back 2 s: all pass, unchanged
./test-x70-shot live          # not held: every check passes
./test-x70-shot live motor    # the crop left in the middle: 9 of them fail
```

On the made-up quick step (a tenth of the width in 0.7 s) the picture has begun 0.45 s after the person (the motor
alone 0.75 s; told 0.3 s ahead 0.15 s) and its speed comes 0.42 s after theirs (the motor alone 0.65 s; with news
that is not old 0.28 s).

### Not proven

- No live crop has been looked at. All of this is the simulator's picture and the tracker's logs.
- The real-log replay takes the tracker's own estimate of the person's place as the news and as the truth: lateness
  inside that estimate is not in these numbers.
- "News 0.06 / 0.01" on the real logs means the same readings handed over earlier. A follower on the programme
  picture may be rougher or steadier than today's; the planner adapts its smoothing, the numbers may move.
- The `sure` input was tried with word made from the truth only. Nothing produces such word yet.
- Tilt live is as before (its own settings, not "with them"), checked on made-up nods, bows and sitting down only.
- The settings were searched on one service (and the same movement in a wider shot) and judged on five others and on
  two real logs.
- **The 31 December log is not a clean judge.** It was never in a search, and no number was tuned on it. But I looked
  at it while choosing: the "with them" settings were picked as the direction after I had seen their result on it
  beside the earlier ones, and it was this log that showed a fixed smoothing to cost a tenth of a second, which is
  why the smoothing now follows the measured jitter (its one number, `speed_noise`, was then set by the made-up
  checks). What came after that, the centring work above, used the late part of that evening for choosing and this
  log only for the table.
- The spring's rows were made with the first version of `tools/live_spring.cpp` on my traces of 60 rows a second, of
  which it read every second one: 30 readings a second, as in the corrected tool, but without its later filter.

`tools/shot-lab/` has the tools all this was made with (no recordings).

Everything below describes the planner with the stream held back, as first searched for one second ahead. It is kept
as the yardstick only. (The release took the planner with one set of pan settings searched for two seconds ahead; the
four balances `pan(0..3)` described below are not in it.)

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
