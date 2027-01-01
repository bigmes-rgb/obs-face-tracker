# X70 Auto-Tracking Head: Handoff for Claude Code

29 Nov 2026 · Moneer. Living copy: https://claude.ai/artifact/Ayo6DKXeCgAVzLHi26Ef5x (this file is the same content for sessions that cannot open it).

## Goal and what finished looks like

The goal is an unattended camera that frames the preacher at Corona Arabic Church as well as a good human operator would, live on the stream, every Sunday. The camera is a Sony PXW-X70 on a converted Vidpro MH-430 pan/tilt head, driven by an ESP32, with person tracking done in OBS on the church PC.

What "professional" means here, in the owner's words and from what he has rejected:

- **Moves with the subject, not after him.** The camera starts while he is walking, travels at his speed, and stops when he stops. Today it visibly moves after he has already stopped.
- **Calm when he is calm.** No twitching for gestures, hand waving, leaning or swaying. A tolerance box (dead zone) where nothing moves, as in broadcast auto-trackers.
- **Smooth like an operator.** Eased starts and stops, no jitter at slow speed, no hunting back and forth, no overshoot.
- **Correct headroom.** The head stays inside the top of the picture with sensible room above it; tilt never runs away up or down.
- **Stays on the right person.** One presenter, locked, never handed to someone walking past.
- **Zoom later.** Automatic zoom and digital reframing were raised and are on hold by the owner; pan and tilt come first.
- **Reliable and simple to run.** One phone page to adjust, a joystick that always wins, safe stops, nothing that needs a laptop or soldering at the church.

The owner wants this audited against industry practice (Sony PTZ Auto Framing, Panasonic auto-tracking, broadcast robotic heads) and rebuilt where needed. Fixes must address root causes, not tune around them.

## Brief for the Claude Code session

Start with an independent audit of the whole system against the goal above, then recommend what an industry-standard design would be. This document records what was built and tried; treat it as evidence, not as the answer. Earlier decisions may be wrong, and the owner wants them challenged.

**Scope of the audit**

1. **Detection and tracking technology.** Person detector, body pose, the per-frame follower, identity lock, how many looks a second, how old each answer is. Compare with current industry and open-source practice and recommend a stack.
2. **Following law (framing and motion).** When to move, how fast, when to stop, tolerance box, headroom, lead room, leaning and gestures, latency handling, learning of camera response.
3. **Head firmware and motion control.** Stepper timing, ramps, microstepping, limits, presets, joystick priority, VISCA handling, safety stops, Wi-Fi.
4. **Joystick box.** Input filtering, direction setup, link to the head.
5. **The web pages.** Head page (control, setup wizard, system), the phone tracking page, settings hierarchy and conflicts.
6. **The OBS plugin as a whole.** Threads, frame path, CPU on the church PC, settings, presets, logs, recorder.
7. **Hardware.** What the MH-430 conversion can and cannot deliver (backlash, resolution, torque, mounting); whether it limits smoothness.
8. **Code quality and reasoning.** Dead code, duplicated logic, magic numbers, comments that no longer match the code, tests.

**How to work**

- Measure before changing. Use the recorder files, the minute statistics and the replay tools (Tools section). Build replays against real footage before shipping a behaviour change.
- Explain findings in plain language with numbers; the owner is not an electrician or programmer.
- Rank recommendations by effect on the stream, with effort and risk.
- Fixes go on new branches and reach the owner as numbered builds he installs himself.

**Deliverables**

- An audit report: what is good, what is wrong (with evidence), what industry does instead.
- A recommended architecture and a staged plan, each stage with a measurable pass condition.
- Only then, the changes, one stage at a time.

## Owner, constraints and working preferences

The owner is Moneer, AV and tech lead for Corona Arabic Church, who also runs a print shop. He builds and installs everything himself and tests during real services.

| Topic | What he wants |
| --- | --- |
| Standard | Gold standard, root causes, no "bandage" fixes, no half-baked solutions; research first, including community forums |
| Honesty | Correct him when he is wrong; say plainly when something is unknown or untested |
| Language | Plain words, short answers first; he is usually on his phone |
| Electronics | Not an electrician; no soldering; plug-in or screw-terminal parts; wiring as breadboard-style pictures, not schematics |
| CAD and printing | Bambu Lab H2D (with 10 W laser); Autodesk Fusion; every printed part also as a Fusion-editable STEP |
| Updates | Wireless (over the air), one page that updates both the head and the joystick box, builds made on GitHub, no IDE on his PC |
| Settings | Named choices first (Gentle, Firm and so on) with numbers under Advanced; real units; one place per setting, no conflicts |
| Tracking | No separate spotter camera; low CPU; manual lock on one presenter; joystick always overrides |
| Patience | Has said "we are going in circles" and "bandage style"; wants measurement before change and fewer, better iterations |

**Security and privacy rules (standing)**

- Never log in to his accounts or enter credentials; never use his cookies or sign-in to get past a bot check.
- The GitHub repositories are public: no Wi-Fi names, passwords or keys in code.
- Treat his email and personal details as private.
- Do not sign in to Facebook.

## System overview

The camera's picture goes through the switcher into OBS, where the plugin finds the preacher and sends speed commands to the head over Wi-Fi. The follower is the newest part: it updates his position on every frame between the detector's slower looks.

```text
Sony PXW-X70 --HDMI--> Roland V-8HD (program out) --HDMI--> Elgato Cam Link --USB--> church PC

Church PC: OBS 33 with the tracking plugin
  Frame copy (about 960 px wide)
    --about 4 looks a second--> Detector thread (YOLOX + MoveNet pose) --> Presenter tracker
    --up to 30 a second-------> Follower thread (NanoTrack, every frame) --position each frame--> Presenter tracker
  Presenter tracker (lock, body core, referee) --> Framing law (tolerance box, headroom) --> Camera link (VISCA, fine speeds)

Camera link <--VISCA over Wi-Fi, TCP 5678; head reports if it obeys--> Head (ESP32, 2 ms motion task, limits)
Head --> 2 x TMC2209 drivers --> pan and tilt steppers
Joystick box (ESP32) --UDP 52380--> Head            (joystick always wins for 3 s)
Phone tracking page (served by the head) --obs-websocket 4455--> OBS
```

The tracker only sees the X70 while the switcher has it on air, because OBS receives the program feed. The joystick box talks to the head directly, and the phone page changes the plugin's settings through OBS's websocket.

## Hardware

The head is a stock Vidpro MH-430 whose original DC gearmotors were replaced by stepper motors with pinions driving the head's own gearing. Items marked "confirm" were not recorded in this conversation and should be checked on the bench.

