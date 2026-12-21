# Compares the torso point of two builds (old_<ms>.csv and new_<ms>.csv from core_replay) against the pose torso
# of every frame: aim error when calm and with an arm out, false "walking" while standing, and speed error.
import numpy as np, pandas as pd, sys
W = 640.0
def arms(fn):
    A = []
    for l in open(fn):
        p = l.split(); n = 1 if len(p) - 2 == 57 else 0; best = 0; a = 0.0
        for i in range(n):
            q = [float(v) for v in p[2 + i * 57: 2 + (i + 1) * 57]]
            h = q[3] - q[1]
            if h <= best or not q[5]: continue
            best = h; k = np.array(q[6:]).reshape(17, 3); a = 0.0
            if k[5, 2] >= .35 and k[6, 2] >= .35:
                sm = (k[5, 0] + k[6, 0]) / 2; sw = max(8.0, abs(k[5, 0] - k[6, 0]))
                for w in (9, 10):
                    if k[w, 2] >= .35: a = max(a, abs(k[w, 0] - sm) / sw)
        A.append(a)
    return np.array(A)
arm = arms(sys.argv[1])
def med(v, n=15):
    s = pd.Series(v).interpolate(limit_direction='both')
    return s.rolling(n, center=True, min_periods=1).median().values
for look in sys.argv[2:]:
    o = pd.read_csv('old_%s.csv' % look); nw = pd.read_csv('new_%s.csv' % look)
    truth = med(o.raw_torso.values)
    tv = np.gradient(pd.Series(truth).rolling(9, center=True, min_periods=1).mean().values, o.t.values)
    still = np.abs(tv) < 0.03 * W
    out = arm > 1.3                       # a wrist out beyond 1.3 shoulder widths from the body's middle
    print('\nlooks every %s ms (answer %s ms late): %d frames, arm out in %.0f%%, standing still %.0f%%' % (look, look, len(o), 100 * out.mean(), 100 * still.mean()))
    print('%-34s %12s %12s' % ('', 'now', 'body core'))
    for name, m in (('calm', ~out), ('arm out', out)):
        for lab, d in (('aim error, average % of width', lambda x: 100 * np.nanmean(np.abs(x.torso_x - truth)[m]) / W),
                       ('aim error, worst 1% (% of width)', lambda x: 100 * np.nanpercentile(np.abs(x.torso_x - truth)[m], 99) / W),
                       ('"walking" while standing (% time)', lambda x: 100 * np.mean((np.abs(x.vx) > 0.10 * W)[m & still]) if (m & still).any() else np.nan),
                       ('speed seen while standing, avg %/s', lambda x: 100 * np.nanmean(np.abs(x.vx)[m & still]) / W),
                       ('drawn box off the body, worst 1%', lambda x: 100 * np.nanpercentile(np.abs(x.box_cx - truth)[m], 99) / W)):
            print('%-9s %-34s %10.2f %12.2f' % (name, lab, d(o), d(nw)))
    walk = ~still
    print('%-9s %-34s %10.2f %12.2f' % ('walking', 'aim error, average % of width', 100 * np.nanmean(np.abs(o.torso_x - truth)[walk]) / W, 100 * np.nanmean(np.abs(nw.torso_x - truth)[walk]) / W))
    print('%-9s %-34s %10.2f %12.2f' % ('walking', 'speed error, avg % of width/s', 100 * np.nanmean(np.abs(o.vx - tv)[walk]) / W, 100 * np.nanmean(np.abs(nw.vx - tv)[walk]) / W))
