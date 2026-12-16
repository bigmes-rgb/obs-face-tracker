# Audit measurement scripts

Analysis scripts behind the numbers in `docs/AUDIT.md`. They do not touch the plugin or the head; they read footage, logs and the output of `tools/footage_extract`. Python 3 with `numpy` and, for `egomotion.py` only, `opencv-python-headless`.

| Script | What it does | Input → output |
| --- | --- | --- |
| `egomotion.py` | Camera movement per frame, from the background above the lower-third banner (median optical flow of corner features) | `service.mp4` → `ego.csv` |
| `motion.py` | His position on the stage (picture position + camera turn), his steps and walks, sway, and what the recorded camera did around each move | `rows.txt` (from `tools/footage_extract`), `ego.csv` → `full.json`, `full.npz` |
| `loopsim.py` | Closed-loop simulator: the current zone law ported line by line from `tick_filter` (build 40), the presenter Kalman, follower or detector timing, VISCA sending, and the head's tracking ease; plus a sketch of the proposed stage-coordinate design | library |
| `synth.py`, `sweep.py` | Standard moves (step and stop, short step, walk across, sway) through both designs; video-delay and head-ramp sweeps | prints tables (Section 5.3) |
| `realloop3.py` (uses `realloop2.py` for the list of designs) | His real stage movement from the footage through each design, and the recorded camera, with the same measures | `full.npz` [`tight`] → table (Section 5.4) |
| `logstats.py` | Distribution of the `X70-STATS` minute lines in an OBS log | OBS log → table (Section 5.5) |

Steps:

```sh
# 1. detector + pose on every frame (build tools/footage_extract.cpp against ncnn 20250503 and dlib headers)
ffmpeg -i service.mp4 -f rawvideo -pix_fmt rgb24 - | footage_extract 640 360 30 \
  data/person_model/yolox_nano.param data/person_model/yolox_nano.bin \
  data/pose_model/movenet_lightning.param data/pose_model/movenet_lightning.bin 100 > rows.txt
# 2. camera movement, his movement
python3 egomotion.py service.mp4 ego.csv
python3 motion.py rows.txt ego.csv full.json
# 3. simulations
python3 sweep.py
python3 realloop3.py full.npz tight
# 4. OBS log
python3 logstats.py obslog.txt
```

Assumptions to keep in mind: the video path delay is set to 100 ms (never measured), the camera's speed scale is assumed calibrated, and the proposed design in `loopsim.py` is an untuned sketch used to show what the structure can do.
