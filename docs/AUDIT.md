# X70 auto-tracking: independent audit

29 Nov 2026. Covers `bigmes-rgb/obs-face-tracker` (branch `low-cpu`, plugin build 40) and `bigmes-rgb/x70-head` (branch `main`, head build 42), measured against the goal in `docs/HANDOFF.md`: an unattended camera that frames the preacher like a skilled operator. It should be calm when he is calm, move while he moves, stop when he stops, keep correct headroom and never switch people.

The measurement scripts used here are in `docs/audit/` so every number can be reproduced.

**Update, 30 Nov 2026: the plan below has been implemented and tested offline. See `docs/IMPLEMENTATION.md`.** On his real movements from the footage, the new design:

- does 57 % of its travel while he moves;
- moves during 4 % of his standing time;
- makes 0.5 reversals a minute.

One pass condition was revised with evidence: lag 0.85 s instead of 0.7 s, because staying calm on single steps inside the box costs about 0.15 s.

None of it has run on the church PC yet.

---

## 1. The short version

**The camera does not move with him because of how the following rule is built, not because of detection.** The detector finds him almost all the time and the new per-frame follower knows where he is to within about half a percent of the picture. The rule that turns that knowledge into camera movement has three built-in problems:

1. **It waits.** It starts only after he has been outside the box for 0.6 s, or above walking pace for 0.5 s. On top of that sit two smoothing stages in series, one in the plugin and one in the head (about 0.2 s each), and an unmeasured video delay. In total the camera reaches half his speed about 1.1-1.3 s after he starts.
2. **It re-centres after he stops.** Once moving, it keeps going until he is back near the middle. Because it started late, he is far off-centre when he stops, so most of the camera's travel happens after he has stopped. That is exactly what you see.
3. **It can overshoot and swing back.** It works out his speed in picture pixels while the picture itself is moving. Its guess of the camera's own speed runs ahead of what the picture shows, so his estimated speed is wrong whenever the camera starts or stops, and the rule feeds that wrong speed forward.

**Measured on your 28 Nov footage**, on the part of the recording where the camera moved:

- Only **15 %** of the camera's travel happened while he was moving; the other 85 % happened while he stood still.
- The camera's movement followed his by about **2.2 s**.
- At 8:32 he walked about 40 % of the picture width to the left in 2.5 s. The camera did not move until he was 38 % of the width off-centre (the edge is 50 %), then panned slowly for 7 s after he had stopped.

