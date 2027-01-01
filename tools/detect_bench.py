#!/usr/bin/env python3
"""Is detection better or worse with this change? One command, on recorded services, with no camera and no church.

  python3 tools/detect_bench.py run --set dev                 # build, run the clips, print the scores
  python3 tools/detect_bench.py run --set dev --save before   # ... and keep them under a name
  python3 tools/detect_bench.py run --set dev --against before
  python3 tools/detect_bench.py run --set held --against before_held   # held-back clips: final checks only
  python3 tools/detect_bench.py run --set dev+cross           # somebody walks across in front of the presenter
  python3 tools/detect_bench.py run --set dev --pc church     # at the speed of that PC, and what it costs there
  python3 tools/detect_bench.py faults --set dev              # the worst moments, with times in the video
  python3 tools/detect_bench.py loop --set dev                # the closed loop: detection turns a simulated camera

It runs the plugin's own detector, pose, presenter tracker and follower (tools/detect_bench.cpp) over the clips and
compares them with a reference made offline by much larger models (tools/detect_reference.py says how, and how good).

loop: the plugin's own detection and camera control turn a simulated X70 head over the still, wide recordings, and the
pictures are what that camera would have seen (tools/closed_loop.hpp). Scored by what the viewer sees, next to the same
camera control given the reference's body in place of the detection ("perfect eyes"): the difference is what detection
costs. About a minute and a half for the 6 development clips.

Set up once (the video is not in the repository):
  BENCH_DIR   a folder with a.mp4, b.mp4 and c.mp4 (the recordings of 28 Nov, 29 Nov and 27 Dec 2026, 640x360, 30
              pictures a second; each only for its own clips), and room for the reference and the results
  NCNN_DIR    where ncnn 20250503 is installed (built with the options of cmake/ncnn.cmake; add -DNCNN_AVX512=OFF to
              time it as the church PC would run it, which has AVX2 only)
  loop also needs the OBS headers (Debian and Ubuntu: libobs-dev; elsewhere OBS_INCLUDE)
Python: numpy; for +cross also opencv-python-headless.
"""
import argparse
import concurrent.futures as cf
import glob
import gzip
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BENCH = os.environ.get('BENCH_DIR', os.path.join(ROOT, 'bench'))
PACKED = os.path.join(ROOT, 'tests', 'data', 'detect-reference.csv.gz')  # what is missing in ref/ is filled in from here
NCNN = os.environ.get('NCNN_DIR', os.path.join(BENCH, 'ncnn'))
W, H, CROP_H, FPS = 640, 360, 296, 30.0  # the bottom 64 rows are the programme's banner

# name: recording, start (s), length (s), what is in it. D: for development. H: held back, for final checks only. K: held
# back a second time, for work that has looked at the H clips (the crossings below). E: for development, J: held back, of
# 27 Dec 2026, when the plugin turned the camera itself: 40 s out of every 100 s or so of what the X70 sent while it had
# the preacher LOCKed, chosen by the clock before any score, every other one held back.
CLIPS = {
    'D01': ('a', 75, 40, 'whole body, still camera, short steps'),
    'D02': ('a', 245, 40, 'close, the camera chases'),
    'D03': ('a', 335, 40, 'close, the camera chases'),
    'D04': ('b', 4200, 40, 'pulpit, walks round it'),
    'D05': ('b', 4479, 13, 'close, arm out to the side'),
    'D06': ('b', 4849.5, 30, 'walks, arm out'),
    'D07': ('b', 5047.5, 33, 'walks, arm above the head'),
    'D08': ('b', 6330, 40, 'smaller in the picture, walks, arms up'),
    'D09': ('b', 7130, 40, 'people come on stage behind'),
    'D10': ('b', 7196.5, 34, 'a row of people behind'),
    'D11': ('b', 8130, 33, 'a row of people behind, people in front'),
    'H01': ('a', 150, 40, 'whole body, still camera'),
    'H02': ('a', 515, 40, 'close, walks out of the picture'),
    'H03': ('b', 4275, 40, 'walks round the pulpit'),
    'H04': ('b', 4880, 40, 'pulpit, walks across'),
    'H05': ('b', 5300, 40, 'walks, arms up'),
    'H06': ('b', 5860, 33, 'walks out of the picture'),
    'H07': ('b', 6400, 40, 'smaller in the picture, walks across'),
    'H08': ('b', 7095, 17, 'walks across'),
    'H09': ('b', 7890, 36, 'a row of people behind, people in front'),
    'K01': ('b', 3900, 40, 'behind the pulpit'),
    'K02': ('b', 4600, 40, 'beside the pulpit'),
    'K03': ('b', 6000, 40, 'smaller in the picture, walks'),
    'K04': ('b', 6200, 40, 'smaller in the picture, arm out'),
    'K05': ('b', 6550, 40, 'smaller in the picture, walks'),
    'K06': ('b', 6812, 34, 'smaller in the picture, turns away'),
    'E01': ('c', 2975, 40, 'the X70 itself, LOCKed on the preacher'),
    'E02': ('c', 3170, 40, 'the X70 itself, LOCKed on the preacher'),
    'E03': ('c', 3400, 40, 'the X70 itself, LOCKed on the preacher'),
    'E04': ('c', 3600, 40, 'the X70 itself, LOCKed on the preacher'),
    'E05': ('c', 3950, 40, 'the X70 itself, LOCKed on the preacher'),
    'E06': ('c', 4150, 40, 'the X70 itself, LOCKed on the preacher'),
    'E07': ('c', 4340, 40, 'the X70 itself, LOCKed on the preacher'),
    'E08': ('c', 4530, 40, 'the X70 itself, LOCKed on the preacher'),
    'E09': ('c', 4680, 40, 'the X70 itself, LOCKed on the preacher'),
    'E10': ('c', 4880, 40, 'the X70 itself, LOCKed on the preacher'),
    'E11': ('c', 5060, 40, 'the X70 itself, LOCKed on the preacher'),
    'E12': ('c', 5222, 40, 'the X70 itself, LOCKed on the preacher'),
    'J01': ('c', 3070, 40, 'the X70 itself, LOCKed on the preacher'),
    'J02': ('c', 3285, 40, 'the X70 itself, LOCKed on the preacher'),
    'J03': ('c', 3530, 40, 'the X70 itself, LOCKed on the preacher'),
    'J04': ('c', 3700, 40, 'the X70 itself, LOCKed on the preacher'),
    'J05': ('c', 4050, 40, 'the X70 itself, LOCKed on the preacher'),
    'J06': ('c', 4250, 40, 'the X70 itself, LOCKed on the preacher'),
    'J07': ('c', 4430, 40, 'the X70 itself, LOCKed on the preacher'),
    'J08': ('c', 4605, 40, 'the X70 itself, LOCKed on the preacher'),
    'J09': ('c', 4810, 40, 'the X70 itself, LOCKed on the preacher'),
    'J10': ('c', 4960, 40, 'the X70 itself, LOCKed on the preacher'),
    'J11': ('c', 5170, 40, 'the X70 itself, LOCKed on the preacher'),
}

