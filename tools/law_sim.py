# Closed-loop test of pan framing, modelled on the plugin's real measurement chain:
#  - a look every `look` s, its answer `lat` s after the picture was taken
#  - the person's place and speed come from a Kalman filter over the looks (as presenter-tracker.cpp)
#  - the camera's own speed comes from the background sliding between the last two looks (as the plugin)
# "now" = build 36: picture-space filter + background speed, dwell rule.
# "new" = person filtered in stage coordinates (picture place + how far the camera has turned), delay compensated
#          with the camera's own known turning since the picture, and the motion-led rule.
import numpy as np
from law_scenarios import scenario
BH = 0.4   # body height in picture widths (tight shot)
class KF:
    def __init__(s, p, acc=3.0 * BH, meas=0.03 * BH): s.p = p; s.v = 0; s.P = np.array([[meas**2, 0], [0, 0.0]]); s.q = acc; s.r = meas
    def predict(s, dt):
        s.p += s.v * dt; F = np.array([[1, dt], [0, 1]]); q = s.q**2
        Q = q * np.array([[dt**4 / 4, dt**3 / 2], [dt**3 / 2, dt**2]]); s.P = F @ s.P @ F.T + Q
    def update(s, z):
        S = s.P[0, 0] + s.r**2; K = s.P[:, 0] / S; y = z - s.p; s.p += K[0] * y; s.v += K[1] * y
        s.P = s.P - np.outer(K, s.P[0, :])

class Law:
    def __init__(s, new, box=0.20, strength=1.0):
        s.new = new; s.outer = box / 2; s.strength = strength
        s.xf = s.xd = 0; s.out = 0; s.walk = 0; s.moving = False; s.u = s.ud = 0; s.v = 0
        s.mode = 'rest'; s.still = 0; s.onset = 0; s.dir = 0; s.w_cmd = 10.0; s.dwell = 0.6
    def step(s, x, v_world, lat, h):
        outer = s.outer
        s.v += (v_world - s.v) * min(1, h / (0.25 if not s.new else 0.12))
        wf = 2 / 0.06; a = wf * wf * (x - s.xf) - 2 * wf * s.xd; s.xd += a * h; s.xf += s.xd * h
        xf = s.xf; ax = abs(xf); v = s.v
        pull = min(s.strength * (1.6 if ax > 0.3 else 1.0), 0.35 / (lat + 0.30))
        ff_keep = max(0.0, min(1.0, (0.45 - lat) / 0.25))
        if s.new: ff_keep = 1.0       # the delay is compensated, so travelling with him is safe at any look age
        vv = v - np.sign(v) * 0.02 if abs(v) > 0.02 else 0.0
        if not s.new:
            s.out = s.out + h * (1 + 3 * (ax - outer) / max(1e-3, outer)) if ax > outer else max(0, s.out - 2 * h)
            s.walk = s.walk + h if abs(v) > 0.10 else max(0, s.walk - h)
            if not s.moving and (s.out > s.dwell or ax > 0.3 or s.walk > 0.5): s.moving = True
            elif s.moving and ax < 0.25 * outer and abs(v) < 0.03 and abs(s.u) < 0.03: s.moving = False; s.out = 0
            tgt = pull * xf + ff_keep * vv if s.moving else 0.0
        else:
            fast = abs(v) > 0.06
            if fast and (s.dir == 0 or np.sign(v) == s.dir): s.onset += h; s.dir = np.sign(v)
            elif fast: s.onset = h; s.dir = np.sign(v)
            else: s.onset = max(0, s.onset - 2 * h)
            s.still = s.still + h if abs(v) < 0.035 else 0.0
            s.out = s.out + h if ax > outer else max(0, s.out - 2 * h)
            far = ax > 0.3
            if s.mode != 'follow' and (s.onset > 0.2 or far): s.mode = 'follow'
            elif s.mode == 'follow' and s.still > 0.15 and not far: s.mode = 'settle' if ax > outer else 'rest'
            elif s.mode == 'rest' and s.out > s.dwell: s.mode = 'settle'
            elif s.mode == 'settle' and ax < 0.8 * outer: s.mode = 'rest'
            if s.mode == 'follow': tgt = pull * xf + vv
            elif s.mode == 'settle': tgt = float(np.clip(pull * (xf - np.sign(xf) * 0.7 * outer), -0.03, 0.03))
            else: tgt = 0.0
        w = s.w_cmd; a = w * w * (tgt - s.u) - 2 * w * s.ud; s.ud += a * h; s.u += s.ud * h
        if tgt == 0 and abs(s.u) < 0.002: s.u = s.ud = 0
        return s.u

