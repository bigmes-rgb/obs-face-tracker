#!/usr/bin/env python3
"""Score a flight recording (the .csv of "Record 5 minutes for analysis") with the stream numbers of docs/AUDIT.md.

    python3 tools/score_recording.py "X70 tracking 2026-12-06 10-31-07.csv"

  travel while he moves   share of the camera's travel that happened while the presenter was moving (higher = better)
  moving while he stands  share of his standing time during which the camera moved (lower = calmer)
  lag                     delay from his movement to the camera's (best cross-correlation, 0-4 s)
  reversals per minute    pan direction changes less than 2 s apart (back-and-forth)
  worst off-centre        99th percentile of his distance from the framing point, share of the picture width
  tilt moves per minute

Session logs ("X70 tracking recordings/sessions", written all the time) and flight recordings both work. Only the
time the head was the tracker's counts: rows where it was calibrating, or held (joystick in hand, a preset, tracking
blocked, the X70 off air, paused) are left out. The lag here is measured from the plugin's own estimate of his
movement, so it leaves out the video delay and the detection (about 0.2-0.3 s more in reality).

Recordings from plugin builds with the X70 protocol 2 (Dec 2026 on) and a calibrated camera carry the head's own angles (columns cam_*, subj_*):
they are scored in degrees. Older recordings are scored from the pixel columns (person_v_x, camera_v_x, err_x), which
are rougher (the camera's speed there is only measured at the detector's looks).
Pass conditions of Stage 3 (Normal feel, Medium box): travel >= 50 %, still <= 6 %, lag <= 0.85 s, reversals <= 2/min,
off-centre <= 20 %, tilt moves <= 1/min.
"""
import csv
import math
import sys


def load(fn):
    rows = []
    with open(fn, newline='') as f:
        lines = [l for l in f if not l.startswith('#')]
    rd = csv.DictReader(lines)
    for r in rd:
        rows.append(r)
    return rows


def fnum(r, k, default=float('nan')):
    try:
        v = r.get(k, '')
        return float(v) if v not in ('', None) else default
    except ValueError:
        return default


