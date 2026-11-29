# Replays the presenter's real stage movement (from motion.py) through the recorded camera and each simulated design.
# Usage: python3 realloop3.py full.npz [tight]   (tight = only the part of the footage where the recorded camera moved)
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np, loopsim as L
from realloop2 import designs
Z = np.load(sys.argv[1]); t, seg, xs, bh, dxa, core = Z['t'], Z['seg'], Z['xs'], Z['bh'], Z['dx'], Z['core']
SC = L.SIZE / 640.0; dt = 1 / 240.
only_tight = len(sys.argv) > 2
acc = {k: dict(tw=0.0, tt=0.0, still=0.0, still_mv=0.0, n=0.0, xc={}, offs=[], rev=0, mins=0.0) for k, *_ in designs}
for s in np.unique(seg):
    I = np.where(seg == s)[0]
    if len(I) < 20 * 30: continue
    if only_tight and t[I[0]] < 234: continue
    b = np.nanmedian(bh[I]) * SC
    x = xs[I] * SC; m = ~np.isnan(x); x = np.interp(np.arange(len(x)), np.where(m)[0], x[m])
    x = np.convolve(np.pad(x, (2, 2), mode='edge'), np.ones(5) / 5, 'valid')
    tt = np.arange(0, (len(x) - 1) / 30.0, dt); xw = np.interp(tt, np.arange(len(x)) / 30.0, x); xw = xw - xw[0]
    vp = np.convolve(np.gradient(xw) / dt, np.ones(41) / 41, 'same')
    for key, name, d, kw in designs:
        if d is None:
            if t[I[0]] < 234: continue
            v = np.interp(tt, np.arange(len(x)) / 30.0, np.convolve(-dxa[I], np.ones(5) / 5, 'same') * 30 * SC)
            e = np.interp(tt, np.arange(len(x)) / 30.0, (core[I] - 320) * SC)
        else:
            r = L.run(xw, dt, L.Cfg(video_delay=0.10, bh=b, **kw), d); v, e = r['v'], r['err']
        a = acc[key]; walk = np.abs(vp) > 0.15 * b; still = np.abs(vp) < 0.08 * b; mv = np.abs(v) > 0.02 * b
        a['tw'] += np.sum(np.abs(v[walk])) * dt; a['tt'] += np.sum(np.abs(v)) * dt
        a['still'] += still.sum(); a['still_mv'] += (still & mv).sum(); a['offs'].append(np.abs(e) / L.SIZE); a['mins'] += tt[-1] / 60
        # reversals: sign changes of camera speed between moves less than 2 s apart
        sv = np.sign(v) * (np.abs(v) > 0.02 * b); nz = np.where(sv != 0)[0]
        for k in range(1, len(nz)):
            if sv[nz[k]] != sv[nz[k - 1]] and (nz[k] - nz[k - 1]) * dt < 2.0: a['rev'] += 1
        # cross-correlation of his speed and the camera's speed, lags 0..4 s, every 50 ms
        for lag_s in np.arange(-1.0, 4.01, 0.05):
            lag = int(round(lag_s / dt))
            if lag >= 0: p, q = vp[:len(vp) - lag], v[lag:]
            else: p, q = vp[-lag:], v[:len(v) + lag]
            num = np.sum((p - p.mean()) * (q - q.mean())); den = np.sqrt(np.sum((p - p.mean())**2) * np.sum((q - q.mean())**2))
            o = a['xc'].setdefault(round(lag_s, 2), [0.0, 0.0]); o[0] += num; o[1] += den
print('%-48s %10s %10s %9s %9s %10s %9s' % ('', 'travel', 'camera', 'reversals', 'best lag', 'r at', 'off-centre'))
print('%-48s %10s %10s %9s %9s %10s %9s' % ('design', 'while he', 'moving', 'per min', 'his->cam', '0.3 s', 'p99'))
print('%-48s %10s %10s %9s %9s %10s %9s' % ('', 'moves', 'while still', '', '(s)', '', ''))
for key, name, d, kw in designs:
    a = acc[key]
    if a['tt'] == 0: continue
    xc = {k: v[0] / v[1] for k, v in a['xc'].items() if v[1] > 0}; best = max(xc, key=xc.get)
    offs = np.concatenate(a['offs'])
    print('%-48s %9.0f%% %9.1f%% %9.1f %9.2f %10.2f %8.1f%%' % (name, 100 * a['tw'] / a['tt'], 100 * a['still_mv'] / max(1, a['still']), a['rev'] / a['mins'], best, xc[0.3], 100 * np.percentile(offs, 99)))
