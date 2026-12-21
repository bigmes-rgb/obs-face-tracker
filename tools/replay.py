#!/usr/bin/env python3
"""Replays a flight recording made with the "Record 5 minutes for analysis" button.

    python3 replay.py <path without extension>  [--video out.mp4]

Prints what happened in plain numbers and, with --video, draws the tracker's boxes and commands back onto the
recorded pictures so that every move can be watched together with its cause.
"""
import sys, csv, json, numpy as np

def load(base):
    rows = [l for l in open(base + '.csv', errors='replace')]
    head = rows[0][2:].strip(); cols = rows[1].strip().split(',')
    T = np.array([[float(v) if v not in ('', 'nan') else np.nan for v in r.strip().split(',')] for r in rows[2:] if r.strip()])
    D = []
    for l in open(base + '.det.csv', errors='replace').read().split('\n')[2:]:
        p = l.split(',')
        if len(p) < 13: continue
        info = dict(kv.split('=') for kv in p[12].split() if '=' in kv)
        d = dict(frame=int(p[0]), t=float(p[1]), det_ms=int(p[2]), pose_ms=int(p[3]), n=int(p[4]), i=int(p[5]), info=info)
        if d['i'] == -2:   # a follower result (NanoTrack, every frame between looks), not a look
            continue
        if d['i'] >= 0:
            d.update(box=[float(v) for v in p[6:10]], score=float(p[10]), kp=np.array([float(v) for v in p[13:13 + 51]]).reshape(17, 3) if p[11] == '1' and len(p) >= 64 else None)
        D.append(d)
    return head, cols, T, D

def summary(base):
    head, cols, T, D = load(base); c = {n: i for i, n in enumerate(cols)}
    t = T[:, c['t']]; dur = t[-1] - t[0]; W = T[0, c['pic_w']]; H = T[0, c['pic_h']]
    found = T[:, c['found']] > 0
    looks = sorted(set(d['frame'] for d in D)); lt = sorted(set(d['t'] for d in D))
    gaps = np.diff(lt) if len(lt) > 1 else np.array([0.0])
    print('recording: %.0f s, picture %dx%d, %d video frames (ticks %.0f a second)' % (dur, W, H, len(T), len(T) / max(dur, 1e-6)))
    print('looks: %d (%.1f a second), time between looks median %.0f ms, worst %.0f ms; detector %.0f ms, pose %.0f ms (median)' % (
        len(lt), len(lt) / max(dur, 1e-6), 1000 * np.median(gaps), 1000 * gaps.max(), np.median([d['det_ms'] for d in D]), np.median([d['pose_ms'] for d in D])))
    print('information age (what the movement law is tuned to): median %.0f ms' % (1000 * np.nanmedian(T[:, c['look_latency']])))
    print('presenter in view %.0f%% of the time; pose known %.0f%% of that; head off the top of the picture %.1f%%' % (
        100 * found.mean(), 100 * T[found, c['pose_known']].mean() if found.any() else 0, 100 * T[:, c['head_off_top']].mean()))
    for ax, n in (('x', W), ('y', H)):
        e = T[found, c['err_' + ax]] / n * 100; mv = T[:, c['moving_' + ax]] > 0
        cmd = T[:, c['cmd_' + ax]] / n * 100; starts = int(np.sum(mv[1:] & ~mv[:-1]))
        acc = np.gradient(T[:, c['sent_' + ('pan' if ax == 'x' else 'tilt')]], t)
        print('  %s: off the cross %.1f%% typical, %.0f%% worst | camera asked to move %.0f%% of the time, %d starts (%.1f a minute) | command up to %.0f%%/s | tolerance half-size %.0f%%' % (
            'left-right' if ax == 'x' else 'up-down   ', np.median(np.abs(e)) if len(e) else 0, np.abs(e).max() if len(e) else 0, 100 * mv.mean(), starts, starts * 60 / max(dur, 1e-6), np.abs(cmd).max(),
            np.nanmedian(T[:, c['box_half_' + ('w' if ax == 'x' else 'h')]]) / n * 100))
    print('  learned head strength: pan %.2f..%.2f, tilt %.2f..%.2f; camera speed measured %.0f%% of the time' % (
        T[:, c['gain_x']].min(), T[:, c['gain_x']].max(), T[:, c['gain_y']].min(), T[:, c['gain_y']].max(), 100 * T[:, c['camera_v_known']].mean()))
    return head, cols, T, D

