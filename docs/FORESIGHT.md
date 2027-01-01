# Foresight without waiting

The smooth shot held the stream back two seconds so that the crop could know what comes. That is gone: the cameras are cut on a switcher in front of OBS, and every cut came two seconds late. The question here: how much of that knowledge can be had without waiting?

**Short answer.** About 0.16 s of it, not two seconds.

- **Worth it, built:** carrying the preacher's place to the newest picture (`src/body-carry.hpp`). The place in use was 135 ms old, 10 times a second. Now it is that of the newest picture, 30 times a second, at nearly the same accuracy (0.16° instead of 0.15° in its own picture). No new cable, no added delay.
- **Worth it, built:** carrying it on to the programme picture while the X70 is on air. That picture comes 50 to 70 ms sooner than the X70's own feed, so the place a crop needs is the place in the very picture that goes out. No second follower runs: the same small piece of picture is looked for there.
- **Not worth it:** telling from the body what the preacher does next. In these pictures the body does not show it early enough.

Percentages are of the picture's width. Measured on two services (29 Nov and 27 Dec, two preachers), at the church PC's speed. "Unseen" means clips that no setting was chosen on.

## 1. News that is less old

How far the plugin's own estimate is off while they move, rms (27 Dec, the 60 pictures a second of that recording as the programme, 60 ms ahead of the X70's own feed):

| | age of the place, against the X70's newest own picture | off in the picture that goes out, unseen (tuned on) | off against where they really are at that moment, unseen (tuned on) | unrest while they stand, unseen |
|---|---|---|---|---|
| before | 135 ms | 1.16 % (1.22) | 1.88 % (2.00) | 0.303° |
| carried, X70's own feed | 36 ms | 0.95 % (0.96) | 1.48 % (1.52) | 0.290° |
| carried, programme picture | 21 ms newer than it | **0.88 %** (0.88) | **1.29 %** (1.28) | 0.287° |

11 unseen clips and 12 tuned on. The last column but one is for a feed that shows the moment 184 ms late, as the X70's own does at church.

If the programme picture looks different, it still holds (unseen): darker, blurred, moved by 3 pixels and 0.5 % larger 1.15 %; the offset between the feeds wrong by 10 ms 1.35 % instead of 1.29 %.

How soon the plugin can tell that they are setting off and not leaning (74 times they went, 75 they stayed; one false call in ten leans), after it first shows in the X70's own picture. Measured with the first version of the carrying:

| | 7 of 10 told by |
|---|---|
| before | 0.21 s |
| carried | 0.13 s |
| carried, programme picture | 0.06 s |

