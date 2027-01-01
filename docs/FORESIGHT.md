# Foresight without waiting

The smooth shot held the stream back two seconds so that the crop could know what comes. That is gone: the cameras are cut on a switcher in front of OBS, and every cut came two seconds late. The question here: how much of that knowledge can be had without waiting?

**Short answer.** About 0.13 s of it, not two seconds.

- **Worth it, built:** carrying the preacher's place to the newest picture (`src/body-carry.hpp`). The place in use is 67 ms old instead of 136 ms, 30 times a second instead of 10, at the same accuracy. No new cable, no added delay.
- **Worth it for the crop only, not built:** running the follower on the programme picture while the X70 is on air. It takes off another 60 ms. It needs changes in files that are not the detector's.
- **Not worth it:** telling from the body what the preacher does next. In these pictures the body does not show it early enough.

All percentages are of the picture's width. Measured on two services (29 Nov and 27 Dec, two preachers), at the church PC's speed. "Unseen" means clips that no setting was chosen on.

## 1. News that is less old

How far the place the camera is steered by is from where they really are at that moment, rms, while they move (27 Dec, 8 unseen clips, the plugin's own estimator):

| | delay | today | carried | gain |
|---|---|---|---|---|
| X70's own feed (now) | 184 ms | 1.81 % | 1.62 % | 10 % |
| programme picture | 124 ms | 1.42 % | 1.31 % | 8 % |
| both, against now | | 1.81 % | 1.31 % | **28 %** |
| unrest of the place while they stand | | 0.275° | 0.282° | none |

On the 12 clips it was tuned on, the first line is 1.91 to 1.67 % (13 %).

The age itself, from the plugin's own threads run in real time at the church PC's speed on two clips: 136 ms in use today, 67 ms carried. Off by 0.52 and 0.58 % today, 0.54 and 0.56 % carried.

How soon the plugin can tell that they are setting off and not leaning (74 times they went, 75 they stayed; one false call in ten leans), after it first shows in the X70's own picture:

| | 7 of 10 told by |
|---|---|
| today | 0.21 s |
| programme picture | 0.17 s |
| carried | 0.13 s |
| both | 0.06 s |

**What the questions about the programme picture came to**

- **Cost.** The follower with the pose takes 56 ms a picture on the church PC, so it gets 8 to 15 pictures a second from any feed. 60 a second is not possible (the follower alone, without the pose, would need 96 % of a thread), and not needed once the place is carried. Scaling 1080p down takes 1.1 to 1.6 ms a picture here, so about 3 to 5 ms there: 10 to 14 % of a thread at 30 pictures a second. That is an estimate from this machine, not measured at the church.
- **Steadier?** No. The 1.5 times detail is thrown away: the follower looks at 255 pixels and the pose at 192. What helps is only that it is fresher.
- **At a cut.** It shows on the very first picture. Compare the programme picture with the X70's picture of the same moment, as `x70-feed-match` already does: at cuts the likeness was -0.16 to 0.03, in the fastest camera moves never under 0.46. A threshold of 0.25 parts them, but that is only 5 or 6 cuts of one service.
- **One time line.** Time of the picture = its arrival minus its feed's delay. The programme's delay is the X70's minus the offset `x70-feed-match` measures. 10 ms of error there is 0.2 % of the width at 5°/s, so its steps of 1/60 s are fine. Going back to the X70's feed, the first two or so pictures are older than what is known, and the estimator leaves them out already.
- **Where it pays most.** For a crop that is cut out of the programme picture. If the follower runs on that same picture, the place belongs to the very picture that is cropped, and nothing has to be guessed ahead.

**In the closed loop** (a simulated head, today's motor law, two sets of clips) the motor's picture gains little, and not everywhere:

| today / carried | 184 ms, unseen | 184 ms, tuned on | 124 ms, unseen | 124 ms, tuned on |
|---|---|---|---|---|
| more than 20 % of the width off, % of the time | 2.1 / 1.4 | 3.6 / 3.3 | 1.3 / 2.4 | 3.3 / 2.8 |
| camera pans while they stand, % of that time | 16.1 / 14.8 | 15.1 / 15.1 | 13.7 / 13.2 | 13.2 / 13.3 |
| turns back within 2 s, a minute | 1.8 / 1.8 | 1.6 / 1.6 | 1.0 / 1.3 | 0.8 / 0.8 |

The law waits on purpose, so 0.07 s of fresher news hardly shows in the motor's moves. A crop without delay gains directly.

## 2. Knowing it before it shows

"Shows" = they have gone 2 % of the width from where they stood. Learnt on one service and judged on the other, both ways: 450 times they set off, 71 minutes of standing. The body points are those of a large pose model, 15 times a second: better than the plugin has.

**Before it shows**, while they stand. How many of the starts are foretold, and how long before it shows (median; minus = after):

| false calls a minute | judged on | speed | all of the movement | and the body |
|---|---|---|---|---|
| 1 | 27 Dec | 6 %, -0.07 s | 15 %, 0.00 s | 23 %, 0.13 s |
| 1 | 29 Nov | 4 %, -0.07 s | 29 %, 0.00 s | 34 %, 0.13 s |
| 2 | 27 Dec | 11 %, -0.07 s | 26 %, 0.07 s | 31 %, 0.13 s |
| 2 | 29 Nov | 9 %, -0.07 s | 49 %, 0.07 s | 42 %, 0.20 s |

They set off 6 to 7 times a minute of standing. To foretell a quarter to a third of those, 0.13 s ahead, costs one false start a minute. Pans that should not have been are today's fault; this would add to them. At 0.3 to 0.6 s ahead there is nothing to build on.

**After it shows:** are they going, or is it a lean? Starts told, with one false call in ten leans (judged on 27 Dec; 201 went, 225 stayed):

| after it shows | speed | all of the movement | and the body |
|---|---|---|---|
| 0.00 s | 27 % | 39 % | 62 % |
| 0.13 s | 75 % | 83 % | 85 % |
| 0.27 s | 89 % | 90 % | 88 % |

Judged on 29 Nov the body helps less: 22, 35 and 45 % at once, and after 0.13 s it does harm (69 % without, 54 % with). So the body is ahead for a tenth of a second at the very start, and then adds nothing. Carrying the place gives about as much (section 1), for every movement and with nothing learnt.

**Where they will be**, rms error of the forecast (judged on 27 Dec):

| ahead | they stay | place + speed | speed, fitted | movement, learnt | and the body |
|---|---|---|---|---|---|
| 0.33 s | 2.18 % | 1.42 % | 1.18 % | 1.01 % | 0.97 % |
| 0.60 s | 3.76 % | 3.00 % | 2.54 % | 2.25 % | 2.16 % |
| 2.0 s | 10.0 % | 12.4 % | 9.3 % | 8.6 % | 8.1 % |

The body makes the forecast about 5 % better. Two seconds ahead, nothing is much better than saying that they stay.

**Are the points too coarse or too seldom?** No. The plugin's own points, at the church PC's 9 a second and 0.07 s late, tell a start from a lean as well as the large model does (area under the curve 0.89 and 0.90 at the moment it shows, 0.92 and 0.93 after 0.07 s). The reason is the picture and the person:

- Before a first step, people shift their weight for about half a second. That is in the feet and the pressure under them. The feet and knees are out of the picture in these shots, and the pulpit often hides the hips.
- What is left is the lean of the upper body, and a preacher leans all the time without going anywhere: 225 leans and 201 starts in 40 minutes.

## What was built

`src/body-carry.hpp`, used by `src/follower-thread.cpp`. When a pose is ready, its picture is already old. The head and the upper half of the chest are cut out of that picture (small and grey), and the same piece is looked for in every picture that came since and in every new one. Each new pose gives a fresh piece, so nothing drifts. If the piece is not found, if the preacher is covered, or if the pose is older than 0.6 s, nothing is made up: then it is as it was before.

- Not the whole torso: a pulpit in front of it stands still and held the place back by 0.03 s.
- The head is looked for once more by itself, up and down, because the height is the face's and a head nods. Without that the face's height jittered.
- **Somebody else near the preacher:** nothing is carried until two seconds after a look last saw them side by side (`look_pace::alone` in `src/work-pace.hpp`), and it is as it was before. Without that rule the steady places kept the tracker on a passer-by longer than before. The rule costs about a third of the gain on the unseen clips, where others are often close.
- It runs on a small thread of its own (`face-carry`) and never holds up the video or the follower. About 0.8 ms a picture here, so about 2 ms or 6 to 7 % of one thread on the church PC (estimated).
- Tests: `tests/test-body-carry.cpp` (new) and `tests/test-work-pace.cpp`, both run on every push. The real thread class was also run on service clips with the thread checker: no races, nothing left over from before a stop.

What else changed, on unseen clips (today / carried):

| | 27 Dec | 28 and 29 Nov | with somebody walking across |
|---|---|---|---|
| the place against where they are right now, 95 % | 1.93 / 1.33 % | 2.02 / 1.85 % | 2.05 / 1.93 % |
| on somebody else | 0 / 0 | 0 / 0 | 0.95 / 0.30 % of the time, 6 / 3 times |
| without their place, each crossing | | | 0.24 / 0.14 s |
| the place against its own picture while walking, 95 % | 1.27 / 1.46 % | 1.80 / 2.12 % | 2.20 / 1.82 % |
| sideways jumps, a minute | 0 / 0 | 0.64 / 0.96 | 1.83 / 1.83 |
| face height, 95 % | 1.21 / 1.22 % | 1.36 / 1.28 % | 1.66 / 1.29 % |
| face height jumps, a minute | 0.14 / 0.41 | 0.53 / 0.53 | 1.07 / 0.92 |

So each single place is a little rougher, and it is much newer. The crossings are few, so read them as "no worse".

**Not proven yet:** it has not run on the church PC, and the Windows build has not been made (that is made for pull requests only). No setting changes, and there is no switch for it. To take it out, take out the one call of `follow->see()` in `src/face-tracker-manager.cpp`.

## If the programme picture is to be used

Only worth it together with a crop without delay. What it needs, in files of the head's side:

1. `src/x70-feed-match.*` gives the likeness of each programme picture to the X70's own at once, not only the offset. Under 0.25 the X70 is not on air, and that picture is not for the follower.
2. The filter on the programme source hands its pictures to the follower while the X70 is on air. Otherwise the X70's own feed does.
3. Each picture's time is its arrival minus its own feed's delay, so that the places from both feeds go into one stage estimator.
4. At a change of feed the follower is started again on the place it had, and the carrying too. The two pictures must show the same part of the scene. If the switcher scales or crops, that has to be measured first.

## Sources

- Slow detector, fast tracker, caught up by replaying the movement since: [MOVEX](https://arxiv.org/abs/2104.08918v2). It uses optical flow. Here flow slipped to the background, so a cut-out piece is used.
- A speed forecast can drive a pan-tilt camera the wrong way when the delay is long and varies: [tracking and latency control with an off-the-shelf PTZ camera](https://www.scitepress.org/PublishedPapers/2014/46741/46741.pdf).
- The shift of weight before a first step lasts about half a second: [gait initiation study, 2021](https://www.frontiersin.org/journals/human-neuroscience/articles/10.3389/fnhum.2021.709780/pdf).
- The OBS forum's thread on [the plugin this one comes from](https://obsproject.com/forum/threads/face-tracker.144419/) has advice on tuning against overshoot, none on foresight. No study was found that gives a lead time from body points in video.
