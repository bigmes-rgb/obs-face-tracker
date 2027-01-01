# X70 tracking: what was built after the audit

29 Nov 2026. This implements the design in `docs/AUDIT.md` (Sections 7 and 8) across both repositories. Everything below was tested offline:

- the operator law and estimator in closed loop against the 28 Nov footage;
- the calibration on rendered pictures with known answers;
- the camera link against a pretend head;
- the plugin's whole X70 path end to end, with a simulated head, picture and presenter.

It first ran on the church PC and the real head on 29 Nov (12:04 to 12:15). What that showed, and what was changed, is in the next section.

## First test on the real head (29 Nov 2026)

From the head's diagnostics, the session log and the OBS log of that test.

**Worked as designed:**

- protocol 2: 13,014 commands, no safety stops;
- the link: 7 ms median round trip;
- the status messages to the phone pages: 462 received;
- the Calibrate button: 99.94 % fit;
- following during walks: within about 1 degree.

Scored from the session log (`tools/score_recording.py`, which now reads session logs too), the 1.7 minutes the head was the tracker's:

| | Result | Pass |
| --- | --- | --- |
| Share of the camera's travel while he moves | 85 % | ≥ 50 % |
| Camera moving while he stands | 4.1 % | ≤ 6 % |
| Lag | 0.50 s | ≤ 0.85 s |
| Reversals per minute | 2.3 | ≤ 2 |
| Worst off-centre (99th percentile) | 45 % | ≤ 20 % |
| Tilt moves per minute | 6.9 | ≤ 1 |

The three misses come from these faults (now fixed; each has a test that reproduces it and failed before the fix):

| What happened | Why | Fix | Test |
| --- | --- | --- | --- |
| At 12:11:51 the camera ran 6 degrees left after nothing ("he moves left at 1.73 body heights/s"), then froze with him 44 % off for 4 s | The detector merged two people into one box (760 px wide instead of 300). The follower moved onto it, and the position estimate took the 2-degree step as a walk at 6.6 degrees a second. When the box came back to him he was far off on the other side, and "never swing back while following" held the camera still. | The estimate now rejects a step he cannot have made (beyond four times its own uncertainty, at least a quarter of his height). The step must hold for 0.3 s before the estimate starts again there, standing still, so it is never read as a speed. While following, the camera still never swings back on a wobble. Once he is no longer walking that way and is far off on the other side, it goes back and finishes the move near the framing point. | "a box that jumps 2 degrees", "box snaps back after the camera chased it" |
| He drifted slowly sideways and got 35 % off before the camera moved | Too slow to count as walking, so only the "far off" rule caught it | Once he has left the comfort box and kept going the same way for 0.15 of his height (about 0.7 degrees), the camera follows. A single step stops just past the edge and is eased back slowly, as before. | "slow steady drift"; end to end (a slow single step out of the box) |
| Tilt climbed 6 degrees in 4 s (12:12:53) | The follower's box stuck at the top edge of the picture, so "his head" rose exactly as fast as the camera tilted up. Tilt also flickered between "at once" and "slowly" on the edge. | When the head point keeps moving with the camera for 0.7 s, tilt stops and waits until the head point is believable again, for at most 8 s. Entering and leaving "at once" now have a gap between them. | "head measurement stuck at the top edge", "step up" |
| The status said "Lost sight of him for a moment" 97 % of the time while following | Every moment between two detector looks counted as "coasting" | Coasting only after 0.6 s without a look | end to end |
| LOCK was pressed six times in three minutes (12:11 to 12:13), several times on the same person | LOCK did not change "Choosing the person": in Automatic the tracker may hand a lost lock to someone else after the wait | LOCK now switches "Choosing the person" to Manual and saves it, so a lock stays a lock | |
| A step that ended just outside the comfort box was eased back 5 s late | The "he stands outside the box" check used a position pushed forward by a speed that is mostly noise while he stands | That check now uses where he was measured, averaged over half a second | end to end (once the follower was really used in it) |

New in the OBS log:

- "X70: his position jumped ..." when the estimate starts again after a jump;
- "X70: tilt stops: ..." when the tilt guard acts;
- `position_jumps=` and `tilt_unsure=` at the end of X70-STATS2.

**OBS CPU was about 50 %, and one detection took 160 to 480 ms.** The hidden X70 capture ("Video Capture Device 2") runs at 1920x1080, 50 fps MJPEG. Setting it to 1280x720 at 30 fps should roughly halve the decoding and detection work without hurting the tracking.

## Overshoot (29 Nov, all four sessions)

The camera tended to overshoot.

**Where.** Searching the session logs for moves that swing back:
- **16:19:58, build 57:** the camera went 3.6° → 7.8° → 0.1° → 5.4° → 4.0° in 10 s, 19° of travel for a net 0.4°.
- **14:04–14:05, build 53:** 4 back-and-forths, up to 21 times the travel needed.

**Why: the calibration in use was wrong.**
- At 16:19: a video delay of 16 ms where the automatic checks a minute later measured 140–154 ms, and a picture of 8.75° where it was about 7.8°.
- At 14:04: a picture of 20° where the camera was zoomed to about 10°.
- The law simulator with these errors reproduces the behaviour: the 16 ms delay gives 1–2 swings and 150–180 % travel after a brisk step; the 20° width never settles.

**Why the delay was wrong: the camera link fell out of step.**

| Session | Link in step (round trip about 7 ms) | After a late reply (round trip about 1 ms) |
| --- | --- | --- |
| 12:17 | until 13:06 | from 13:07 |
| 13:11 | until 13:19; the delay measured 146–160 ms | from 13:20 until OBS closed at 16:16; the delay measured 0–20 ms, 15 times |
| 16:17 (fresh start) | throughout; the delay measured 140–154 ms | n/a |

How the link falls out of step:
1. When a reply comes after the plugin has stopped waiting (700 ms), it stays in the connection.
2. Every later answer is then read one request late. Each further late reply adds another step.
3. The head's clock in the angle reports is fitted to the earliest-arriving answers. Once all of them are late, every angle is stamped late by that much: about 150 ms on 29 Nov.
4. The calibration then found a delay of 0 ms, the Calibrate button at 14:09 stored it, and the next session (with a healthy link) ran on it.

The "round trip" of 1 ms was the sign: the answer was already waiting when it was asked for. The 14:09 session rows show it too: the picture moved before the head said it did.

**Fixes:**

| Where | Fix | Test |
| --- | --- | --- |
| `libvisca-thread.cpp` (plugin: needs the installer) | Before every request, whatever is still waiting in the connection is read and thrown away, so every answer belongs to the request just sent. The OBS log says when that happened. | `test-x70-link late`: the pretend head answers two requests after the plugin stopped waiting. The old code ends with a "round trip" of 0.09 ms; the new one keeps a real 7 ms. |
| `x70-calibration` (tracking core) | A video delay below 50 ms (the camera, the capture card and OBS take at least two or three frames) is never taken. The button keeps the delay in use; the automatic calibration fits the width with the known delay. | `test-x70-calibration`: head angles 150 ms late give a fitted delay of 0 ms (as on 29 Nov); it is refused, and the width still comes out within 2 %. |
| `x70-v2` (tracking core) | A stored delay below 50 ms (the 16 ms now stored at the church) is treated as unknown and measured again. A measured delay is no longer thrown away while a different picture width waits for confirmation (at 16:20 a measured 140 ms was). Two answers within 8 % (was 5 %) count as the same width: zoomed in, they scatter by up to 5 %. | `test-x70-v2 stored-delay`: starting from the stored 16 ms, it is refused, measured again as 128 ms (true 120), and the delay in use never drops below 50 ms. |

**Not read in full:** the session log of 13:11 grew to 19.8 MB, over the 10 MB the Drive connector downloads. Its OBS log (the whole three hours) and its first hour were analysed.


## The preacher's real walking through the tracking (29 Nov stream, and a clip)

`tools/clip_sim.cpp` replays a presenter's real walk through build 59's estimator, law and a model of the head, with
the X70's real calibration (picture about 9.5 degrees wide, video delay 150 ms, follower on every frame).

**Where the walk comes from.** The plugin's own detector and body pose ran over the stream, and the background's shift
gave how far the on-air camera turned. So the walk is where he really went, whatever that camera did.

**Data:**
- `tests/data/sermon-2026-11-29-*.csv.gz`: the 29 Nov sermon, 54 min in one shot (stream 1:02:50-1:56:42).
  He walked 314 times: median 0.7 s, longest 2.7 s, across 0.9 of the picture's width.
- `tests/data/clip-2026-11-29-*.csv`: a 91 s clip sent the same evening. It is from another service (the preacher
  wears a different suit; it is not in the 29 Nov stream), so there are no logs for it.

**The stream does not show the X70 tracking.**
- From 1:02:50 to 1:56:42 the on-air shot has no cut and moved twice.
- In the same minutes the OBS log has more than 20 tracker follows (14:28-14:31).
- So the camera on air was not the one being tracked. Judging the X70 itself needs its own pictures: the plugin's
  "Record 5 minutes for analysis", or a recording of the hidden X70 feed.
- After 14:32 the tracker never moved the head again (tracker_secs 0 to the end): the X70 capture's settings were
  changed at 14:32:56 and no X70 status followed.

**The settings, over the 54 min (body pose; the box middle gives the same order):**

| Feel | Box | Lead room | Moves/min | Moves ending >5 % past him | Turn-backs/min | Off-centre, 99 % | >20 % off |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Calm | Medium | None | 3.96 | 11 % | 0.43 | 17 % | 0.4 % |
| Calm | Medium | A little | 4.11 | 17 % | 0.41 | 19 % | 0.9 % |
| **Calm** | **Large** | **None** | **2.16** | **7 %** | **0.13** | **19 %** | **0.8 %** |
| Calm | Large | A little | 2.03 | 18 % | 0.13 | 20 % | 1.1 % |
| Calm | custom 68 % | None | 0.74 | 5 % | 0.06 | 26 % | 9.1 % |
| Normal | Medium | None | 5.22 | 15 % | 0.67 | 16 % | 0.5 % |
| Normal | Medium | A little | 5.57 | 21 % | 0.71 | 16 % | 0.4 % |
| Normal | Large | None | 2.49 | 14 % | 0.28 | 18 % | 0.6 % |

- **Lead room adds overshoot in every combination.** The camera is already level with him when he stops (his walks
  are short), so it ends past him. On the 28 Nov footage it makes no real difference. The default is now "None".
- **Calm with the Large box is the calmest camera for this preacher:** half the moves of Medium, a third of the
  turn-backs, the fewest moves past him. But it leaves him further off-centre (below).