| Part | What it is | Notes |
| --- | --- | --- |
| Camera | Sony PXW-X70 | XLR handle on, LCD open; HDMI out to the switcher; zoom not yet controlled |
| Head | Vidpro MH-430 (Bescor MP-360 class), about 6 lb before conversion | Flat base, one 3/8"-16 and two 1/4"-20 holes; on a printed copy of the tripod's quick-release plate (12 mm variant) |
| Motors | 2 steppers, 200 steps/turn, with pinions on the head's gears | Model and voltage: confirm |
| Drivers | 2 TMC2209 on UART (addresses: pan 0, tilt 1), R_sense 0.11 ohm | 600 mA run current, holds at half; StealthChop; 128 microsteps |
| Controller | ESP32 dev board on a 7 x 9 cm soldered perfboard (interim rig) | A FYSETC E4 (ESP32 + TMC2209) was bought as the later board |
| Pins | EN 27 (high = motors off, 10k pull-up), pan STEP 25 / DIR 26, tilt STEP 32 / DIR 33, UART RX 16 / TX 17 | From the firmware ("soldering map v3") |
| Gearing (measured by the setup wizard) | pan 4.22, tilt 3.03 motor turns per head turn | As saved on the owner's head |
| Travel limits (saved) | pan -15203 to 16759 steps, tilt -3266 to 4304 steps | Top speed set to 30 RPM at the motor |
| Joystick box | Original Vidpro controller with a spare ESP32 inside | Stick R204B1-M4: blue sensor to GPIO 34, green to 35; POWER button 25; CW/CCW button 26; LED 2 |
| Power | Head ESP32 from a USB phone charger on the test rig; motor supply: confirm | |

**Mechanical questions worth auditing**

- Gear backlash and the head's own gear quality (the MH-430 family is known for jerky, overshooting motion with its original motors).
- Resolution at slow pans: at 128 microsteps and about 4:1 gearing, one microstep is roughly 0.003 degrees of head turn (calculated, not measured).
- Balance of the camera on the tilt axis and the holding current.
- The pan joint loosening on the tripod plate (anti-rotation screws were advised).

## Firmware: head and joystick box