def run(new, scen, look=0.25, lat=0.25, noise=0.004, seed=1, box=0.20, trace=False):
    t, px, stop = scenario(scen); h = t[1] - t[0]; rng = np.random.default_rng(seed)
    L = Law(new, box=box); cam = 0.0; camv = 0.0
    hist = []; next_look = 0.0; pend = None; kf = None; t_kf = 0; last_pic = None
    ego_v = 0.0; cam_meas = 0.0      # background: speed over the last interval, and the turning added up
    est = 0.0; est_rate = 0.0        # the plugin's own model of the head's turning, from its commands
    cam_meas_at = 0.0; est_at = 0.0
    errs = []; vs = []; tr = []
    for i in range(len(t)):
        seen = px[i] - cam + rng.normal(0, noise)
        hist.append((t[i], seen, cam, est))
        if pend is None and t[i] >= next_look: pend = i; next_look = t[i] + look
        if pend is not None and t[i] >= t[pend] + lat:
            tp, z, cam_true, e_at = hist[pend]
            if last_pic is not None:
                dtp = tp - last_pic[0]; ego_v = (cam_true - last_pic[2]) / dtp; cam_meas += cam_true - last_pic[2]
            last_pic = hist[pend]; cam_meas_at = cam_meas; est_at = e_at
            zz = z + cam_meas if new else z           # stage coordinates in the new chain
            if kf is None: kf = KF(zz); t_kf = tp
            else: kf.predict(tp - t_kf); t_kf = tp; kf.update(zz)
            pend = None
        if kf is not None:
            age = t[i] - t_kf
            if new:
                # where he is now, in the picture: stage place now, less where the camera points now
                cam_now = cam_meas_at + (est - est_at)
                xs = kf.p + kf.v * min(0.6, age) - cam_now
                v_world = kf.v
            else:
                xs = kf.p + kf.v * min(0.4, age)
                v_world = kf.v + ego_v
        else:
            xs = 0; v_world = 0
        cmd = L.step(xs, v_world, lat + 0.5 * look if True else lat, h)
        camv += (cmd - camv) * min(1, h / 0.15)
        cam += camv * h
        est_rate += (cmd - est_rate) * min(1, h / 0.2); est += est_rate * h
        errs.append(px[i] - cam); vs.append(camv)
        if trace: tr.append((t[i], px[i], cam, xs, v_world, cmd, L.mode if new else L.moving))
    errs = np.array(errs); v = np.array(vs); out = {}
    if stop is not None:
        after = t > stop
        out['camera travel after he stopped (% width)'] = np.sum(np.abs(v[after])) * h * 100
        out['he moved (% width)'] = abs(px[-1] - px[0]) * 100
        mv = np.abs(v) > 0.01
        out['camera starts after he starts (s)'] = (t[np.argmax(mv)] - 2.0) if mv.any() else np.nan
        out['camera at rest after he stopped (s)'] = (t[np.where(np.abs(v) > 0.01)[0][-1]] - stop) if mv.any() else np.nan
        w = (t > 2.0) & (t < stop + 0.5)
        out['worst framing error, walk (% width)'] = np.max(np.abs(errs[w])) * 100
        out['final offset (% width)'] = abs(errs[-1]) * 100
    else:
        out['camera travel (% width)'] = np.sum(np.abs(v)) * h * 100
        out['worst framing error (% width)'] = np.max(np.abs(errs)) * 100
    return (out, tr) if trace else out

if __name__ == '__main__':
    import sys
    look = float(sys.argv[1]) if len(sys.argv) > 1 else 0.25
    for scen in ('step and stop', 'small step in box', 'walk across', 'lean and sway', 'gesturing'):
        print('\n== %s (a look every %.0f ms, answered %.0f ms later)' % (scen, look * 1000, look * 1000))
        a = run(False, scen, look, look); b = run(True, scen, look, look)
        for k in a: print('   %-42s now %7.2f   new %7.2f' % (k, a[k], b[k]))