# The same clips seen by a camera that turns after the presenter: a window WIN_W wide of the still picture, moved as an
# X70 on its head would (a chase that starts late, with the head's acceleration), enlarged to the whole picture. The
# reference moves with it exactly. Few of the real clips have the camera turning, and that is when the follower and the
# tracker have it hardest. (Still shots only.)
WIN_W = 400.0
VIRTUAL = ['D01', 'D04', 'D07', 'D08', 'D09', 'D10', 'H01', 'H03', 'H04', 'H05', 'H07', 'H09']

# The same clips with somebody who walks across in front of the presenter, twice: once straight on, once slowly, standing
# in front of them for a while. The recordings have nobody who does, and it is when the follower and the tracker go with
# the wrong person (27 Dec 2026). They are people cut out of the recordings (needs OpenCV): recording, second, box, head
# (middle and radius), how tall they would be with their feet in the picture. Others for each kind of clip.
CROSS = {'D': [('b', 900, (38, 50, 170, 296), (97, 78, 20), 325), ('b', 900, (428, 42, 556, 296), (480, 74, 27), 325)],
         'H': [('b', 900, (250, 55, 380, 296), (301, 88, 23), 325), ('b', 3188, (402, 52, 522, 296), (452, 88, 27), 325)],
         'K': [('b', 8700, (500, 60, 606, 296), (545, 95, 28), 410), ('b', 1880, (478, 92, 624, 296), (545, 139, 34), 375)]}
# how: size against the presenter's, the speed of the first and the second walk (presenter's heights a second), how long
# the second one stands in front of them (s)
CROSSINGS = {'a': (1.3, 0.35, 0.25, 2.5), 'b': (1.0, 0.5, 0.35, 1.5), 'c': (1.5, 0.5, 0.3, 2.0),
             'd': (1.2, 0.25, 0.2, 4.0), 'e': (1.1, 1.0, 0.15, 0.0)}


def virtual(name):
    return name.endswith('v')


def crossed(name):
    return name[3:4] == 'x'


def recording(name):
    return CLIPS[name[:3]]


SETS = {'dev': 'D', 'held': 'H', 'fresh': 'K', 'dev27': 'E', 'held27': 'J'}


def clip_names(which):
    """dev, held, fresh, dev27, held27: the clips as recorded and as the turning camera sees them. +real or +virtual: one
    kind only; +cross: with somebody walking across in front of the presenter, each clip in the five ways of
    CROSSINGS."""
    base, _, kind = which.partition('+')
    if base in SETS or base == 'all':
        n = [c for c in CLIPS if base == 'all' or c[0] == SETS[base]]
        v = [c + 'v' for c in n if c in VIRTUAL]
        x = [c + 'x' + how for c in n if c in VIRTUAL or c[0] == 'K' for how in CROSSINGS]
        return n if kind == 'real' else v if kind == 'virtual' else x if kind == 'cross' else n + v
    return which.split(',')


# How long each part takes on a PC, ms. church: an i7-7700 that OBS keeps half busy, wall time measured during the service
# of 27 Dec 2026: the detector 284 (build 183, square pictures; half of that since), the pose 40, the follower 16. That is
# 2.9 times a 2.1 GHz Xeon core for the first two: another detector's look_ms is 2.9 times its milliseconds there.
PCS = {'church': {'look_ms': '142', 'pose_ms': '40', 'fol_ms': '16'}}

# ---- build and run --------------------------------------------------------------------------------------------------
SRC = ['tools/detect_bench.cpp', 'src/presenter-tracker.cpp', 'src/body-follower.cpp', 'src/x70-global-motion.cpp']
# the closed loop also has the plugin's camera control, with the stand-ins for OBS of its own test
LOOP_SRC = ['src/x70-v2.cpp', 'src/x70-fast-line.cpp', 'src/x70-telemetry.cpp', 'src/x70-stage-estimator.cpp',
            'src/x70-framing-law.cpp', 'src/x70-calibration.cpp', 'src/x70-status.cpp', 'src/ptz-backend.cpp',
            'src/x70-shot-desk.cpp', 'src/x70-shot-planner.cpp',
            'tests/obs-stubs-v2.cpp']


def build(loop=False):
    """One program per version of the code: kept while the code does not change, and runs may overlap."""
    m = hashlib.sha256(b'loop' if loop else b'')
    src, inc = SRC + (LOOP_SRC if loop else []), []
    if loop:
        obs = os.environ.get('OBS_INCLUDE', '/usr/include/obs')  # Debian and Ubuntu: package libobs-dev
        stub = os.path.join(BENCH, 'build', 'stub')
        os.makedirs(stub, exist_ok=True)
        with open(os.path.join(stub, 'obsconfig.h'), 'w') as f:
            f.write('#pragma once\n' + ''.join('#define OBS_%s ""\n' % n for n in (
                'DATA_PATH', 'PLUGIN_PATH', 'PLUGIN_DESTINATION')) + '#define OBS_RELEASE_CANDIDATE 0\n#define OBS_BETA 0\n')
        with open(os.path.join(ROOT, 'src', 'plugin-macros.h.in')) as g:
            text = re.sub(r'^#cmakedefine (\w+).*', r'#define \1 1', g.read(), flags=re.M)
        with open(os.path.join(stub, 'plugin-macros.generated.h'), 'w') as f:
            f.write(text)
        inc = ['-DWITH_LOOP', '-I' + stub, '-I' + obs]
    for f in src + (['tools/closed_loop.hpp'] if loop else []) + sorted(os.path.relpath(h, ROOT) for h in glob.glob(os.path.join(ROOT, 'src', '*.hpp'))):
        with open(os.path.join(ROOT, f), 'rb') as h:
            m.update(h.read())
    out = os.path.join(BENCH, 'build', 'detect_bench-' + m.hexdigest()[:12])
    if os.path.exists(out):
        return out
    os.makedirs(os.path.dirname(out), exist_ok=True)
    lib = glob.glob(os.path.join(NCNN, 'lib*', 'libncnn.a'))
    if not lib:
        sys.exit('ncnn not found in %s (NCNN_DIR)' % NCNN)
    objs, jobs = [], []
    for s in src:
        o = '%s.%d.%s.o' % (out, os.getpid(), os.path.basename(s))
        objs.append(o)
        jobs.append(subprocess.Popen(['g++', '-O2', '-std=c++17', '-c', '-Isrc', '-Idlib'] + inc + [
                                      '-I' + os.path.join(NCNN, 'include', 'ncnn'), s, '-o', o], cwd=ROOT))
    if any(j.wait() for j in jobs):
        sys.exit('build failed')
    subprocess.check_call(['g++'] + objs + lib + ['-lpthread', '-o', '%s.%d' % (out, os.getpid())])
    os.replace('%s.%d' % (out, os.getpid()), out)
    for o in objs:
        os.remove(o)
    return out


