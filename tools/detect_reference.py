#!/usr/bin/env python3
"""The reference tools/detect_bench.py scores against: where the presenter really was in every frame of the clips, made
offline by models far too slow for the plugin, and by looking at the pictures. Needed once per recording.

  python3 tools/detect_reference.py boxes  [clips]   # 1. everybody, 5 times a second (YOLOX-x), and the background's
                                                     #    movement from frame to frame: about 3 min a clip and core
  python3 tools/detect_reference.py link   [clips]   # 2. which of them is the presenter (seconds)
  python3 tools/detect_reference.py sheet  [clips]   # ... and a sheet of pictures to CHECK that by eye
  python3 tools/detect_reference.py pose   [clips]   # 3. their pose, 15 times a second (RTMPose-l 384x288)
  python3 tools/detect_reference.py write  [clips]   # 4. smoothed with no delay: the CSVs the bench reads
  python3 tools/detect_reference.py pack              # 5. all of them into tests/data/detect-reference.csv.gz, which the
                                                     #    bench unpacks when ref/ is empty: positions only, no pictures
  python3 tools/detect_reference.py check  [clips]   # how good it is: against a second, bigger pose model (RTMPose-x)

BENCH_DIR as for detect_bench.py, with models/yolox_x.onnx (YOLOX release 0.1.1rc0, Apache-2.0) and
models/rtmpose-l/, models/rtmpose-x/ (RTMPose body7 384x288 ONNX, Apache-2.0). None of them ship with the plugin.
SEEDS: where the presenter is when "the biggest person" is wrong, from the sheets. LEAVE_OUT: frames in which even a
person could not say (half out of the picture). Python: numpy, opencv-python-headless, onnx, onnxruntime.
"""
import glob
import gzip
import os
import subprocess
import sys
from concurrent.futures import ProcessPoolExecutor

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from detect_bench import BENCH, CLIPS, CROP_H, FPS, H, PACKED, W, clip_names  # noqa: E402

REF = os.path.join(BENCH, 'ref')
# clip: [(frame, x, y of the upper body)]; x -1: nobody from here on
SEEDS = {'D11': [(0, 236, 150)], 'H02': [(840, -1, -1), (1008, 592, 150)],
         'H09': [(162, -1, -1), (192, 305, 161), (198, 309, 135), (204, 312, 158)]}
LEAVE_OUT = {'H02': [(834, 1008)], 'H09': [(156, 192)]}
EVERY = 6  # frames between two looks of the big detector


def frames(name, fmt='rgb24'):
    rec, start, dur, _ = CLIPS[name]
    p = subprocess.Popen(['ffmpeg', '-v', 'error', '-threads', '1', '-ss', str(start), '-t', str(dur), '-i',
                          os.path.join(BENCH, rec + '.mp4'), '-an', '-f', 'rawvideo', '-pix_fmt', fmt, '-'],
                         stdout=subprocess.PIPE)
    i = 0
    while True:
        b = p.stdout.read(W * H * 3)
        if len(b) < W * H * 3:
            return
        yield i, np.frombuffer(b, np.uint8).reshape(H, W, 3)
        i += 1


def session(path_or_bytes):
    import onnxruntime as ort
    o = ort.SessionOptions()
    o.intra_op_num_threads = o.inter_op_num_threads = 1
    return ort.InferenceSession(path_or_bytes, o, providers=['CPUExecutionProvider'])