Both firmwares live in the public repository [bigmes-rgb/x70-head](https://github.com/bigmes-rgb/x70-head) (branch `main`, latest head build 42). GitHub Actions compiles them, publishes a release, and the head's page installs both over the air.

**Head (`x70_head/x70_head.ino`, pages in `x70_head/pages.h`)**

- Motion: FastAccelStepper plus TMC2209 over UART. A FreeRTOS control task on core 1 (priority 2) runs every 2 ms: motion, VISCA polling and joystick-box input, under a recursive motion lock. The web server runs in `loop()`. A stall safety net stops the motors if the control task stops running.
- Speed scale: Sony VISCA speed tables (`SONY_PAN` 25 steps up to 120 deg/s, `SONY_TILT` 19 steps up to 80 deg/s) plus a custom fine-speed command `8x 01 06 7E pppp tttt FF` (signed 16-bit hundredths of Sony-table units) so the tracker can ask for any speed.
- Inquiries answered: power, version (model bytes 0x58 0x70, which tells the plugin "X70 head"), pan/tilt position, and from build 42 `8x 09 7E 01 FF`, which reports per axis whether it obeys the tracker (0 obeys, 1 tracking blocked, 2 joystick in hand, 3 at a limit, 4 motors off, 5 going to a preset).
- Ports: VISCA TCP 5678 and UDP 52381; joystick box UDP 52380 / 52379. Replies to OBS are sent non-blocking; a connection stuck for 2 s is closed.
- Safety: joystick beats tracking for 3 s after release (`MANUAL_HOLD_MS`); web joystick deadman 600 ms; tracker deadman 3 s; braking to a limit over 0.5 s; 20 RPM cap until limits exist. Limits apply only when both ends are set and are sorted by position.
- Pages: Control (stage map, double-tap to go, pad with trace, Precise/Normal/Fast, 6 named presets), Setup wizard (directions for screen stick and joystick box, centre, gears measured by auto-turn, limits with a live dial and reversed-stick detection, feel Calm/Balanced/Lively), System (health check, software update for both boards, network with two Wi-Fi networks, events, diagnostics, motors). It also serves the phone tracking page, which talks to OBS through obs-websocket on port 4455 (`GetSourceFilter`, `SetSourceFilterSettings`).
- Telemetry: `/diag` text dump, per-axis reason codes (`whyCode`), request log, per-part timing, status JSON, an events log of 96 entries.
- Default device password `x70head123` is in the public code and the README (change it on the Wi-Fi page; worth flagging in the audit).

**Joystick box (`x70_joystick/x70_joystick.ino`)**

- Reads the original proportional stick on two ADC pins, learns its range, low-pass filters it (0.55) with push/let-go hysteresis 0.085/0.045, and sends it to the head over UDP.
- Its axis directions can be flipped from the head's setup wizard (`F` message), saved in the box.
- Wi-Fi power saving is off on both boards for steady timing (`radioAwake`).

## OBS plugin

The plugin is a fork of norihiro/obs-face-tracker: [bigmes-rgb/obs-face-tracker](https://github.com/bigmes-rgb/obs-face-tracker), branch `low-cpu`, pull request #1 into `main`. It ships as one Windows installer for OBS 33, `FaceTracker-X70-for-OBS-33.exe`, released as "Face Tracker for the X70 head (build N)". The latest is build 40.

**Frame path.** The filter sits on the Cam Link source, which carries the V-8HD program feed. Frames are scaled to about 960 px wide and copied for analysis at the "track_fps" rate (default 12), or up to 30 a second while the follower is active.

**Detection (engine "Whole person").** These run on a detector thread at Windows LOWEST priority:

- ncnn YOLOX tiny or nano person detector.
- MoveNet Lightning body pose, 192 px, 17 keypoints, Apache-2.0, run on the presenter.
- Both are single-threaded; ncnn is built without OpenMP or Vulkan.

The older engines (dlib HOG, CNN face) remain.

**Presenter tracker (`src/presenter-tracker.cpp`).** One Kalman track per person, with a clothing-colour signature, a presenter lock and lock-hold. Its outputs to the law:

- Aim is the body core: the middle of the shoulders and hips, in picture pixels, with its own speed (from build 37).
- Vertical aim is the head from the pose, plus a `head_off_top` rule.

**Follower (build 40).** NanoTrack V2 (Apache-2.0), ported to ncnn without OpenCV in `src/body-follower.cpp`. It runs on every frame on its own thread (`src/follower-thread.cpp`, below-normal priority). The detector acts as referee at each look:

- It compares where the follower had the presenter when that picture was taken.
- It learns how the follower's box sits on the body core.
- It restarts the follower after two disagreements, a refused jump, a low score, or clothing that is clearly someone else's.
- A smaller jump in one picture (0.09 body heights or more from the prediction) is a slip onto a waving arm: its results are left out until the follower is back within 0.07 body heights, and a slip longer than 0.4 s restarts it at the next look (13 Dec close shot: largest step handed to the camera 269 -> 79 px; `tools/rec_replay.cpp` replays a flight recording through the tracker).

While it follows, the law is tuned to the follower's age. The camera speed then comes from the commands sent to the head, not from the looks.

**Framing law (`tick_filter` in `src/face-tracker-ptz.cpp`), the "operator" or zone mode:**

- **Tolerance box.** Large, Medium, Small or custom width and height. Vertically it is limited to the room above the head.
- **Starting and stopping.** Moves start after a dwell time outside the box (1.0, 0.6 or 0.3 s by speed), or when far off, walking or at the picture edge. It stops when he is nearly centred and still.
- **Pull.** Capped by latency at min(pull, 0.35 / (lat + 0.30)). Feed-forward of his speed fades out as latency grows.
- **Learning.** The pan gain is learned (bounded 0.5 to 2, time constant 3 s); tilt gain is fixed at 1 with half pull.
- **Extras.** Lead room, pursuit, anticipation, and a "must" rule when the head reaches the picture edge.

**Camera link (`src/libvisca-thread.cpp`).** VISCA over TCP. The plugin recognises the X70 head and then:

- uses fine speeds;
- ignores its own invert boxes;
- asks the head every 250 ms whether it obeys (build 36).

While the head is blocked, the joystick is in hand or the motors are off, the tracker sends nothing and learns nothing. If the head turns but the picture does not slide (another camera on air), tracking holds 10 s, doubling to a minute.

**Settings.** Groups in the filter properties cover detector and crop, framing (headroom, lead, sensitivity, tolerance box, strength, anticipation, pursuit), presets, numbers under Advanced, and debug. Named choices and their numbers are kept paired. Plugin invert boxes are ignored for the X70 head.

**Telemetry**

- `X70-STATS` line in the OBS log each minute: seen, lost, off-centre average and worst, commands, people, pose, gain, look age, zone, strength, held %, notlive, follow %, follower ms and starts, detector age.
- Flight recorder button "Record 5 minutes for analysis" (group 6). It writes an `.avi`, a 50-plus column `.csv` of every tick and a `.det.csv` of every detection and follower box. Files go to Videos\X70 tracking recordings.
- The Face Tracker dock (since 6 Dec 2026): a one-line status at the top (dot + headline; the why and the calibration in its tooltip; a second small line only for a red problem or a button's answer), then **Calibrate** and **Record 5 min**. Calibrate either starts ("Calibrating... n%" on the button) or says, in a quiet line right under the buttons, why it cannot (no link, older head software, detector not Person, no picture, guided setup not done, blocked, joystick, motors off, preset), and when it ends whether it measured something, with the measurement's own reason when it did not (since 13 Dec 2026; before, only the OBS log had it). Record turns red with a countdown ("Stop recording 4:37"); when it ends the same line under the buttons names the files. The "Update tracking now" row moved to the bottom. Test: `tests/test-flight-recorder.cpp` (CI) checks the files the button writes.

## Tools, test harnesses and data

Every behaviour change so far that worked was first checked offline against real service footage. The tools below are in the plugin repository's `tools/` folder unless marked otherwise.

| Tool | What it does |
| --- | --- |
| `footage_extract.cpp` | Runs the plugin's own detector and pose over raw video frames; writes one row per frame (box, score, 17 keypoints) |
| `footage_compare.py` | Found rate, flicker and aim statistics from those rows |
| `core_replay.cpp` + `core_compare.py` | Replays rows through the presenter tracker at a chosen look rate and delay; compares box-centre torso against body core |
| `follow_replay.cpp` | Same replay with and without the NanoTrack follower; reports "where is he now" error while moving and standing |
| `framing_sim.py` | Early closed-loop simulator of the framing law (older law version) |
| `replay.py` | Reads a flight recording (.avi, .csv, .det.csv); summary and overlay video |
| `x70_report.py` | Summarises `X70-STATS` minute lines from an OBS log |
| `telemetry-server/` | The log receiver for the owner's own server (one Python file, a systemd unit, the Caddy lines, a README). The plugin's log uplink (`src/x70-uplink.cpp`, `src/x70-uplink-host.cpp`; X70 Head window, System, "Logs to your server") sends the session log and its events, the shake test's files, OBS's log and the head's report there as they grow: append at the offset the server reports, so nothing is lost or doubled when the server or OBS was away; 40 KiB/s at most while OBS is live. Off until switched on. Nobody types a key: the PC makes its own and asks to be accepted (`/x70/v1/enrol`), its card shows a six-character code, and the server's owner accepts it there (`x70_telemetry.py --accept <device> <code>`); the server keeps only the key's SHA-256. The owner's receiver runs on his presenter droplet as its own service and Caddy site (installed 14 Dec 2026 by that server's own session, with `--auto-accept` for the church PC's name and a guard that stops it if the disk runs short); its address is the default in `CMakeLists.txt` (`X70_UPLINK_URL`), so on the church PC the switch is all there is. Test: `tests/test-x70-uplink.cpp` runs the sender against the real receiver with curl |

Two further harnesses were built during this work but are not in a repository:

- A newer closed-loop law simulator (`tools/law_sim.py (scenarios in tools/law_scenarios.py)`) that models the real measurement chain: Kalman over looks, background-measured camera speed, head lag.
- A real-time threaded follower test, run under ThreadSanitizer.

The Claude Code session should rebuild these from this description if useful.

**Data available**

- Service footage: 9 min 40 s, 640 x 360, 30 fps, on Google Drive (file id `1jgb3mS0ii1nYGYTB0ko-MhYX74dzSJMv`). The YouTube copy cannot be downloaded from the cloud because of the bot check.
- The owner's live OBS log is a Google Doc he re-pastes; export it as text (id `119dDAbeD2c5I6m9H3RbYopjTPTJ3574HMr48l9tY_rM`).
- Head diagnostics dumps the owner pasted from the System tab, builds 31 to 41.
- Still needed from the owner: a 5-minute flight recording with build 40 (walk, stop, lean, wave, someone crossing in front).

## History: what was tried and what happened

Newest first. Dates before 28 Nov are approximate; build numbers are the plugin's unless marked "head".

| When | What | Result |
| --- | --- | --- |
| 29 Nov | Plugin build 40: NanoTrack follower on every frame, detector as referee | On footage, the "where is he now" error while he walks fell from 2.2 to 0.8% and from 2.3 to 1.4% of the width; not yet run in a service |
| 29 Nov | Plugin build 37: aim and speed from the shoulder/hip core instead of the box | On footage, worst aim error fell from 11.3 to 6.2% of the width; false "walking" while standing fell from 5.9 to 1.7% of the time |
| 28 Nov | Plugin build 36 with head 42: stop reconnects on every settings change; the head reports when it is not obeying; hold when the picture does not follow | Reconnect bug reproduced and fixed (39 reconnects in 60 changes before, none after) |
| 28 Nov | Plugin build 35: flight recorder (video, every tick, every detection) | No recording received yet |
| 28 Nov | Service with tolerance box at 80% of the screen | "Keeps them in the frame but doesn't move right with the subject" |
| 28 Nov | Plugin builds 29 to 33: latency-aware law, bounded gain learning, tilt fixed gain and half pull, pose-head tilt only, `must` rule | Fixed oscillation and tilt runaway; the camera still moves after he has stopped |
| 28 Nov | Plugin builds 26 and 27: invert boxes ignored for the X70 head; headroom rules | Exposed that the head's tilt was reversed (owner flipped it on the head) |
| 28 Nov | Footage study: service video through the plugin's detector | He was found in 99.8 to 100% of frames; the aim point (head versus torso) was the problem, not detection |
| 27-28 Nov | Head: setup wizard redesign, non-blocking replies to OBS, limits need both ends, fine-speed command, settings audit, per-axis telemetry (head builds about 31 to 42) | "Camera won't move up" traced to a reversed tilt stick saving the down limit above the range; fixed |
| Late Nov | Tracking page on the phone, AI tuning assistant from logs, MoveNet body pose for head framing | Pose in use; tuning assistant built |
| Late Nov | Person detector (YOLOX via ncnn) replaced face detection; presenter lock; zone (operator) law | Much better than faces; still lost fast walkers at first |
| Late Nov | Plugin forked from norihiro/obs-face-tracker to cut CPU; built for OBS 33 on Windows only | Face detection found too noisy ("locks onto random things") |
| Late Nov | OTA updates, one page updating both boards, two Wi-Fi networks, joystick box built into the Vidpro controller | Working |
| Mid Nov | Stepper conversion of the MH-430 on an ESP32 + 2 TMC2209 perfboard rig; printed tripod plate | Pan and tilt run on the bench and on the tripod |
| Early Nov | Design studies: printed direct-drive brushless head (GM5208 + FOC), worm and belt options, Digital Bird DB3 | Owner chose to convert the MH-430 with steppers to save cost and time |

## Bugs found and fixed

Each of these was a root cause found from logs, dumps or footage. Some first diagnoses were wrong; those are listed too, because the audit should not repeat them.

| Symptom | Root cause | Fix |
| --- | --- | --- |
| Camera link dropped and remade 73 times in one minute; 8 minutes in coarse speed mode | Plugin read the old settings after releasing them, so every settings change looked like a new address | Compare before release; ask the version question three times; remember an X70 address |
| Wrong camera strength learned all evening (0.70) | The tracker kept commanding while tracking was blocked and another camera was on air; picture noise was learned | Head reports "not obeying"; learning paused; implausibly weak responses not learned; hold when the picture does not follow |
| Hand waving sends the box off the body | Aim and speed came from the box centre; an arm out stretches the box | Aim, speed and look-ahead from the shoulder/hip core |
| Camera "won't move up" | Tilt stick reversed, so the down limit was saved above the range | Limits act only with both ends set and sorted; wizard detects a reversed stick |
| Motors paused up to 70 s | Blocking TCP write to OBS inside the motion task | Non-blocking replies; close a connection stuck for 2 s |
| Page stick and joystick box fought | Both wrote the same command | Separate commands per source, mixed in the motion task |
| False "joystick box OFFLINE" events | Unsigned underflow with a stale time | Signed time difference |
| Wizard flipped directions twice | Confirmation sheet hidden behind the wizard (same z-index) | Z-index fixed (head build 37) |
| Oscillation on the church PC | Law designed for 0.1 s looks; real looks were 0.25 s, learned gain 0.22 | Latency-aware pull cap, bounded gain (build 29) |
| Tilt runaway | Removing plugin inverts exposed reversed head tilt | Owner flipped tilt on the head; tilt gain fixed, half pull |
| Camera rested with the head out of the top | Pose "face" landed on the chest when the head was cut off | `head_off_top` rule; vertical box limited to room above the head |
| Headroom not adjusting | Tolerance box could reach the picture top | Box limited vertically (build 27) |
| OBS at 120 fps: 56% lagged frames, 325 ms looks | OBS frame rate too high for the PC | Owner set 60 fps; 30 fps recommended |
| Windows build errors | JavaScript in an Arduino `.ino` raw string broke the prototype generator; `CONTEXT` clashes with a Windows type; ncnn needs the full Windows API | Pages moved to `pages.h`; constants renamed; ncnn included first with `_WIN32_WINNT 0x0A00` |
| Reversed pan reported but the head kept running away on the X70's own feed (audit, Dec 2026) | The reversed check held tilt only | Pan is held too until fixed (test `pan-reversed`) |
| A stranger walking in could take a Manual LOCK after the presenter left the picture | The locked track could be re-won with no similarity check | The LOCK is kept only by someone who looks like the presenter (follow-state test) |
| Dock green "On him" while the capture was frozen | Status came from the last detection, not from pictures arriving | Red within 2 s of no picture; the camera holds (test `picture-freeze`) |
| Head left on the older law for a whole connection after a Wi-Fi blip | VISCA over TCP has no sequence numbers: a late camera-info reply was read as the protocol answer, and silence was taken for "older head" | Only a 4-byte 90 5y 0p FF counts; an address that said protocol 2 keeps it (link tests `proto-lost`, `lag-reconnect` with `tests/lag-proxy.py`) |
| Camera kept turning after the filter was switched off or the capture froze (older law) | The link thread re-sent the last speed every 0.4 s, so the head's deadman never fired | A speed nobody set for 0.5 s is replaced by one stop (link test `legacy-stop`: the camera is still within 1 s, and the older law's last speed does not come back when protocol 2 stops) |
| A preset recalled in the dock or the X70 Head window while following was undone: once the camera got there, the tracker pulled it back to the person (or OBS cut to the wide shot) | The preset went to the head only; after the head's 3 s hold the tracker followed the person again | A preset from the dock or the window pauses tracking, so the camera stays there, and the dock says "Press Resume (or LOCK someone) to follow again"; LOCK ends this pause (a pause the operator pressed stays until Resume). Released (nobody followed): nothing changes. The joystick box's preset buttons still hand back to tracking after 3 s |
| The dock showed everything at one weight: Calibrate and Record between LOCK and the presets, the head's builds on its line, bold tags, a source list and filter buttons above the picture, an update line cut off mid-word | It grew a row at a time | One headline (the status line, semi-bold), then what the operator presses (LOCK / Release / Pause), the head's quiet line (dot, "Head ready · Wi-Fi", a coloured link only when something needs someone; builds in the tooltip), the picture, the head's presets as a small row under it (not in front while zoom is not part of them yet), and at the bottom, small: Calibrate, Record, Setup (source, filter switch and window, Show all region, Check for updates). The update line shows by itself only with news, news first, cut with "...". Nothing but the headline and LOCKED is bold. After the motors were off for a while (head `mv`), one quiet line under the presets with OK (`/set?mvok=1`); the same in the X70 Head window's presets card. Drawn by `tests/render-dock-head.cpp` |
| Session log blank for 225 s on 6 Dec | Rows were written only on the protocol-2 driving path | Rows go on whatever the protocol (test `older-protocol`) |
| A failed STOP was dropped while the window said "STOP sent"; STOP was a 3 s pause | The link popped the request before sending; the head's STOP was a manual hold | STOP is retried for 5 s and the window says whether it arrived; on head builds from Dec 2026 STOP keeps tracking off until Follow is switched on |
| Head and box stranded on their setup network after a power cut that took the router too | Wi-Fi was tried once at power-up | Retried every 25 s (head PR #6) |
| A bad update needed a USB reflash | The new build was marked good before setup() ran | Kept only after 60 s of normal running, else the board goes back by itself (head PR #6) |
| "Check for updates" switched the tracking mid-stream (6 Dec, 14:38) | No live check before the hot swap | Checks only while live; switching asks first; a build OBS did not close cleanly with is skipped at start |
| LOCKED with the follower on, he stepped out from behind the pulpit half a body height aside and the camera stayed on the old place for good, while every screen said following (identity stress test, Dec 2026) | A follower just started again on him, with no result taken yet, still owned the track: the look did not move it, every follower result was judged against the old place and rejected as a jump, and the follower was started again at the next look | The look places him until the follower has a result taken (follow-state test "he stops behind the pulpit 3 s": before, no measurement and 19 starts; identity harness, 0.6 m beside the pulpit: lost 29.9 s to 1.0 s) |
| Found again after more than 1 s unseen, the person got a speed of several body heights a second and the next look fell outside the gate | A filter update against the long-unseen place; a box that jumps between two looks | Found again after more than 1 s, and where no follower still has him, he is placed afresh with no speed; a look may not give more than 2.5 body heights a second (identity harness) |
| LOCKED with the follower on, the camera swung about 1.8 deg towards a person crossing in front and back, still LOCKED | The follower slid onto the passer-by | The follower is stopped when another confirmed person this look found sits where it puts the presenter (identity harness: cross in front, wrong 1.7 s to 0) |
| While the camera turned, rejected follower results moved the track | The camera's turn was applied to the track before the result was judged, so every rejected result added it again | The turn goes to a copy, written back only when the result is taken |
| In Manual, after he had been gone 1 s, a man in a similar dark suit (0.62) or the IMAG screen showing him (0.9) took the LOCK anywhere in the picture and kept it, still "LOCKED" | Taking him back asked only for clothing above 0.6, wherever the person was | Far from where he was last seen, clothing must score 0.66 (just under the 0.68 the same person scores: at 0.7 he was refused when he came back on the other side of the stage in other light); a person or screen seen while he was there is never taken for him; someone else is merged into him only if first seen near where he was lost, or if he looked like him for 2 looks (follow-state test "similar clothes or a screen": before, followed; identity harness: similar suit and screen, wrong about 26 s to 0). Not covered: someone at 0.66 or more never seen with him, and a screen that turns on only after he left |
| Release pressed while he walked: the camera kept turning about 13 degrees for 1.9 s while the dock said "Following nobody" (pressure test, Dec 2026) | The law took the Release for a presenter lost at the edge of the picture and pursued him | Released (or nobody chosen) the law forgets whom it followed: the camera only brakes (test `release-walking`) |
| The head's reports stopped for 1-1.5 s while he walked (Wi-Fi): he seemed to slow down, the camera went the wrong way when they came back, and it was held for 3 s as "reversed" while he walked out of the shot (pressure test, Dec 2026) | His pictures were placed on the stage with the angle held at the last report; the reversed-pan check compared that held angle with a picture that still slid | Pictures more than 0.25 s after the newest report are not placed on the stage (since 20 Dec 2026: placed with the head's path worked out from the speeds sent, for up to 1.6 s, see the 2:53 PM row); with no report and no placed picture for 0.3 s the camera eases to a hold until he is placed again; the picture checks leave out pictures with no report around them (test `head-reports-stop`) |
| A first move after a long gap without the law (protocol 1, the Calibrate button) started from the old move's speed | The law kept its state across the gap | When the drive ran without the law for more than 0.3 s, the law starts afresh |
| False status words: "Lost him: holding the shot" or "Following nobody" while the camera turned after him, "On him" after a picture stall while he was out of the shot | The presenter's state was checked before the law's pursuit, and a LOCKed presenter not found was told as "on him" | Pursuit is said first ("Turning after him"); LOCKed but not found is said as "Lost sight of him for a moment" (no words added or changed) |
| Camera swung about a third of the picture away from a presenter standing still, then back (6 Dec recording at 277 s; also after a short follower gap followed by a box a little off him) | A few glitched follower readings, or the first reading after a gap, set his speed on their own: they counted as precise readings, the 0.25 s quick-speed window still held readings from before the gap, and no speed was too high, so 5 to 8 deg/s came out of a few frames; the quick speed and pace also stayed in use after his place was held | After three or more missing follower frames the next 0.2 s of follower readings are trusted less and the quick-speed window starts again (detector looks are not affected); his speed, quick speed and pace are capped at 2 box heights a second, which is above his pace 999 times in 1000 and still right for a head-to-waist box. (Zeroing the quick speed and pace once his place is held was tried and taken out: the camera then stopped short as he walked out of a tight shot, and lost him for good in 13 more of 220 brisk walks.) (test `test-x70-sermon ... glitches`; 6 Dec as on the day p99 off-centre 32% to 19%) |

**Wrong diagnoses made earlier (do not repeat)**

- "Detection is the weak link", judged from a phone video of a monitor. Real footage showed 99.8 to 100% found.
- "Won't move up" blamed first on a page fetch timeout and then on the web loop. The real causes were the blocking OBS write and the reversed limit.
- RTMPose expected to be 2 to 3 times faster. RTMDet-nano needs about the same computing as the current detector.
| "It loses the subject and just continues on its own" (13 Dec 2026: lost for 15 s in plain sight of the detector, camera 10 degrees off on an empty stage) | The detector answered twice for one body (all of him, and his upper body inside that box). The second box became a "person"; that twin then took every sighting from the presenter, and in manual mode a twin "seen together with him" can never be taken back as him. A LOCK click could also land on such a part-box and follow a patch of jacket | One body, one person (`presenter_tracker::update` step 4, `SAME_BODY`): a box 80 % inside a bigger box of the same look, or drawn round the box someone was just found by, never starts a person. Looks that saw a person but gave the presenter no sighting, four recordings: 66 -> 15 (the rest are the first second before the LOCK) |
| The same, after a spell without head reports (13 Dec, 14:28) | The tracker moves people by the camera's reported turn between pictures. When the reports came back after a spell, the whole spell's turn (640 px) was applied in one step, long after the pictures had shown it: the next look of him was "a body height away" and became a new person | `head_history::known` and `x70v2_state::camera_shift`: no shift across a spell without reports (0.25 s and more between two) |
| Camera turned on by itself for 2 s after losing him, a whole picture width and more | "Lost at the edge while followed: keep turning his way" ran at the law's last command, which was the catch-up speed (4.6 deg/s when he walked 1.6), for 2 s; it also started when he was "lost" only because the head's reports had stopped | Pursuit goes at his own pace (never faster than the last command), for 0.6 of the picture's width at most, only if his pace was that way, and never while the camera's angle is not being reported (`PURSUE_W`, `PURSUE_PACE`, `law_input::cam_unknown`). Test: `test-x70-v2 walk-out` |
| Camera turned 4 degrees to an empty spot and swung back (13 Dec, 14:21) | The follower stayed on the stage behind him; restarted on him, its results were judged against the old spot and rejected for 1.2 s, and its offset to the body came from the old spot | A follower started again places the track on the look it starts from (`follow_started`); its first result has a wider gate (`FOL_FIRST_V`) |
| "It shakes when it first pans" (close shot) | After a change of direction the motor takes up the gear play at the move's speed: the picture stood for 0.45 s and then moved at 2.2-2.7 deg/s at once | The play is crossed at a creep (`PLAY_*` in `x70-v2.hpp`), the head's own ramp takes the move on: the first picture speed is about 40 % lower. Test: `test-x70-v2 turn-round` |
| After a spell without reports the camera seemed, for one report, to be where it had been a second earlier (13 Dec, 14:28 at 62.9 s: 3.8 degrees off; the person was placed 3.8 degrees wrong, every tracked box shifted about 540 px, and the camera was sent after them) | Found by the independent audit of 14 Dec 2026. VISCA over TCP has no numbers on its replies: the reply that had been held up arrived first and was read as the answer to the request then waiting; being "too old to be right", it was stamped with the present time (`v2_exchange`) | Every report is filed under the time the head measured it (the head's clock), and reading goes on until the reply to this request comes; late reports are kept and counted in the OBS log ("angle reports came late"). Test: link `held-reply` (x70-138's link: 8.6 degrees off the head's path; now 0.02) |
| In such a spell the plugin sent the head nothing for 0.7 s at a time (it waited that long for each reply), so the head ran on at its last speed until its own stop timer (0.6 s) braked it; the tracker's easing for a camera it cannot see never reached the head | The reply wait (700 ms) was longer than the head's stop timer (audit, 14 Dec 2026) | The exchange waits 200 ms (`V2_REPLY_WAIT_MS`), so speeds reach the head five times a second through a spell and the replies held up come back as reports 0.2 s apart: the head's path through the spell is known afterwards. The connection is still made again after about 3 s without any answer, as before. Test: link `held-reply` (the head never brakes, no report gap over 0.3 s), `head-reports-stop` with late reports. In the simulator this alone does not shorten the run past a person who stops during a spell (the easing starts 0.3 s after the last placed picture): that needs the spells gone, or the head's path worked out from the speeds sent (20 Dec 2026, the 2:53 PM row) |
| The automatic calibration gave the pan gear play as 0.13, 0.05, 0.10 and 0.04 degrees in four recordings of one afternoon | With a spell without reports in its 12 s, the solver drew the head's angle in a straight line across it; the fit still passed at 99 % (audit, 14 Dec 2026; reproduced: true play 0.10 came out as 0.00-0.19, the picture up to 5 % too wide, the delay up to 0.03 s out) | Pictures from a spell are left out of the fit (`REPORT_GAP_S` in `x70-calibration.cpp`); with the link's late reports there is seldom a spell left. Test: `test-x70-calibration` "1.3 s without reports" (play 0.09-0.10 in all 12 windows) |
| The tracker's box left him in plain view for 25 s and the camera swung 20 degrees to the wall (20 Dec 2026, 2:38:55-2:39:20 PM, a tight shot: his body 80-90 % of the picture's height) | A tilt bounce cut his box at the picture's top edge. The presenter track learned every look's box height, so his size shrank from 650 to 263 px; his full box then failed the size gate (more than 1.8 times), a second track started beside him, and the shrunken track took his hand, then a box the picture's corner cut | A box cut by the picture's edge never sets his size, his learned height shrinks at most 12.5 % a second, and a box around the tracker's place is him, not a second person (`presenter-tracker.cpp`). Test: `test-follow-state` with the day's 27 boxes, look by look |
| Tracking too strong after the worship set, in pan (1.7 times) and tilt (1.8 times, owner: "tilt just sucks", switched off) (20 Dec 2026, 2:37-2:45 PM) | The calibration from another zoom was kept (27.2 degrees wide against 16 in the sermon): the correction from the camera's moves only allowed 0.7-1.4. Tilt's degrees come from its own gear number, which disagreed with pan's by 1.77 times | Pan's scale is measured from the camera's own moves and adopted as an automatic calibration after three agreeing moves; tilt's scale against pan's after two, judged against a pan scale from the last 2 minutes, and kept for the next session in `x70-learned.txt` (`x70-scale.hpp`, `measure_scale`). Test: `test-x70-v2 picture-scale` |
| Moves ended past him: 23 % of them more than 5 % of the picture past him (20 Dec 2026 sermon) | The church's head acts 0.08-0.23 s (median 0.13) after a speed is sent, over its Wi-Fi; the law was tuned on a head that acts in 0.009 s | The head's lag is measured from its own reports as it runs (`x70-head-lag.hpp`, session log `head_lag_ms`); the law acts that much earlier and corrects more gently. Test: law "the head's lag" (10-300 ms within 1 ms), sermon "a slow head" (moves ending more than 10 % past him: 10.8 % to 4.8 %) |
| The camera stood still for up to 8 s with him 11-23 % off (20 Dec 2026, six times; 3:03:20 PM the longest) | A catch-up that ended past him stayed in follow: swinging back against his walk is refused, and the move ended only once the camera was on him while he stood | A catching follow that has run past him ends (`x70-framing-law.cpp`). Test: law "a catch-up that ran past him" with the day's own law inputs |
| Found again far off, the camera swung 20 degrees at 24 degrees a second (20 Dec 2026, 2:39 PM) | One sighting after a loss launched a catch-up at full speed | For 0.5 s after he is found again the camera turns at most 0.35 widths a second, then goes after him if he is still there. Test: law "found again far off" |
| The camera ran 4.5 degrees past him (28 % of the picture) when the head's reports stopped for 0.93 s while it caught up, and he was lost for 6.5 s (20 Dec 2026, 2:53 PM) | With no report the camera's angle stood still for the tracker (carried on at the last speed for 0.25 s at most), so it kept asking for the catch-up speed; the head got the speeds and turned 6.6 degrees in the spell | The head's path past its newest report is worked out from the speeds sent, through its motion profile, the measured lag later (`x70-head-path.hpp`, `head_history::set_ahead`): the law steers on it, his pictures in the spell are placed with it and placed again when the reports return (`stage_estimator::refresh`), and the first report after the spell bridges it with that path, put right by what it missed. On the day's 32 spells it put the head 0.17 degrees (median, worst 1.5) from where the next report found it; the held angle was 0.42 off (worst 5.2). Test: `head-reports-stop` (the 2:53 PM case: 3.0 degrees past him before, 0.14 now), law "where the head is when its reports stop" |

## Open problems and untested work

The biggest open problem is that the camera moves after the presenter has already stopped. In simulation, about half a second passes between something happening and the plugin knowing it on the church PC, and a typical step lasts about a second.

| Problem | Evidence | State |
| --- | --- | --- |
| The picture shakes when a pan stops (and when it starts), also when the joystick drives | Owner, 13 Dec 2026. The head's commanded speed is a soft S at both ends for the joystick (`x70_joystick_feel.h`) and for tracking (`x70_motion_profile.h`), so the shake is how the motor, gears and mount answer, not the command. Not measured yet: the flight recordings hold 3 pictures a second and the 6 Dec session log 10 rows a second, too slow to show it (at that rate the picture is still 0.4 s after a stop). The 29 Nov video's speed ripple turned out to be the old law hunting (period 0.8 s whatever the speed), not the motor's cycle | Cause not proven. Suspects: the driver's current step from holding to running at the first step, and its fade back after a stop (`IHOLD` half of `IRUN`); play and wind-up in the head's gears; the mount swaying. From plugin build of 14 Dec the picture's movement is measured on every frame while the head turns and for 2 s after (session log `gm_dx`, `gm_dy`, `gm_t`, 30 a second), whoever turns it. Next: read a session log with joystick starts and stops; the owner tries Smoothness 1 s against 3 s on the head's page (a sway changes with it, a knock does not) From 14 Dec the test is automatic: X70 Head window, System, **Shake test** (`src/x70-shake-test.cpp`, head build 53 or newer, never while OBS is live). It drives the head through the page stick, 10 starts and stops under each of normal, hold at full current, strong drive and normal again (about 5 minutes, within 10 degrees), measures the background shift of every picture (unevenness of the picture's speed in the first 0.8 s of a start, how far the picture still moves in the 1.5 s after the head says it stands, spread of the speed at steady speed), compares each setting with normal by a rank test (1 in 100) and a 30 % difference of the means, and writes every number to `shake-<time>.csv` next to the recordings. It refuses to judge when the two normal runs differ, and says so when the picture shook no more than at rest. In 600 simulated runs: no wrong verdict; a start shake 5 times smaller found in 96 %, 2 times smaller in half. Not yet run on the real head: its result decides the firmware change (or rules the drivers out) |
| The dock's preview stands still, often | Owner, 13 Dec 2026. Not reproduced and nothing in OBS's log said anything about it. OBS's own video loop did not stall in the four recordings (no tick over 33 ms), though it skips 1.4-1.7 % of frames on this PC (Intel HD 630, 1080p60, QuickSync) | Cause not proven. From 14 Dec the plugin writes in OBS's log when the preview is not drawn for a second and why (`dock preview: not drawn for ...`), when OBS's window itself did not respond (`dock: OBS's window did not respond ...`), and when the camera sent no picture (`the camera sent no picture for ...`, also in the session's events). The preview's display is now closed and reopened with its window, as OBS does for its own preview (`OBSQTDisplay`): before, a display left on a rebuilt window (dock pulled out or put back) kept its last picture **27 Dec 2026, a service of 2 h 20 min with this in place: the preview stood still once, 1.4 s, while OBS was starting (the camera had not given a picture yet); OBS's window stood still for 2-3 s twice at the start and once while closing, never in between.** So the display left on a rebuilt window was most likely the cause. Look for the same lines if it is ever reported again |
| Spells of 1-2.5 s in which the head's reports stop reaching the plugin (the cause itself; what they did to the tracking is fixed, see "Bugs found and fixed") | 13 Dec 2026: 37 spells of a second or more in the four recordings (1, 11, 9, 16), 84 % of them 1.0-1.6 s long, a second group at 2.1-2.4 s, none between. The link is one TCP connection: a lost packet from the head holds every reply behind it until the head sends it again (about 1-1.5 s on its side). The independent audit of 14 Dec 2026 reads the two groups as that resend and its repeat | Strong suspect, not proven. To prove it: the head's `/diag` after a service (`v2Deadman`, `v2GapMax`, `obsDropped`), the OBS log of the same service (the link lines, now with "angle reports came late"), and one `pktmon` capture on the head's port. If it holds, carry the 40-a-second exchange in single datagrams with a sequence number (the head already answers VISCA over UDP on 52381 and copies the header): a lost one then costs one exchange, not a second. Pass: through `tests/lag-proxy.py` at 2 % loss no gap over 0.1 s; then a service with none over 0.3 s |
| Camera moves after he stops | Owner's observation; simulator: with 0.5 s of delay most camera travel on a 1.2 s step lands after the stop | Follower (build 40) cuts the delay; a motion-led rule (start on hip motion, stop when he stops, slow creep inside the box) was simulated but not shipped because it reacted to swaying. 27 Dec 2026: the Lively feel goes with him softly from the start (IMPLEMENTATION.md, "the operator's hand"); in simulation a third less of it, not yet tried on the head |
| Looks are slow on the church PC | Detector 80 to 170 ms and look age 160 to 250 ms there, against 35 ms for detector + pose on the cloud test machine | Cause unknown: CPU contention, LOWEST thread priority, frame conversion or the older i7-7700; multi-threading gave no gain on a 2-core machine |
| Tracker sees the program feed | When the X70 is off air the tracker watches another camera; the owner blocks tracking from the joystick | Safety net in build 36; proper fix is a dedicated X70 feed (V-8HD AUX output plus a second capture) |
| Hand-wave and gesture behaviour live | Fixed offline (build 37); not seen live yet | Needs a recording |
| Someone crossing in front of the presenter | Not in the footage clips | Follower handover untested; clothing check is the safety net |
| Pan jitter with the joystick | Owner report; box smoothing added later | Not re-tested |
| Tilt and headroom | Many fixes (builds 27 to 31); owner ran a wide box to stay calm | Needs a recording with build 40 |
| Plugin presets | May not save the newer settings | Not checked |
| Zoom | X70 zoom control (LANC was researched early) | On hold by the owner |
| Online logs | A log receiver on a DigitalOcean droplet was planned | Blocked on a token; owner now pastes logs |
| A catch-up that ends past him stays there | Test `head-reports-stop` (reports and commands lost for 1.5 s, then caught up): the camera stopped 1.1 degrees (14 %) past him and the law stayed in "follow", still, until he walked again. A "catching up" move ends only within 0.3 of the comfort box of him, and the swing back is refused | Candidate fix measured, not shipped: end such a move (to a reframe) once he has stood 2.5 s. Sermon replay better (fewer surges, less off-centre), clip replay with the Lively feel 0.02-0.05 more turn-backs a minute |
| Default device password in public code | `x70head123` in the README and firmware | Should be forced to change on first setup |

**Unverified on the owner's hardware**

- Plugin builds 36, 37 and 40, and head build 42.
- Follower speed and CPU on the church PC (expected below the detector, unmeasured).
- Whether OBS copies frames at 30 a second without overload.

## Measurements and evidence

Figures from this work, so the audit can start from numbers rather than impressions. "Footage" means the 9 min 40 s service video replayed offline; "church PC" means the owner's OBS log.

| Measure | Value | Where from |
| --- | --- | --- |
| Presenter found by the detector | 99.8 to 100% of frames; flicker 0.3 to 0.5% | Footage |
| Presenter found during the sermon | 99 to 100% of each minute, zero losses; aim jumped 46 to 85% off centre in some minutes | Church PC, 28 Nov |
| Detector time | 80 to 170 ms (church PC); 24 ms YOLOX-nano + 11 ms pose (cloud test machine) | Logs; local timing |
| Age of each look | 160 to 250 ms | Church PC |
| Detector with 2 threads | No gain over 1 thread | Cloud test machine (2 cores) |
| NanoTrack follower | 3.6 ms a picture in the plugin's port, 6 ms in OpenCV; stayed on him for 2 x 2 minutes; frame-to-frame jitter 0.3 to 0.4% of width (detector 0.4%) | Footage |
| Where he is now, while moving (look every 0.25 s, 0.25 s late) | Detector only 2.2 / 2.3% of width; with follower 0.8 / 1.4%; worst 1%: 6.8 / 10.1% against 3.9 / 4.4% | Footage, two stretches |
| Body core against box centre | Wide shot worst aim error 11.3 to 6.2%; false walking while standing 5.9 to 1.7% of the time; arm out, worst error 9.7 to 3.5% | Footage |
| Reconnects on settings changes | 39 in 60 changes before the fix, none after | Test against a pretend head |
| Head motion task pauses | up to 28 ms after the fixes | Head diagnostics |
| Simulated step and stop (35% of width in 1.2 s, 0.5 s delay) | Camera starts about 0.9 s after him; most of its travel lands after he stops, with either rule | Simulator |

The last row is the central finding: with half a second of delay no following rule can move during a short step, so the delay itself has to come down.

## Research and industry references

Commercial auto-trackers combine several cues and run a fast tracker between slow detections. Sony describes its PTZ Auto Framing as tracking from the person's skeleton, head, face and clothing, with a registered face to keep the main subject. Panasonic's tracking software pairs body detection with motion detection and face recognition. Neither can be reused here: Sony's runs inside its cameras, and Panasonic's drives only Panasonic heads.

| Technology | Why it was considered | Status here |
| --- | --- | --- |
| [YOLOX](https://github.com/Megvii-BaseDetection/YOLOX) nano/tiny on [ncnn](https://github.com/Tencent/ncnn) | Person detector, CPU friendly | In use |
| [MoveNet Lightning](https://www.tensorflow.org/hub/tutorials/movenet) | 17-point skeleton for head and body core | In use |
| [NanoTrack](https://github.com/HonglinChu/NanoTrack) (models from [SiamTrackers](https://github.com/HonglinChu/SiamTrackers)) | Per-frame single-person tracker, a few ms a picture | In use from build 40 |
| [RTMDet + RTMPose](https://github.com/open-mmlab/mmpose/tree/main/projects/rtmpose) | More accurate skeleton; detector compute similar to YOLOX-nano (0.99 GFLOPs) | Candidate, not built |
| BlazePose detector-tracker pipeline ([example](https://github.com/tankmasterrl/openvino_blazepose)) | Detect once, then take the region from the previous frame's landmarks | Pattern adopted by the follower design |
| Intel OpenVINO on the HD 630 | Move model work off the CPU | Candidate, not built |
| Face registration / re-identification | Keep the right person when several are on stage | Clothing colour used today |
| Kalman tracking (ByteTrack/OC-SORT style) | Steady positions and speeds between looks | Own Kalman per person in use |

**Video-routing fact relevant to tracking off air**

The [Roland V-8HD](https://proav.roland.com/global/products/v-8hd) can send any input to a dedicated AUX output without affecting the main feed. With a second capture device, the tracker could watch the X70 at all times.

**Sources**

- [Sony BRC-AM7 announcement](https://pro.sony/en_CA/press/brc-am7-ptz-camera-announcement)
- [Sony SRG-A40 / SRG-A12](https://pro.sony/en_XK/products/ptz-network-cameras/srg-a40)
- [Upstream plugin: norihiro/obs-face-tracker](https://github.com/norihiro/obs-face-tracker)

## Build, release and repo conventions

Both repositories build on GitHub Actions. The owner installs numbered builds himself: the head from its System page, the plugin from the GitHub release.

| | Head firmware | OBS plugin |
| --- | --- | --- |
| Repository | `bigmes-rgb/x70-head`, branch `main` | `bigmes-rgb/obs-face-tracker`, branch `low-cpu` (PR #1 into `main`) |
| Build | Arduino CLI on Actions; build number stamped into `FW_BUILD` | Windows (OBS 33) about 8 minutes, Linux; macOS skipped |
| Release | GitHub release + Pages site `bigmes-rgb.github.io/x70-head` with `version.txt`; the head offers "Update both" | One asset `FaceTracker-X70-for-OBS-33.exe`, named "Face Tracker for the X70 head (build N)"; failed runs still use up a number |
| Checks | Compile | Clang format check over `src/` and `ui/` (vendored code lives in `third_party/`); Linux treats unused variables as errors; a plugin-load test runs OBS |

**Gotchas learned**

- **Arduino builds.** JavaScript inside a raw string in an `.ino` breaks the Arduino prototype generator. Web pages live in `pages.h`.
- **Windows names.** Windows headers define names such as `CONTEXT` and the `min` and `max` macros. Files that use ncnn include it first, with `_WIN32_WINNT 0x0A00` and `NOMINMAX`.
- **Format check.** Long comments can reflow differently under the CI's clang-format version, so keep them short.
- **Model files.** Everything in `data/` is packaged. On Windows checkout, the `.param` text files get Windows line endings; ncnn reads them fine.
- **Commits.** Messages end with the Claude co-author and session lines the session is given.

**Local checks used so far**

- Syntax-compile each changed file against OBS headers and stubs before pushing.
- Replay footage through any changed tracking code.
- Run a pretend VISCA head (a small Python TCP server) for link changes.
- Use a browser-driven pretend head (`mock.js` with Playwright) for head page changes.

## Running Claude Code remotely

Run the audit as a Claude Code cloud session, so it works with the owner's computer off. [Claude Code on the web](https://code.claude.com/docs/en/claude-code-on-the-web) runs on Anthropic-managed cloud machines at claude.ai/code. Sessions keep going when the browser is closed, and can be followed from the Claude mobile app. It needs access to the GitHub repositories, which both projects already live in.

1. Open [claude.ai/code](https://claude.ai/code) (or Code in the Claude app) and sign in.
2. Connect GitHub when asked. Give the Claude GitHub App access to `bigmes-rgb/obs-face-tracker` and `bigmes-rgb/x70-head`.
3. Start a session on `bigmes-rgb/obs-face-tracker`, and ask it to add `bigmes-rgb/x70-head` too.
4. Paste the kickoff message below. Close the browser whenever you like and check in from your phone.

A cloud session cannot reach the church PC, the head or the church Wi-Fi. That is fine: it works through GitHub builds that the owner installs, and through files he sends (recordings, OBS logs, head dumps).

**Kickoff message to paste**

```markdown
Read docs/HANDOFF.md in both repositories (obs-face-tracker on branch low-cpu, and x70-head on main) before anything else. It is the full history of this project.

Goal: professional, unattended pan/tilt (zoom later) tracking of the preacher, moving with him like a skilled operator: calm when he is calm, moving while he moves, stopping when he stops, correct headroom, never switching people.

First task: an independent audit of the whole system against that goal: detection and tracking technology, the following law, head firmware and motion control, joystick box, web pages and settings, the OBS plugin's threads and CPU, the hardware's limits, and code quality. Do not assume earlier decisions were right. Compare with industry practice (Sony PTZ Auto Framing, Panasonic auto-tracking, broadcast robotic heads, current open-source trackers) and recommend an industry-standard design.

Measure before changing; use the tools in tools/ and real footage. Report in plain language with numbers, ranked by effect on the stream, with effort and risk, and a staged plan with a pass condition for each stage. Do not change code until I have read the audit.
```
