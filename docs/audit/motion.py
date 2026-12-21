# Presenter motion and camera behaviour on the service footage.
#  rows: footage_extract output (one presenter per frame, box + 17 keypoints, 640x360)
#  ego:  egomotion.py output (background slide per frame)
# Stage coordinates: x_stage = x_picture - cumulative background slide (camera turn), in pixels of this 640-wide shot.
import numpy as np, sys, json
W, H, FPS = 640.0, 360.0, 30.0
def load_rows(fn):
    R = []
    for l in open(fn):
        p = l.split()
        if len(p) < 59: R.append([float(p[0])] + [np.nan] * 57); continue
        R.append([float(p[0])] + [float(v) for v in p[2:8]] + [float(v) for v in p[8:59]])
    return np.array(R)
R = load_rows(sys.argv[1]); E = np.genfromtxt(sys.argv[2], delimiter=',', names=True)
n = min(len(R), len(E) + 1)
R = R[:n]
dx = np.zeros(n); dy = np.zeros(n); cut = np.zeros(n, bool)
dx[1:] = E['dx'][:n - 1]; dy[1:] = E['dy'][:n - 1]; cut[1:] = E['cut'][:n - 1] > 0
t = R[:, 0]; x0, y0, x1, y1 = R[:, 1], R[:, 2], R[:, 3], R[:, 4]; k = R[:, 7:].reshape(-1, 17, 3)
bh = y1 - y0
def mid(idx, need):
    c = k[:, idx, 2] >= 0.35; m = c.sum(1)
    x = np.where(c, k[:, idx, 0], 0).sum(1) / np.maximum(m, 1); x[m < need] = np.nan; return x
sx = mid([5, 6], 2); hx = mid([11, 12], 2)
core = np.where(np.isnan(hx), sx, 0.5 * (sx + hx))
core = np.where(np.isnan(core), 0.5 * (x0 + x1), core)
# shots: split at cuts, at big jumps of the box height (zoom / another camera), and at gaps
jump = np.zeros(n, bool); jump[1:] = np.abs(np.diff(np.nan_to_num(bh))) > 0.25 * np.nan_to_num(bh[1:], nan=1)
brk = cut | jump
seg_id = np.cumsum(brk)
cam = np.zeros(n)   # camera turn, picture px (+ = camera turned right: background slid left)
for i in range(1, n):
    cam[i] = 0 if brk[i] else cam[i - 1] - dx[i]