**A simulation of the current rule** (ported line by line, with the head's own smoothing) reproduces this. It also predicts that **build 40 will swing back and forth more than build 37**, not less. The follower makes the plugin believe its delay is small, so it lifts the safety caps, while the real delay (video path plus the two smoothing stages) is unchanged. This has not been seen live yet. It is the first thing to check.

**What industry does instead.** Sony, Panasonic, Seervision/Vinten and the published research all use the same structure:

- Estimate where the person is in the camera's own angles, not in picture pixels.
- A tolerance zone with two edges: start moving at the outer edge, stop when he is back inside an inner edge.
- Travel at his speed while he walks.
- One smooth speed-up and slow-down profile, in one place.
- Re-centre a still speaker only slowly, after a wait.
- Keep tilt almost locked.

**The same simulation with that structure, driven by his real movements from the footage:**

- 50 % of the camera's travel while he moves, instead of 15-35 %.
- The camera reacts about 0.65 s after him, instead of 1-2 s.
- The camera is still for 94 % of the time he stands still, instead of 74-88 %.
- No back-and-forth after stops.

**What no design can do.** About 0.3 s of delay is physics (video path plus estimation). 39 of his 42 moves in the footage were single steps lasting under 1.2 s, and nothing can travel *with* a step that short. The right answer for those steps is to stay still if he stays well framed, which the recommended design does on purpose.

**Do now (about 30 minutes, no code):**

1. Turn the head's automatic update off. It can install a new build mid-service when the camera has been still for 5 minutes.
2. Set the head's "Soft start and stop" to 0.2 s. In simulation this halves the back-and-forth.
3. Set OBS to 30 fps and, at the same time, lower Kp pan and Kp tilt by 6 dB. This keeps the camera speed the same.
4. Record 5 minutes with build 40 in a service.

The full ranked list is in Section 9 and the staged plan in Section 8.

---

## 2. What was measured, and the limits

| Source | What it gave | Limits |
| --- | --- | --- |
| Service footage, 28 Nov morning (9 min 40 s, 640×360, 30 fps, 17,395 frames) | The plugin's own detector and pose on every frame (`tools/footage_extract`, YOLOX-nano, MoveNet); camera movement measured from the background (`docs/audit/egomotion.py`); his position on the stage = position in the picture + camera turn | Streamed program with a lower-third banner, so the bottom 100 px were excluded. It is not recorded whether the X70 was on the tracker or a volunteer for the tight shots (Section 5.2). |
| OBS log "Core22" (28 Nov evening, 18:28-21:26, 151 X70-STATS minutes) | Look age, detector compute, frame lag, camera-link events | Plugin **before build 36** (no `held=`/`follow=` fields); much of the evening the X70 was off air or tracking was blocked. Nothing in it tells how builds 36, 37 or 40 behave. |
| Code: plugin (≈ 11,600 lines), head and joystick firmware (≈ 1,900 lines + pages) | Everything in Section 4 | |
| Closed-loop simulation (`docs/audit/loopsim.py`) | Current law ported line by line from `tick_filter`; presenter Kalman as `presenter-tracker.cpp`; follower or detector timing; head easing as `motionTick`; VISCA sending | The video path delay is assumed (100 ms) because it has never been measured. Gains are assumed calibrated. The proposed law is a sketch to show what the structure can do; it is not tuned. |
| Web research (vendor manuals, papers, practitioner write-ups) | Section 6 and Section 10 | Reddit could not be reached. No vendor publishes latency figures. |

**Biggest gap:** there is no flight recording from any build, and no live log from builds 36, 37 or 40. Until one exists, the behaviour of the current builds is known only from simulation.

---

## 3. What is good and should stay

- **Detection.** The presenter is found in 99.8-100 % of frames. Aiming at the shoulder and hip core rather than the box centre was the right call: it measured better on footage and ignores arm gestures.
- **The detect-slowly, follow-every-frame pattern** (YOLOX + MoveNet looks, NanoTrack in between) is what commercial trackers do. Re-checked here on 2 minutes of footage: while he moves, the error in "where is he now" falls from 1.7 % to 0.6 % of the width (worst 1 %: 7.0 % to 3.7 %), with one follower start in 2 minutes.
- **Per-person tracks with a presenter lock and a manual lock** match broadcast practice. Manual mode never gives the lock away.
- **Head motion control.** It has its own task and core, a timing watchdog, a stall safety net, braking curves to the limits, limits only with both ends set, non-blocking replies to OBS, deadmen for the page (0.6 s) and the tracker (3 s), and the joystick always wins (3 s). This is the same set of safety behaviours as professional heads.
- **The head reports whether it is obeying** (blocked, joystick in hand, at a limit, motors off). This was a good root-cause fix.
- **Telemetry.** The flight recorder, the per-minute stats and the head diagnostics. The tooling exists; it needs to be used.
- **Way of working.** Offline replay against real footage before shipping, named choices with numbers underneath, plain-language comments.

---

## 4. Findings, area by area

Severity: **High** = visibly hurts the stream or risks a failure during a service. **Medium** = limits how good it can get, or makes it fragile. **Low** = tidiness or future risk.

### 4.1 Following law: the main cause of "moves after he stops"

**What it does now** (`tick_filter`, `src/face-tracker-ptz.cpp:1307-1578`).

- It works on the error between the presenter and the framing point, in picture pixels.
- It enters a "moving" state after 0.6 s outside the tolerance box (Normal), or after his speed has been above 10 % of the width per second for 0.5 s.
- While moving it commands `pull × error + his speed` and smooths that command (critically damped, w = 10/s).
- It leaves "moving" only when he is back within a quarter of the box and nearly still.
- The head then smooths the command a second time (`trackRamp`, 0.5 s).

| Finding | Evidence | Severity |
| --- | --- | --- |
| **Re-centring is the stop rule.** Once moving, the camera keeps going until he is back within 25 % of the box. With about 1 s of lag the error is large at the moment he stops, so most of the camera's travel happens after he stops. This is by design, not a tuning problem. | Simulation of the ported law, detector only (build 37): the camera starts 0.95 s after him, keeps moving 3.1 s after he stops, and travels 46 % of the width after a 35 % step. With anticipation at 0 it no longer overshoots, but then nearly all of its travel happens after he stopped. | High |
| **His speed is estimated in picture coordinates**, as picture speed plus a model of the camera's speed. The model (a 0.2 s lag of the command) leaves out the video path, the follower and Kalman lag, and the head's second smoothing. Whenever the camera starts or stops, the two terms are out of step, so his estimated speed is wrong by roughly the camera's own speed. The law then feeds that false speed forward. | Simulation: removing the feed-forward removes the overshoot (7.7 % → 0 %). Keeping it gives 1 reversal (detector) to 4 reversals (follower). The oscillation that build 29 fixed by capping `pull` has the same mechanism; the cap treated the symptom. | High |
| **Build 40 is likely to swing back and forth more, not less.** The follower makes the plugin's latency figure small (about 0.06 s), which lifts the latency cap on `pull` and the fade on feed-forward. But that figure leaves out the video path and the two smoothing stages, which are the larger part of the real delay. | Simulation, 100 ms video path, 35 % step: build 40 gives 4 reversals, 15 % overshoot, and the camera still moving 6.2 s after the stop. The detector alone gives 1 reversal and 3.1 s. On the real movements from the footage: 11 reversals a minute against 1.8 (Section 5.4). **Not yet seen live.** | High (risk) |
| **Two smoothing stages in series.** The plugin smooths its command (about 200 ms delay) and the head smooths it again (`trackRamp` 0.5 s, about 210 ms). Each looks harmless; together they add about 0.4 s and make the loop prone to overshoot. A head with `trackRamp` 1.0 s keeps swinging in simulation. | `face-tracker-ptz.cpp:1564-1568`, `x70_head.ino:335`. Sweep with build 40: ramp 0.2 s → 2 reversals; 0.5 s → 4; 1.0 s → 6 and no settling. | High |
| **The start rule waits for evidence that takes about 0.5 s to gather** (0.6 s dwell, or 0.5 s above walking pace), on top of the delays above. | Ported law: first camera motion 0.87-1.0 s after he starts, in every scenario. | Medium |
| **Speed units depend on OBS's frame rate.** The command sent is `zone_cmd × second × 10^(Kp/20) / sqrt(W·H)`, where `second` is OBS's frame interval. At 60 fps the camera turns half as fast as at 30 fps for the same setting. The gain learning (bounded 0.5-2) and the phone page's "good Kp" formula (which contains FPS) partly hide this. Converting a picture speed into degrees per second goes through five factors that must agree: Kp in dB, OBS fps, picture size, the head's `trackScale` and the gear ratio. The one that actually matters, the field of view in degrees, is not among them. | `face-tracker-ptz.cpp:1622-1644`, `pages.h:502`. The church PC runs OBS at 60 fps (log line 58). | Medium |
| **Gain "learning" from the background** is a workaround for not knowing the camera's angle. It is slow (3 s), bounded, and wrong while another camera is on air (since build 36 this is handled by holds). | `face-tracker-ptz.cpp:1354-1397`. Log: 0.70 was learned for 40 minutes while the head was blocked (before build 36). | Medium |
| **Tilt** follows the pose head with half pull and no feed-forward, plus a `must` rule at the picture edge. Operators almost never tilt during a sermon, and small nods and bows should never move the camera. Sony offers a pan-only scope; Disney's research held tilt constant because tilt changes are "highly unaesthetic". | `face-tracker-ptz.cpp:1550-1558` | Medium |
| **Lead room and "looking room"** are implemented and sensible. Lead room is applied as an offset to the error, so it also feeds the stop and re-centre problem. | `face-tracker-ptz.cpp:1401-1417` | Low |

### 4.2 Latency: where the delay comes from

This is the delay from a change in his movement to a visible change in the camera's movement, for the current design with the follower. "Measured" means from logs or footage; "estimated" means from the code or typical figures.

| Stage | Delay | Source |
| --- | --- | --- |
| Lens → HDMI → V-8HD → Cam Link → OBS | 60-200 ms (estimated; **never measured**). Roland lists up to 4 frames for HDMI inputs on sibling switchers. | device figures |
| Wait for the next analysed frame (one every 33 ms) | 0-33 ms | code |
| Follower compute and hand-over | 10-25 ms | 3.6-6 ms measured offline |
| Kalman speed estimate (follower, 30/s) | 130 ms to half, 170 ms to 90 % | computed from the code's filter constants |
| Error smoothing + speed smoothing in the law | 60 + 120 ms | code |
| Start rule (dwell, or walking pace held) | 500-600 ms | code |
| Plugin command smoothing | about 200 ms | code (w = 10/s) |
| VISCA send (at most 25 a second) + Wi-Fi | 10-50 ms | code; spikes of 50-300 ms are reported on ESP32 Wi-Fi even with power saving off |
| Head tracking smoothing (`trackRamp` 0.5 s) | about 210 ms | firmware |
| **Total, until the camera reaches half his speed** | **about 1.1-1.3 s** | sum; the simulation gives 0.9 s to the first visible motion |

With the detector alone (builds up to 37) the measurement part is a look every 250 ms that is 160-260 ms old when it arrives (church PC log, median 254 ms), so worse.

The largest items are not the computer vision. They are the start rule (about 0.55 s) and the two smoothing stages (about 0.4 s), and those are design choices that can be removed. The video path is unknown and must be measured once.

### 4.3 Estimation: picture coordinates versus stage coordinates

Everything is estimated in picture pixels while the picture itself moves. That one choice is the root of three separate workarounds in the code: the background-speed measurement, the "camera rate" model and the gain learning.

Broadcast robotic heads and the commercial trackers estimate the subject in the head's own angles:

> subject angle = head angle when the picture was taken + pixel offset × degrees per pixel

The X70 head already knows its angle to 1/300 of a degree, because it counts its own steps. It already answers the standard position question (`8x 09 06 12 FF`, `x70_head.ino:418`). What is missing:

- a timestamp on both sides;
- a one-off measurement of the video delay;
- a one-off measurement of the degrees per pixel.

In stage coordinates the camera's own movement does not appear in the estimate of his movement. "Travel with him" then becomes safe at any speed, and a stop is seen as a stop. Control engineers call this arrangement a Smith predictor: the standard answer when a loop has a known delay.

### 4.4 Detection and tracking technology

| Item | Finding | Severity |
| --- | --- | --- |
| Detector | YOLOX-nano/tiny on ncnn is a sound, licence-clean choice (Apache-2.0 / BSD-3). Real compute on the church PC is **49-87 ms per look including pose** (`last_ms` in the log), not 80-170 ms. The "about N ms" figures in the log are measured from hand-over to collection, so they come in steps of the frame-copy interval (82, 99, 166 ms). Here: 25.9 ms detector + 10.7 ms pose per frame. Published CPU figures for similar models with OpenVINO are 5-15 ms, so a benchmark is worth doing, but it is not the main lever. Avoid Ultralytics YOLO (AGPL-3.0). | Medium (diagnosis) |
| Look age | 160-260 ms (median 254 ms) on the church PC, mostly waiting. A finished result is collected only when the next frame is copied (every 83 ms at `track_fps` 12), and the next look is staged only on a tick after the interval has passed. | Medium |
| Pose | MoveNet Lightning on the presenter only, at the look rate. Well used for the head point, the shoulder/hip core and facing direction. Ankles are available but unused, and the feet are the best cue for "he has stopped". | Low |
| Follower | NanoTrack on every frame, with the detector as referee: the right pattern. Its box is learned relative to the body core, which is good. Untested live, and untested with someone crossing in front, because the footage tool feeds one person per frame. | Medium (untested) |
| Identity | One track per person (association by distance and clothing, ByteTrack-like), presenter lock, manual lock, lock hold 10 s. The clothing signature is a 4×4×4 colour histogram, which is weak when two men in dark suits stand under the same light (the footage has several speakers like that). In automatic mode the lock goes to the **biggest** person after 10 s without a sighting. Sony registers up to 40 faces to keep the main subject; current open-source practice is a small re-identification network (OSNet-x0.25: 0.08 GFLOPs). | Medium |
| Threads | Detector thread at LOWEST priority, follower at BELOW_NORMAL, both single-threaded. Reasonable on a 4-core / 8-thread i7-7700, but LOWEST invites starvation by OBS's encoder, NDI and browser threads. That may explain part of the 2-3× gap to the cloud machine. | Low |

### 4.5 OBS plugin: frame path, threads, CPU

| Finding | Evidence | Severity |
| --- | --- | --- |
| The 1080p frame is scaled and converted to 960×540 BGRX **inside OBS's video thread** (async filter callback). It is then copied into a newly allocated frame object every time: about 2 MB, 30 times a second while following. OBS reported **2.8 % of frames lagged due to rendering** in the 28 Nov evening stream at 60 fps (16,671 of 587,113). The plugin is one plausible contributor; it has never been isolated. | `face-tracker-ptz.cpp:1949-2063`, `texture-object.cpp`; log line 7334 | Medium |
| OBS at 60 fps doubles the per-frame cost and halves the speed scale (4.1). 30 fps is enough for a church stream. | log line 58 | Medium |
| The flight recorder (MJPEG + CSV) is a good design, but no recording has been received yet. | HANDOFF | High (blind spot) |
| The X70-STATS "moving %" counts the law's moving state, not real camera motion. Before build 36, "seen" also counted another camera's picture. | Log: "moving" 100 % in minutes where his top speed was 1-4 % of the width per second | Low |
| **Plugin presets save only the old PID keys** (`Kp`, `Ki`, `track_x`…, including the upstream typo `e_nonlineaeer_*`). None of the framing settings (headroom, tolerance box, strength, lead) are saved, so presets do nothing for this law. This answers the open question in the handoff. | `face-tracker-preset.cpp:33-62` | Medium |
| Upstream code paths are still compiled and selectable: dlib HOG and CNN face detectors, per-face correlation trackers, PID with integral and derivative, nonlinear dead band. | 54 references | Low |

### 4.6 Head firmware and motion control

| Finding | Evidence | Severity |
| --- | --- | --- |
| **Automatic firmware update can start during a service.** The head checks GitHub every 10 minutes and installs a new build when nothing has moved for 5 minutes. A calm preacher with a still camera is exactly that situation. `autoUpdate` defaults to on. Professional equipment never updates itself while it may be on air. | `x70_head.ino:83, 946-950` | High |
| A second smoothing stage on tracking commands (4.1). | `x70_head.ino:335` | High |
| Position is open loop: steps are counted and saved to flash after 2 s at rest. A slip, a stall or a hand-turned head silently moves every preset and limit. There is no home switch and no output encoder. | `x70_head.ino:372-375` | Medium |
| No position streaming or timestamps. They are needed for 4.3. | | Medium |
| Holding current is half of 600 mA, with StealthChop. Fine for pan; on tilt it depends on balance (check on the bench). StealthChop loses torque at speed, and no StealthChop→SpreadCycle threshold is set. The tracking speeds are well inside StealthChop's range. | `configure()` | Low |
| Good: limits with braking curves, both ends required and sorted; joystick priority for 3 s; deadmen; motion task on its own core with timing telemetry; non-blocking replies; Wi-Fi power saving off on both boards. | | Good |

### 4.7 Joystick box

Smoothing, hysteresis, learned centre and range, a plausibility check at start-up, and events sent three times with ids: all solid. Two small points:

- An mDNS lookup blocks the loop for up to 1.5 s while the head is not answering. It only happens with the stick at rest.
- The box accepts Wi-Fi details, direction flips and update orders from any device on the network, without a password (`x70_joystick.ino:265-280`).

**Severity: Low.**

### 4.8 Web pages and settings

| Finding | Evidence | Severity |
| --- | --- | --- |
| Tracking feel is set in two places: on the head (`trackScale` "gentleness", `trackRamp` "soft start and stop") and in the plugin (strength, sensitivity, Kp). The head values change the plugin's loop gain and delay without the plugin knowing. This breaks "one place per setting". | `pages.h:403-405`; the plugin's defaults comment assumes "the head's tracking speed scale at 0.2" | Medium |
| The phone page still exposes Kp in dB, with a "good" range computed from FPS and field of view. Owner-facing settings should be in plain units, or derived automatically. | `pages.h:500-502` | Medium |
| The phone page's table of tolerance-box heights for each sensitivity (12/20/28 %) disagrees with the plugin's (10/14/20 %). The plugin wins, so until the page re-reads, it can show a number that is not in force. | `pages.h:506` vs `face-tracker-ptz.cpp:82` | Low |
| The default device password `x70head123` is in the public code and README. OTA updates and the Wi-Fi page are protected only by it. | `x70_head.ino:26` | Medium |

### 4.9 Hardware (MH-430 conversion)

Calculated from the saved gear ratios (pan 4.22, tilt 3.03 motor turns per head turn) and 128 microsteps:

| Quantity | Pan | Tilt |
| --- | --- | --- |
| One microstep at the camera | 0.0033° | 0.0046° |
| One full motor step at the camera | 0.43° | 0.59° |
| Tracking top speed (`trackScale` 0.2 × 120 °/s) | 24 °/s | 16 °/s |

For a full-body shot from about 20 m (about 13° wide, 1920 px), one microstep is about half a pixel, so resolution is not the limit. Three things have not been measured and could be:

1. **Backlash** in the MH-430's own gear stage. This head family is known for jerky starts and stops, and Bescor's own manual admits irregular slow tilt. Every reversal of pan direction would give a dead time and then a jump. The current law reverses often (Section 5).
2. **Microstep non-linearity** at very slow pans. With only 4.22:1 after the motor, one full step is 0.43° at the camera, and a microstep position error of a few percent of a step repeats every 0.43°. At a slow reframe (0.1-0.2 °/s) that is a ripple of about 0.3 Hz, which may be visible. Measure it with the camera on a distant straight edge.
3. **The quick-release plate and pan joint loosening** (already reported). Any give there turns into overshoot in the picture.

### 4.10 Code quality and tests

| Finding | Evidence | Severity |
| --- | --- | --- |
| The framing law is one 454-line function with 186 numeric literals. It mixes statistics, safety holds, learning, estimation, the state machine and output scaling. That makes it hard to reason about and impossible to test on its own. | `tick_filter` | Medium |
| There are no unit tests of the law or the tracker. CI only checks formatting, compiles, and loads the plugin. Behaviour changes rely on offline scripts run by hand. | `.github/workflows`, `test-onsdriver/` | Medium |
| The offline tools cannot be re-run as committed. `footage_compare.py` imports `sim` from `/home/claude/ctl`, which is not in the repo. `law_sim.py` duplicates the law and has a dead first copy of the decision block. | `tools/` | Low |
| Comments are thorough and mostly match the code (a strength). Many long comments record history rather than intent. | | Low |

---

## 5. Measurements

### 5.1 How the preacher moves (28 Nov footage, his position on the stage)

| Measure | Value |
| --- | --- |
| Time standing still (under 0.08 box-heights per second) | **77 %** |
| Sway while standing (distance from his own 2-second average) | median 0.7 %, 95th percentile 4 %, max 17 % of his box height |
| Moves (above a quarter box-height per second for 0.4 s or more) | 42 in 9.6 minutes (4.4 a minute) |
| Of those, **single steps under 1.2 s** | **39** (median 0.8 s, about a third of his box height, which is about a tenth of the picture width in the tight shot) |
| Real walks of 1.2 s or more | 3 (6:32, 8:32, 9:01; 1.8-2.5 s, about 1.2-1.4 box heights each) |

**What this means for the design.** His style is to stand and take single steps. A camera cannot travel *with* a 0.8 s step when it has about 0.3 s of unavoidable delay. For those steps the operator's choice is to stay still if he remains comfortably framed, or reframe smoothly just after the step. Only the three real walks can be followed in the true sense. The tolerance box should be sized so that a single step from the framing point stays inside it: about ±10-16 % of the width in the tight shot.

### 5.2 What the camera in the recording did

The first 3:55 is a locked-off wide shot. From 3:55 the shot is tighter and the camera pans. Whether the X70 was on the tracker (builds 29-33, tolerance box about 80 %) or a volunteer was on it is not recorded; the earlier footage study labelled it "operator". One detail points to the tracker: at 8:32 the camera started moving when he reached 30 % of the width off-centre, which is exactly the law's "far off" rule (`ax > 0.3 × size`). **Please confirm.**

| Measure (tight part, 3:55-9:40) | Value |
| --- | --- |
| Share of the camera's travel that happened while he was moving | **15 %** (85 % while he stood still) |
| Camera moving while he stood still | 27 % of his standing time |
| Lag from his movement to the camera's (best cross-correlation) | **2.2 s**; correlation near zero at 0-0.5 s |
| Pan moves | 29 in 5.8 minutes, median 2.2 s long, peak speed 2.4 % of the width per second; 5 reversals within 2 s |
| His worst distance from the centre (99th percentile) | 40 % of the width (the edge is 50 %) |

Example, 8:32 (`docs/audit/` reproduces it): he walks 1.3 box heights to the left between 8:32.2 and 8:34.8. The camera is still until 8:34.5, when he is 37.7 % of the width off-centre. It then pans at a steady, slow speed until 8:41.5, entirely after he has stopped.

### 5.3 Simulation: the current law and the proposed structure, on standard moves

All with a 100 ms video path, follower jitter 0.4 % of the width, OBS at 60 fps and head `trackRamp` 0.5 s unless stated. "Step" = he moves 35 % of the width in 1.2 s, then stands.

| Case | Camera starts after him | Still moving after he stops | Travel after he stops | Reversals | Overshoot |
| --- | --- | --- | --- | --- | --- |
| Current law, detector only (build 37) | 0.95 s | 3.1 s | 46 % of width | 1 | 7.7 % |
| Current law + follower (build 40) | 0.87 s | 6.2 s | 110 % | 4 | 14.6 % |
| Build 40, head ramp 0.2 s | 0.84 s | 2.6 s | 47 % | 2 | 8.2 % |
| Build 40, head ramp 1.0 s | 0.90 s | > 10 s | 372 % | 6 | 26.7 % |
| Proposed structure (sketch) | 0.49 s | 1.2 s | 31 % | 0 | 8.7 % (left in place, not corrected) |

Sensitivity to the unknown video delay, current law + follower: 0 ms → 2 reversals; 60 ms → 3; 100 ms → 4; 160 ms → 8. **Measuring the video path is therefore not optional.**

Mechanism check: with the feed-forward of his speed set to 0 (anticipation 0), the detector-only law no longer overshoots at all. The overshoot comes from estimating his speed in picture coordinates (4.1).

### 5.4 Simulation driven by his real movements (tight part of the footage)

His stage position from the footage drives the closed loop. The recorded camera is listed for comparison; the other rows are the simulated designs.

| Design | Travel while he moves | Camera moving while he stands | Reversals a minute | Lag his→camera | Worst off-centre (p99) |
| --- | --- | --- | --- | --- | --- |
| Camera in the 28 Nov recording (measured) | 15 % | 26.8 % | 2.0 | 2.15 s | 39.6 % |
| Current law, detector only (build 37) | 31 % | 11.8 % | 1.8 | 1.15 s | 21.0 % |
| Current law + follower (build 40) | 24 % | 25.9 % | **11.1** | 0.95 s | 19.4 % |
| Build 40 with head ramp 0.2 s (Stage 0) | 35 % | 13.4 % | 5.3 | 0.90 s | 17.0 % |
| Proposed, Medium comfort box (±10 %) | **50 %** | **6.1 %** | 2.4 | **0.65 s** | 18.5 % |
| Proposed, Large comfort box (±16 %) | **50 %** | **5.6 %** | 1.7 | **0.65 s** | 17.3 % |

The proposed rows are a sketch of the structure, not a tuned design; Stage 3 tunes it against these same numbers.

### 5.5 Church PC (OBS log, 28 Nov evening, before build 36)

| Measure | Value |
| --- | --- |
| OBS | 33.0.3, **60 fps**, QSV encoder, i7-7700 (4 cores / 8 threads) |
| Lagged frames (rendering) | **2.8 %** (16,671 of 587,113) |
| Detector + pose compute | 49-87 ms per look (`last_ms`); pose 17-23 ms |
| Look age | median 254 ms (10th-90th percentile 242-261 ms) |
| People in view | up to 15 (wide shots of the congregation) |
| Camera link | reconnect storm at 19:14 (dozens of reconnects in a minute): the settings bug fixed in build 36 |
| Learned pan gain | 0.70 for about 40 minutes while the head was blocked (also fixed in build 36) |

---

## 6. How industry does it

What the commercial and broadcast trackers have in common (sources in Section 10). V = vendor documentation, P = published research, C = practitioner or community experience.

| Aspect | Sony PTZ Auto Framing (BRC-AM7, SRG-A40) | Panasonic AW-SF100/200 | Seervision / Vinten VEGA (drives broadcast heads) | Trackmind (open source, written by a church) | This system today |
| --- | --- | --- | --- | --- | --- |
| Dead zone | "Sensitivity" 0-5; at 0 the camera moves until the composition is reached, then stops (V) | "Tracking Disable Area", adjustable up to the whole frame (V) | Deadband width and height, up to nearly the whole frame (V) | 17 % of the frame (C) | Tolerance box 12/20/32 % wide |
| Motion feel | "Speed" 1-5 sets acceleration and deceleration; lower for presentations (V) | PTZ speed −2..+2 (V) | "Smoothness" 0-1, 0.5 recommended; settle time about 3 s (V) | Brakes faster than it accelerates; look-ahead 0.4 s, "too high causes oscillation" (C) | Strength, plus plugin smoothing, plus head smoothing |
| Still subject | Stops once the composition is reached | Does not move inside the area | Waits the settle time, then reframes | Gentle re-centre after 1.5 s | Re-centres straight after the stop |
| Who to follow | Skeleton + head + feature matching; up to 40 registered faces (V) | Body detection; optional face authentication (V) | Pose + person ID (V) | Size gate 70-140 % of the locked person (C) | Body detection + clothing colour; manual lock |
| Tilt | Control scope P/T/Z, P/T or pan only (V) | — | Separate pan and tilt settings | — | Half-strength pull on the pose head |
| Loss | Wait time, then back to a start position (V) | Back to a preset after 1-30 s (V) | Fallback after 3 s (V) | 2 s, then home preset (C) | Holds; in automatic mode the lock goes to the biggest person after 10 s |
| Network | — | "Wired recommended… wireless may not give sufficient tracking performance" (V) | Wired | RTSP delay of 1-3 s "means the camera lags" (C) | Wi-Fi to the head |

Research on imitating human operators points the same way:

- **Disney Research, hybrid robotic/virtual PTZ (P).** Plain proportional following "saturates at about twice the human error" because of filter lag. Their good path was a **trigger with hysteresis** (move when the error is large, stop when it is small), **constant-velocity segments**, and **polynomial ease-in and ease-out**. Tilt was held constant. A gain of 0.75 with 2 s of delay was unstable.
- **Grundmann et al., CVPR 2011 (P).** Professional camera paths are made of still segments, constant-velocity segments and smooth transitions between them.
- **Chen & Carr, WACV 2015 (P).** Smoothing a tracker's output "looks robotic"; operators anticipate and leave lead room.
- **Chen et al., CVPR 2016 (P).** Kalman post-smoothing "reduces jitter but causes overshooting".

**The consensus structure:**

- Estimate where the person is in the camera's own angles.
- Use a dead zone with hysteresis: start at the outer edge, stop when inside an inner edge.
- Pursue at constant velocity while they travel.
- Apply jerk-limited easing in and out, in one place.
- Reframe a still subject slowly and separately, after a settle time.
- Keep tilt nearly locked.
- Pay for delay with framing margin, never with more feedback gain.

---

## 7. Recommended design

```text
                  X70 feed (program today; dedicated AUX feed later)
                                   |
         +-------------------------+--------------------------+
         | Vision (keep, refine)                              |
         |  detector + pose  ~5-8 looks/s  (YOLOX + MoveNet)  |
         |  follower         every frame   (NanoTrack)        |
         |  identity         tracks + re-ID + operator lock   |
         +-------------------------+--------------------------+
                                   | picture position + capture time
                                   v
  head angle at capture time --> STAGE ESTIMATOR (new)
  (streamed by the head,         subject angle = head angle + pixel offset x deg/px
   timestamped)                  Kalman in degrees; walking / standing from hips & feet
                                   |
                                   v
                         SHOT PLANNER (new "operator")
                         REST -> FOLLOW -> HOLD -> REFRAME
                         comfort box with hysteresis, lead room,
                         headroom from the eye line, tilt nearly locked
                                   | wanted speed in deg/s, 30-50 a second
                                   v
                  HEAD (one motion profile: jerk-limited S-curve,
                  brakes faster than it accelerates, limits, joystick wins)
                                   |
                         streams its angle back (50 a second)
```

The five decisions behind it:

1. **Estimate in the head's angles, not in picture pixels.** The head counts its own steps exactly, and the picture says where he is relative to where the camera pointed when it was taken; their sum is where he is on the stage. The camera's own movement then disappears from his estimated speed, so "travel with him" cannot feed back on itself. The background-speed measurement, the camera-rate model and the gain learning can all go.
2. **Calibrate instead of tune.** Two numbers make the units physical: degrees per pixel (at the current zoom) and the video delay. Both can be measured automatically in about 20 seconds: the head makes two short moves and the plugin watches the background. Kp in dB, OBS fps and `trackScale` then drop out of the owner's settings.
3. **One operator, explicit states.**
   - **REST:** the camera is still. Sway, gestures and short steps that stay inside the comfort box are ignored.
   - **FOLLOW:** entered when he is really travelling and heading out of the comfort box, or is already far out. Camera speed = his stage speed plus a gentle trim toward the framing point, with lead room.
   - **HOLD:** entered when his speed drops. The camera slows to a stop and stays there while he is inside the comfort box. No re-centring.
   - **REFRAME:** only if he stands outside the comfort box for 1.5-3 s, then a slow, eased move.

   This is Disney's trigger with hysteresis and Sony's "move until the composition is reached, then stop".
4. **One motion profile, on the head.** The plugin sends a wanted speed in degrees per second, 30-50 times a second. The head turns that into a jerk-limited S-curve and may brake harder than it accelerates. The plugin's own smoothing goes. Joystick priority, limits and deadmen stay where they are.
5. **Measure the outcome, not the internals.** The flight recorder and one replay script compute the same numbers every time (Section 8): offline on footage in CI, and live from a recording.

**What stays:** YOLOX + MoveNet + NanoTrack, the presenter tracks, the body-core aim, the manual lock, the flight recorder, the head's motion task, limits, joystick priority, the safety deadmen, the phone page idea and the named settings.

**What it cannot do:** see Section 1. For real walks it starts within about half a second and stops within about half a second, which is how a good human operator behaves. Single short steps are deliberately not chased.

**An alternative worth knowing (not recommended now).** Digital reframing of a wider shot has no mechanical lag and can run a few hundred milliseconds behind live, so it can move exactly with him. Examples are Sony's crop auto framing on its camcorders, Microsoft's iCam2 and Disney's hybrid camera. It needs a 4K source and a capture path that bypasses the 1080p V-8HD. The X70 records 4K only with Sony's paid upgrade; whether it then outputs 4K over HDMI needs checking. The owner has put this on hold; it remains the route to "perfect" if pan/tilt levels off.

---

## 8. Staged plan

Each stage ends with a numbered build (or a settings change) and a pass condition measured the same way every time: offline on the 28 Nov footage and the scenario set, and live from a 5-minute flight recording during a service. A stage that does not pass is fixed before the next one starts.

**The stream numbers.** All come from the recorder's `.csv`, computed by one replay script, and are the measures used in Section 5.4:

- **Travel while he moves:** the share of the camera's travel that happens while he is moving. Higher is better; ideal is close to 100 % for real walks.
- **Calm:** the share of his standing time during which the camera moves. Lower is better.
- **Lag:** delay from his movement to the camera's movement (best cross-correlation).
- **Reversals:** changes of pan direction within 2 s of each other, per minute.
- **Worst off-centre:** 99th percentile of his distance from the framing point.

| Stage | What | Effort | Risk | Pass condition |
| --- | --- | --- | --- | --- |
| **0. Settings and evidence (now, no code)** | (a) Head: turn **automatic update off** (System tab). (b) OBS to 30 fps, and at the same moment lower Kp pan and Kp tilt by 6 dB, which keeps the camera speed exactly the same. (c) Head "Soft start and stop" (tracking ramp) from 0.5 to 0.2 s. (d) If build 40 is seen swinging back and forth, set "When the person walks" to "Travel with them, a little behind" (anticipation 0.6). (e) Record 5 minutes with build 40 in a service: walk, stop, lean, wave, someone crossing in front. | 30 min | Low | Recording received; automatic update shows "off"; the OBS log shows 30 fps. Expected from (c), in simulation: reversals 11 → 5 a minute, calm 26 % → 13 %. |
| **1. Measurement tools** | Replay script that computes the five numbers from a recording. A "Measure delay" button: the head makes two short moves and the plugin times the background. A backlash test on the head page: slow reversals, measured in the picture. A unit-test harness for the law in CI, using the scenario set and the footage walks. | 2-3 evenings | Low (no behaviour change) | The five numbers for the build 40 recording; video delay known to ±20 ms over 5 trials; pan and tilt backlash in degrees; CI runs the law tests. |
| **2. Stage coordinates and physical units** | Head: streams its angle with a timestamp (about 50 a second) and takes speeds in degrees per second. Plugin: calibrates degrees per pixel and video delay; Kalman in degrees; commands in °/s. Remove Kp in dB, the fps dependence, the background speed and the gain learning. Keep the current zone law on top for now. | 1-2 weeks | Medium (touches both firmwares) | Offline: his estimated stage speed, while he stands and the camera moves, stays under 0.05 box-heights per second. Live: same camera speed at OBS 30 and 60 fps (±5 %); no gain line in the log; reversals after a stop drop to 0-1. |
| **3. Operator law and one motion profile** | New shot planner (REST / FOLLOW / HOLD / REFRAME) in its own file, with tests. Head: S-curve profile for tracking, braking faster than accelerating. Plugin smoothing removed. Named choices: comfort box (Small / Medium / Large), feel (Calm / Normal / Lively), reframe (Never / Slow / Normal). | 1-2 weeks | Medium | Offline (CI), on the footage: travel while he moves ≥ 50 %; calm ≤ 6 %; lag ≤ 0.7 s; reversals ≤ 2 a minute; no reversals after a stop in any scenario; short steps inside the box cause no motion. Live: the same on a service recording, and the owner's verdict. |
| **4. Tilt and headroom** | Tilt locked, except a slow reframe when the eye line leaves a band. Headroom set from the eyes (pose), not the box top. The head is never cut off. | 3-5 evenings | Low | Live: at most one tilt move a minute during a sermon; the top of the head never outside the picture; headroom within ±3 % of the chosen value 95 % of the time. |
| **5. Identity** | A small re-ID network (OSNet-x0.25 class) alongside the clothing colours. A size gate of 70-140 % of the locked person. Manual lock as the service default. On loss: hold, then a chosen preset. | 1 week | Low-medium | Staged rehearsal: 10 people crossing in front of him and 10 walking behind, 0 switches. If he leaves and comes back within 10 s, the same person is picked up again. |
| **6. Dedicated X70 feed** | V-8HD AUX output (always the X70) into a second capture device; the tracker watches that. Remove the "not live" heuristics. | 1 evening + about $100-150 of hardware | Low | Tracking carries on normally while the X70 is off air; no "picture does not follow" holds in the log. |
| **7. CPU and frame path** | Copy the frame in OBS's thread and do the scaling and conversion on a worker; reuse buffers. Benchmark the detector: ncnn against OpenVINO (CPU) at 320-416 px. | 3-5 evenings | Low | OBS lagged frames < 0.5 % over a service; look age < 120 ms. |
| **8. Hardware (only if Stage 1 shows backlash or slow-speed ripple)** | A magnetic encoder on the output shaft (plug-in breakout boards exist) for absolute angle and backlash compensation. Anti-rotation pins on the plate. | 1-2 weeks | Medium | Reversal dead time under 50 ms; a slow pan (0.2 °/s) without visible ripple on a distant edge. |
| **Later** | Zoom (X70 via LANC), possibly digital reframing. | | | |
| **Housekeeping (alongside)** | Force a password change on first setup; head update only on request, never while OBS is connected; fix or remove plugin presets; one owner per setting (move `trackScale` and `trackRamp` off the phone page once units are physical); make `tools/` reproducible; retire the unused upstream paths. | small, spread out | Low | Settings audit: each setting has one home, and the head and the plugin cannot disagree. |

Stages 0-1 are the prerequisite for everything else. Today there is **no live recording of builds 36, 37 or 40**, so every claim about them, including this audit's simulated risk that build 40 swings back and forth more, is unconfirmed.

---

## 9. Ranked by effect on the stream

| # | Issue | Effect on the stream | Fix | Effort | Risk |
| --- | --- | --- | --- | --- | --- |
| 1 | **Following rule: starts late, re-centres after he stops, can swing back** | The visible problem: camera moves after him, not with him (85 % of its travel after he stopped, 2.2 s lag) | Stages 2 + 3 | 2-4 weeks | Medium |
| 2 | **Build 40 may swing more** (two smoothing stages, unmeasured delays, latency caps lifted by the follower) | Back-and-forth after stops; simulated 11 reversals a minute | Stage 0: head ramp 0.2 s, anticipation lower if seen; Stage 2 removes the cause | Minutes | Low |
| 3 | **No live evidence** for builds 36-40 | Decisions are made blind | Stage 0 recording, Stage 1 replay script | 1-3 evenings | None |
| 4 | **Automatic head update during a service** | Rare, but the camera stops and restarts on air | Turn it off now; code: never while OBS is connected | 1 min / 1 evening | None |
| 5 | **Tracker watches the program feed** | Tracking holds whenever the X70 is off air; the first move after a cut is late | Stage 6 (dedicated feed) | 1 evening + hardware | Low |
| 6 | **Tilt moves with nods and gestures** | Nodding camera, unsteady headroom | Stage 4 | 3-5 evenings | Low |
| 7 | **2.8 % lagged frames at 60 fps** (cause not isolated) | Small stutters in the stream itself | Stage 0 (30 fps), Stage 7 | Minutes to evenings | Low |
| 8 | **Identity on a crowded stage** (clothing colours only; automatic mode picks the biggest person after 10 s) | Rare switch to the wrong person, mainly with several speakers | Stage 5 | 1 week | Low-medium |
| 9 | **Unmeasured backlash and slow-speed ripple** | Possible jerk on reversals, uneven slow pans | Measure (Stage 1); fix if needed (Stage 8) | Evening / weeks | Medium |
| 10 | Settings in two places, Kp in dB, presets that save nothing, default password | Fragile tuning; one wrong slider silently de-tunes the loop | Housekeeping, Stage 2/3 naming | Small | Low |
| 11 | Code structure and tests | Slower, riskier changes | Done as part of Stages 1-3 | Included | Low |

---

## 10. Sources

**Vendors**

- Sony BRC-AM7 help guide, PTZ Auto Framing settings: https://helpguide.sony.net/rc/brc-am7/v1/en/contents/ptz_auto_framing_setting.html and control scope, speed and sensitivity: https://helpguide.sony.net/rc/brc-am7/v1/en/contents/changing_ptz_afr_control_scope.html
- Sony SRG-A40: https://pro.sony/de_AT/products/ptz-network-cameras/srg-a40
- Panasonic AW-SF100 operating manual: https://pna-b2b-storage-mkt.s3.amazonaws.com/production/266545_AW-SF100_operating_manual_en.pdf
- Seervision (Q-SYS) deadband and smoothness: https://training.qsc.com/mod/book/view.php?id=2166 and https://help.qsys.com/Content/VisionSuite/seervision_control.htm
- Vinten VEGA presenter tracking: https://www.vinten.com/en/vega/presenter-tracking/
- PTZOptics Move 4K auto-tracking reference: https://docs.ptzoptics.com/articles/cameras/move-4k/autotracking-reference-guide
- Roland V-80HD latency FAQ (closest sibling of the V-8HD): https://support.roland.com/hc/en-us/articles/29780195476251-V-80HD-How-many-frames-of-latency-are-there-for-input-output
- TMC2209 / StealthChop and SpreadCycle: https://www.analog.com/en/resources/app-notes/an-015.html
- FastAccelStepper: https://github.com/gin66/FastAccelStepper/wiki

**Research**

- Chen & Carr, "Mimicking Human Camera Operators" (WACV 2015): https://la.disneyresearch.com/wp-content/uploads/Mimicking-Human-Camera-Operators-Paper.pdf
- Disney Research, "Hybrid Robotic/Virtual Pan-Tilt-Zoom Cameras for Autonomous Event Recording": https://la.disneyresearch.com/wp-content/uploads/Hybrid-Robotic-Virtual-Pan-Tilt-Zoom-Cameras-for-Autonomous-Event-Recording-Paper.pdf
- Chen et al., "Learning Online Smooth Predictors for Realtime Camera Planning" (CVPR 2016): https://openaccess.thecvf.com/content_cvpr_2016/papers/Chen_Learning_Online_Smooth_CVPR_2016_paper.pdf
- Grundmann et al., "Auto-Directed Video Stabilization with Robust L1 Optimal Camera Paths" (CVPR 2011): https://research.google/pubs/pub37041/
- Microsoft iCam2: https://microsoft.com/en-us/research/wp-content/uploads/2016/02/tr-2005-128.pdf

**Open source and community**

- Trackmind (church-written tracker; dead zone, braking, look-ahead lessons): https://github.com/Liberty-Baptist-Church-Yuma/Trackmind
- Frigate PTZ autotracking (calibrated movement weights): https://docs.frigate.video/configuration/autotracking
- OBS Face Tracker forum thread (users asking for operator-like ease in/out): https://obsproject.com/forum/threads/face-tracker.144419/page-6
- Church Production, training operators to follow the pastor: https://churchproduction.com/education/how-to-train-camera-operators-to-follow-the-pastor
- NanoTrack and VitTrack CPU timings (OpenCV zoo): https://huggingface.co/opencv/opencv_zoo/blob/8a1a70cce93b53bd55cebced420389736ccb27e7/models/object_tracking_vittrack/README.md
- NanoDet-Plus (CPU timings with OpenVINO): https://github.com/RangiLyu/nanodet
- OSNet model zoo: https://kaiyangzhou.github.io/deep-person-reid/MODEL_ZOO
- Ultralytics YOLO11 licence (AGPL-3.0): https://docs.ultralytics.com/models/yolo11/
- Bescor MP-101 user experience: https://www.dvinfo.net/forum/special-mounts-applications/95975-motorized-pan-tilt-bescor-mp-101-a.html
- ESP32 Wi-Fi power save and latency: https://docs.espressif.com/projects/esp-idf/en/latest/esp32c3/api-guides/wifi-driver/wifi-performance-and-power-save.html

---

## Appendix: reproducing the numbers

Scripts are in `docs/audit/`; see `docs/audit/README.md`. In short:

1. Build ncnn (tag 20250503) and dlib headers, then `tools/footage_extract.cpp`, `tools/follow_replay.cpp`.
2. `ffmpeg -i service.mp4 -f rawvideo -pix_fmt rgb24 - | footage_extract 640 360 30 yolox_nano.param yolox_nano.bin movenet_lightning.param movenet_lightning.bin 100 > rows.txt`
3. `python3 egomotion.py service.mp4 ego.csv` (camera movement from the background)
4. `python3 motion.py rows.txt ego.csv full.json` (his stage movement, what the recorded camera did)
5. `python3 sweep.py` and `python3 synth.py` (standard moves); `python3 realloop3.py full.npz tight` (his real movements through each design)
6. `python3 logstats.py obslog.txt` (OBS log minute statistics)