- **On the 28 Nov footage the Large box lets the presenter get up to 25 % off-centre** (Medium: 17 %). So feel and box
  stay a choice for the church, not a new default.
- **The custom 68 % box leaves him more than 20 % off-centre 9 % of the time.**

**Keeping him in the middle (the camera trailing him).** Measured over the same 54 min, build 59, no lead room:

| Setup | Starts after he walks | Off-centre while walking (mean / 90 %) | Left off-centre 1.5 s after he stops | Off-centre overall | Turn-backs/min |
| --- | --- | --- | --- | --- | --- |
| As at the church that day (Calm, custom 68 %, link out of step, delay 16 ms) | mostly not at all | 10 % / 23 % | 11 % | 9.3 % | 0.07 |
| Calm, Large | mostly not at all | 8 % / 17 % | 8 % | 6.4 % | 0.13 |
| **Calm, Medium** | **0.75 s** | **7 % / 15 %** | **5 %** | **4.6 %** | **0.43** |
| Normal, Medium | 0.60 s | 7 % / 15 % | 4 % | 4.1 % | 0.67 |

- **The custom 68 % box doubled how far off-centre he was.** He walks in short steps (median 0.7 s) that rarely
  leave such a box, so the camera seldom moved with him and left him where he stopped.
- **The rest is reacting, not the law.** An ideal reacting system (40 ms video path, no time to confirm a walk, a
  head three times faster) gets 5-6 % / 10-11 % while he walks, with twice the turn-backs: a 0.7 s step is mostly
  over before any reaction. An operator beats this by seeing the step coming (weight shift, a turn of the shoulders
  or head), which needs the X70's own pictures of him to learn.
- **Two law changes were tried and not kept.**
  - Follow as soon as he walks 0.15-0.35 body heights, wherever he is, and finish each move centred: no better
    while walking, 1.5-2 times the moves and 2-3 times the turn-backs.
  - Creep to the middle once he has stood 2 s: 1 % closer on average, with the camera drifting 17-26 % of the time
    he stands.
- **For keeping him in the middle, the Medium box.** The release notes recommend Calm, Medium, no lead room.

**What would close the gap: seeing the step coming.** The same 54 min, Normal, Medium, with the detector given
foresight (`CLIP_FORESIGHT`):

| Foresight | Camera starts after he does | Off-centre while walking (mean / 90 %) | Turn-backs/min |
| --- | --- | --- | --- |
| none (today) | 0.60 s | 7 % / 15 % | 0.67 |
| 0.2 s | 0.43 s | 6 % / 12 % | 0.69 |
| 0.4 s | 0.19 s | 5 % / 9 % | 0.63 |
| 0.6 s | 0.03 s | 3 % / 7 % | 0.69 |

- Foresight halves the worst trailing and adds no movement.
- The body prepares a step about 0.3-0.5 s before the heel leaves the floor (anticipatory postural adjustments).
- In this stream the upper body gives no early cue: hips and shoulders show a walk at the same time as today's
  detection (about 0.4 s after it starts). The legs, where the cue is, are under the stream's banner or behind the
  pulpit.
- So the next step needs pictures with the feet in them (the X70's own feed, or a fixed wide camera's clean feed)
  of several people walking. A step predictor trained on them can label itself from what each person did next.
- Predicting where he stops from the smooth-walk speed curve was also tried. It was worse than keeping his present
  speed, which the estimator already does.

**Waist-level shots (the goal), simulated on the same 54 min.** Picture 4.8 degrees wide instead of 9.5; the
detector's box covers head to waist. Normal feel, Medium box:

| | Starts after he walks | Off-centre while walking (mean / 90 %) | Out of the picture | Turn-backs/min |
| --- | --- | --- | --- | --- |
| Full body, today | 0.60 s | 7 % / 15 % | 0 | 0.67 |
| Waist level, today | 0.52 s | 12 % / 24 % | 0.4 % (about 15 s an hour) | 2.9 |
| Waist level, 0.4 s foresight | 0.12 s | 8 % / 14 % | 0.2 % | 2.7 |
| Waist level, 0.4 s foresight, head limits in real degrees | 0.10 s | 6 % / 11 % | 0.15 % | 2.7 |

- **Every decision now scales with the picture or with the box.** The head's acceleration and top speed are shares of
  the picture width, so zoomed in to waist level the head is half as agile in real terms while he walks just as
  fast. The walk thresholds are in body heights taken from the box, which at waist level is half his height, so
  sways and gestures start moves.
- **Judging his size as a whole person** (not the box) calms the camera (turn-backs 2.9 -> 1.8/min) but lets him get
  further off-centre before it follows (15 % while walking).
- **So waist level needs:** foresight (a view with his feet: the fixed wide camera), decisions in real units (head
  limits in degrees, his size from something the zoom does not cut, such as his shoulders or the wide camera), and
  the wide camera to know where he is when he steps out of the tight picture. The remaining chasing of gestures in
  a tight shot is what a step predictor (step or sway?) and an operator-style smoother learned from human
  operators are for.
