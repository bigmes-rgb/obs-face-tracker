# Foresight without waiting

The smooth shot held the stream back two seconds so that the crop could know what comes. That is gone: the cameras are cut on a switcher in front of OBS, and every cut came two seconds late. The question here: how much of that knowledge can be had without waiting?

**Short answer.** About 0.13 s of it, not two seconds.

- **Worth it, built:** carrying the place to the newest picture (`src/body-carry.hpp`). His place in use is 67 ms old instead of 136 ms, 30 times a second instead of 10, at the same accuracy. No new cable, no longer delay.
- **Worth it for the crop only, not built:** running the follower on the programme picture while the X70 is on air. It takes off another 60 ms. It needs changes in files that are not the detector's.
- **Not worth it:** telling from the body what he does next. His body does not show it early enough in these pictures.

All percentages are of the picture's width. Measured on two services (29 Nov and 27 Dec, two preachers), at the church PC's speed. "Unseen" means clips that no setting was chosen on.

## 1. News that is less old

How far the place the camera is steered by is from where he really is at that moment, rms, while he moves (27 Dec, 8 unseen clips, the plugin's own estimator):

| | delay | today | carried | gain |
|---|---|---|---|---|
| X70's own feed (now) | 184 ms | 1.81 % | 1.54 % | 15 % |
| programme picture | 124 ms | 1.42 % | 1.24 % | 13 % |
| both against now | | | 1.24 % | **31 %** |
| unrest of the place while he stands | | 0.275° | 0.280° | none |

And when the plugin can tell that he is setting off and not leaning (74 times he went, 75 he stayed; one false call in ten leans), after it first shows in the X70's own picture:

| | 7 of 10 told by |
|---|---|
| today | 0.21 s |
| programme picture | 0.17 s |
| carried | 0.13 s |
| both | 0.06 s |

**What the questions about the programme picture came to**

- **Cost.** The follower with the pose takes 56 ms a picture on the church PC, so it gets 8 to 15 pictures a second from any feed. 60 a second is not possible (the follower alone, without the pose, would need 96 % of a thread), and not needed once the place is carried. Scaling 1080p down takes 1.1 to 1.6 ms a picture here, so about 3 to 5 ms there: 10 to 14 % of a thread at 30 pictures a second. That is an estimate from this machine, not measured at the church.
- **Steadier?** No. The 1.5 times detail is thrown away: the follower looks at 255 pixels and the pose at 192. What helps is only that it is fresher.
- **At a cut.** It shows on the very first picture. Compare the programme picture with the X70's picture of the same moment, as `x70-feed-match` already does: at cuts the likeness was -0.16 to 0.03, in the fastest camera moves never under 0.46. A threshold of 0.25 is safe on what there is, but that is only 5 or 6 cuts of one service.
- **One time line.** Time of the picture = its arrival minus its feed's delay. The programme's delay is the X70's minus the offset `x70-feed-match` measures. 10 ms of error there is 0.2 % of the width at 5°/s, so the steps of 1/60 s are fine. Going back to the X70's feed, the first two or so pictures are older than what is known, and the estimator leaves them out already.
- **Where it pays most.** For a crop that is cut out of the programme picture. If the follower runs on that same picture, the place belongs to the very picture that is cropped, and nothing has to be guessed ahead.

**In the closed loop** (a simulated head with today's motor law) the gain is small: more than 20 % of the width off 2.11 → 1.41 % of the time, pans while he stands 16.1 → 13.6 %, turning back 1.78 → 1.53 a minute, and on the other set 3.61 → 3.45 %, 15.1 → 13.3 %, 1.59 → 1.06. The law waits on purpose. Fresher news helps the motor little and a crop without delay directly.

## 2. Knowing it before it shows

"Shows" = he has gone 2 % of the width from where he stood. Learnt on one service, judged on the other, in both directions: 384 times he set off, 48 minutes of standing.

**Before it shows**, while he stands, how many of the times he sets off are foretold:

| false calls a minute | his speed | all of his movement | and the body |
|---|---|---|---|
| 1 (27 Dec) | 8 %, too late | 14 %, 0.07 s before | 24 %, 0.13 s before |
| 1 (29 Nov) | 3 %, too late | 44 %, 0.07 s before | 33 %, 0.20 s before |
| 2 (27 Dec) | 13 %, too late | 27 %, 0.07 s before | 38 %, 0.13 s before |
| 2 (29 Nov) | 8 %, too late | 67 %, 0.07 s before | 44 %, 0.20 s before |

He sets off 5 to 7 times a minute while he stands. To foretell a quarter to a third of those, 0.13 to 0.2 s ahead, costs one false start a minute. Today's fault is pans that should not have been; this would add to them.

**After it shows**, he is going and not leaning (one false call in ten leans):

| after it shows | his speed | all of his movement | and the body |
|---|---|---|---|
| 0.00 s | 27 % | 39 % | 62 % |
| 0.13 s | 75 % | 83 % | 85 % |
| 0.27 s | 89 % | 90 % | 88 % |

The body is ahead for about a tenth of a second, right at the start, and then it adds nothing. Carrying the place gives about as much (the table above), for every movement and with nothing learnt.

**Where he will be**, error against the plain forecast:

| ahead | he stays | place + speed | speed, fitted | movement, learnt | and the body |
|---|---|---|---|---|---|
| 0.33 s | 2.23 % | 1.40 % | 1.17 % | 1.01 % | 0.96 % |
| 0.60 s | 3.85 % | 2.94 % | 2.53 % | 2.26 % | 2.15 % |
| 2.0 s | 10.4 % | 12.4 % | 9.4 % | 8.8 % | 8.3 % |

The body makes the forecast 5 % better. Two seconds ahead, nothing is much better than saying that he stays.

**Are the points too coarse or too seldom?** No. The plugin's own points, at the church PC's 9 a second and 0.07 s late, tell as much as a large model 15 times a second (area under the curve 0.89 and 0.90 at the moment it shows, 0.92 and 0.93 after 0.07 s). The reason is the picture and the person:

- A person who starts to walk shifts weight for about half a second first, but that is in the feet and the pressure under them. The feet and knees are out of the picture in these shots, and the pulpit often hides the hips.
- What is left is the lean of the upper body, and a preacher leans all the time without going anywhere: 133 leans and 143 starts in 28 minutes.

## What was built

`src/body-carry.hpp`. When a pose is ready, its picture is already old. The head and the upper half of the chest are cut out of that picture (small and grey), and the same piece is looked for in every picture that came since and in every new one. Each new pose gives a fresh piece, so nothing drifts. If the piece is not found, if he is covered, or if the pose is older than 0.6 s, nothing is made up: then it is as it is today.

- Not the whole torso: a pulpit in front of it stands still and held the place back by 0.03 s.
- It runs on a small thread of its own (`face-carry`) and never holds up the video or the follower.
- The head is looked for once more by itself, up and down, because the height is the face's and a head nods.