def detector_key(opts, name):
    """Names what the detector's answers depend on (its code and models, and the pictures it is given), so that kept
    answers are used only while these do not change."""
    m = hashlib.sha256()
    for f in ['src/person-detect-core.hpp', 'src/pt-det.hpp', 'data/pose_model/movenet_lightning.bin',
              'data/person_model/yolox_%s.bin' % opts.get('model', 'tiny'),
              'data/person_model/yolox_%s.param' % opts.get('model', 'tiny')]:
        with open(os.path.join(ROOT, f), 'rb') as h:
            m.update(h.read())
    m.update(repr((CLIPS[name[:3]], CROP_H, WIN_W)).encode())
    if virtual(name):
        with open(os.path.join(BENCH, 'ref', name + '_win.txt'), 'rb') as h:
            m.update(h.read())
    if crossed(name):
        with open(os.path.join(BENCH, 'ref', name + '_path.txt'), 'rb') as h:
            m.update(h.read())
    return m.hexdigest()[:60]


def run_clip(a):
    exe, name, opts, use_cache = a
    rec, start, dur, _ = recording(name)
    if virtual(name):
        make_virtual(name)
    if crossed(name):
        people = make_crossed(name)
    key = detector_key(opts, name)
    cdir = os.path.join(BENCH, 'cache')
    os.makedirs(cdir, exist_ok=True)
    args = [exe, str(W), str(H), os.path.join(ROOT, 'data'), os.path.join(BENCH, 'ref', name + '_cam.csv')]
    if virtual(name):
        args += ['win=' + os.path.join(BENCH, 'ref', name + '_win.txt'), 'win_w=%g' % WIN_W]
    else:
        args += ['crop_h=%d' % CROP_H]
    args += ['%s=%s' % kv for kv in opts.items()]
    if use_cache:
        args += ['cache=' + os.path.join(cdir, '%s-%s.bin' % (name, key[:16])), 'key=' + key]
    ff = subprocess.Popen(['ffmpeg', '-v', 'error', '-threads', '1', '-ss', str(start), '-t', str(dur), '-i',
                           os.path.join(BENCH, rec + '.mp4'), '-an', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-'],
                          stdout=subprocess.PIPE)
    if not crossed(name):
        r = subprocess.run(args, stdin=ff.stdout, stdout=subprocess.PIPE, check=True)
        ff.wait()
        return name, r.stdout.decode()
    p = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    with cf.ThreadPoolExecutor(1) as ex:
        out = ex.submit(p.stdout.read)
        draw_crossed(name, people, ff.stdout, p.stdin)
        p.stdin.close()
        txt = out.result()
    if ff.wait() or p.wait():
        sys.exit('%s failed' % name)
    return name, txt.decode()


def cut_out(person):
    """One of CROSS as a picture with an alpha channel, down to the bottom of its box; and where the head is in it."""
    import cv2
    rec, t, (x0, y0, x1, y1), (hx, hy, hr), _ = person
    raw = subprocess.run(['ffmpeg', '-v', 'error', '-ss', str(t), '-i', os.path.join(BENCH, rec + '.mp4'), '-frames:v', '1',
                          '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-'], stdout=subprocess.PIPE, check=True).stdout
    im = np.frombuffer(raw, np.uint8).reshape(H, W, 3).copy()
    m = np.full((H, W), cv2.GC_BGD, np.uint8)
    m[y0:y1, x0:x1] = cv2.GC_PR_BGD
    m[hy + hr:y1, x0 + (x1 - x0) // 6:x1 - (x1 - x0) // 6] = cv2.GC_PR_FGD
    m[hy:y1, (x0 + x1) // 2 - 12:(x0 + x1) // 2 + 12] = cv2.GC_FGD
    cv2.ellipse(m, (hx, hy), (int(0.8 * hr), hr), 0, 0, 360, int(cv2.GC_FGD), -1)
    cv2.grabCut(im, m, None, np.zeros((1, 65)), np.zeros((1, 65)), 8, cv2.GC_INIT_WITH_MASK)
    a = ((m == cv2.GC_FGD) | (m == cv2.GC_PR_FGD)).astype(np.uint8)
    _, part, st, _ = cv2.connectedComponentsWithStats(a)
    a = (part == 1 + np.argmax(st[1:, 4])).astype(np.uint8) * 255
    a = cv2.GaussianBlur(cv2.morphologyEx(a, cv2.MORPH_CLOSE, np.ones((5, 5), np.uint8)), (3, 3), 0)
    return np.dstack([im, a])[y0:y1, x0:x1], (hx - x0, hy - y0)


def make_crossed(name):
    """The walks of the two people, and the reference: the presenter is not asked for while their middle is hidden."""
    import cv2
    src, out = os.path.join(BENCH, 'ref', name[:3]), os.path.join(BENCH, 'ref', name)
    d = np.genfromtxt(src + '.csv', delimiter=',', names=True)
    n = len(d)
    tall = float(np.nanpercentile(d['y1'] - d['y0'], 95))
    face = float(np.nanmedian(d['face_y']))
    core = np.interp(np.arange(n), np.nonzero(~np.isnan(d['core_x']))[0], d['core_x'][~np.isnan(d['core_x'])])
    size, *speed, stand = CROSSINGS[name[4]]
    path = np.full((2, n), np.nan)
    people = []
    for w, person in enumerate(CROSS[name[0]]):
        im, (hx, hy) = cut_out(person)
        k = size * tall / person[4]  # nearer to the camera than the presenter
        im = cv2.resize(im, None, fx=k, fy=k, interpolation=cv2.INTER_AREA if k < 1 else cv2.INTER_LINEAR)
        people.append((im, hx * k, hy * k, face))
        half, v = im.shape[1] / 2, speed[w] * tall / FPS
        side = 1 if w == 0 else -1  # from the left; from the right
        x, stood = (-half if side > 0 else W + half), 0
        f = int((0.2 if w == 0 else 0.55) * n)
        while f < n and -half - 1 <= x <= W + half + 1:
            path[w, f] = x
            if w == 1 and stood < stand * FPS and abs(x - core[f]) < 0.05 * tall:
                stood += 1
            else:
                x += side * v
            f += 1
    np.savetxt(out + '_path.txt', path.T, fmt='%.2f')
    shutil.copy(src + '_cam.csv', out + '_cam.csv')
    rows = open(src + '.csv').read().split('\n')
    col = rows[0].split(',').index('there')
    half = [p[0].shape[1] / 2 for p in people]
    with open(out + '.csv', 'w') as f:
        f.write(rows[0] + '\n')
        for j in range(n):
            c = rows[j + 1].split(',')
            if any(abs(path[w, j] - core[j]) < 0.9 * half[w] for w in (0, 1)):
                c[col] = '0'
            f.write(','.join(c) + '\n')
    return people


def draw_crossed(name, people, src, dst):
    path = np.loadtxt(os.path.join(BENCH, 'ref', name + '_path.txt'))
    for f in range(1 << 30):
        raw = src.read(W * H * 3)
        if len(raw) < W * H * 3:
            return
        if f < len(path) and not np.isnan(path[f]).all():
            pic = np.frombuffer(raw, np.uint8).reshape(H, W, 3).copy()
            for w, (im, hx, hy, face) in enumerate(people):
                if np.isnan(path[f, w]):
                    continue
                left, top = int(round(path[f, w] - im.shape[1] / 2)), int(round(face - hy + 1.5 * np.sin(f * 0.6)))
                # the legs go on as they are at the bottom of the cut-out
                x = np.arange(max(0, left), min(W, left + im.shape[1]))
                y = np.arange(max(0, top), CROP_H)
                if len(x) == 0:
                    continue
                part = im[np.minimum(y - top, im.shape[0] - 3)[:, None], (x - left)[None, :]].astype(np.float32)
                a = part[..., 3:] / 255
                at = np.s_[y[0]:CROP_H, x[0]:x[-1] + 1]
                pic[at] = (part[..., :3] * a + pic[at] * (1 - a) + 0.5).astype(np.uint8)
            raw = pic.tobytes()
        dst.write(raw)


def unpack():
    ref = os.path.join(BENCH, 'ref')
    if all(os.path.exists(os.path.join(ref, c + '.csv')) for c in CLIPS):
        return
    os.makedirs(ref, exist_ok=True)
    with gzip.open(PACKED, 'rt') as z:
        for part in z.read()[2:].split('\n> '):
            name, _, rows = part.partition('\n')
            if os.path.exists(os.path.join(ref, name)):
                continue
            with open(os.path.join(ref, name), 'w') as f:
                f.write(rows if rows.endswith('\n') else rows + '\n')


def run(names, opts, use_cache, jobs):
    unpack()
    exe = build()
    out = {}
    # the long ones first, so that the last one does not run alone
    order = sorted(names, key=lambda n: -recording(n)[2])
    with cf.ThreadPoolExecutor(jobs) as ex:
        for name, txt in ex.map(run_clip, [(exe, n, opts, use_cache) for n in order]):
            out[name] = parse(txt)
    return {n: out[n] for n in names}


def parse(txt):
    r = {'T': [], 'M': [], 'L': [], 'F': [], 'W': [], 'E': [], 'C': None, 'B': [0, 0, 0, 0]}
    for line in txt.splitlines():
        k = line[:1]
        if k in 'TMFW' and line[1:2] == ' ':
            r[k].append([float(v) for v in line[2:].split()])
        elif k == 'L':
            p = line[2:].split('|')
            h = p[0].split()
            r['L'].append((int(h[0]), float(h[1]), int(h[3]), [[float(v) for v in q.split()] for q in p[1:]]))
        elif k == 'E':
            r['E'].append(line[2:])
        elif k in 'BC':
            r[k] = [float(v) for v in line[2:].split()]
    for k in 'TMFW':
        r[k] = np.array(r[k]) if r[k] else np.zeros((0, {'T': 14, 'M': 6, 'F': 7, 'W': 9}[k]))
    return r


def make_virtual(name):
    """The window's path, and the reference and the camera's turn as seen in it."""
    out = os.path.join(BENCH, 'ref', name)
    src = os.path.join(BENCH, 'ref', name[:3])
    d = np.genfromtxt(src + '.csv', delimiter=',', names=True)
    cam = [l.split(',') for l in open(src + '_cam.csv').read().split()]
    n, k, win_h = len(d), W / WIN_W, WIN_W * H / W
    i = np.arange(n)
    good = ~np.isnan(d['core_x']) & ~np.isnan(d['face_y'])
    x, y = np.interp(i, i[good], d['core_x'][good]), np.interp(i, i[good], d['face_y'][good])
    # the chase: it sees them 0.25 s late, starts when they are over 6 % of the picture off, stops when they are within
    # 1.5 %, at most 0.6 widths a second, gaining 1 width a second in a second
    wx, wy = np.zeros(n), np.zeros(n)
    px, vx, on = x[0], 0.0, False
    py = y[0]
    for f in range(n):
        e = (x[max(0, f - 8)] - px) / WIN_W
        on = abs(e) > (0.015 if on else 0.06)
        want = float(np.clip(1.8 * e, -0.6, 0.6)) if on else 0.0
        vx += float(np.clip(want - vx, -1 / FPS, 1 / FPS))
        px += vx * WIN_W / FPS
        ey = y[max(0, f - 8)] - py
        py += np.clip(0.8 * ey / FPS if abs(ey) > 0.05 * win_h else 0.0, -2, 2)
        wx[f] = min(max(px - WIN_W / 2, 0), W - WIN_W)
        wy[f] = min(max(py - 0.24 * win_h, 0), CROP_H - win_h)
        px = wx[f] + WIN_W / 2
        py = wy[f] + 0.24 * win_h
    np.savetxt(out + '_win.txt', np.c_[wx, wy], fmt='%.3f')
    cx, cy = through_window(name, wx, wy, out + '.csv')
    with open(out + '_cam.csv', 'w') as f:
        for j, c in enumerate(cam):
            f.write('%d,%.3f,%.3f' % (j, cx[j], cy[j]))
            f.write(',%.1f,%.1f\n' % ((float(c[3]) - wx[j]) * k, (float(c[4]) - wy[j]) * k) if len(c) > 3 else '\n')


def through_window(name, wx, wy, out):
    """The reference of the wide picture as seen in a window with its top left corner at wx, wy; returns how the
    background moves from frame to frame there."""
    src = os.path.join(BENCH, 'ref', name[:3])
    d = np.genfromtxt(src + '.csv', delimiter=',', names=True)[:len(wx)]
    cam = np.array([[float(v) for v in l.split(',')[1:3]] for l in open(src + '_cam.csv').read().split()])[:len(wx)]
    k, n = W / WIN_W, len(wx)
    dx, dy = np.diff(wx, prepend=wx[0]), np.diff(wy, prepend=wy[0])
    sx, sy = (lambda v: (v - wx) * k), (lambda v: (v - wy) * k)
    x0, x1 = np.clip(sx(d['x0']), 0, W), np.clip(sx(d['x1']), 0, W)
    y0, y1 = np.clip(sy(d['y0']), 0, H), np.clip(sy(d['y1']), 0, H)
    cx, fy = sx(d['core_x']), sy(d['face_y'])
    inside = (cx > 0) & (cx < W) & (fy > 0) & (fy < H)
    g = lambda v: '' if np.isnan(v) else '%.2f' % v
    v_cam = d['v_cam'] * k + np.gradient(np.convolve(np.pad(wx, 2, 'edge'), np.ones(5) / 5, 'valid')) * FPS / WIN_W
    with open(out, 'w') as f:
        f.write('frame,core_x,face_y,x0,y0,x1,y1,there,gone,arms_up,v_cam,v_stage\n')
        for j in range(n):
            f.write(','.join([str(j)] + [g(v[j]) for v in (cx, fy, x0, y0, x1, y1)] + [
                str(int(d['there'][j] > 0 and inside[j])), str(int(d['gone'][j])), str(int(d['arms_up'][j])),
                '%.4f' % v_cam[j], g(d['v_stage'][j])]) + '\n')
    return (cam[:, 0] - dx) * k, (cam[:, 1] - dy) * k


# ---- the reference --------------------------------------------------------------------------------------------------
class Ref:
    """Per frame: core x, face y, shoulders y, the box, whether they are in the picture, and what they are doing."""

    def __init__(self, name, path=None):
        d = np.genfromtxt(path or os.path.join(BENCH, 'ref', name + '.csv'), delimiter=',', names=True)
        self.n = len(d)
        self.core, self.face = d['core_x'], d['face_y']
        self.box = np.stack([d['x0'], d['y0'], d['x1'], d['y1']], 1)
        self.there = d['there'] > 0      # in the picture, and the reference is sure of them
        self.gone = d['gone'] > 0        # out of the picture
        self.arms = d['arms_up'] > 0     # a wrist above the middle of the face
        self.h = float(np.nanmedian(self.box[:, 3] - self.box[:, 1]))
        self.v_cam = d['v_cam']          # the camera's turn, widths a second
        self.v_stage = d['v_stage']      # their own speed across the stage, body heights a second
        self.walk = np.abs(self.v_stage) > 0.25
        self.cam_moves = np.abs(self.v_cam) > 0.04

    def at(self, a, t):
        """a (per frame) at times t, straight lines between frames"""
        p = np.clip(np.asarray(t) * FPS, 0, self.n - 1)
        i = np.minimum(p.astype(int), self.n - 2)
        return a[i] + (p - i) * (a[i + 1] - a[i])

    def frame(self, t):
        return np.clip(np.round(np.asarray(t) * FPS).astype(int), 0, self.n - 1)


def rsd(e):
    """spread that a few wild values do not set (1.48 x the median distance from the median)"""
    return 1.4826 * np.median(np.abs(e - np.median(e))) if len(e) else np.nan


def pct(e, q):
    return float(np.percentile(np.abs(e), q)) if len(e) else np.nan


# ---- scores ---------------------------------------------------------------------------------------------------------
def measure(name, r, ref):
    """The raw errors of one clip; score() puts the clips together. Sideways errors are in % of the picture's width,
    up and down in % of its height (360, the whole picture). Each clip's constant offset is taken out of the sideways
    errors and told on its own (bias): it puts the picture off for good, but does not move the camera."""
    o = {}
    # looks
    fr = np.array([l[0] for l in r['L']], int)
    keep = ref.there[fr]
    found, core_e, face_e, hr, twins, fr2 = [], [], [], [], [], []
    for (f, _, picked, ps), k in zip(r['L'], keep):
        if not k:
            continue
        b = ref.box[f]
        best, bi = 0.0, None
        for p in ps:
            if p[4] < 0.30:
                continue
            ix = min(p[2], b[2]) - max(p[0], b[0])
            iy = min(p[3], b[3]) - max(p[1], b[1])
            if ix <= 0 or iy <= 0:
                continue
            v = ix * iy / ((p[2] - p[0]) * (p[3] - p[1]) + (b[2] - b[0]) * (b[3] - b[1]) - ix * iy)
            if v > best:
                best, bi = v, p
        found.append(best >= 0.5)
        tw = 0
        if bi is not None and best >= 0.5:
            hr.append((f, (bi[3] - bi[1]) / (b[3] - b[1]), (bi[2] - bi[0]) / (b[2] - b[0])))
            if bi[5] > 0:
                if bi[6] > 0:
                    core_e.append((f, (bi[6] - ref.core[f]) / W * 100))
                if bi[7] > 0:
                    face_e.append((f, (bi[7] - ref.face[f]) / H * 100))
            for p in ps:
                if p is bi or p[4] < 0.30:
                    continue
                ix = min(p[2], bi[2]) - max(p[0], bi[0])
                iy = min(p[3], bi[3]) - max(p[1], bi[1])
                if ix > 0 and iy > 0 and ix * iy > 0.8 * (p[2] - p[0]) * (p[3] - p[1]):
                    tw = 1
        twins.append(tw)
    o['found'] = np.array(found, float)
    o['twins'] = np.array(twins, float)
    ce = np.array(core_e).reshape(-1, 2)
    fe = np.array(face_e).reshape(-1, 2)
    o['look_core'] = ce[:, 1] - np.median(ce[:, 1]) if len(ce) else ce[:, 1]
    o['look_face'] = fe[:, 1]
    hr = np.array(hr).reshape(-1, 3)
    o['look_h'] = np.abs(np.diff(np.log(hr[:, 1]))) if len(hr) > 1 else np.zeros(0)
    o['look_age'] = np.array([l[1] - l[0] / FPS for l in r['L']])

    # what the camera is steered by: each measurement against where they were in that same picture
    M = r['M']
    M = M[M[:, 1] * FPS <= ref.n - 1]
    f = ref.frame(M[:, 1])
    ok = ref.there[f] & ~np.isnan(ref.at(ref.core, M[:, 1]))
    M, f = M[ok], f[ok]
    ex = (M[:, 2] - ref.at(ref.core, M[:, 1])) / W * 100
    ey = (M[:, 3] - ref.at(ref.face, M[:, 1])) / H * 100
    bw = ref.box[f, 2] - ref.box[f, 0]
    off = (M[:, 2] < ref.box[f, 0] - 0.25 * bw) | (M[:, 2] > ref.box[f, 2] + 0.25 * bw)
    good = ~off
    o['bias'] = float(np.median(ex[good])) if good.any() else np.nan
    o['bias_y'] = float(np.median(ey[good])) if good.any() else np.nan
    if good.any():
        ex -= o['bias']
    o['m_t'], o['m_x'], o['m_y'], o['m_off'] = M[:, 1], ex, ey, off
    o['m_f'], o['m_precise'] = f, M[:, 5] > 0
    o['m_walk'], o['m_cam'], o['m_arms'] = ref.walk[f], ref.cam_moves[f], ref.arms[f]
    # how much the error changes from one measurement to the next 0.2 s on: what the camera would twitch by
    j = np.searchsorted(M[:, 1], M[:, 1] + 0.2 - 1e-6)
    has = j < len(M)
    dt = np.zeros(len(M))
    dt[has] = M[j[has], 1] - M[has, 1]
    has &= dt < 0.4
    o['m_jump'] = np.abs(ex[np.minimum(j, len(M) - 1)] - ex)[has] if len(M) else np.zeros(0)
    o['m_jump_y'] = np.abs(ey[np.minimum(j, len(M) - 1)] - ey)[has] if len(M) else np.zeros(0)
    o['m_jump_t'] = M[has, 1]
    o['m_body'] = np.abs(np.log(M[:, 4] / np.maximum(1, ref.box[f, 3] - ref.box[f, 1])))

    # the whole time: is there a fresh place for them, and is it theirs
    T = r['T']
    n = min(len(T), ref.n)
    T = T[:n]
    first = r['L'][0][1] + 0.7 if r['L'] else 0  # the LOCK and the follower's start
    there = ref.there[:n] & (np.arange(n) / FPS > first)
    last_m = np.full(n, -9.0)
    Mall = r['M']
    k = 0
    cur, cur_x = -9.0, np.nan
    mx = np.full(n, np.nan)
    for i in range(n):
        while k < len(Mall) and Mall[k, 0] <= i / FPS + 1e-3:
            cur, cur_x = Mall[k, 1], Mall[k, 2]
            k += 1
        last_m[i], mx[i] = cur, cur_x
    stale = np.arange(n) / FPS - last_m
    fresh = stale < 0.35
    fm = ref.frame(np.maximum(0, last_m))
    b = ref.box[fm]
    bw = b[:, 2] - b[:, 0]
    wrong = fresh & ((mx < b[:, 0] - 0.25 * bw) | (mx > b[:, 2] + 0.25 * bw))
    o['t_there'], o['t_lost'], o['t_wrong'] = there, there & ~fresh, there & wrong
    # ... following somebody while they are out of the picture
    o['t_gone'] = ref.gone[:n]
    o['t_ghost'] = ref.gone[:n] & (T[:, 1] == 1) & fresh
    x = T[:, 6]
    now = np.where(x >= 0, (x - ref.core[:n]) / W * 100, np.nan)
    now = now[there & ~wrong & ~np.isnan(now)]
    o['now'] = now - np.median(now) if len(now) else now
    o['starts'] = T[-1, 11] if n else 0
    o['slips'] = T[-1, 12] if n else 0
    o['minutes'] = n / FPS / 60
    # somebody crossed in front of them: the time from then on without their place, and that on somebody else
    o['cross'] = []
    if crossed(name):
        path = np.loadtxt(os.path.join(BENCH, 'ref', name + '_path.txt'))[:n]
        at = [np.nonzero(~np.isnan(path[:, w]))[0][0] for w in (0, 1)] + [n]
        bad = o['t_lost'] | o['t_wrong']
        o['cross'] = [(bad[a:z].sum() / FPS, o['t_wrong'][a:z].sum() / FPS) for a, z in zip(at, at[1:])]
    o['ms'], o['busy'] = r['C'], r['B']
    return o


def runs(mask, least):
    d = np.diff(np.r_[0, mask.astype(int), 0])
    return [(a, b) for a, b in zip(np.where(d == 1)[0], np.where(d == -1)[0]) if b - a >= least]


ROWS = [  # key, words, unit, better (-1 lower, +1 higher), the smallest change worth naming
    ('found', 'detector finds them', '% of looks', 1, 0.3),
    ('twins', 'a second box on the same body', '% of looks', -1, 0.5),
    ('look_core', 'look: sideways noise', '% width', -1, 0.05),
    ('look_core95', 'look: sideways error, 95 %', '% width', -1, 0.2),
    ('look_h', 'look: box height jumps over 15 %', '% of looks', -1, 0.5),
    ('bias', 'camera gets: beside their middle all along', '% width', -1, 0.3),
    ('bias_y', '  ... above or below their face', '% height', -1, 0.3),
    ('m_x_sd', 'sideways noise', '% width', -1, 0.05),
    ('m_stand95', '  standing, camera still, 95 %', '% width', -1, 0.1),
    ('m_walk95', '  walking, 95 %', '% width', -1, 0.2),
    ('m_cam95', '  camera turning, 95 %', '% width', -1, 0.2),
    ('m_x99', '  worst 1 %', '% width', -1, 0.4),
    ('twitch', 'sideways jumps over 3 % in 0.2 s', 'a minute', -1, 0.5),
    ('m_y95', 'face height error, 95 %', '% height', -1, 0.2),
    ('m_arms', '  ... with a hand above the face', '% height', -1, 0.3),
    ('twitch_y', 'face height jumps over 4 % in 0.2 s', 'a minute', -1, 0.5),
    ('m_body', 'body height off by over 20 %', '% of time', -1, 1.0),
    ('now95', 'where they are right now, 95 %', '% width', -1, 0.2),
    ('lost', 'no place for them', '% of time', -1, 0.1),
    ('wrong', 'on somebody else or nothing', '% of time', -1, 0.1),
    ('wrong_n', '  ... times', 'count', -1, 0.5),
    ('ghost', 'follows somebody while they are out', '% of that time', -1, 2.0),
    ('cross', 'somebody crosses: without their place', 's each time', -1, 0.1),
    ('cross_wrong', '  ... on somebody else', 's each time', -1, 0.1),
    ('cross_n', '  ... over 1 s', 'times', -1, 0.5),
    ('starts', 'follower starts', 'a minute', -1, 0.3),
    ('slips', 'follower slips', 'a minute', -1, 0.3),
    ('age', 'a look is this old', 'ms', -1, 3),
    ('ms', 'detector + pose', 'ms, 1 thread', -1, 2),
    ('ms_fol', 'follower', 'ms, 1 thread', -1, 0.2),
    ('fol_load', '  ... of one core', '%', -1, 2.0),
    ('looks', 'looks', 'a second', 1, 9e9),
    ('fols', "follower's pictures", 'a second', 1, 9e9),
    ('fol_poses', '  ... with the pose', 'a second', 1, 9e9),
    ('busy', 'all of it on the PC of --pc', '% of a thread', -1, 3.0),
]


def score(ms):
    v = list(ms.values())
    cat = lambda k, m=None: np.concatenate([o[k] if m is None else o[k][m(o)] for o in v])
    mins = sum(o['minutes'] for o in v)
    s = {}
    s['found'] = 100 * cat('found').mean()
    s['twins'] = 100 * cat('twins').mean()
    s['look_core'] = rsd(cat('look_core'))
    s['look_core95'] = pct(cat('look_core'), 95)
    s['look_h'] = 100 * np.mean(cat('look_h') > np.log(1.15))
    on = lambda o: ~o['m_off']
    s['bias'] = np.nanmean([abs(o['bias']) for o in v])
    s['bias_y'] = np.nanmean([abs(o['bias_y']) for o in v])
    s['m_x_sd'] = rsd(cat('m_x', on))
    s['m_stand95'] = pct(cat('m_x', lambda o: on(o) & ~o['m_walk'] & ~o['m_cam']), 95)
    s['m_walk95'] = pct(cat('m_x', lambda o: on(o) & o['m_walk']), 95)
    s['m_cam95'] = pct(cat('m_x', lambda o: on(o) & o['m_cam']), 95)
    s['m_x99'] = pct(cat('m_x', on), 99)
    s['twitch'] = sum(len(events(o['m_jump_t'][o['m_jump'] > 3])) for o in v) / mins
    s['m_y95'] = pct(cat('m_y', lambda o: on(o) & ~o['m_arms']), 95)
    s['m_arms'] = pct(cat('m_y', lambda o: on(o) & o['m_arms']), 95)
    s['twitch_y'] = sum(len(events(o['m_jump_t'][o['m_jump_y'] > 4])) for o in v) / mins
    s['m_body'] = 100 * np.mean(cat('m_body', on) > np.log(1.2))
    s['now95'] = pct(cat('now'), 95)
    there = sum(o['t_there'].sum() for o in v)
    s['lost'] = 100 * sum(o['t_lost'].sum() for o in v) / there
    s['wrong'] = 100 * sum(o['t_wrong'].sum() for o in v) / there
    s['wrong_n'] = sum(len(runs(o['t_wrong'], 9)) for o in v)
    gone = sum(o['t_gone'].sum() for o in v)
    s['ghost'] = 100 * sum(o['t_ghost'].sum() for o in v) / gone if gone else np.nan
    x = np.array([c for o in v for c in o['cross']]).reshape(-1, 2)
    s['cross'], s['cross_wrong'] = x.mean(0) if len(x) else (np.nan, np.nan)
    s['cross_n'] = np.sum(x[:, 0] > 1) if len(x) else np.nan
    s['starts'] = sum(o['starts'] for o in v) / mins
    s['slips'] = sum(o['slips'] for o in v) / mins
    s['age'] = 1000 * np.median(cat('look_age'))
    c = np.array([o['ms'] for o in v])
    w = lambda i: float((c[:, i] * c[:, i + 1]).sum() / c[:, i + 1].sum()) if c[:, i + 1].sum() else np.nan
    s['ms'] = w(0) + w(2)
    s['ms_fol'] = w(4)
    s['fol_load'] = float((c[:, 4] * c[:, 5]).sum()) / 1000 / (mins * 60) * 100
    b = np.array([o['busy'] for o in v]).sum(0) / (mins * 60)
    s['busy'], s['looks'], s['fols'], s['fol_poses'] = 100 * b[0] if b[0] else np.nan, b[1], b[2], b[3]
    return {k: float(x) for k, x in s.items()}


def events(t, gap=0.5):
    """moments less than gap apart are one event"""
    out = []
    for x in np.sort(t):
        if not out or x - out[-1][1] > gap:
            out.append([x, x])
        out[-1][1] = x
    return out


def table(s, old=None):
    for k, words, unit, better, least in ROWS:
        a = s[k]
        if k in ('busy', 'cross', 'cross_wrong', 'cross_n') and np.isnan(a):
            continue
        line = '%-38s %8.2f  %-15s' % (words, a, unit)
        if old:
            b = old.get(k, np.nan)
            d = a - b
            say = '' if np.isnan(d) or abs(d) < least else ('better' if d * better > 0 else 'WORSE')
            line += ' before %8.2f  %s' % (b, say)
        print(line)


def clock(name, t):
    rec, start, _, _ = recording(name)
    x = start + t
    return '%s %d:%02d:%04.1f' % (rec, x // 3600, x // 60 % 60, x % 60)


def faults(ms, top):
    """The moments that would cost the camera most: error over 3 % of the width or 5 % of the height, or no place."""
    rows = []
    for name, o in ms.items():
        for a, b in runs(o['t_wrong'], 6):
            rows.append(((b - a) / FPS * 30, name, a / FPS, (b - a) / FPS, 'on somebody else or nothing', np.nan))
        for a, b in runs(o['t_lost'], 6):
            rows.append(((b - a) / FPS * 10, name, a / FPS, (b - a) / FPS, 'no place for them', np.nan))
        for key, lim, words in (('m_x', 3, 'sideways'), ('m_y', 5, 'face height')):
            e = np.abs(o[key])
            hit = (e > lim) & ~o['m_off']
            for a, b in events(o['m_t'][hit], 0.4):
                k = (o['m_t'] >= a) & (o['m_t'] <= b) & hit
                tags = [w for w, m in (('walking', 'm_walk'), ('camera turning', 'm_cam'), ('hand up', 'm_arms'))
                        if o[m][k].mean() > 0.3]
                rows.append((e[k].max() * max(0.1, b - a), name, a, b - a, words + ' ' + ', '.join(tags),
                             o[key][k][np.argmax(e[k])]))
    rows.sort(key=lambda r: -r[0])
    for r in rows[:top]:
        print('%s  (%-4s +%5.1f s)  %5.2f s  %-45s %s' %
              (clock(r[1], r[2]), r[1], r[2], r[3], r[4], '' if np.isnan(r[5]) else 'worst %+.1f %%' % r[5]))


# ---- the closed loop -------------------------------------------------------------------------------------------------
# The plugin's detection turns a simulated X70 head, which moves the window over the wide picture (tools/closed_loop.hpp).
# Scored by what the viewer sees, against the same camera control given the reference's body instead (perfect eyes).
LOOP_ROWS = [
    ('x95', 'off the middle, 95 % of the time under', '% width', 0.3),
    ('far', '  more than 20 % of the width off', '% of time', 0.3),
    ('y95', 'face off its height, 95 % under', '% height', 0.5),
    ('out', 'face out of the picture', '% of time', 0.1),
    ('path95', 'picture off where perfect eyes put it, 95 %', '% width', 0.3),
    ('still', 'camera pans while they stand', '% of that time', 1.0),
    ('back', 'turns back within 2 s', 'a minute', 0.3),
    ('tilts', 'tilt moves', 'a minute', 0.5),
]


def loop_clip(a):
    exe, name, eyes, opts, tag = a
    name = name[:3]
    rec, start, dur, _ = recording(name)
    out = os.path.join(BENCH, 'loop', '%s-%s-%s' % (tag, name, eyes))
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    with open(os.path.join(out, 'x70-learned.txt'), 'w') as f:
        f.write('tilt_k 1.0 1 1\n')  # as after the first tilt moves of any service
    ref = os.path.join(BENCH, 'ref', name)
    args = [exe, str(W), str(H), os.path.join(ROOT, 'data'), ref + '_cam.csv', 'crop_h=%d' % CROP_H, 'win_w=%g' % WIN_W,
            'loop=' + eyes, 'truth=' + ref + '.csv', 'session=' + out] + ['%s=%s' % kv for kv in opts.items()]
    ff = subprocess.Popen(['ffmpeg', '-v', 'error', '-threads', '1', '-ss', str(start), '-t', str(dur), '-i',
                           os.path.join(BENCH, rec + '.mp4'), '-an', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-'],
                          stdout=subprocess.PIPE)
    r = subprocess.run(args, stdin=ff.stdout, stdout=subprocess.PIPE, check=True)
    ff.wait()
    with open(os.path.join(out, 'out.txt'), 'wb') as f:
        f.write(r.stdout)
    return name, eyes, parse(r.stdout.decode()), out


def loop_measure(name, r, perfect, out):
    w, v = r['W'], perfect['W']
    wide = Ref(name)
    n = min(len(w), len(v), wide.n)
    w, v = w[:n], v[:n]
    win_h = WIN_W * H / W
    o = {}
    t = np.arange(n) / FPS
    seen = wide.there[:n] & ~np.isnan(wide.core[:n]) & ~np.isnan(wide.face[:n]) & (t > 1.5)
    wall_y = w[:, 2] > CROP_H - win_h - 0.5  # the banner stops the camera: that is not the plugin's doing
    x = (wide.core[:n] - w[:, 1]) / WIN_W - 0.5
    y = (wide.face[:n] - w[:, 2]) / win_h - 0.25
    o['x'], o['y'] = 100 * x[seen], 100 * y[seen & ~wall_y]
    o['out'] = ((np.abs(x) > 0.5) | (y < -0.25) | (y > 0.75))[seen]
    o['path'] = 100 * ((w[:, 1] - v[:, 1]) / WIN_W)[seen]
    vp = w[:, 5] / 13.0  # widths a second
    calm = seen & ~wide.walk[:n]
    o['still'] = (np.abs(vp) > 0.01)[calm]
    s, last, back = np.sign(np.where(np.abs(vp) > 0.01, vp, 0)), (0, -9.0), 0
    for i in np.nonzero(s)[0]:
        if last[0] and s[i] != last[0] and t[i] - last[1] < 2.0:
            back += 1
        last = (s[i], t[i])
    o['back'] = back
    m = np.abs(w[:, 6]) > 0.1
    o['tilts'] = int((m[1:] & ~m[:-1]).sum())
    o['minutes'] = n / FPS / 60
    return o


def loop_score(v):
    v = list(v)
    cat = lambda k: np.concatenate([o[k] for o in v])
    mins = sum(o['minutes'] for o in v)
    return {k: float(x) for k, x in dict(
        x95=pct(cat('x'), 95), far=100 * np.mean(np.abs(cat('x')) > 20), y95=pct(cat('y'), 95),
        out=100 * cat('out').mean(), path95=pct(cat('path'), 95), still=100 * cat('still').mean(),
        back=sum(o['back'] for o in v) / mins, tilts=sum(o['tilts'] for o in v) / mins).items()}


def closed_loop(names, opts, jobs, save, against, by_clip):
    unpack()
    exe = build(loop=True)
    names = sorted({n[:3] for n in names if n[:3] in VIRTUAL}, key=lambda n: -recording(n)[2])
    tag = os.path.basename(exe)[-6:] + hashlib.sha256(repr(sorted(opts.items())).encode()).hexdigest()[:4]
    todo = [(exe, n, e, opts, tag) for e in ('1', 'ref') for n in names]
    with cf.ThreadPoolExecutor(jobs) as ex:
        res = {(n, e): (r, out) for n, e, r, out in ex.map(loop_clip, todo)}
    ms = {e: {n: loop_measure(n, res[n, e][0], res[n, 'ref'][0], res[n, e][1]) for n in names} for e in ('1', 'ref')}
    s, best = loop_score(ms['1'].values()), loop_score(ms['ref'].values())
    old = None
    if against:
        with open(os.path.join(BENCH, against + '.json')) as f:
            old = json.load(f)
    print('%-44s %8s  %-15s perfect eyes' % ('', 'plugin', ''))
    for k, words, unit, least in LOOP_ROWS:
        line = '%-44s %8.2f  %-15s %8.2f' % (words, s[k], unit, best[k])
        if old:
            d = s[k] - old[k]
            line += '     before %8.2f  %s' % (old[k], '' if abs(d) < least else 'better' if d < 0 else 'WORSE')
        print(line)
    if by_clip:
        for n in sorted(names):
            for e in ('1', 'ref'):
                q = loop_score([ms[e][n]])
                print('%-4s %-8s' % (n, 'plugin' if e == '1' else 'perfect'), '  '.join('%s %6.2f' % (k, q[k]) for k in q),
                      res[n, e][1])
    if save:
        with open(os.path.join(BENCH, save + '.json'), 'w') as f:
            json.dump(s, f, indent=1)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('what', choices=['run', 'faults', 'build', 'loop'])
    p.add_argument('--set', default='dev',
                   help='dev, held, fresh, dev27, held27, all (add +real, +virtual or +cross), or clip names with commas')
    p.add_argument('--save')
    p.add_argument('--against')
    p.add_argument('--no-cache', action='store_true', help='run the detector again (needed for its milliseconds)')
    p.add_argument('--jobs', type=int, default=os.cpu_count())
    p.add_argument('--top', type=int, default=40)
    p.add_argument('--by-clip', action='store_true')
    p.add_argument('--opt', action='append', default=[], help='name=value for tools/detect_bench.cpp')
    p.add_argument('--pc', choices=sorted(PCS), help='run at the speed of this PC, and add up what it costs there')
    a = p.parse_args()
    if a.what == 'build':
        return print(build())
    opts = dict(PCS[a.pc] if a.pc else {}, **dict(o.split('=', 1) for o in a.opt))
    names = clip_names(a.set)
    if a.what == 'loop':
        return closed_loop(names, opts, a.jobs, a.save, a.against, a.by_clip)
    res = run(names, opts, not a.no_cache, a.jobs)
    ms = {n: measure(n, res[n], Ref(n)) for n in names}
    if a.what == 'faults':
        return faults(ms, a.top)
    s = score(ms)
    old = None
    if a.against:
        with open(os.path.join(BENCH, a.against + '.json')) as f:
            old = json.load(f)
        if np.isnan(s['ms']):
            s['ms'] = old['ms']  # answers kept from an earlier run: nothing was timed
    table(s, old)
    if a.by_clip:
        for n in names:
            q = score({n: ms[n]})
            print('%-4s %-42s' % (n, recording(n)[3]), '  '.join(
                '%s %.2f' % (k, q[k]) for k in ('found', 'm_x_sd', 'm_x99', 'twitch', 'm_y95', 'lost', 'wrong', 'starts')
                + (('cross',) if crossed(n) else ())))
    if a.save:
        with open(os.path.join(BENCH, a.save + '.json'), 'w') as f:
            json.dump(s, f, indent=1)


if __name__ == '__main__':
    main()
