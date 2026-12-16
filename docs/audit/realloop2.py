# Designs compared in docs/AUDIT.md Section 5.4, and an older per-walk table (python3 realloop2.py full.npz).
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np, loopsim as L
designs = [('footage', 'camera in the 28 Nov recording', None, {}),
           ('cur_det', 'current law, detector only (build 37)', 'cur', dict(follower=False)),
           ('cur', 'current law + follower (build 40)', 'cur', {}),
           ('cur_r02', 'build 40 with head ramp 0.2 s (Stage 0 setting)', 'cur', dict(track_ramp=0.2)),
           ('pro', 'proposed, Medium comfort box (+/-10 %)', 'pro', {}),
           ('pro_L', 'proposed, Large comfort box (+/-16 %)', 'pro', dict(zone=0.32))]

def main():
    Z = np.load(sys.argv[1]); t, seg, xs, bh, dxa, core = Z['t'], Z['seg'], Z['xs'], Z['bh'], Z['dx'], Z['core']
    SC = L.SIZE / 640.0; dt = 1 / 240.
    agg = {k: dict(walks=[], calm=[], secs=0.0) for k, *_ in designs}
    for s in np.unique(seg):
        I = np.where(seg == s)[0]
        if len(I) < 20 * 30: continue
        b = np.nanmedian(bh[I]) * SC
        x = xs[I] * SC; m = ~np.isnan(x)
        x = np.interp(np.arange(len(x)), np.where(m)[0], x[m])
        x = np.convolve(np.pad(x, (2, 2), mode='edge'), np.ones(5) / 5, 'valid')
        tt = np.arange(0, (len(x) - 1) / 30.0, dt); xw = np.interp(tt, np.arange(len(x)) / 30.0, x); xw = xw - xw[0]
        moving_cam = np.abs(np.convolve(dxa[I], np.ones(9) / 9, 'same')).max() > 0
        for key, name, d, kw in designs:
            if d is None:
                if t[I[0]] < 234: continue           # wide shot: camera was locked off, not a tracking shot
                v = np.interp(tt, np.arange(len(x)) / 30.0, np.convolve(-dxa[I], np.ones(5) / 5, 'same') * 30 * SC)
                e = np.interp(tt, np.arange(len(x)) / 30.0, (core[I] - 320) * SC)
                r = dict(v=v, err=e)
            else:
                cfg = L.Cfg(video_delay=0.10, bh=b, **kw); r = L.run(xw, dt, cfg, d)
            agg[key]['walks'] += L.walk_metrics(xw, dt, r, b)
            c = L.calm_metrics(xw, dt, r, b); c['secs'] = tt[-1]; agg[key]['calm'].append(c); agg[key]['secs'] += tt[-1]
    print('%-48s %7s %7s | %-34s | %-34s' % ('', 'calm*', 'starts', 'short steps (<1.2 s)', 'real walks (>=1.2 s)'))
    print('%-48s %7s %7s | %8s %8s %8s %6s | %8s %8s %8s %6s' % ('design', '%still', '/min', 'start s', 'after s', 'after%', 'n', 'start s', 'after s', 'after%', 'n'))
    for key, name, d, kw in designs:
        a = agg[key]; C = a['calm']; tot = a['secs']
        wavg = lambda k: sum(c[k] * c['secs'] for c in C if np.isfinite(c[k])) / tot
        row = '%-48s %6.1f%% %7.1f |' % (name, wavg('cam_moving_while_still_pct'), wavg('starts_per_min'))
        for lo, hi in ((0, 1.2), (1.2, 99)):
            W = [w for w in a['walks'] if lo <= w['dur'] < hi]
            if W:
                A = lambda k: np.array([w[k] for w in W], float)
                row += ' %8.2f %8.2f %7.0f%% %6d |' % (np.nanmedian(A('start')), np.median(A('after_s')), 100 * np.median(A('after_frac')), len(W))
            else: row += ' ' * 36 + '|'
        print(row)
    print('* calm = share of the time he stands still (< 0.08 body heights/s) during which the camera moves; lower is calmer')
    print('  start = camera start after his start (negative: it was already moving); after = how long / how far (share of his walk) it moves after he stops')

if __name__ == '__main__':
    main()