- `clip_sim`: `CLIP_CAM_HFOV` (the camera's picture width), `CLIP_BODY` (the share of him the box covers), and
  "out of the picture" (more than 40 % of the width off the middle).

**A predictive planner (model predictive control), prototype in `tools/clip_sim.cpp` (`CLIP_MPC`).**
- Every frame it tries 49 head speeds, rolls the head's own motion profile forward 1.2 s, and keeps the speed whose
  path frames him best. His path comes from his speed, fading over tau (0.4 s: his walks are short), so the camera
  plans to arrive where he will stop.
- Costs: little inside the tolerance zone, a lot outside it, a small cost for starting to move and for changing
  speed (so a sway is not worth a move). Tilt, the head limits and the lost-him cases stay with the law.
- The same family of methods plans the camera in drone cinematography (Nägeli et al. 2017, CineMPC 2024).

| Normal, Medium (tau 0.4 s, start 0.006, centre 0.3) | Off-centre overall | While walking (mean / 90 %) | Out of the picture | Turn-backs/min |
| --- | --- | --- | --- | --- |
| Full body, law | 4.1 % | 7 % / 15 % | 0 | 0.67 |
| Full body, planner | 3.8 % | 7 % / 13 % | 0 | 0.72 |
| Knee level (6.5 degrees, box head to knees), law | 4.9 % | 10 % / 20 % | 0.12 % | 1.71 |
| Knee level, planner | 4.0 % | 9 % / 17 % | 0.05 % | 1.38 |
| Knee level, planner, 0.3 s foresight | 3.4 % | 6 % / 11 % | 0.03 % | 1.38 |

- At the same number of moves the planner keeps him better framed (full body, small box: 2.5 % overall at 8.9
  moves/min against the law's 3.3 % at 8.4).
- **A step's first sign in the upper body.** Averaged over his 210 walks, 0.4-0.2 s before a walk the shoulders
  move back slightly (-1 to -3 px of 640) while the hips lead them (+1 to +2 px): the lean into a step. But while he
  stands the same measure varies by 3.3 px, so in this 640x360 stream it cannot tell a single step from a sway. In
  the X70's own 1920x1080 picture at knee level he is 3-4 times larger and the knees show the stepping leg: to be
  tested on its recordings.

**Independent audit (1 Dec) and the fixes that followed.** An auditor given the code and the data (not these notes)
ran the plugin's estimator, law and profile on the 54 min sermon and the 28 Nov footage. Confirmed here and fixed:
- **Following aimed level with him** (`gap = e + lead`): the camera learns he stopped only a reaction time later
  (the picture's age, `t_off`, the lookahead), so at his speed it ran past him by that much. Now it trails by that
  reaction time (at most 0.45 s; not when catching up with someone far off, whose move still ends on him).
  Sermon, Normal, Medium: moves ending more than 5 % past him 15 % -> 7 %, turn-backs 0.67 -> 0.56 a minute, worst
  while walking 15 % -> 13 %; knee level 4.9 % -> 4.3 % overall, 20 % -> 18 %, turn-backs 1.71 -> 1.28;
  28 Nov footage: camera moving while he stands 4.0 % -> 2.2 %, reversals 0.4 -> 0.2 a minute.
- **The braking cap on the catch-up trim never acted** (`kp * gap` stays under `sqrt(2 * 0.7 * decel * gap)` for any
  gap under about one picture width). The trailing above does its job.
- **Coasting:** after 0.5 s without a picture the estimate held his place but kept reporting his speed until it
  expired, and the feed-forward turned the camera past him. Now the speed reported is 0 once the place is held.
  Audit's test (0.25 W/s walk, he stops in a 1.2-1.4 s gap): 18-20 % past him and a swing back -> never past him,
  4.7 % short, no swing back. Gaps up to 0.5 s (slow detector looks) are as before.
- **The Predictive feel is off the Feel list** until it is rebuilt: its planner and the rules took turns (the planner
  lost track of the speed the rules sent), reversals cost nothing, its speed-change cost was too small, its roll-
  forward assumed the head was not accelerating, and it crept while he stood. The two fixes above give the rules
  the gains Predictive had. A stored "predictive" still works.

Found and not fixed yet (next):
- **Tilt runs on the pan's limits**: the head has one profile for both axes, so tilt corrections start and stop
  about 3x harder than the law's tilt limits (`x70-v2.cpp`, `x70_head.ino`). Needs separate limits per axis in the
  protocol (plugin and head).
- **A turn-back can restart from hold** with no walk-grace guard (97 command blips under 0.25 s in 54 min). A guard
  tried by the auditor needs tuning (it raised the 28 Nov 99th-percentile off-centre to 21 %).
- **Zoomed in, the thresholds shrink**: v_on, disp, drift and the estimator's noise are in box heights, which a
  knee-level box cuts to 0.75 of him. A size reference that zooming does not change (shoulders or stature from the
  pose, or stage distance) and a minimum comfort width in degrees.
- **Steps against walks**: for his short steps the camera moves after the step is over (95 % of a walk's travel
  after he stops). Not following steps that stay inside the box, one eased settle move after a step that leaves
  it, and following only sustained walks cut multi-surge moves 12 % -> 1 % and reversals about 60 % in the
  auditor's prototype, for about 1 point more off-centre until foresight comes.
- **Gestures through the follower** (its box between detector looks) may move the camera; the X70's own recordings
  will tell.
- The head is not told to take up the gear play quickly on a reversal; reframes start and stop abruptly for their
  speed; the estimator's speed noise depends on the frame rate.

**Research (1 Dec): keeping him centred in a tight shot.** No reactive tracker (homemade or commercial) can stay with
a 0.7 s step: seeing it and getting the head to his speed takes longer than the step. The route the evidence
supports is a hybrid: the head for the big moves, and a digital crop of a slightly wider picture for the fine
centring, on program video delayed by up to 0.5 s so the crop knows where he goes before the viewer sees it
(Disney's hybrid robotic/virtual camera, Microsoft iCam2). Simulated on the sermon at knee level (head 1.3x wider,
crop 6.5 degrees): worst off-centre while walking 20 % -> about 7 % with a simple look-ahead crop, but with too many
small corrections (about 8 a minute) for now; it needs a planner that holds still and then moves once per step. On
the 1080p feed a 1.3x crop is slightly soft; a 4K source would not be.

**The Predictive feel (in the plugin, now off the list).** The planner above, built into the framing law (`law_settings.predictive`,
`feel_predictive`; Feel "Predictive (new)" in OBS and on the phone page).
- **The rules still decide when the camera moves.** That keeps their proven guards: a sway, a box that jumps onto
  someone else, the noise of slow detector looks. The planner decides how: the speed, and where the move ends.
  It runs until it has brought the camera to rest itself; when it would stop before the rules have finished a
  move, the rules finish it. A slow reframe of someone standing, and the turn after him when he is lost at the
  edge, stay the rules'.
- **Measured on the 54 min sermon, Normal against Predictive:**

| | Off-centre overall | While walking (mean / 90 %) | Out of the picture | Turn-backs/min |
| --- | --- | --- | --- | --- |
| Full body, Medium, Normal | 4.1 % | 7 % / 15 % | 0 | 0.67 |
| Full body, Medium, Predictive | 3.8 % | 7 % / 13 % | 0 | 0.84 |
| Knee level, Medium, Normal | 4.9 % | 10 % / 20 % | 0.12 % | 1.71 |
| Knee level, Medium, Predictive | 4.3 % | 9 % / 18 % | 0.07 % | 1.28 |

- **28 Nov footage:** lag 0.77 s (Normal 0.81), worst off-centre 16.9 % (17.4 %), reversals 0.4/min (0.4).
- **Tests:** the scenarios run with Predictive too, under the looser limits Calm, Lively and the Large box get (it
  comes to rest about 1 s after he stops, against Normal's 0.8 s: it brakes more smoothly). The end-to-end test
  runs a "predictive" mode. Its single step at 62 s now checks the rule whichever way the step falls (outside the
  box: eased back; inside: still), because Predictive ends the walk before it better centred and the same step stays
  inside the box.
- **Tried and not kept:** finer slow speeds (the camera crept and hunted: 23-30 checks failed); a cost on where a
  move ends (the camera kept creeping after he stopped); letting the planner start moves itself (it chased a box
  that jumped onto someone else and reversed on slow, noisy looks).
- The interface to the tracking core is unchanged, so "Update tracking now" brings the planner; the option in the
  Feel list needs the new installer (or the phone page).

**What is left, with Calm, Large and no lead room.** 4 moves in 54 min end more than 10 % past him:
- 2 are him walking out and stepping back.
- 2 are the detector jumping about 150 px in 0.2 s, at stream 1:24:48 and 1:53:24.
- None is the law.

**The 91 s clip.** At 1:23 he held an arm far out and the detector box widened by about 120 px. The body pose (on by
default) keeps that out of the tracking; a look without the pose falls back to the box middle.

**A brake on the whole follow command was tried and not kept** (never more speed than can be stopped before his last
measured place). With lead room the camera is level with him when he stops, and no brake helps then.

The simulator gained two inputs for this, both off by default:
- `report_stale`: head angles arriving late, as with the camera link out of step.
- `stage_path.meas`: where the detector puts him, when that is not his body.
## Updating the tracking while OBS runs

OBS cannot unload or reload a plugin while it runs. I checked libobs at 30.0, 32.0 and master:
- there is no call to unregister a source type;
- every filter keeps its own copy of the plugin's callbacks;
- even at shutdown the plugin's library is never closed.

I found no community project that does it either. So the plugin now does what OBS itself does for Lua script sources: fixed callbacks, with the code behind them swappable.

- **Two parts.**
  - The plugin is a fixed shell: the OBS filter, the detector, the follower and the dock.
  - Everything that decides how the camera moves is the *tracking core*: the presenter tracker, the stage estimator, the operator law, the calibration, the status words and the telemetry.
  - The shell has a core built in. `src/x70-brain.hpp` is the fixed interface between the two.
- **"Update tracking now"** in the Face Tracker dock:
  1. It asks GitHub for the newest release of this repository.
  2. It downloads that release's core for this computer (`x70-brain-<build>-windows-x64-abi<N>.dll` or `...-macos-universal-abi<N>.dylib`) with the system's curl, run without a shell.
  3. It checks the file against the SHA-256 checksum GitHub publishes for it.
  4. It switches to the new core. The download lands in OBS's plugin settings folder (`plugin_config/face-tracker/brains`).
- **The switch** (`src/x70-brain-host.cpp`):
  - Each filter switches at the start of its next video tick, on OBS's video thread. That is also where the detector results, the follower and the X70 tick come in. Calls from the dock, the LOCK button and the settings take the filter's lock, and so does the switch.
  - The new core is handed the settings and the calibration in use, the session folder, and a LOCK on wherever the presenter was. In the end-to-end test it locked on him again 0.07 s after the switch.
  - A switched-out core stays loaded until OBS quits, so nothing can be left pointing into freed code. That costs a few MB per update.
- **At OBS start** the newest core already downloaded is used, if it is newer than the plugin's own, and if OBS closed cleanly the last time it ran with it. Before a downloaded build N is loaded, a file `running-N` is written in the `brains` folder; a clean close of OBS removes it. If it is still there at the next start (OBS crashed, or was ended from Task Manager), that start uses the plugin's own core and the update line says why. "Check for updates" does not go back to that build by itself; Update tracking tries it again on purpose; while OBS is live, the check and the question before that switch both say that OBS did not close cleanly with that build (the question's default answer is No). (By hand: delete the `x70-brain-*` files in that folder and restart OBS.)
- **Both builds show wherever the update line shows** (dock, X70 Head window): "Plugin build 100 · tracking build 102 (downloaded)". The plugin build is the installer's (camera link, detector, dock, windows); after a switch the line says those still need the installer. The OBS log has "[face-tracker] plugin build M" at start.
- **While OBS streams or records**, the dock's "Check for updates" only says what is available (the button then reads "Update tracking"), and every switch of the tracking asks first, in the dock and in the X70 Head window. A stalled download ends within about 15 s, so closing OBS during one does not hang.
- Tested in CI by `tests/test-x70-update.cpp` (the update path, with a stand-in curl that answers as GitHub does) and by a second start of the end-to-end test after a run that never closed.
- **What needs the full installer.** A release whose core no longer fits the plugin has another `X70_BRAIN_ABI`. The dock then says so, and that release needs the installer and an OBS restart. The same goes for changes to the shell itself (the dock, the detector, the follower). Changes to the tracking itself, like every fix from the two tests on 29 Nov, can be loaded live. The interface is guarded:
  - `tools/brain_abi.py` (in CI) fails when the interface headers change without a decision about `X70_BRAIN_ABI`.
  - The end-to-end test runs the whole two minutes through the plugin's side of the interface. It switches to another build at 75 s, while tracking, and checks that the camera keeps him, the calibration is kept and the session log goes on in a second file. It also checks that at start the newest downloaded core is taken and one of another interface is not.
- **Interface 2 (Dec 2026).** The full telemetry added two calls to the interface: `note()` (the shell tells the core what a person or OBS did: LOCK, pause, settings changes, recording start / stop / new file) and `ext()` (spare, for later additions without another interface change). Cores of interface 1 cannot be used by this shell, nor the other way round, so this release needs the installer once.
- **Interface 3 (27 Dec 2026).** Nothing changed in size, but what the plugin's shell hands over did: the body points now come in the right order, and the clothing colours are counted another way. An older plugin with this core would aim about 3 % of the picture's width beside the presenter, so it is told to use the installer.
- **Each session log names the tracking build** that wrote it (`# X70 session log, plugin 0.9.1, tracking build 57`).

## Mac

The Mac build (universal, Apple silicon and Intel) runs in CI again, and each release carries `FaceTracker-X70-for-OBS-33-macOS.pkg` next to the Windows installer, and the Mac tracking core for "Update tracking now". It is not signed by Apple. If macOS refuses to open it: System Settings, Privacy & Security, Open Anyway.

## Second test (29 Nov 2026, afternoon, build 53, streaming)

A phone video of the dock, the session log and the OBS log, one hour.

| What happened | Why | Fix |
| --- | --- | --- |
| The dock flipped between "On him" and "Lost sight of him for a moment" about twice a second (1,009 times in the hour; the presenter state changed on almost every second row of the session log) | While OBS streamed, a detector look took 0.37 s on average, up to 0.86 s. "Lost sight" was timed from his last sighting, so just before each slow look came back it passed 0.6 s. It also passed the 1 s "lost him" mark 30 times, and that holds the camera. | `presenter-tracker`: judged by the looks, not the clock. Coasting only when two looks in a row missed him; lost when they have missed him for a second. A new end-to-end mode, `slow-looks` (a look every 0.5 s, taking 0.45 s), reproduces it: before, "lost sight" showed 70 % of the minute and the dock changed 240 times; now 0 % and 6 times. |
| The card also hopped between "Following", "Coming to rest" and "On him" within fractions of a second | Each state was shown the moment it began | The dock and the phone pages change at most once a second between ordinary states. Problems (red) and what the operator did (joystick, preset, pause, Calibrate, filter off) show at once. |
| For about 50 minutes the tracker believed the picture was 20 degrees wide while the camera was zoomed in to about 5-10 degrees | A re-check at 13:27 measured the new width with a 99.97 % fit. It was thrown away because that movement could not tell the video delay, which wandered to the edge of the range searched. | When a movement cannot tell the delay, the automatic calibration fits the width with the delay it already knows. |

**Not explained yet.** The video delay measured 150-160 ms at 13:16 (four tries) and 0-20 ms after 14:09 (the button and two automatic tries), with the capture settings unchanged. One of them is wrong. A delay of 0 ms is not possible for a USB capture. The session log, at 10 rows a second, is too coarse to tell which. The next flight recording will tell.

**Load.** OBS rendered at 1920x1080, 60 fps, and streamed with QuickSync on the i7-7700's graphics. It missed 15-20 % of its frames for rendering lag, against under 0.1 % in the morning test without streaming. The hidden X70 capture was still 1920x1080, 50 fps, MJPEG: setting it to 1280x720 at 30 fps cuts its decoding by about two thirds.

## In one paragraph

The camera now works the way broadcast trackers do:

- **Stage angles.** The plugin knows where the preacher is in the head's own angles (the head reports its angle 40 times a second, timestamped), so the camera's own movement no longer pollutes his speed.
- **Explicit states.** A small operator decides what to do: stay still, follow, stop, or reframe slowly.
- **One profile.** The head runs one smooth speed-up/slow-down profile, the same code the plugin uses to predict it.
- **It calibrates itself.** From any ordinary movement (the joystick before the service, presets, its own tracking) it measures the camera's degrees per pixel, the video delay and the gear play, and keeps refining them. The button is still there for an immediate measurement.
- **Few settings.** Everything technical is measured or worked out. What is left is taste: feel, tilt, headroom, tolerance box, lead room, seats, who to follow.
- **Telemetry everywhere.** Every decision and every calibration is in the OBS log, with a statistics line each minute. A session log records 10 rows a second whenever OBS runs, ready for scoring.
- **Fallback.** With an older head or plugin, everything works exactly as before.

## Results (simulation driven by his real movements on the 28 Nov footage)

| | Before (build 40) | Now (Normal feel, Medium box) | Stage 3 pass condition |
| --- | --- | --- | --- |
| Share of the camera's travel while he moves | 24 % | **57 %** | ≥ 50 % |
| Camera moving while he stands | 25.9 % | **4.1 %** | ≤ 6 % |
| Lag from his movement to the camera's | 0.95 s | 0.81 s | ≤ 0.85 s (see below) |
| Back-and-forth (reversals per minute) | 11.1 | **0.5** | ≤ 2 |
| Worst off-centre (99th percentile) | 19.4 % | 17.4 % | ≤ 20 % |
| Tilt moves per minute | — | 0.3 | ≤ 1 |

**Feels:**

| Feel | Lag | Camera moving while he stands | Reversals per minute | Notes |
| --- | --- | --- | --- | --- |
| Calm | 0.94 s | 2.2 % | 0.1 | |
| Normal | 0.81 s | 4.1 % | 0.5 | |
| Lively | 0.63 s | 7.1 % | 0.7 | since 27 Dec 2026 the operator's hand, below; before: 0.51 s, 3.4 %, 0.5 |
| Large box | — | 2.4 % | 0.0 | ignores most single steps |

**Standard moves:**

- A walk across the stage: the camera reaches half his speed 0.73 s after he does, is at rest 0.27 s after he stops, and never swings back.
- A brisk step: at rest 0.75 s after he stops, ending 0.5 % from the framing point.
- A step that ends inside the comfort box: the camera does not move (0 out of 10 noise draws).
- Sway, gestures and nods: no movement at all.

**Lag pass condition changed from 0.7 s to 0.85 s.** The audit's sketch reached 0.65 s, but it also chased single steps that ended inside the box. Making the camera calm on those, as Sony's and Seervision's deadband trackers are, costs about 0.15 s of lag on this preacher, because most of his moves are single steps. "Lively" got 0.51 s that way until 27 Dec 2026.

**Lively: the operator's hand (27 Dec 2026).** The owner after a service: on small moves the camera "would move after the fact, in steps", and Lively "was just faster speed, still after the fact". What was asked for: with him as he moves, always centred, and so gentle that nobody feels the camera move.

- *Why the old rules cannot do it.* They decide first and move then. On a small move that is late, and quick once it goes. Deciding sooner does not help: in his first third of a second a lean and the start of a walk look alike. His speed, how far he is from where he stood, and hips against shoulders together tell them apart 60 to 74 times in 100 (hips against shoulders alone: a coin toss). A camera that set off early on such a guess was tried first and was worse than Normal: it swung out and back with the leans.
- *What it does instead.* Nothing is decided. The pan speed is one smooth motion from two pulls, eased twice: how far off centre he is (next to nothing near the middle, half at the edge of the Tolerance box, all of it beyond) and his own speed, taken on only as far as he has really left the place where he has been standing. When he is on his way back to the middle by himself, it lets him. Pursuit, catching up from far off and the first moments after he is found again are the rules of before.
- *Detector looks only* (no follower): he is seen later and less exactly, so it asks for 1.6 times less.

Simulated on his recorded movement from five services (17 pictures a second, 180 ms video delay, the real head's lag), a viewer's measures:

| | Off centre, mean | Camera travel that is not his own (mostly after the fact), % of the width a minute | Push, rms (%/s²) | Hard pushes a minute | He stands more than 8 % off, still camera |
| --- | --- | --- | --- | --- | --- |
| Normal | 5.3 % | 68 | 13.2 | 11.2 | 8.6 % |
| Lively before | 4.8 % | 72 | 14.7 | 11.8 | 5.6 % |
| Lively now | 5.2 % | 49 | 9.2 | 3.7 | 0.1 % |

In all eight cases tried (this one, 9 and 30 pictures a second, Wi-Fi gaps, delay wrong by ±50 ms, a noisier place, no follower) the last four columns beat both Normal and the Lively of before. A walk ends on him instead of 8 to 9 % past him. What it costs: he is more than 12 % off 9.3 % of the time (Normal 9.1, Lively before 7.1); the camera turns back 2.7 times a minute (2.3, 3.0); while he stands the camera drifts slowly (more than 1 % of the width a second) 25 % of the time against 12 %, and quick moves while he stands go from 5.4 to 3.8 %. **Not yet tried on the real head**, where very slow pans may show the motor's steps. Normal and Calm are unchanged.

**Stress cases** (all run in CI): video delay 60 or 160 ms; delay calibration wrong by ±30 ms; focal length wrong by ±10 %; detector only, without the follower; Wi-Fi stalls of 200 ms every 5 s; OBS at 60 fps. None shows back-and-forth above 1 per minute.

### End to end (the plugin's whole X70 path, `tests/test-x70-v2.cpp`)

A simulated head (protocol 2, its S-curve, 0.3° of gear play, reports 40 a second), a picture with 120 ms of video delay, and a presenter seen by the detector and the per-frame follower. Two minutes:

| Part | What happened | Result |
| --- | --- | --- |
| Joystick before the service | Calibrated itself 4.5 s after the first move; the delay and gear play were measured once the joystick had turned round | picture width within 0.6 %, delay 138 ms (true 120), gear play 0.28° (true 0.30) |
| One minute of him | Stood, walked right, stood, walked left, stood, one step out of the box | 89 % of the camera's travel while he moved; still while he swayed; at rest 1 s after each walk; the single step not chased, eased back to 4 % within 7 s; no back-and-forth; worst off-centre 12 % |
| Another camera on air while he walked | Held after 0.8° of turning | head travel 3.2° in 12 s (it was 15° before this check was rewritten) |
| Calibrate button | Scripted moves | width within 0.7 %, delay 130 ms, play 0.28° |
| Telemetry | Decision lines, X70-STATS2, session log | all present; session log 10 rows a second, 35 columns |

With the follower switched off (detector only) the safety checks pass (holds off air, no back-and-forth, keeps him), and the framing is looser by design: worst off-centre 29 %.

## What changed, by stage

| Stage | Done | Evidence |
| --- | --- | --- |
| 0. Settings | Head: automatic update off by default, and never while OBS is connected. Tracking "soft start" note recommends 0.2 s with the old plugin. | Code review; compiles |
| 1. Measurement | `tools/score_recording.py` scores a flight recording or a session log with the stream numbers. Recorder has new columns (head angle, presenter on the stage, operator state). `X70-STATS2` line each minute in the OBS log with the same numbers. CI runs the law, calibration, link and end-to-end tests on every push. | Tests in `tests/`; workflow `.github/workflows/x70-tests.yml` |
| 2. Stage coordinates and physical units | Head protocol 2: speeds in degrees per second, angle report with the head's clock, combined "speeds + report" exchange 40 a second, profile limits set by the plugin, 0.6 s deadman. Plugin: stage estimator in degrees; clock alignment; no Kp in dB, no OBS-fps dependence, no gain learning on this path. **Self-calibration** from ordinary movement, plus the button. **Gear play compensated**: the lens angle is the motor's angle through the measured play. Zoom changes measured while panning and corrected. | Link test against the pretend head: 40 reports/s, timestamps never in the future and at most 24 ms old with 2-12 ms random delays, head moved within 0.015° of the plugin's own model. Calibration on rendered pictures: focal length within 1.7 %, delay within 6 ms, backlash within 0.03°; refuses a plain wall and another camera's picture. Ordinary movement: see below. |
| 3. Operator law, one profile | `src/x70-framing-law.cpp`: REST / FOLLOW / HOLD / REFRAME / PURSUE; follows only when he travels out of the comfort box; brakes on a quick speed estimate; never swings back on a wobble while following (but goes back when a wrong measurement left him far off); follows a slow steady drift; catch-up capped by the head's braking distance. One jerk-limited S-curve, identical code on the head (`x70_motion_profile.h`) and in the plugin. Feels Calm / Normal / Lively. | `tests/test-x70-law.cpp`: 105 checks, all pass |
| 4. Tilt and headroom | Tilt aims at the middle of the face (from the pose) at the chosen headroom; rests inside a band; averaged decisions (nods and bows ignored); moves at once only when the head would leave the picture. Options: Calm, Locked, Off. | Nod test: no tilt movement; step-up test: head back in the picture within 1.2 s |
| 5. Identity | A lost presenter is taken back only by someone 70-140 % of his size in the picture. Presets now save the framing settings. | Follower replay unchanged on footage |
| 6. Dedicated X70 feed | Automatic, no setting. When the filter sits on a source that is not on air in OBS (the X70's own feed, hidden, as at the church), it tracks the whole time, whatever the switcher shows, so the shot is ready when the director cuts to it. Only the joystick's block button, the joystick in hand, motors off, a preset or Pause hold it. Only on a source that is on air (the switcher's program) does it hold while the picture does not follow the head. | End-to-end test, "own feed": with another camera on air it never holds, keeps following, and he is 5 % off centre when the director cuts back |
| 7. CPU | The 1080p frame is now only copied in OBS's video thread; scaling, conversion and the background measurement run on their own thread. Detector and follower timestamped by arrival. | Compiles against OBS headers; not yet measured on the church PC |
| 8. Hardware | Not started. The gear play is now measured all the time and compensated; the session log shows it, so whether an encoder is needed will be known after the first service. | — |

### How the self-calibration decides

Every 4 s until everything is known, then every 30 s, the plugin looks at the last 12 s. If the head turned 2° or more and the background could be matched, it fits the picture's movement to the head's. It is careful about what such a window can and cannot show:

- **Picture width** is known from any turn of 2° or more.
- **Video delay** needs a start or a stop. At a steady speed, a delay looks the same as an offset.
- **Gear play** needs the head to turn round by more than the play. One-way movement only shows how much play was left at the start: the lens may have rested anywhere within it.

A value the movement cannot show is reported as "not measurable" and the one in use is kept. The fit must explain 99 % of the picture's movement, so nothing is taken when:

- another camera is on air;
- someone walks through the picture;
- the background is plain.

Windows that overlap the button's scripted moves, or a time the picture did not follow the head, are skipped. A different picture width (a zoom, a moved camera) is taken only after two answers in a row agree; small refinements use the median of the last five. Each try is one line in the OBS log.

Tests on rendered pictures (`tests/test-x70-calibration.cpp`, 70 checks):

- **Joystick back and forth:** width within 1.2 %, delay within 6 ms, play within 0.01°.
- **Tracking one way with stops:** width and delay right; play correctly "not measurable".
- **A steady pan already under way:** width right; delay and play correctly "not measurable".

Three bugs found by these tests were fixed. Before the fixes, a window with no tilt movement "measured" a 1.4° tilt play, pictures at the window's edges faked a delay, and a window with a single start claimed a wrong delay. The end-to-end test then found more:

- the self-calibration was being blocked by its own unmodelled play;
- the zoom correction read calibration errors as a zoom;
- another camera's picture let the head run away to 10°/s before the hold (now it holds within 0.8°, also for slow drifts);
- the link's first connection counted as a reconnect;
- the session log wrote 9 rows a second instead of 10.

**Not done, and why:**

- **A re-identification network** (OSNet class). It needs a trained model converted to ncnn, and the public weights come from research datasets with non-commercial licences. The size gate and the manual lock cover the main risk for now.
- **Live tuning.** That needs your recordings.

## The smooth shot: a live crop that goes with them at once, and a motor that follows underneath

A motor can only answer. When he leans, steps or stops, the camera learns of it with his picture, and whatever the head then does comes after him: on New Year's Eve 2026 (Lively, 80 minutes of speaking) 0.9 s after him. The owner's words: "It's much smoother. Delay in moving after he moves." A motor with gears and a camera on it cannot set off softly and at once. A crop in the picture can: it has no weight and no gears.

So two things move. The crop goes with him as soon as his place is known, softly, within a small room (8 % of the width on each side). The motor follows underneath as before and carries the long way; the crop knows from the head's own reports how the camera turns and takes that out, so what goes out is one movement. This way of working is published and was tried on real events (Disney Research, [Hybrid Robotic/Virtual Pan-Tilt-Zoom Cameras for Autonomous Event Recording](https://la.disneyresearch.com/wp-content/uploads/Hybrid-Robotic-Virtual-Pan-Tilt-Zoom-Cameras-for-Autonomous-Event-Recording-Paper.pdf). There is a US patent on a method of this kind, US 10165157 B2, in force until 2035 according to Google Patents. This is a private church's use; anyone who wants to sell it should have that looked at.)

**Nothing is delayed.** The first version (builds 229 to 236) held the stream back two seconds to know where he goes next. It was soft and exact, and the owner did not want it: the operator cuts the cameras on a switcher in front of OBS, and a picture two seconds late is confusing there. Now every picture goes out as it came in, in the same moment, and the sound is not touched. What can be had without waiting comes from fresher news of him (`docs/FORESIGHT.md`) and from better judgement (`docs/SHOT-PLANNER.md`).

**Switching it on.** In the Face Tracker dock, "Smooth shot: off", Switch on, in the scene that is streamed; before or during a stream. The plugin finds the picture that is streamed by itself (the one live input to be seen in the scene that is not the X70's own feed; it asks when there are more). It stays on for the next time. Switched off, the crop eases out.

**What it costs.** The X70's picture is shown 16 % closer (8 % room on each side; the filter's slider goes from 2 to 12), so the X70 is zoomed out a little to get the framing back, and the picture is resampled: 1655 of its 1920 columns are on air, still more than the 1280 the public stream shows. No pictures are kept, so no memory to speak of. It needs the X70's own feed in OBS besides the switcher's program, as at the church, or the X70 streamed directly.

| Part | Where | What it does |
| --- | --- | --- |
| Is the X70 on air? | `src/x70-feed-match.*` | The switcher does not say which camera is on air. Every program picture is compared with the X70's own feed, patch by patch (a title laid over a part changes nothing), and the crop is there on exactly the X70's pictures; the other cameras are not touched. The comparison also measures how much later or sooner the program comes in than the own feed. |
| Crop | `src/x70-smooth-shot.*` (OBS filter "X70 Smooth Shot") | Passes every picture straight on and crops that very picture. One log line a minute. |
| Where he was, where the lens pointed | `src/x70-shot-desk.*` (tracking core) | Puts his places on the stage once the head's reports cover them. Pictures from a spell without reports keep the crop as it was; then it goes back to the plan in 1.5 s, softly. |
| Where to look | `src/x70-shot-planner.*` (tracking core) | Plans the picture's path: soft, near him, not with every sway. |

**Which moment a picture shows.** At the church the switcher's program (a capture card) shows a moment 50 to 71 ms before the picture of the X70's own feed that arrives with it, because the own feed is slower to come in. So the place measured on the own feed is older than the picture it is for; the comparison measures by how much, the planner bridges it with his speed, and the lens's direction at that moment is covered by the head's reports.

**What it does to the picture.** Three ways of measuring, the camera alone against the same with the crop:

| | the camera alone | with the crop |
| --- | --- | --- |
| **The real picture** (recording of 31 December, three stretches of 25 s with a lot of movement; the wall in the picture is measured and the crop's path added) | | |
| the picture's speed follows his after | 0.79 s | 0.16 to 0.20 s with places from the program's pictures, 0.27 s from the own feed's, 0.39 s without the fresher places (below) |
| off the middle, mean | 8.3 % | 6.2 to 6.3 %; 6.3 %; 6.4 % |
| more than 12 % off | 22 % of the time | 13 % |
| hard pushes in 75 s | 21 | 10 to 12 |
| **The session log** of the same evening (a part not used for choosing the settings; his places as old as they were that evening) | | |
| off the middle, mean | 5.1 % | 3.4 % |
| hard pushes a minute | 3.2 | 0.9 |
| out-and-back moves a minute | 2.2 | **4.3** |
| **In the loop** (the real law, a made-up head; 23 movements the settings were not chosen on) | | |
| sets off after him | 0.68 s | 0.40 s |
| off the middle: a lean, a step, a walk | 3.3, 5.0, 6.7 % | 1.5, 3.6, 5.8 % |
| all of it nearer to him than the camera alone | | in 23 of 23 |
| the walk alone nearer to him than the camera alone | | in 19 of 23 |

What is not solved, and what it costs:

- **A long walk is hardly better centred** (5.8 against 6.7 %). The motor starts when he is about 8 % off, and 8 % is all the room the crop has: in a walk the one is used up when the other begins.
- **The picture goes out and back more often** (4.3 times a minute against 2.2), because it goes with him before it can know whether he stays there.
- **A walk while the head's reports are missing** ends further off than with the camera alone (7.5 against 6.5 %): the crop is held then, on purpose.
- In `tests/test-x70-v2.cpp smooth-shot` the limits for softness, lateness and centring are met together, but only just. They are limits for that one piece of movement; on others single ones are missed while the crop is still better than the camera alone.
- None of this has run at the church yet.

**Fresher places, only while it is on.** The crop is as quick as what it is told. So while the smooth shot is switched on, his place is carried to every new picture of the X70's own feed (`src/body-carry.hpp`, `docs/FORESIGHT.md`): about 0.1 s newer, 30 times a second instead of 10. The 0.27 s in the table count on 0.07 s of that. Switched off, nothing is carried and the tracking is what it was. OBS comes first: when it shows 2 % of its pictures late, nothing is carried for five minutes, and the log says so. The program's own pictures give another 0.05 to 0.06 s, which makes the 0.16 to 0.20 s. Making the part around him small costs OBS's video thread time, so the plugin measures that on the computer it runs on and uses them only while it can take it (`src/x70-places-gate.hpp`); otherwise the places come from the own feed. All of these times are calculated on that recording: none has been seen on the real camera yet.

**The log when the camera is off.** On 31 December OBS stayed open after the service with the head switched off, and the session log went on at 30 rows a second: 37 MB an hour, which fills the log server's free space within a day. When the head has not answered for two minutes the log now gets one row in ten seconds, and every row again as soon as it answers (`test-x70-v2 head-off`).

**From the two-second version.** The first start takes what it had added to the sound inputs' sync offsets out again, once, and only that: an offset set by hand stays. A tracking core of this kind that meets an older plugin (the dock's live update brings only the core) sees from the times it is asked for that the picture is still held back, and plans with the old settings.

Tests: `tests/test-x70-feed-match.cpp` (made-up feeds: cuts, fades, a title, gaps), `tests/test-x70-shot.cpp` (the planner on made-up movement; the motor alone must fail), `tests/test-x70-v2.cpp smooth-shot` (in the loop with the head: a lean, a step, walks, a spell without reports, Release; and once more as the held-back filter asks), `tests/test-x70-smooth-shot.cpp` (the filter in a real OBS core: no delay, no frame lost or doubled, crop on exactly the X70's pictures, sound untouched, the old version's offsets taken out, the switch, when fresher places are asked for). The last one needs OBS's library and a display, so it is run by hand, not in CI, and in five ways (see its first lines).

The session log's last four columns are its own: `shot_t` (when the lens saw the picture that goes out now), `shot_x`, `shot_y` (where it looks, off the camera's middle, shares of the outgoing picture), `shot_w` (1 the X70 is on air).

## Pictures OBS shows late: stutter that no tracking can take out

OBS puts a picture together 60 times a second. When it is not done in 16.7 ms, the picture before goes out once more and the next one jumps twice as far. While the camera stands nobody sees it. In a camera move it is a stutter, however smoothly the head turns.

This was measured on the public stream of 27 Dec 2026, picture by picture (22 minutes, 2.6 of them with the X70 moving): 10.3 % of the pictures in moves were repeats, spread over nearly every second of them. OBS's own count for the same minutes: 9.1 % late. Its profile of the whole service says where the time went, per picture: 16.7 ms in all, 7.5 ms drawing, and 6.0 ms fetching the finished picture back from the graphics chip. That fetching is done for DistroAV's "NDI Main Output" alone (the stream is encoded on the chip itself). "NDI Preview Output" draws and fetches the preview on top. Nothing at the church receives either.

What the video also says about the head itself: while it stands, the picture stands (within a third of a pixel, 99 % of the time). After a stop the picture passes its resting place by 0.6 of a pixel in the median stop and by 3 in the worst tenth (of 1920). So a stop does not shake.

The dock says it now while it happens: "OBS is late with 9 % of its pictures: moves stutter" (from 2 % over 20 s, gone again under 0.7 %; `src/x70-late-pictures.hpp`). If NDI's outputs are on, the line has a button, "NDI off...": it opens DistroAV's own window with both outputs unticked, to be confirmed there with OK (`ui/x70-ndi-off.hpp`). The minute's numbers in OBS's log say what is left (`obs_lagged`): on New Year's Eve 2026, with NDI's outputs off, 7 pictures of 554,255 in two and a half hours on air.

## Settings: what you choose, and what it works out

With the updated head and plugin, the filter's window and the phone page show only choices of taste. They hide the ones the tracker now works out itself:

| Hidden (worked out) | Replaced by |
| --- | --- |
| Speed (Gentle / Normal / Firm), When the person walks | Feel (Calm / Normal / Lively) |
| The camera may: turn and tilt / turn only | Tilt: Calm / Locked / Off (an earlier "turn only" becomes Off) |
| If the person walks out of the picture | Fixed: keeps turning that way for 2 s |
| Reverse pan / tilt, the control loop, the old framing units | The head knows its directions; speeds are in degrees per second |
| The tracker sees: program / the X70 itself | Automatic: a source hidden in OBS is the X70's own feed (tracks always); one on air may be the program (holds while another camera is on air) |
| Kp, OBS frame rate, the head's speed scale and soft start | The calibration (degrees per pixel, delay, gear play) |

The phone page shows the old knobs again with an older plugin. The filter shows the X70 choices only while an X70 head with protocol 2 answers.

## What you see: the tracker says what it is doing

The same plain-English status appears in three places. It has a headline (what the camera is doing), a line of why (and what to do, if anything), and a colour:

- **green:** following him;
- **amber:** waiting, held or learning (nothing is wrong);
- **red:** something needs fixing;
- **grey:** off.

This follows broadcast auto-trackers: Sony's PTZ Auto Framing labels its state and highlights it whenever it is not tracking, and OBSBOT uses green for "locked on" and yellow for "lost".

1. **The Face Tracker dock in OBS** (Tools → New Face Tracker Dock…, then pick the X70 camera's filter). A status card sits above the live view and updates four times a second. A bar shows the calibration's progress, a countdown shows when tracking will look again, and the calibration in use is listed. The live view is redrawn while the new tracking drives:
   - **him:** corner brackets in the state's colour;
   - **anyone else:** thin grey boxes;
   - **ignored seats and sides:** shaded;
   - **tolerance box:** yellow, as the settings call it, with the framing point;
   - **camera turning:** a blue arrow, longer the faster it turns;
   - **not following:** the picture edged in amber or red.

   None of this goes into the stream.
2. **The head's control page on a phone.** The big status line uses the tracker's own words, with a pulsing dot while the camera moves, a countdown and a progress bar. The plugin sends the status to the head once a second and at once when it changes, so this works without connecting the phone to OBS. The head's own state still wins while it is updating, its motors are off, or the page's joystick is in use.
3. **The tuning page** (the "Tracking settings" button): the same, as a card at the top.

| Status | Colour | When |
| --- | --- | --- |
| On him, holding steady | green | he is inside the tolerance box (standing, swaying, gesturing) |
| Following him → / ← | green | he walks; the camera moves with him |
| Coming to rest | green | he stopped; the camera eases to a stop |
| Easing back to frame him | green | he stood off-centre for a few seconds |
| Turning after him | green | he walked out of the picture (up to 2 s) |
| Lost sight of him for a moment | amber | not seen for a moment; the shot is kept |
| Lost him: holding the shot | amber | not seen for longer; Automatic picks the biggest person after the countdown, Manual waits for LOCK |
| Following nobody | amber | no one chosen (Release, or never locked) |
| You are driving | amber | the joystick has the camera (3 s after you let go, tracking takes over) |
| Going to a preset | amber | |
| Waiting: another camera is on air | amber | only when the tracker watches the switcher's program (on air in OBS): it is not the X70 right now; countdown to the next look. Never with the X70's own (hidden) feed |
| Paused | amber | paused in the dock |
| Getting to know the camera | amber | not calibrated yet; move it a little with the joystick |
| Calibrating: 42 % | amber | the button's moves |
| Update the head for the new tracking | amber | the head runs older software |
| Tracking is blocked | red | the CW/CCW button or the head's page |
| The motors are off | red | |
| The head is not set up yet | red | gear ratios not set |
| No camera connection | red | the camera does not answer |
| Tracking is off | grey | the filter is switched off |

![The control page on a phone: following, another camera on air, tracking blocked](images/status-phone.png)

![The tuning page while calibrating](images/status-phone-tuning.png)

![The dock's status card in each state](images/status-dock-cards.png)

**Kept in step:** the words live in `src/x70-status.cpp`, and the pages carry a copy (x70-head `pages.h`, `trkWords`). `tools/check_status_words.py` compares all 252 combinations on both pages, and CI runs it against the matching x70-head branch.

**Fixed on the way:**
- The setting "Show them on the main OBS preview too (they are never recorded or streamed)" was wrong: it drew the boxes into the camera's own picture, so they *did* go out while the X70 was on air. It is now labelled as such.
- The recording frame was drawn blue, not red as its description says.

**The same picture at home and at church.** With the person detector, the preview always shows the overlay above: green corners on the person followed, thin grey frames on everyone else, and the yellow box where the head goes. Up to build 89 that overlay was drawn only while the head was driving. Without the head (at home, or before it answered), the older debugging picture showed instead: blue boxes around whole bodies, a stick figure from the body pose, and a small green box on the head. The face detectors keep their own picture (blue = faces found, green = the one followed), and the group's title gives the colours for the detector in use.

## Who to follow: LOCK and Release

| Control | What it does |
| --- | --- |
| **LOCK** | Follow the person nearest the yellow cross, and only that person. "Choosing the person" becomes Manual, so the tracker waits for them when they leave the picture instead of taking someone else. |
| **Double-click a person** | In the dock's preview: the same LOCK, on the person under the pointer instead of the one at the cross. No need to turn the camera first. Right-click a person for the same thing ("LOCK on this person"). |
| **Release** | Follow nobody until LOCK. With the person detector, "Choosing the person" also becomes Manual. Before this change, Release (then called "Reset tracking") cleared the lock, but in Automatic the biggest person was picked again about a second later, so it looked as if nothing had happened. Other detectors keep "Reset tracking", which starts the search again. |
| **Pause** | Holds the camera. The tracker keeps the person, so Resume carries on with them. |
| **Follow automatically** | "Choosing the person" goes back to Automatic: the biggest person on stage is followed. |

**Where they are.** The controls sit wherever the operator looks for "who":

- **Filter window:** group **1. Who to follow**. First the setting, "Choosing the person" (and, in Automatic, what to do when the person is lost). Under it, a live "Now: …" line and the one action that fits it: **LOCK on the person at the yellow cross** while nobody is locked on, **Release: follow nobody** while somebody is. The lines are "Now: LOCKED on the person you chose", "Now: following nobody", "Now: Automatic, following the biggest person on stage" and "Now: LOCK pressed, taking…". OBS gives every button in this window a row of its own, as wide as its words, and cannot place two side by side or style them. Build 89 stacked both buttons, which looked stuck on, so the window now shows one at a time. The dock has both side by side, with their state in colour, for use during the service. The window refreshes at most once a second while something changes.
- **Dock:** one row under the status card: LOCK, Release, Pause. Before this, the dock had no LOCK, and Pause and Reset were separate buttons further down.
- **Dock preview:** double-click a person, or right-click and choose "LOCK on this person". The preview's tooltip says so, and so does LOCK's.
- **Tuning page on the phone:** "Who to follow" with LOCK and Release side by side, then Follow automatically.
- **Hotkeys:** "Face Tracker PTZ: lock on the person at the cross" and "Face Tracker PTZ: Release (follow nobody until LOCK)".
- **OBS WebSocket:** `lock_request` / `release_request` settings, and the filter's `lock` / `reset` calls.

**Every press is answered, from the tracker, not the button.** A press is only confirmed when the tracker has looked at the picture and resolved it. The same answer is then shown in every place:

| | Dock | Filter window | Preview | Phone pages |
| --- | --- | --- | --- | --- |
| LOCK pressed | button amber "Locking..." | "Now: LOCK pressed, taking…" | | button amber "Locking…" |
| Double-click on a person | an amber ring opens out where you clicked (0.7 s); then as LOCK, in the words "taking the person you double-clicked…" and "LOCKED on the person you double-clicked." | "Now: LOCK, taking the person you double-clicked…" | the ring, then the corners flash as for LOCK | as LOCK |
| Double-click on nobody | amber: "Nobody there: double-click on a person in the picture to LOCK on them." (6 s). Nothing changes. | | the ring | |
| LOCK took | button bright green "LOCKED" for 1.5 s, then green; "LOCKED on the person at the yellow cross." | "Now: LOCKED on the person you chose"; the button becomes Release | the green corners flash thick, and a thin green outline stays while locked | "LOCKED ✓" (green); the main page's status gets a green LOCKED ✓ tag |
| Locked, person out of sight | button amber "LOCKED" | the out-of-picture wording | | status "Lost him", tag LOCKED |
| LOCK found nobody | red line: "LOCK found nobody in the picture…" (10 s) | the same, in red, in place of the "Now:" line | | red: "LOCK found nobody" |
| No look within 3 s | red: "LOCK did not take: the tracker has not looked at the picture since…" | the same, in red | | after 7 s: "No answer from the tracker. Is the X70's picture showing in OBS?" |
| Released | Release greyed "Released"; amber "Following nobody" | "Now: following nobody…"; the button becomes LOCK | no green outline | amber "Following nobody", Release greyed |
| Paused | Pause becomes amber "Resume" | | | status "Paused" |

![The dock's LOCK / Release / Pause row in each state](images/lock-release-dock.png)

![The tuning page: Automatic, Locking…, LOCKED, Released, LOCK found nobody, no answer](images/lock-release-phone-tuning.png)

![The head's main page: the status with its who tag](images/lock-release-phone.png)

**How the phone pages know.** Without an OBS connection, the main page gets "who" from the tracker's status message to the head (`8x 01 7E 04`), using three more bits of its flags byte:

- 32: Manual;
- 64: a LOCK took (held 4 s);
- 128: a LOCK found nobody (held 6 s).

A head running older firmware ignores them. The status ids and words are unchanged. The tracking interface stays at version 2, so "Update tracking now" can bring the core's part. The dock and the filter window are part of the plugin itself and need the installer.

**Tested.** `tests/test-follow-state.cpp` drives the real person tracker through each case:

- Automatic picks the biggest person;
- LOCK after turning the camera takes the reader at the cross;
- the "just took" bit sets and clears;
- the locked person leaves and the tracker waits;
- Release follows nobody for 10 s, even from Automatic;
- LOCK with nobody in the picture is answered in red;
- the red answer replaces the filter window's "Now:" line for 10 s, and a LOCK that takes clears it at once;
- a LOCK that is never looked at is answered after 3 s;
- the filter window refreshes at most once a second;
- a double-click on the reader's knees, far from the cross, takes the reader from the bigger preacher, with the double-click wording;
- just outside a person's box still counts; on the empty floor finds nobody, answered in amber at once, and the person followed is kept;
- with two people overlapping, the one whose upper body is nearer the pointer is taken.

**How a double-click finds the person** (`person_at` in `src/follow-state.hpp`). The dock maps the pointer through the same fit as the preview's drawing, to the picture's pixels, which are the overlay's pixels too. The filter takes it on its next video tick, where the detector's boxes are. It looks among everyone drawn (the grey frames and the person followed):

1. the boxes the point is in, the nearest upper body if there are two;
2. otherwise a near miss: a fifth of a box's width at the sides, a twentieth of its height above and below.

LOCK is then asked at that person's upper body, the point the tracker measures from, so a neighbour whose head is nearer the pointer is not taken. Unlike the cross's LOCK, which takes the nearest person however far away, a double-click on nobody takes nobody. Nothing in the tracking core changed, so "Update tracking now" is not needed for it; the dock and the filter are part of the plugin and come with the installer.

The end-to-end test (`tests/test-x70-v2.cpp`) checks that the head receives flag 64 within a second of a LOCK, holds it for about 4 s, and gets no 128. Every row of the table was also checked by drawing the dock offscreen (`tests/render-dock-controls.cpp`, not in CI because it needs Qt), and the phone pages in a headless browser with the head's answers simulated.

## The wide shot while the person is out of sight

A tracking camera that has lost its presenter holds a shot of an empty corner of the stage until they come back. Broadcast auto-trackers, and the operators who run them, cut to a wide shot instead and back to the tracking camera once it has found the person again. The filter can do the same with any OBS scene: another camera, the whole room, a slide.

**Setting.** In **1. Who to follow**:

- **While the person is out of sight, show:** "This camera, holding its shot" (the default, as before), or any scene of the collection. A scene that was renamed or deleted stays in the list, marked "(not in this scene collection)".
- **...after the person is out of sight for:** 3, 5 (default) or 10 seconds. Shown only with a scene chosen.

**What it does** (`src/wide-fallback.hpp` decides; the filter switches):

| When | What happens |
| --- | --- |
| The person followed has been out of sight for the time set | OBS switches to the wide scene. The dock says: "Out of sight: showing "…". The camera comes back by itself once it has found the person." |
| They are back in the picture for 1.5 s (the camera catches up meanwhile) | OBS switches back to the scene it was showing. The dock says "Found the person: back to this camera." in green. |
| Automatic gave up on them and took the biggest person on stage | The same: back once that person has been seen for 1.5 s. |
| Release while the wide scene is on | It stays until LOCK takes somebody and they are seen for 1.5 s. |
| Pause | No wide shot while paused: the operator is holding the camera on purpose. |

**What it never does:**

- It never switches away from a scene in which this camera is not on air (another camera, slides). It needs the X70's source to be on air, and says why it did not switch in the event log.
- It never switches back over a scene the operator chose meanwhile. Back means "back from our wide shot", only while OBS still shows it.
- It never switches from OBS's video thread. `obs_frontend_set_current_scene` waits for OBS's window, which may itself be waiting for the video thread: the kind of freeze fixed in build 91. The filter hands the switch to OBS's UI thread (`obs_queue_task`) and is told the outcome on its next tick. The task holds the filter by a weak reference, so a filter removed meanwhile is simply skipped.

**The camera keeps watching while it is off air.** OBS hands a hidden source's frames to its filters (`async_tick` in libobs runs for every source, shown or not), so the tracker still sees the person come back. A capture source set to **Deactivate when not showing** sends no frames while hidden. Then the tracker would never see them, so after 3 s without a look the filter switches back at once. It says on the dock's status line, in red, and in the filter's window that the wide shot is off until that setting is turned off. Choosing the scene again turns it back on.

**Each loss is noted.** Every time the person followed is out of sight for 2 s or more, the event log (`out-of-sight`) and OBS's log get how long it lasted and the most people the detector saw meanwhile, for example "the person was out of sight 38.5 s; the detector saw up to 5 people meanwhile". A long loss with others in view means the person was probably in the picture and not recognised. That is the case better re-identification (OSNet) would fix, so the next services' logs show whether it is worth adding.

**Tested.** `tests/test-wide-fallback.cpp` (in CI) runs the decisions at OBS's tick and look rates:

- out of sight 12 s: wide at 5 s, back 1.5 s after they are seen, the loss noted as 12 s with 2 people;
- the detector missing looks (0.6 s gaps, ten times): no switch, nothing noted;
- flicker while coming back: the 1.5 s start again;
- paused: no switch; resumed with nobody in sight: wide at once;
- no scene chosen: no switch, losses still noted;
- camera not on air: asked once, not again for that loss;
- Automatic giving up, and Release: wide until somebody is followed and seen;
- a source that stops while hidden: back after 3 s, no more wide shots until the settings change;
- the setting cleared while wide: OBS left as it is.

The switching itself needs OBS and was checked by compiling it against OBS's headers.

## The camera link never holds up OBS's video

OBS runs a filter's settings update on its video thread: `obs_source_update` only marks the update, and the next video tick runs it. The filter's update hands the camera settings to the camera link (`set_config`), which takes the link's lock. Up to build 89, the link kept that lock while it looked up the head's name and opened the connection. libvisca's `VISCA_open_tcp` does that with a blocking `gethostbyname` and `connect` with no time limit. With no head at the address (at home, or with the head off the Wi-Fi), one try lasted seconds: up to about 20 s on Windows for an address with nothing there. Every settings change made during a try, such as switching Manual / Automatic, froze all of OBS's video until the try ended. A playing video looked as if it had stopped.

Now:
- the link copies the address under the lock and connects without it;
- it opens the connection itself, with a 1.5 s limit, and hands it to libvisca through libvisca's callback table (which also drops late replies before each request, as before);
- a new address that arrives during a try is taken on the next try.

`tests/test-x70-link.cpp` mode `slow-connect` checks this. Its address has a full listening queue, so the connection hangs. Five settings changes during the try each return in under 50 ms. The link then gives up on the dead address after 1.5 s and connects to the pretend head at the new address. Against the build-89 link, the first settings change was still waiting after 60 s, when the test was stopped.

## The X70 head inside OBS

Everything on the head's own phone page is now in OBS too, so nothing about the head needs a phone or a browser.

- **The X70 Head window** (Tools → X70 Head, or **Head ▸** in the dock). It talks to the head that the selected Face Tracker filter drives: the camera address, port 80. It has the head page's colours, a scrollbar on every page, and four pages, sorted by how often someone needs them:
  - **Control** (every service): what needs someone now (a motor driver not answering, setup steps left, an update), each with a button to where it is fixed; Follow the presenter; the six presets (click to go, click an empty tile to save there, the ⋯ corner or a right-click names, replaces or deletes one; "GOING..." then "HERE"); an on-screen stick (drag, or the arrow keys; Shift for full speed) with Precise / Normal / Fast and, under them, what full stick means now (0.4 / 1 / 2 picture widths a second and the degrees per second, from the head's `jw`; an older head or unknown gears: a share of the top speed); the stage map (double-click to aim there, or "Set the limits" when it has none).
  - **Setup** (once, and when something changes): the guided setup with its progress (directions, also for the joystick box; centre; gears, measured by the head turning the camera itself or typed; limits with the reversed-stick check; movement feel); **Camera calibration for tracking**, the tracker's own automatic calibration from the picture, with its progress and "Calibrate now"; Movement feel (Calm / Balanced / Lively worked out for the gears; when the motors' top speed caps all three, it says so). **Fine-tuning** is folded away: the exact numbers, directions, travel limits (each end set from where the camera is, asking before replacing one already set), gears, centre.
  - **Updates**: head and joystick box builds, checked with GitHub by itself when the page opens, and **Update head and joystick box** with the head page's six steps. It sends Stop first and waits until the head is still (the head updates only when still), asks first while OBS streams or records, and gives up with a message after 6 minutes of silence. Update automatically.
  - **System**: the nine-line health check (one line when all is well, every line when something needs a look); Motors and camera (motors powered, asking before releasing them; where the camera aims, top speed, who moves it); connection; and folded away, the Wi-Fi and device password form and the head's report (Recent events and Why it moves, fetched every 5 s while open, with Copy).
  - Every switch shows that it was pressed at once ("Telling the head...") until the head confirms it, or says it did not. Flips, limits and centre confirm with a short message.
  - Until the head first answers, the window shows "Connecting to the head..." instead of default numbers. When it does not answer, it says so, says what OBS is doing to find it, and offers "Look for it now" and "Type its address by hand". When a head that answered goes away, the last values stay, greyed, under a banner, and only what needs the head is disabled: pages still scroll and folds still open.
  - A STOP button is always in the header (also Ctrl+.), and is never disabled. STOP goes ahead of any queued move. The stick stops when the window is hidden, the page changes or the head stops answering. Sliders and number boxes ignore the mouse wheel unless clicked first, so scrolling the page never changes a setting.
- **Finding the head by itself** (`src/x70-head-find.*`). The head advertises `x70head.local`, which is the default address. When the head has not answered for 10 s (or at once when there is no address), OBS asks for `x70head.local` with multicast DNS (a direct question from its own port, so Windows lets the answer in), then, if that fails, asks every address of its own /24 network for `/s` on port 80 and takes the first answer that looks like an X70 head (it has `gp`, `ps`, `fw` and `jsc`). It tries again after 30 s, 1, 2, 5 and 10 minutes, one search at a time. It changes the filter's camera address only when the filter drives a VISCA-over-TCP camera and its address is a name, empty, or the address where the head was last seen (`x70_head_seen`), so another camera's address is never replaced. The dock and the window say "looking for it on the network...", "found it at its new address" or "not found on the network; looking again in 1 min". `tests/test-x70-head-find.cpp` (CI) checks the rules, the multicast DNS question and answers (compressed, from another device, looping, cut off), and the scan against the pretend head.
- **Safety fixes found by the audit**: OBS no longer freezes for up to 1.5 s when a head's link goes away (the link's thread is stopped by a reaper thread, and joined once in `obs_module_unload`); the waits use `poll()` on Linux and macOS (no 1024-socket limit); Flip on the dock acts once per press and says when the head has flipped.
- **The dock's head line**, under Calibrate and Record: the head's build, Wi-Fi and the joystick box, with one tag for what needs someone (Setup 4/6, Update 48, Password) that opens the window where it is fixed; the saved presets as buttons (the one the camera is at is lit amber); and when the tracker finds a direction turned the wrong way round, the fix as one button (Flip up / down). The tracker's finding is read from its status words, so the tracking interface did not change.
- **One update button** at the bottom of the dock: Check for updates asks GitHub for the newest tracking (switched to at once, as before) and the newest head build. When the head has a newer build, the button becomes **Update all** and updates the head and the joystick box too, asking first while OBS is live. The head line follows each step.
- **How it talks to the head** (`src/x70-head-link.*`): its own thread per head, shared by the window and the docks, so OBS never waits for the head. It asks for the status every 5 s for the dock, twice a second while the window is open, and every second while the head restarts for an update. Commands are queued and each answer is the head's full status, so a change shows at once. Nothing is stored in OBS: the head keeps its settings.
- **Tests**: `tests/test-x70-head-link.cpp` (CI) drives every request against `tests/mock-head.py`, which behaves like the head, including the update with its restarts. `tests/render-head-window.cpp` and `tests/render-dock-head.cpp` draw the window and the dock offscreen against it.

## Telemetry

| Where | What |
| --- | --- |
| OBS log, each decision | `X70: camera follows (he moves right at 0.42 body heights/s, 12% off the framing point)`, `camera stops`, `camera reframes slowly`, `camera turns after him`, tilt moves, `holding: joystick in hand` (or blocked, motors off, preset, not on air, paused), `the head is free again` |
| OBS log, each calibration | `automatic calibration try: accepted/not used, fit, picture width, delay (measured or not measurable), gear play pan / tilt (measured or not measurable)`; the button's result; zoom corrections; "the picture does not follow the head" with how far the lens turned |
| OBS log, each minute | `X70-STATS2`: the stream numbers over the tracker's own time (`tracker_secs`; time the joystick or a preset had the head is left out), time in each state, why the head was held, the link (exchanges/s, round trip median/p95/max, failures, reconnects), reports and measurements per second, look age, detector time, follower time, people in view, frame worker time, OBS lagged frames and CPU, and the calibration in use |
| Session log | `Videos/X70 tracking recordings/sessions/session <date time>.csv`, 30 rows a second while OBS runs with the X70 head, flushed every second. The newest 40 sessions are kept, and at most 3 GB. 66 columns: head (lens and motor) angles and speeds, his stage angle and speeds, framing errors, commands, operator states, held reason, calibration in use, zoom, presenter state and box, people, look age, detector time, background shift. Added in December: why the law did what it did (`law_flags`, `start_why`, `vff`, `trim`, `v_rule`, `subj_pace`), the head's own states and flags, link up, on air, paused, the head limit, the status, the reversed-direction check (`tilt_check`, `pan_check`, `tilt_reversed`, `pan_reversed`), and what the plugin measured of the picture and the head (`tilt_scale`, `tilt_sure`: tilt's picture scale against pan's and whether the picture confirmed it; `head_lag_ms`: how long the head takes to act on a speed, -1 until measured), the pan speed actually sent (`sent_vpan`: the law's `cmd_vpan` eased or held, 0 when the X70 tracking sent nothing) and how old the head's newest report is (`report_age_ms`: it grows through a spell without reports; `cam_pan` then follows the head's path worked out from the speeds sent). Each spell of 0.3 s or more goes in the event log (`spell`) with how far that path was from the report after it. `tools/score_recording.py` scores it. |
| Event log | `session <date time>.events.csv` beside it: `t,clock,who,what,detail`, one row per thing that happened. `who` says whether it was on purpose: **person** (LOCK, pause, reset, Calibrate, Record, a setting changed with old → new value, the filter switched off, the joystick or a preset taking the head), **tracker** (follow and why, slow down, stop, reframe, tilt moves, a jump), **head**, **obs** (recording start / stop / pause / new file, streaming, the scene on air, exit), **link**, **plugin** (calibration). `t` is the session log's time; `clock` is the wall clock. The X70-STATS2 line goes here once a minute too. |
| Subtitles with the recording | When OBS records, `<video name>.srt` next to the video (`<video name>.x70.srt` if that name is taken). VLC and most players show it. One cue a second: what the camera is doing (`FOLLOWING right at 2.2 deg/s (his pace 0.35 body h/s) \| him: 12% right of the mark \| tilt: still`), then what happened in the last 3 s, labelled OPERATOR, TRACKER, HEAD, OBS, LINK or PLUGIN, people's first. Pauses are left out, so the cues stay on the video's timeline; a new file (automatic file splitting) starts its own `.srt`; "Update tracking now" during a recording carries on in the same file. |
| Reversed direction | Every half second the tracker compares where the background should slide (from the head's reported motion and the video delay) with where it does slide. Two clear answers the wrong way (each at least 3% of the picture, 1.5 s apart) mark that axis reversed. For tilt, tracking then holds tilt (pan only), the dock says "(tilt held: reversed)" with "Flip up / down" on the head's page, and the event and OBS logs say so. Two answers the right way clear it. It was added after 6 Dec 2026, when the tilt moved down whenever it was asked to move up. |
| OBS log, status | `X70 status: Following him → (good)` each time the status changes |
| Head, `/diag` | New lines: protocol 2 driving or not, speed commands, angle reports, stops for 0.6 s of silence, the longest gap between commands, the profile in use; the tracker's last status and its age |
| Head, Recent events | A protocol-2 deadman stop |

## Install and first use

1. **Head and joystick box.** Merge the `x70-head` pull request into `main`. GitHub builds and publishes the release. On the head's page, open System and tap Update both.
2. **Plugin.** Merge the `obs-face-tracker` pull request into `low-cpu`. Pull request #1 then builds the Windows installer, "Face Tracker for the X70 head (build N)". Install it.
3. **OBS.** Set OBS to 30 fps (Settings, Video). The new path does not depend on the frame rate.
4. **Let it calibrate itself.** Put the X70 on air with the stage behind the speaker in view. Move the camera with the joystick a few degrees one way, stop, then back the other way, slowly. The filter's status line then reads "tracking in degrees" with the picture width, delay and gear play. Or press Calibrate now (filter window or phone page): the camera moves a few degrees and comes back in about 10 seconds.
5. **Open the Face Tracker dock** (Tools → New Face Tracker Dock…, pick the X70 camera's filter) and keep it next to the preview: it says what the tracking is doing.
6. **Choose** (see the settings list in the pull request or the summary).
7. **Score.** After the service, run `python tools/score_recording.py "<the session .csv>"`, or send the session `.csv` and the OBS log.

**If anything looks wrong**, the joystick still wins at any time. To go back to the previous behaviour, install plugin build 40; the new head firmware still understands it.

## Where things are

| File | What |
| --- | --- |
| `src/x70-stage-estimator.*` | Presenter in the head's angles; the head's angle history |
| `src/x70-framing-law.*` | The operator (pan and tilt states, feels) |
| `src/x70-motion-profile.hpp` | The S-curve; the head runs a copy |
| `src/x70-global-motion.*` | How far the background slid between two pictures |
| `src/x70-calibration.*` | The calibration script and fit, and what a window can measure |
| `src/x70-v2.*` | Glue: head reports → lens angle → estimator → law → head; self-calibration; on-air and zoom checks; decision lines, statistics, session log; the status each tick |
| `src/x70-telemetry.*` | Event log rows, who did it (person, tracker, head, OBS, link, plugin), the recording's subtitles |
| `src/x70-status.*` | What the tracking is doing, in plain English (the dock, the filter window, the head's pages) |
| `src/follow-state.hpp` | Who is followed, the answer to LOCK and Release, the person under a double-click in the dock's preview |
| `src/wide-fallback.hpp` | When OBS switches to the wide shot and back; each loss's length and the people seen meanwhile |
| `ui/x70-status-card.hpp` | The dock's status card; `tests/render-status-card.cpp` draws it offscreen |
| `src/x70-head-link.*`, `src/x70-head-view.*` | The head's web interface from OBS, and what the window shows from it (health, alerts, setup steps, the update's steps) |
| `ui/x70-head-window.*`, `ui/x70-head-widgets.hpp` | The X70 Head window and its parts (cards, switches, stage map, stick, dials) |
| `ui/x70-head-strip.hpp` | The head's line, presets and fix in the dock |
| `tools/check_status_words.py` | The head's pages say exactly what the plugin says |
| `src/frame-worker.*` | Frame scaling off OBS's video thread |
| `src/libvisca-thread.*` | Camera link, protocol 2, link telemetry |
| `tools/clip_sim.cpp` | A presenter's real walk from a service clip through the tracking, with the day's calibration and settings |
| `tests/` | Closed-loop law tests, calibration tests (scripted and ordinary movement), link test with a pretend head, end-to-end test of the glue, footage fixture |
| `tools/score_recording.py` | Stream numbers from a flight recording or session log |
| x70-head `x70_head/x70_head.ino` | Protocol 2, S-curve tracking, deadman, update and password safety, protocol-2 diagnostics |
| x70-head `x70_head/pages.h` | The tracker's status on the control and tuning pages; feel, tilt, feed and calibration; old knobs hidden with the new plugin; password warning |

**Pictures send themselves (27 Dec 2026).**

- One picture a second, 640 wide, as the detector sees it, for the whole time OBS is live and the logs are being sent (`src/x70-live-pictures.hpp`). They go to the owner's server as they are taken, so a service can be followed while it runs. The file is `x70-live-<date>-<time>.mjpg`: JPEGs one after another, each with the session log's clock in its comment ("x70 t=12345.678 pic=640x360"). Pictures come whenever OBS draws the X70: on air, in a preview or in the dock.
- The pictures of a 5-minute recording (`.avi`) go too, once the recording is finished (the recorder writes the file's length into its head at the end).
- The order is always: the logs, then the live pictures, then recordings, all within the 40 KB/s used while live. At most 300 MB of live pictures and 240 MB of recordings; the rest stays on the PC.
- While OBS is live and the logs are being sent, the dock starts recordings by itself (`src/x70-auto-record.hpp`): after two minutes of following, when the person goes out of sight, and every 25 minutes; at least 20 minutes apart, so an hour of worship cannot use up the sermon's, at most 8 in one service. Stop recording stops one. The event log says "Recording 5 minutes by itself" and why.
- Tested in `tests/test-x70-uplink.cpp` (against the real receiver) and `tests/test-flight-recorder.cpp`.