xs = core + cam   # presenter in stage coordinates (this shot's pixels)
def smooth(v, w):
    m = ~np.isnan(v)
    if m.sum() < 2: return v
    vv = np.interp(np.arange(len(v)), np.where(m)[0], v[m]); kk = np.ones(w) / w
    return np.convolve(np.pad(vv, (w // 2, w - 1 - w // 2), mode='edge'), kk, 'valid')
res = {'frames': int(n), 'shots': []}
walks = []; stands = 0; total = 0; sway = []; cam_moving_still = 0; cam_moving = 0; still_frames = 0
lag_samples = []; after_stop = []; start_delay = []
for s in np.unique(seg_id):
    I = np.where(seg_id == s)[0]
    if len(I) < 3 * FPS: continue
    bhs = np.nanmedian(bh[I])
    if not np.isfinite(bhs) or bhs < 60: continue
    xsm = smooth(xs[I], 9); v = np.gradient(xsm) * FPS       # stage speed, px/s (0.3 s smoothing)
    cv = smooth(-dx[I], 9) * FPS                              # camera speed, px/s
    vb = v / bhs; cvb = cv / bhs                              # in body heights per second
    total += len(I)
    walking = np.abs(vb) > 0.25          # a quarter body height a second: about 0.45 m/s for a 1.8 m person
    still = np.abs(vb) < 0.08
    stands += still.sum(); still_frames += still.sum()
    cmov = np.abs(cvb) > 0.05
    cam_moving += cmov.sum(); cam_moving_still += (cmov & still).sum()
    # walk episodes (>= 0.4 s of walking, merged across gaps < 0.3 s)
    w = walking.copy(); i = 0; L = len(I)
    eps = []
    while i < L:
        if w[i]:
            j = i
            while j < L and (w[j] or (j + 9 < L and w[j:j + 9].any())): j += 1
            if j - i >= 0.4 * FPS: eps.append((i, j))
            i = j
        else: i += 1
    for (a, b) in eps:
        dist = abs(xsm[min(b, L - 1)] - xsm[a]) / bhs
        pk = np.max(np.abs(vb[a:b]))
        # camera: when did it start moving (relative to walk start), how long and how far it kept moving after he stopped
        pre = max(0, a - int(1.5 * FPS)); post = min(L, b + int(4 * FPS))
        c = np.abs(cvb) > 0.05
        st = np.where(c[pre:b])[0]
        d0 = (pre + st[0] - a) / FPS if len(st) else np.nan
        after = c[b:post]
        k2 = np.where(~after)[0]
        t_after = (k2[0] / FPS) if len(k2) else (post - b) / FPS
        travel_after = np.sum(np.abs(cv[b:b + int(t_after * FPS)])) / FPS / W * 100   # % of picture width
        travel_during = np.sum(np.abs(cv[a:b])) / FPS / W * 100
        walks.append(dict(t=float(t[I[a]]), dur=(b - a) / FPS, dist_bh=float(dist), peak_bh_s=float(pk), cam_start_s=float(d0),
                          cam_after_s=float(t_after), cam_travel_after_pct=float(travel_after), cam_travel_during_pct=float(travel_during)))
    # cross-correlation lag between stage speed and camera speed (only where something moves)
    if np.std(cv) > 0.02 * bhs and np.std(v) > 0.02 * bhs:
        best = None
        for lag in range(0, int(2 * FPS)):
            a_ = v[:len(v) - lag]; b_ = cv[lag:]
            if len(a_) < FPS: break
            r = np.corrcoef(a_, b_)[0, 1]
            if best is None or r > best[1]: best = (lag / FPS, r)
        lag_samples.append((len(I), best))
    # sway while standing: deviation of the core from its 2 s running mean when not walking
    m2 = smooth(xs[I], 60)
    dev = (xs[I] - m2) / bhs
    sway.extend(list(np.abs(dev[still & ~np.isnan(dev)])))
    res['shots'].append(dict(start=float(t[I[0]]), dur=len(I) / FPS, body_h_px=float(bhs), walks=len(eps),
                             cam_moving_pct=float(100 * cmov.mean()), still_pct=float(100 * still.mean())))
sway = np.array(sway)
print('frames %d, usable shot time %.0f s in %d shots' % (n, total / FPS, len(res['shots'])))
for sh in res['shots']: print('  shot at %6.1f s, %5.1f s long, body %3.0f px, walks %d, presenter still %4.1f%%, camera moving %4.1f%%' % (sh['start'], sh['dur'], sh['body_h_px'], sh['walks'], sh['still_pct'], sh['cam_moving_pct']))
print('presenter still (< 0.08 body heights/s): %.1f%% of the time' % (100 * stands / max(1, total)))
print('sway while still, deviation from 2 s mean: median %.3f, p95 %.3f, max %.3f body heights' % (np.median(sway), np.percentile(sway, 95), sway.max()))
print('camera moving %.1f%% of the time; while presenter still: %.1f%% of still time' % (100 * cam_moving / total, 100 * cam_moving_still / max(1, still_frames)))
print('walks: %d' % len(walks))
for wk in walks: print('  %6.1f s: %4.1f s, %.2f body heights, peak %.2f bh/s | camera starts %+.2f s, moves %.2f s after stop (%.1f%% width), %.1f%% width during' % (wk['t'], wk['dur'], wk['dist_bh'], wk['peak_bh_s'], wk['cam_start_s'], wk['cam_after_s'], wk['cam_travel_after_pct'], wk['cam_travel_during_pct']))
if walks:
    A = lambda key: np.array([w[key] for w in walks])
    print('walk duration median %.1f s (p90 %.1f); distance median %.2f bh (p90 %.2f); peak speed median %.2f bh/s' % (np.median(A('dur')), np.percentile(A('dur'), 90), np.median(A('dist_bh')), np.percentile(A('dist_bh'), 90), np.median(A('peak_bh_s'))))
    print('camera start vs walk start median %+.2f s; camera keeps moving after stop median %.2f s (p90 %.2f)' % (np.nanmedian(A('cam_start_s')), np.median(A('cam_after_s')), np.percentile(A('cam_after_s'), 90)))
for ln, b in lag_samples: print('  xcorr shot %d frames: best lag %.2f s (r=%.2f)' % (ln, b[0], b[1]))
json.dump(dict(walks=walks, shots=res['shots']), open(sys.argv[3], 'w'), indent=1)
np.savez(sys.argv[3].replace('.json','.npz'), t=t, seg=seg_id, xs=xs, bh=bh, cam=cam, core=core, dx=dx)