def video(base, out):
    import cv2
    head, cols, T, D = load(base); c = {n: i for i, n in enumerate(cols)}
    cap = cv2.VideoCapture(base + '.avi'); W = T[0, c['pic_w']]; frames = {}
    for d in D: frames.setdefault(d['frame'], []).append(d)
    wr = None; k = 0
    while True:
        ok, im = cap.read()
        if not ok: break
        s = im.shape[1] / W; ds = frames.get(k, [])
        tt = ds[0]['t'] if ds else None
        row = T[np.argmin(np.abs(T[:, c['t']] - tt))] if tt is not None else None
        for d in ds:
            if d['i'] < 0: continue
            b = [int(v * s) for v in d['box']]; cv2.rectangle(im, (b[0], b[1]), (b[2], b[3]), (255, 160, 0), 1)
            cv2.putText(im, '%.2f' % d['score'], (b[0], max(10, b[1] - 3)), cv2.FONT_HERSHEY_SIMPLEX, 0.35, (255, 160, 0), 1)
            if d.get('kp') is not None:
                for x, y, cf in d['kp']:
                    if cf >= 0.35: cv2.circle(im, (int(x * s), int(y * s)), 2, (0, 255, 255), -1)
        if row is not None:
            cx, cy = row[c['cross_x']] * s, row[c['cross_y']] * s; hw, hh = row[c['box_half_w']] * s, row[c['box_half_h']] * s
            cv2.drawMarker(im, (int(cx), int(cy)), (0, 230, 255), cv2.MARKER_CROSS, 16, 1)
            cv2.rectangle(im, (int(cx - hw), int(cy - hh)), (int(cx + hw), int(cy + hh)), (0, 230, 255), 1)
            if row[c['found']] > 0:
                cv2.rectangle(im, (int(row[c['head_x0']] * s), int(row[c['head_y0']] * s)), (int(row[c['head_x1']] * s), int(row[c['head_y1']] * s)), (0, 255, 0), 1)
            # the speed being sent, as an arrow from the middle
            m = (im.shape[1] // 2, im.shape[0] - 14); cv2.arrowedLine(im, m, (int(m[0] + row[c['sent_pan']] * 6), int(m[1] + row[c['sent_tilt']] * 6)), (0, 0, 255), 2)
            cv2.putText(im, 't %.1f  err %+.0f,%+.0f  sent %+.2f,%+.2f  age %.0fms %s%s' % (row[c['t']] - T[0, c['t']], row[c['err_x']], row[c['err_y']], row[c['sent_pan']], row[c['sent_tilt']],
                        1000 * row[c['look_latency']], 'MOVE-X ' if row[c['moving_x']] else '', 'MOVE-Y' if row[c['moving_y']] else ''), (4, 12), cv2.FONT_HERSHEY_SIMPLEX, 0.36, (255, 255, 255), 1)
        if wr is None: wr = cv2.VideoWriter(out, cv2.VideoWriter_fourcc(*'mp4v'), 8, (im.shape[1], im.shape[0]))
        wr.write(im); k += 1
    if wr: wr.release()
    print('wrote', out, k, 'pictures')

if __name__ == '__main__':
    if len(sys.argv) < 2: print(__doc__); sys.exit(1)
    summary(sys.argv[1])
    if '--video' in sys.argv: video(sys.argv[1], sys.argv[sys.argv.index('--video') + 1])