def boxes(name):
    import cv2
    import onnx
    cv2.setNumThreads(1)
    m = onnx.load(os.path.join(BENCH, 'models', 'yolox_x.onnx'))
    d = m.graph.input[0].type.tensor_type.shape.dim
    d[2].dim_value, d[3].dim_value = 320, 640
    del m.graph.value_info[:]
    m.graph.output[0].type.tensor_type.shape.dim[1].dim_value = 4200
    s = session(m.SerializeToString())
    grid, stride = [], []
    for k in (8, 16, 32):
        yy, xx = np.mgrid[0:320 // k, 0:640 // k]
        grid.append(np.stack([xx, yy], -1).reshape(-1, 2))
        stride.append(np.full(xx.size, k))
    grid, stride = np.concatenate(grid), np.concatenate(stride)[:, None]

    def detect(rgb):
        x = np.full((320, 640, 3), 114, np.uint8)
        x[:CROP_H] = rgb[:CROP_H, :, ::-1]
        r = s.run(None, {s.get_inputs()[0].name: x.transpose(2, 0, 1)[None].astype(np.float32)})[0][0]
        c, wh, sc = (r[:, :2] + grid) * stride, np.exp(r[:, 2:4]) * stride, r[:, 4] * r[:, 5]
        k = sc > 0.2
        c, wh, sc = c[k], wh[k], sc[k]
        b = np.c_[c - wh / 2, c + wh / 2]
        i = cv2.dnn.NMSBoxes(np.c_[b[:, :2], wh].tolist(), sc.tolist(), 0.2, 0.6) if len(b) else []
        return [np.r_[np.clip(b[j], 0, [W, CROP_H, W, CROP_H]), sc[j]] for j in np.array(i, int).reshape(-1)]

    prev, D, E, bs, n = None, [], [], [], 0
    for i, f in frames(name):
        g = cv2.cvtColor(f[:CROP_H], cv2.COLOR_RGB2GRAY)
        if i % EVERY == 0:
            bs = detect(f)
            D += [[i, *q] for q in bs]
        dx = dy = 0.0
        inl = 1.0
        if prev is not None:
            mask = np.full(g.shape, 255, np.uint8)
            for q in bs:  # the background only
                mask[max(0, int(q[1]) - 10):int(q[3]) + 10, max(0, int(q[0]) - 14):int(q[2]) + 14] = 0
            pts = cv2.goodFeaturesToTrack(prev, 300, 0.01, 7, mask=mask)
            inl = 0.0
            if pts is not None and len(pts) >= 12:
                q, ok, _ = cv2.calcOpticalFlowPyrLK(prev, g, pts, None, winSize=(21, 21), maxLevel=3)
                back, ok2, _ = cv2.calcOpticalFlowPyrLK(g, prev, q, None, winSize=(21, 21), maxLevel=3)
                k = (ok[:, 0] > 0) & (ok2[:, 0] > 0) & (np.abs(back - pts).max((1, 2)) < 0.5)
                A, l = cv2.estimateAffinePartial2D(pts[k], q[k], method=cv2.RANSAC,
                                                   ransacReprojThreshold=0.7) if k.sum() >= 10 else (None, None)
                if A is not None:
                    cx, cy = W / 2, CROP_H / 2
                    dx = A[0, 0] * cx + A[0, 1] * cy + A[0, 2] - cx
                    dy = A[1, 0] * cx + A[1, 1] * cy + A[1, 2] - cy
                    inl = l.sum() / len(pts)
        E.append([i, dx, dy, 1.0, inl])
        prev, n = g, i + 1
    np.savez(os.path.join(REF, name + '_1.npz'), D=np.array(D), E=np.array(E), n=n)
    return '%s %d frames, %d boxes, worst background match %.2f' % (name, n, len(D), np.array(E)[:, 4].min())


def link(name):
    z = np.load(os.path.join(REF, name + '_1.npz'))
    D, E, n = z['D'], z['E'], int(z['n'])
    cam = np.cumsum(E[:, 1:3], 0)
    seeds = {f: (x, y) for f, x, y in SEEDS.get(name, [])}
    fr = np.arange(0, n, EVERY)
    B = np.full((len(fr), 5), np.nan)

    def iou(a, b):
        ix, iy = min(a[2], b[2]) - max(a[0], b[0]), min(a[3], b[3]) - max(a[1], b[1])
        return 0 if ix <= 0 or iy <= 0 else ix * iy / (
            (a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - ix * iy)

    last, lf = None, 0
    for j, f in enumerate(fr):
        d = D[(D[:, 0] == f) & (D[:, 5] > 0.3)][:, 1:]
        pick = None
        if f in seeds:
            x, y = seeds[f]
            if x < 0:
                last = None
                continue
            if len(d):
                pick = int(np.argmin(np.hypot((d[:, 0] + d[:, 2]) / 2 - x,
                                              d[:, 1] + 0.25 * (d[:, 3] - d[:, 1]) - y)))
        elif last is None:
            if j == 0 and len(d):
                pick = int(np.argmax((d[:, 3] - d[:, 1]) * (d[:, 2] - d[:, 0])))
        elif len(d):
            p = last.copy()
            sh = cam[f] - cam[lf]
            p[[0, 2]] += sh[0]
            p[[1, 3]] += sh[1]
            h, gap, best = p[3] - p[1], (f - lf) / FPS, 1e9
            for i, q in enumerate(d):
                dist = np.hypot((q[0] + q[2] - p[0] - p[2]) / 2, q[1] - p[1]) / max(h, q[3] - q[1])
                r = (q[3] - q[1]) / h
                # (a lectern can hide the lower half in one look and not in the next)
                if dist > 0.2 + gap or r < 0.35 or r > 2.8 or (not 0.55 <= r <= 1.8 and dist > 0.2):
                    continue
                c = dist + 0.5 * (1 - iou(p, q)) + 0.3 * abs(np.log(r))
                if c < best:
                    best, pick = c, i
        if pick is not None and f not in seeds:
            for i, q in enumerate(d):  # the same body with more of it in view: the taller of the two
                o = d[pick]
                if q[3] - q[1] > 1.2 * (o[3] - o[1]) and max(abs(q[0] - o[0]), abs(q[2] - o[2]), abs(q[1] - o[1])) < \
                        0.12 * (q[3] - q[1]):
                    pick = i
        if pick is not None:
            B[j], last, lf = d[pick], d[pick].copy(), f
    np.savez(os.path.join(REF, name + '_2.npz'), fr=fr, B=B)
    return '%s linked %.3f, not at (s) %s' % (name, np.mean(~np.isnan(B[:, 0])), fr[np.isnan(B[:, 0])][:12] / FPS)


def run_pose(name, size, step):
    import cv2
    cv2.setNumThreads(1)
    q = np.load(os.path.join(REF, name + '_2.npz'))
    fr, B = q['fr'], q['B']
    ok = ~np.isnan(B[:, 0])
    s = session(glob.glob(os.path.join(BENCH, 'models', 'rtmpose-' + size, '**', 'end2end.onnx'), recursive=True)[0])
    iw, ih = 288, 384
    mean, std = np.float32([123.675, 116.28, 103.53]), np.float32([58.395, 57.12, 57.375])
    n = int(np.load(os.path.join(REF, name + '_1.npz'))['n'])
    K = np.full((n, 17, 3), np.nan, np.float32)
    for i, f in frames(name):
        a = i // EVERY
        c = min(a + 1, len(fr) - 1)
        if i % step or not ok[a] or not ok[c]:
            continue
        w = (i - fr[a]) / EVERY if c > a else 0
        b = B[a, :4] * (1 - w) + B[c, :4] * w
        cx, cy, bw, bh = (b[0] + b[2]) / 2, (b[1] + b[3]) / 2, (b[2] - b[0]) * 1.25, (b[3] - b[1]) * 1.25
        bw = max(bw, bh * iw / ih)
        k = iw / bw
        x = cv2.warpAffine(f[:CROP_H], np.float32([[k, 0, iw / 2 - k * cx], [0, k, ih / 2 - k * cy]]), (iw, ih))
        sx, sy = s.run(None, {s.get_inputs()[0].name: ((x.astype(np.float32) - mean) / std).transpose(2, 0, 1)[None]})
        K[i, :, 0] = (sx[0].argmax(1) / 2 - iw / 2) / k + cx
        K[i, :, 1] = (sy[0].argmax(1) / 2 - ih / 2) / k + cy
        K[i, :, 2] = np.minimum(sx[0].max(1), sy[0].max(1))
    return K


def pose(name):
    K = run_pose(name, 'l', 2)
    np.savez(os.path.join(REF, name + '_3.npz'), K=K)
    return '%s pose in %d frames' % (name, (~np.isnan(K[:, 0, 0])).sum())


def smooth(y, w=9):
    """a parabola through the w frames around each one: no delay"""
    n, r = len(y), w // 2
    o, t = np.full(n, np.nan), np.arange(-r, r + 1) / r
    for i in range(n):
        a, b = max(0, i - r), min(n, i + r + 1)
        q, tt = y[a:b], t[a - i + r:b - i + r]
        k = ~np.isnan(q)
        if k.sum() >= 4:
            o[i] = np.polyval(np.polyfit(tt[k], q[k], 2), 0)
        elif k.sum():
            o[i] = np.mean(q[k])
    return o


def fill(y, gap):
    k = np.where(~np.isnan(y))[0]
    o = np.full(len(y), np.nan)
    if len(k) < 2:
        return o
    o[k[0]:k[-1] + 1] = np.interp(np.arange(k[0], k[-1] + 1), k, y[k])
    for a, b in zip(k[:-1], k[1:]):
        if b - a > gap:
            o[a + 1:b] = np.nan
    return o


SURE = 0.3  # a body point the reference counts


def core_face(K):
    """the body core (between the middle of the shoulders and of the hips) and the middle of the face, as the plugin
    takes them from its own pose model"""
    s = K[:, :, 2]
    sh = np.where((s[:, 5] > SURE) & (s[:, 6] > SURE), (K[:, 5, 0] + K[:, 6, 0]) / 2, np.nan)
    hp = np.where((s[:, 11] > SURE) & (s[:, 12] > SURE) & (K[:, 11, 1] < CROP_H + 20),
                  (K[:, 11, 0] + K[:, 12, 0]) / 2, np.nan)
    o = fill(hp - sh, 10**6)  # hips out of sight: where they last were from the shoulders
    k = np.where(~np.isnan(o))[0]
    if len(k):
        o[:k[0]], o[k[-1]:] = o[k[0]], o[k[-1]]
    else:
        o[:] = 0
    core = np.where(np.isnan(hp), sh + 0.5 * o, (sh + hp) / 2)
    f = np.where(s[:, :5] > SURE, K[:, :5, 1], np.nan)
    c = (~np.isnan(f)).sum(1)
    return core, np.where(c >= 3, np.nansum(f, 1) / np.maximum(c, 1), np.nan)


def write(name):
    z = np.load(os.path.join(REF, name + '_1.npz'))
    E, n = z['E'], int(z['n'])
    q = np.load(os.path.join(REF, name + '_2.npz'))
    K = np.load(os.path.join(REF, name + '_3.npz'))['K']
    box = np.full((n, 4), np.nan)
    for c in range(4):
        box[q['fr'], c] = q['B'][:, c]
        box[:, c] = fill(box[:, c], EVERY)
        last = np.where(~np.isnan(box[:, c]))[0]
        if len(last) and n - 1 - last[-1] < EVERY:
            box[last[-1]:, c] = box[last[-1], c]
    core, face = core_face(K)
    core, face = smooth(fill(core, 6)), smooth(fill(face, 6))
    wrist = np.fmin(*[np.where(K[:, w, 2] > SURE, K[:, w, 1], np.nan) for w in (9, 10)])
    up = np.convolve((fill(wrist, 6) < face - 4).astype(int), np.ones(7, int), 'same') > 0
    cam = smooth(np.cumsum(E[:, 1]))
    v_cam = -np.gradient(cam) * FPS / W
    h = box[:, 3] - box[:, 1]
    v = np.gradient(smooth(core - cam, 15)) * FPS / np.nanmedian(h)
    there = ~np.isnan(box[:, 0]) & ~np.isnan(core) & ~np.isnan(face)
    gone = np.zeros(n, bool)
    d = np.diff(np.r_[0, np.isnan(box[:, 0]).astype(int), 0])
    for a, b in zip(np.where(d == 1)[0], np.where(d == -1)[0]):
        gone[a:b] = b - a >= FPS / 2
        there[max(0, a - 6):b + 6] = False
    for a, b in LEAVE_OUT.get(name, []):
        there[a:b] = gone[a:b] = False
    first = np.where(there)[0][0]
    g = lambda x: '' if np.isnan(x) else '%.2f' % x
    with open(os.path.join(REF, name + '.csv'), 'w') as f:
        f.write('frame,core_x,face_y,x0,y0,x1,y1,there,gone,arms_up,v_cam,v_stage\n')
        for i in range(n):
            f.write(','.join([str(i), g(core[i]), g(face[i]), *[g(x) for x in box[i]], str(int(there[i])),
                              str(int(gone[i])), str(int(up[i])), '%.4f' % v_cam[i], g(v[i])]) + '\n')
    with open(os.path.join(REF, name + '_cam.csv'), 'w') as f:
        for i in range(n):
            f.write('%d,%.3f,%.3f' % (i, E[i, 1], E[i, 2]))
            f.write(',%.1f,%.1f\n' % (core[i], box[i, 1] + 0.25 * h[i]) if i == first else '\n')
    return '%s there %.2f, gone %.2f, hand up %.2f, walking %.2f, camera turning %.2f, height %.0f px' % (
        name, there.mean(), gone.mean(), up[there].mean(), (np.abs(v[there]) > 0.25).mean(),
        (np.abs(v_cam) > 0.04).mean(), np.nanmedian(h))


def check(name):
    """the same frames through a bigger model: how far the two are apart is about how far either is from the truth"""
    K = np.load(os.path.join(REF, name + '_3.npz'))['K']
    X = run_pose(name, 'x', 30)
    k = np.where(~np.isnan(X[:, 0, 0]) & ~np.isnan(K[:, 0, 0]))[0]
    a, b = core_face(K), core_face(X)
    d = np.genfromtxt(os.path.join(REF, name + '.csv'), delimiter=',', names=True)
    return name, ((a[0] - b[0])[k] / W * 100).tolist(), ((a[1] - b[1])[k] / H * 100).tolist(), \
        ((d['core_x'] - b[0])[k] / W * 100).tolist(), ((d['face_y'] - b[1])[k] / H * 100).tolist()


def sheet(name, count=12):
    import cv2
    z = np.load(os.path.join(REF, name + '_1.npz'))
    B = np.load(os.path.join(REF, name + '_2.npz'))['B']
    p = os.path.join(REF, name + '_3.npz')
    K = np.load(p)['K'] if os.path.exists(p) else None
    want = set((np.linspace(0, int(z['n']) - 7, count) / 6).round().astype(int) * 6)
    out = []
    for i, f in frames(name, 'bgr24'):
        if i not in want:
            continue
        f = f.copy()
        for q in z['D'][z['D'][:, 0] == i]:
            cv2.rectangle(f, (int(q[1]), int(q[2])), (int(q[3]), int(q[4])), (170, 170, 170), 1)
        if not np.isnan(B[i // EVERY, 0]):
            q = B[i // EVERY]
            cv2.rectangle(f, (int(q[0]), int(q[1])), (int(q[2]), int(q[3])), (0, 255, 0), 2)
        for x, y, c in (K[i] if K is not None else []):
            if c > SURE:
                cv2.circle(f, (int(x), int(y)), 2, (0, 0, 255), -1)
        cv2.putText(f, '%s %d' % (name, i), (4, 14), 0, 0.5, (0, 255, 255), 1)
        out.append(cv2.resize(f[:300], None, fx=0.6, fy=0.6, interpolation=cv2.INTER_AREA))
    while len(out) % 4:
        out.append(np.zeros_like(out[0]))
    cv2.imwrite(os.path.join(REF, name + '.jpg'),
                np.vstack([np.hstack(out[i:i + 4]) for i in range(0, len(out), 4)]))
    return os.path.join(REF, name + '.jpg')


def pack():
    with gzip.GzipFile(PACKED, 'wb', mtime=0) as z:
        for name in CLIPS:
            for kind in ('.csv', '_cam.csv'):
                with open(os.path.join(REF, name + kind)) as f:
                    z.write(('> %s%s\n%s' % (name, kind, f.read())).encode())
    print('%s, %d kB' % (PACKED, os.path.getsize(PACKED) // 1024))


def main():
    if sys.argv[1:] == ['pack']:
        return pack()
    step = {'boxes': boxes, 'link': link, 'sheet': sheet, 'pose': pose, 'write': write, 'check': check}
    if len(sys.argv) < 2 or sys.argv[1] not in step:
        sys.exit(__doc__)
    names = clip_names(sys.argv[2] if len(sys.argv) > 2 else 'all+real')
    os.makedirs(REF, exist_ok=True)
    with ProcessPoolExecutor(os.cpu_count()) as ex:
        res = []
        for r in ex.map(step[sys.argv[1]], names):
            res.append(r)
            if sys.argv[1] != 'check':
                print(r, flush=True)
    if sys.argv[1] == 'check':
        for i, words in ((1, 'body core, single frames, % width'), (3, '... as the bench uses it (smoothed)'),
                         (2, 'face height, single frames, % height'), (4, '... as the bench uses it (smoothed)')):
            e = np.concatenate([r[i] for r in res])
            e = e[~np.isnan(e)]
            print('%-40s middle %+.2f, half within %.2f, 95 %% within %.2f (%d frames)' %
                  (words, np.median(e), np.percentile(np.abs(e - np.median(e)), 50),
                   np.percentile(np.abs(e - np.median(e)), 95), len(e)))


if __name__ == '__main__':
    main()