**In the closed loop** (a simulated head, today's motor law, two sets of clips, the first version of the carrying) the motor's picture gains little, and not everywhere:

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
- **When they turn or lift an arm** the piece fits less well, and the place used to be given up. Now its left and its right half are each looked for alone. If both are where the whole is, it is still them. Somebody who walks past in front covers one half first, and then the two do not agree.
- **Somebody else near the preacher:** nothing is carried until two seconds after a look last saw them side by side (`look_pace::alone` in `src/work-pace.hpp`), and it is as it was before. Without that rule the steady places kept the tracker on a passer-by longer than before.
- It runs on a small thread of its own (`face-carry`) and never holds up the video or the follower.
- Tests, run on every push: `tests/test-body-carry.cpp`, `tests/test-work-pace.cpp` and, for the cuts, `tests/test-x70-feed-match.cpp`. The real thread class was also run on service clips with the thread checker, with cuts, stops and starts: no races, nothing left over from before a stop.

What else changed, on unseen clips (before / carried, the X70's own feed):

| | 27 Dec | 28 and 29 Nov | with somebody walking across |
|---|---|---|---|
| the place against where they are right now, 95 % | 1.93 / 1.34 % | 2.02 / 1.85 % | 2.05 / 2.06 % |
| the place against its own picture while walking, 95 % | 1.27 / 1.50 % | 1.80 / 2.13 % | 2.20 / 1.92 % |
| sideways jumps, a minute | 0 / 0.14 | 0.64 / 1.07 | 1.83 / 1.88 |
| face height, 95 % | 1.21 / 1.24 % | 1.36 / 1.28 % | 1.66 / 1.29 % |
| face height jumps, a minute | 0.14 / 0.55 | 0.53 / 0.53 | 1.07 / 1.02 |
| on somebody else | 0 / 0 | 0 / 0 | 0.95 / 0.90 % of the time, 6 / 5 times |

So each single place is a little rougher, and it is much newer.

**With somebody walking across** it is as good as before, not better. An earlier version of this page said 0.95 to 0.30 % on somebody else; that was luck on few crossings. On 216 new ones, drawn with other speeds, sizes and moments, the tracker was on somebody else 7 times before and 7 times with the carrying, for the same time. It was without the preacher's place 0.00 to 0.04 s longer at each crossing.

It runs only while the smooth shot is switched on (`x70shot::in_use()`), and not for five minutes after OBS has shown 2 % of its pictures late. Without it the tracking is what it was: the one call is `follow->see()` in `src/face-tracker-manager.cpp`.

## The programme picture

**How it works.** Each pose is made in the X70's own picture, and that moment is also there as a programme picture, since those come sooner. The piece is cut out of the programme picture of the same moment, at the place the pose gave, and looked for in the newer programme pictures. Nothing is ever searched for across the two feeds, so their brightness, sharpness and size do not matter. All places stay in the X70's own pixels and on its own clock, so the rest of the plugin, and the tracker's interface, are as they were.

**Only the part around them is made.** Making the whole programme picture small cost too much of OBS's video thread. So the tracker says first which part it wants: where the head and chest were last, how fast they go, room for turning round, and some more the longer ago that was. That is a seventh of the picture. Whatever would have to look at a pixel that was not made ends without a place, so a part never gives a place the whole picture would not. If nobody knows where they were in the last 0.3 s, no picture is made.

| the part against the whole picture | 11 clips the room was chosen on | 11 unseen |
|---|---|---|
| of the whole picture's places the part has too | 97.9 % | 97.9 % |
| of these the very same place | 99.4 % | 99.4 % |
| more than 0.05 small pixels apart (480 to the picture's width) | 0.6 % | 0.6 %, 5 pixels at most |
| off while they move, rms, in the picture that goes out | | 1.33 %, whole picture 1.33 % |
| unrest while they stand | | 0.293°, whole picture 0.293° |

The places that differ come right after a gap in the part, and until the next pose: the place is then taken from a neighbouring picture. Most of the missing 2 % is the first 0.2 s after the following starts. (1.33 % and not 1.29 % as in the table above: here the small programme picture is 480 wide, as in the plugin, and not 320.)

**Found in the very picture that goes out** (for after the service of 3 January 2027; the release of that day does not have it). With the small thread a place is there one or two pictures after the picture it belongs to. Between a picture's arrival and its drawing OBS leaves only 0.2 ms, and the thread needs 0.9 ms. So the same search now runs on OBS's video thread, in the picture that is about to be cropped (`follower_thread::find_in_programme`). It gives the place the small thread would have given, only sooner.

- **It became four times cheaper first.** Rows are compared eight pixels at a time (`src/grey-compare.hpp`), and a position that is already worse than the best one is not counted to the end. On 22 clips with 48,357 pictures a search takes 0.050 ms instead of 0.216 (95 of 100 under 0.14 instead of 0.50). The places are the very same in 21 clips. In the other one three more pictures have a place, 0.1 small pixels from that of the whole picture. There the old search counted a position to the end although it was already worse than the best one, ran into what had been left out of the picture, and gave up the whole place for it.
- **What the tracker refuses stays refused.** The place is told as a distance from the last one the tracker itself has taken, at most 0.15 s ago. If the tracker refused that one, nothing is told.
- **Who is sure of a place:** 93 of 100 pictures get one (22 clips replayed, 50,724 pictures; the real threads in real time: 92 and 95 on two clips). It was 87. In the others the piece is lost until the next pose, and the crop goes by the last places. Why, and what was done about it, is below.
- If another thread is just at work on the same pieces, the picture goes to the small thread, as before. Nothing waits.
- **A second gate of the same kind** decides whether the PC can take it: 60 pictures tried first, then the same limits for the part and the search together. If it does not hold, the small thread does the search, as before. The hidden setting `program_places_at_once` forbids it when it is false.

What it gains, as far as it can be told without the recording of 31 December:

| | places 33 ms after their picture | found in the picture itself |
|---|---|---|
| the log of 31 December with the released settings: the picture's speed follows theirs after | 0.358 s | **0.316 s** |
| ... hard pushes a minute, rms push | 0.43, 6.2 | 0.31, 6.2 |
| the loop test (8 runs each): sets off after them | 0.34 s | **0.30 s** |
| ... off the middle: a lean, a step, a walk | 1.30, 2.60, 5.41 % | 1.24, 2.56, 5.24 % |
| ... hardest push: a lean, a step, a walk (limit 0.35) | 0.321, 0.301, 0.274 | 0.329, 0.307, 0.280 |

(In the log's rows the places are made from their smoothed path, with noise and with gaps like the real ones.) So it is 0.04 s. Taken off the 0.16 to 0.20 s measured on the recording, that makes 0.12 to 0.16 s. In the loop test the pushes are 2 to 3 % harder.

On the recording of 31 December itself (three stretches in the picture, together 75 s; the places taken to be as much newer as they are on average, a missed picture as old as with the small thread):

| places | follows after | hard pushes | rms push |
|---|---|---|---|
| the release of 3 January | 0.16 to 0.20 s | 11 to 12 | 10.1 |
| in the picture itself, 13 of 100 without one | 0.14 s | 10 | 10.1 |
| **... 7 of 100 without one, as it is now** | **0.12 s** (0.17, 0.13 and 0.05 s) | 12 | 10.1 |
| ... none without one | 0.12 s | 12 | 10.1 |

So it is 0.12 s by calculation, as soft as before, and finding them in every picture would not make it less. **It has not run on the real camera yet.**

**Why a picture has no place.** Of 100 pictures, on the 22 clips:

| | before | now |
|---|---|---|
| the piece fits only so-so, and its two halves are not where the whole is | 10.0 | 4.1 |
| it fits badly (covered, blurred, turned fast), or the new pose is somebody else's | 1.7 | 1.5 |
| a new pose, but no picture kept of its moment | 0.9 | 0.9 |
| the follower has just started | 0.2 | 0.2 |
| the end of the part that is made | 0.1 | 0.1 |
| **together** | **13.0** | **6.8** |
| the other thread is just at work on the pieces (real threads, one clip; comes on top) | 1.2 | 1.2 |

Usually it is lost in one picture and the 4 to 7 after it go without as well, until the next pose. So it was neither the part's edge nor the other thread. In the largest group it is not the brightness either (2 % of the difference): one half sits about 2 small pixels aside, often each half another way. That is how a jacket opens, or a chest turns a little.

- **So the picture before is asked too:** what they looked like 16 ms ago, looked for in this picture, each half by itself. If both halves are where the whole piece is, the place counts, up to a difference of 4000 instead of 2800. After a new pose the way the piece before has gone does the same.
- **Each half by itself, because of people who walk across.** With the whole of the last picture as the witness even more places were found (95 of 100), and the place went along with somebody who walked past in front, by 11.6 small pixels. The test for that caught it; on the recordings it did not show. 288 more crossings were drawn, slow to fast, from both sides, stopping in front, in like clothes and others, 30 and 60 pictures a second: where the old version was right the new one is, and it is never further off than 0.3 small pixels more. Of its 877 additional places 134 are more than 3 small pixels off, next to places of the old version that are too (there the pose itself is wrong).
- **On the 11 unseen clips** 88 became 93 of 100. The places are as exact as before (0.70 %), the steps from picture to picture smaller (rms 0.105 instead of 0.114 %, 99.9 of 100 under 1.09 instead of 1.24 %). With somebody drawn in who walks across (28 and 29 Nov): as long without their place, and as long on somebody else, as before.
- **What got a little worse,** with the X70's own feed alone: the place against its own picture while walking (95 %) by 0 to 0.08 % of the width, and in one of the five unseen sets one face height jump more.
- It costs 0.041 instead of 0.035 ms a search (four clips).
- Tried and left out: looking for a lost piece again in the next pictures. It brings 0.2 of 100.

**Can a place be younger than its picture?** No, not without paying for it.

- In OBS there is nothing newer. Without buffering it throws away all but the newest picture before it draws ([`ready_async_frame`](https://github.com/obsproject/obs-studio/blob/master/libobs/obs-source.c)). The half picture between arrival and drawing is time in which nothing new has come. With "Buffering" on, newer pictures do wait, but in a list of OBS's own that no plugin can read.
- The X70's own feed comes 50 to 70 ms later.
- The place can be carried ahead by its own speed (a line through the last 0.1 s). On the log of 31 December, with the released settings:

| ahead | follows after | rms push | hard pushes a minute | out and back |
|---|---|---|---|---|
| nothing | 0.316 s | 6.2 | 0.31 | 3.7 |
| 15 ms | 0.296 s | 6.4 | 0.43 | 3.9 |
| 30 ms | 0.279 s | 6.7 | 0.55 | 4.2 |
| 50 ms | 0.252 s | 7.0 | 0.92 | 5.2 |

That is the planner's own bargain once more, quicker against softer, so it is not built. What is left of the lag is the softness that was asked for.

**What the tracking core does with it** (`shot_desk::ask`): the place is put on the stage when the filter asks where to look, before it is answered, and the same place is left out when it comes a second time through the tracker. The filter hands it over with that question, so the interface number stays as it is and an older core simply does not read it. Where the head's reports do not reach up to that picture yet, the place waits for them, as every other does.

**At a cut: is this picture the X70's?** `feed_match::live()` in `src/x70-feed-match.*` answers for the newest picture, at once.

- A picture belongs to the same shot as long as it goes on from the one before, and from the one before that (0.4 alike).
- Every own picture is compared with the programme picture of its moment. What that says holds for the newer pictures of that shot, for up to 2.2 s without a new own picture (a busy USB bus).
- Right after a cut there is only the newest own picture, 50 to 90 ms older. It has to be clearly alike (0.5). In doubt the answer is no: no place, no crop.
- After every cut the carrying starts from nothing. A place is never carried from one shot into another.

| on real pictures | |
|---|---|
| the X70 against the other cameras, 9.8 million pairs (27 Dec) | never more than 0.35 alike; the same preacher at the same pulpit 0.24 |
| one picture to the next with the X70 on air, 129,270 pictures | never less than 0.67 |
| 19 real cuts in three recordings, one picture to the next | never more than 0.14 |
| made-up cuts between real stretches: 50 to 90 ms apart, noise, up to 8 % of the pictures lost | 2,785 cuts to the X70 and as many away: no picture of another camera was ever taken for the X70's. The X70 was known on its first picture 2,775 times, the other 10 times within 0.07 s |
| the same again with the rules as they are now, 27 Dec and 29 Nov | 2,394 cuts to the X70 and as many away: all right on the first picture |
| fades of half a second | the X70's from 0.32 s on, no longer after 0.37 s (at most 0.53); 1 wrong picture in 1,173 fades |
| fades of a second | the X70's from 0.55 s on, no longer after 0.64 s (at most 0.93) |
| **false drops**: whole recordings, each shot of 20 s or more as if the X70 were on air all through it | |
| 27 Dec, 1.8 h, 60 pictures a second | none; also none with titles coming and going, none in 682 stalls of the own feed of 1 or 2 s |
| 28 Nov, 0.16 h, 30 a second | none, the same |
| 29 Nov, 2.9 h, 30 a second | 10 (26 pictures in all), where a close-up camera is swung round fast or somebody covers it; none in the 68 minutes of the preacher at the pulpit |

So the threshold does not rest on 5 or 6 cuts any more. But all of this is one church's cameras. In the whole recordings the own feed is made from the programme (a tenth of a second later, every second picture, noise), because nobody has recorded the two together.

**Known limits**

- A blend of 0.05 to 0.1 s is neither a cut nor a fade: 2 or 3 pictures of the next camera are still taken for the X70's. The switcher cuts hard, so this should not come up.
- If the switcher fades to another camera while the own feed stalls, the X70's crop can stay on for up to 2.2 s. At a hard cut it does not.
- The offset between the feeds has to be known before pictures are handed on. It is learnt while the X70 is on air and moves (2 s in the middle, 5 s at most in 9 of 10 shots). Its first value is up to 16 ms off and settles within a second or so. The smooth shot keeps the last one for the next start.
- It is used only while the tracker looks at the whole picture of the X70, and only while nobody else is near the preacher.

**Cost**

| | here | church PC (estimated, 2.5 to 3 times) |
|---|---|---|
| the part of a 1080-line programme picture made small, on OBS's video thread | 0.06 ms (NV12, YUY2), 0.09 ms (BGRA); 95 of 100 under 0.16 | 0.15 to 0.3 ms |
| the part and the search in it, on OBS's video thread, everything out of cold memory | 0.17 ms (NV12), 0.28 ms (BGRA); 95 of 100 under 0.25 and 0.36 | 0.4 to 0.5 ms, 0.7 to 0.8 ms |
| ... the whole picture, as it was at first | 0.45 to 0.5 ms, 0.9 ms (BGRA) | 1.4 to 2.8 ms |
| is it the X70's, on OBS's video thread | 0.07 ms | 0.2 ms |
| the carrying thread, both feeds | 4 % of a thread | 10 to 12 % |

- OBS's video thread never waits for the tracker: if the lock is taken, the picture is left out. The plugin's own threads were run in real time at the church PC's speed with 60 programme pictures a second. Half of the calls took under 0.013 ms, 99 of 100 under 0.11 ms, the worst of more than 10,000 took 1.2 ms (nothing there has precedence over other programs). With 3 of 4 cores kept busy by other work, 197 calls in 20 s took over 1 ms, 6.2 ms at most. None of them waited for the tracker: the system had put the thread aside each time. The gate measures such time too, so on a PC that busy it can close.
- The last column takes the church PC to be 2.5 to 3 times slower, as it is with the body model. For comparing rows of pixels that is likely too much, but it has not been measured there. If it is right, the second gate (0.5 ms on average) will just let NV12 pass and not BGRA. The log tells.
- With more busy threads than cores (6 on 4) the pose comes only 1 to 2 times a second. Then the carrying runs out between two poses and the place is old, as it was before. The video thread still does not wait.

**The plugin decides by itself whether the PC can take it** (`src/x70-places-gate.hpp`). After the smooth shot is switched on, 60 pictures are made, timed and thrown away. The tracker gets them only if

- one takes under 0.5 ms on average, and 95 of 100 under 1.5 ms,
- OBS needs less than 75 % of the time it has for a picture, or less than 90 % while it shows none late (under 0.1 % in the last 20 s; a single picture does not count, which in the first 17 s would be more than that), and
- OBS does not show pictures late (from 2 %, as in the dock).

This is checked with every picture. As soon as one of them fails, it stops at once, for five minutes, and is then tried again. The places then come from the X70's own feed. Every change is one line in OBS's log, with the numbers and the reason, and the line every minute ends like this:

`the program's pictures for the tracker: on, 3152 handed on, 0.003 ms each (most 0.07 of 3212); 0.22 ms of work a picture (most 0.45); OBS needs 4.6 ms of 16.7 for one; looked for in the very picture that goes out: on, found in 3092 of 3152, 0.003 ms each (most 0.07)`

(From a test with small pictures; the numbers say nothing about the church.) The filter's setting `program_places`, which is not shown, forbids it when it is false.

**When it changes between the two feeds.** With a change every 3 s on the 11 unseen clips, 143 changes: in the quarter of a second after one, the place moves 15 % more from picture to picture than it does otherwise (rms 0.148 against 0.129 % of the width). The large steps are as large as ever: 99.9 % of them under 1.1 %, without changes 1.4 %. One change had a step of 3.1 %, the largest without any is 3.0 %. The place 0.184 s ahead, which the crop aims at, is rougher: 0.33 against 0.26 to 0.28 % rms, and one change had a step of 7.4 %, where the largest without any is 6.0 %. So a change is nearly, but not quite, lost in the usual unrest.

**What this rests on.**

- Proven in tests that run on every push: the part against the whole, somebody who walks out of the part, the gate with made-up costs.
- Proven in a real OBS core (`tests/test-x70-smooth-shot.cpp`, not among the tests of every push): five ways of timing, 658 to 876 pictures handed on in 22 s, none of the other camera, the presenter where they belong in every one. Forbidden by the setting: none. The place found in the very picture was used for exactly that picture each time (about 810 pictures in each run), and when looking was made to take 0.8 ms it stopped after the 60 tries.
- One of the OBS runs, in which the tracker answers at once (`X70_TEST_HAND_MS=0`), now and then has two breaks in the sound and the sound 21 ms off. It is not the filter: in turns it came up in 1 of 6 runs with the filter and in 1 of 6 without it. Where it comes from is not known.
- Shown on recordings only: how good the places are. Both feeds come from the same recording of the stream (640 by 360), so the difference between a USB camera picture and a capture card's is only imitated.
- **Not proven:** anything at the church. The costs there are estimates. On 27 Dec OBS showed 9 % of its pictures late there while the camera followed, and 1.3 % at rest. If it were like that again, both the gate and the carrying itself stay off for most of a service, because both stop from 2 %. On 31 Dec, with the unused NDI outputs off, it was 7 of 554,038 pictures in all.

## Sources

- Slow detector, fast tracker, caught up by replaying the movement since: [MOVEX](https://arxiv.org/abs/2104.08918v2). It uses optical flow. Here flow slipped to the background, so a cut-out piece is used.
- A speed forecast can drive a pan-tilt camera the wrong way when the delay is long and varies: [tracking and latency control with an off-the-shelf PTZ camera](https://www.scitepress.org/PublishedPapers/2014/46741/46741.pdf).
- The shift of weight before a first step lasts about half a second: [gait initiation study, 2021](https://www.frontiersin.org/journals/human-neuroscience/articles/10.3389/fnhum.2021.709780/pdf).
- The OBS forum's thread on [the plugin this one comes from](https://obsproject.com/forum/threads/face-tracker.144419/) has advice on tuning against overshoot, none on foresight. No study was found that gives a lead time from body points in video.