def score(t, vs, vc, off, vct, bh):
    n = len(t)
    if n < 10:
        return None
    # time steps; a gap (rows left out: held, calibrating) counts as one ordinary step, not as tracking time
    dt = [t[i + 1] - t[i] for i in range(n - 1)] + [t[-1] - t[-2]]
    step0 = sorted(dt)[len(dt) // 2]
    dt = [d if d <= 3 * step0 else step0 for d in dt]
    tw = tt = 0.0
    still = still_mv = 0
    rev = 0
    last_sign, last_t = 0, -10.0
    tilt_moves, tilt_was = 0, False
    for i in range(n):
        a, c = abs(vs[i]), abs(vc[i])
        tt += c * dt[i]
        if a > 0.15 * bh[i]:
            tw += c * dt[i]
        if a < 0.08 * bh[i]:
            still += 1
            still_mv += c > 0.02 * bh[i]
        sg = 1 if vc[i] > 0.02 * bh[i] else (-1 if vc[i] < -0.02 * bh[i] else 0)
        if sg:
            if last_sign and sg != last_sign and t[i] - last_t < 2.0:
                rev += 1
            last_sign, last_t = sg, t[i]
        tm = abs(vct[i]) > 0.02 * bh[i]
        tilt_moves += tm and not tilt_was
        tilt_was = tm
    minutes = sum(dt) / 60.0
    offs = sorted(o for o in off if not math.isnan(o))
    p99 = offs[int(0.99 * (len(offs) - 1))] if offs else float('nan')
    # lag: resample to 30 Hz, correlate his speed with the camera's at 0-4 s
    step = 1 / 30.0
    grid = [t[0] + k * step for k in range(int((t[-1] - t[0]) / step))]
    def resample(v):
        out, j = [], 0
        for g in grid:
            while j + 1 < n and t[j + 1] <= g:
                j += 1
            out.append(v[j])
        return out
    a, b = resample(vs), resample(vc)
    best, lag = -2.0, 0.0
    for L in range(0, 121, 3):
        if len(a) - L < 30:
            break
        x, y = a[:len(a) - L], b[L:]
        mx, my = sum(x) / len(x), sum(y) / len(y)
        sxy = sum((p - mx) * (q - my) for p, q in zip(x, y))
        sxx = sum((p - mx) ** 2 for p in x)
        syy = sum((q - my) ** 2 for q in y)
        r = sxy / math.sqrt(sxx * syy) if sxx > 0 and syy > 0 else -2
        if r > best:
            best, lag = r, L * step
    return dict(travel=tw / tt if tt > 0 else 1.0, still=still_mv / still if still else 0.0, lag=lag,
                reversals=rev / minutes if minutes > 0 else 0.0, off=p99,
                tilt=tilt_moves / minutes if minutes > 0 else 0.0, minutes=minutes)


def main(fn):
    # the session's event log ("session <stamp>.events.csv", what happened and why) sits beside its numbers; score those
    if fn.endswith('.events.csv'):
        fn = fn[:-len('.events.csv')] + '.csv'
    rows = load(fn)
    # only the time the head was the tracker's: not calibrating, not held (joystick, preset, blocked, off air, paused)
    v2 = [r for r in rows if fnum(r, 'v2', 0) == 1 and fnum(r, 'v2_calibrating', 0) == 0 and fnum(r, 'held', 0) == 0]
    # which kind of file: by its columns (a session log has the head's angles but no pixel columns; the share of
    # protocol 2 rows says nothing when most of the session was spent with tracking blocked or the joystick in hand)
    cols = set(rows[0].keys()) if rows else set()
    if 'cam_vpan' in cols:
        if len(v2) < 10:
            print('%s: fewer than 10 rows (a second) where the head was the tracker\'s; nothing to score' % fn)
            return 1
        t = [fnum(r, 't') for r in v2]
        vs = [fnum(r, 'subj_vpan', 0) if fnum(r, 'v2_found', 0) else 0.0 for r in v2]
        vc = [fnum(r, 'cam_vpan', 0) for r in v2]
        vct = [fnum(r, 'cam_vtilt', 0) for r in v2]
        bh = [max(0.2, fnum(r, 'body_deg', 1)) for r in v2]
        f = [fnum(r, 'f_px', 0) for r in v2]
        w = [fnum(r, 'pic_w', 1920) for r in v2]
        # picture width in degrees from the focal length
        wdeg = [2 * math.degrees(math.atan(0.5 * w[i] / f[i])) if f[i] > 0 else float('nan') for i in range(len(v2))]
        off = [abs(fnum(r, 'err_pan', float('nan'))) / wdeg[i] if fnum(r, 'v2_found', 0) else float('nan')
               for i, r in enumerate(v2)]
        kind = 'protocol 2 (degrees, from the head), the tracker\'s time out of %.1f minutes' % (
            (fnum(rows[-1], 't') - fnum(rows[0], 't')) / 60.0)
    elif 'person_v_x' in cols:
        t = [fnum(r, 't') for r in rows]
        vs = [fnum(r, 'person_v_x', 0) if fnum(r, 'found', 0) else 0.0 for r in rows]
        vc = [fnum(r, 'camera_v_x', 0) for r in rows]
        vct = [fnum(r, 'camera_v_y', 0) for r in rows]
        bh = [max(10.0, fnum(r, 'box_y1', 0) - fnum(r, 'box_y0', 0)) for r in rows]
        off = [abs(fnum(r, 'err_x', float('nan'))) / max(1.0, fnum(r, 'pic_w', 1920)) if fnum(r, 'found', 0) else
               float('nan') for r in rows]
        kind = 'older build (pixels; camera speed only at looks)'
    else:
        print('%s: not a recording or session log of this plugin (no cam_vpan or person_v_x column)' % fn)
        return 1
    s = score(t, vs, vc, off, vct, bh)
    if not s:
        print('Not enough rows in', fn)
        return 1
    print('%s: %.1f minutes, %s' % (fn, s['minutes'], kind))
    checks = [('travel while he moves', 100 * s['travel'], '%', s['travel'] >= 0.50, '>= 50 %'),
              ('camera moving while he stands', 100 * s['still'], '%', s['still'] <= 0.06, '<= 6 %'),
              ('lag his movement -> camera', s['lag'], ' s', s['lag'] <= 0.85, '<= 0.85 s'),
              ('reversals per minute', s['reversals'], '', s['reversals'] <= 2, '<= 2'),
              ('worst off-centre (99th percentile)', 100 * s['off'], '%', s['off'] <= 0.20, '<= 20 %'),
              ('tilt moves per minute', s['tilt'], '', s['tilt'] <= 1, '<= 1')]
    for name, v, unit, ok, cond in checks:
        print('  [%s] %-36s %7.2f%s   (Stage 3: %s)' % (' ok ' if ok else 'MISS', name, v, unit, cond))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1]) if len(sys.argv) > 1 else print(__doc__) or 0)
