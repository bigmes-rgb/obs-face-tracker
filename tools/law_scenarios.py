# Closed-loop test of the pan framing law: build 36 ("now") against the motion-led law ("new").
# Units: share of the picture width. Person moves in the world; picture position = person - camera.
import numpy as np
W = 1.0
def scenario(name, T=14.0, dt=1/120.):
    t = np.arange(0, T, dt); x = np.zeros_like(t); stop = None
    if name == 'step and stop':      # stands, walks 0.35 of the picture in 1.2 s, stands
        a, b = 2.0, 3.2; x = np.clip((t - a) / (b - a), 0, 1); x = 0.35 * (3 * x**2 - 2 * x**3); stop = b
    elif name == 'small step in box':   # half a step, stays inside the box
        a, b = 2.0, 2.8; x = np.clip((t - a) / (b - a), 0, 1); x = 0.12 * (3 * x**2 - 2 * x**3); stop = b
    elif name == 'walk across':      # walks 1.2 picture widths at a steady pace, then stands
        a, b = 2.0, 8.0; s = np.clip((t - a) / (b - a), 0, 1); x = 1.2 * s; stop = b
    elif name == 'lean and sway':    # hips nearly still, torso sways (what reaches the core)
        x = 0.025 * np.sin(2 * np.pi * 0.5 * t) * (t > 2)
    elif name == 'gesturing':        # standing, arm work makes the core jitter a little
        rng = np.random.default_rng(3); n = np.cumsum(rng.normal(0, 1, len(t))); n = n - np.convolve(n, np.ones(240)/240, 'same')
        x = 0.012 * n / np.std(n)
    return t, x, stop

class Law:
    def __init__(s, new, strength=1.0, box=0.20):
        s.new = new; s.outer = box * 0.5 * W * 2 / 2  # half-width of the tolerance box (zone=20% -> 0.10 each side)
        s.outer = box / 2
        s.xf = 0; s.xd = 0; s.out = 0; s.walk = 0; s.moving = False; s.u = 0; s.ud = 0; s.v = 0
        s.mode = 'rest'; s.still = 0; s.onset = 0; s.dir = 0
        s.w_cmd = 10.0; s.dwell = 0.6; s.strength = strength
    def step(s, x_seen, v_seen, v_cam, lat, h):
        size = W; outer = s.outer
        s.v += (v_seen + v_cam - s.v) * min(1, h / 0.25)
        wf = 2 / 0.06; a = wf * wf * (x_seen - s.xf) - 2 * wf * s.xd; s.xd += a * h; s.xf += s.xd * h
        xf = s.xf; ax = abs(xf); v = s.v
        pull = min(s.strength * (1.6 if ax > 0.3 else 1.0), 0.35 / (lat + 0.30))
        ff_keep = max(0.0, min(1.0, (0.45 - lat) / 0.25))
        vv = v - np.sign(v) * 0.02 if abs(v) > 0.02 else 0.0
        if not s.new:
            s.out = s.out + h * (1 + 3 * (ax - outer) / max(1e-3, outer)) if ax > outer else max(0, s.out - 2 * h)
            s.walk = s.walk + h if abs(v) > 0.10 else max(0, s.walk - h)
            if not s.moving and (s.out > s.dwell or ax > 0.3 or s.walk > 0.5): s.moving = True
            elif s.moving and ax < 0.25 * outer and abs(v) < 0.03 and abs(s.u) < 0.03: s.moving = False; s.out = 0
            tgt = pull * xf + ff_keep * vv if s.moving else 0.0
        else:
            # motion-led: follow while the body core moves, stop when it stops, settle slowly
            fast = abs(v) > 0.06
            if fast and (s.dir == 0 or np.sign(v) == s.dir): s.onset += h; s.dir = np.sign(v)
            elif fast: s.onset = h; s.dir = np.sign(v)
            else: s.onset = max(0, s.onset - 2 * h)
            s.still = s.still + h if abs(v) < 0.035 else 0.0
            if ax > outer: s.out += h
            else: s.out = max(0, s.out - 2 * h)
            far = ax > 0.3
            if s.mode != 'follow' and (s.onset > 0.25 or far): s.mode = 'follow'
            elif s.mode == 'follow' and s.still > 0.2 and not far:
                s.mode = 'settle' if ax > outer else 'rest'
            elif s.mode == 'rest' and s.out > s.dwell: s.mode = 'settle'
            elif s.mode == 'settle' and ax < 0.8 * outer: s.mode = 'rest'
            if s.mode == 'follow': tgt = pull * xf + ff_keep * vv
            elif s.mode == 'settle':
                creep = 0.03
                tgt = np.clip(pull * (xf - np.sign(xf) * 0.7 * outer), -creep, creep)
            else: tgt = 0.0
        w = s.w_cmd; a = w * w * (tgt - s.u) - 2 * w * s.ud; s.ud += a * h; s.u += s.ud * h
        if tgt == 0 and abs(s.u) < 0.002: s.u = s.ud = 0
        return s.u

def run(new, scen, look=0.25, lat=0.25, noise=0.004, seed=1, box=0.20, smith=None):
    smith = new if smith is None else smith
    t, px, stop = scenario(scen); h = t[1] - t[0]; rng = np.random.default_rng(seed)
    L = Law(new, box=box); cam = 0.0; camv = 0.0; cmd = 0.0
    hist = []; next_look = 0; pend = None; x_m = 0; v_m = 0; prev = None; cam_seen_v = 0.0; est = 0.0; est_rate = 0.0; ests = []; est_at = 0.0
    cams = []; errs = []; cmds = []
    for i in range(len(t)):
        seen = px[i] - cam + rng.normal(0, noise); hist.append((t[i], seen, camv, est))
        if pend is None and t[i] >= next_look: pend = i; next_look = t[i] + look
        if pend is not None and t[i] >= t[pend] + lat:
            tt, z, c, e_at = hist[pend]
            cam_seen_v = c; est_at = e_at   # the camera's speed as the picture shows it, measured in the same look
            if prev is not None:
                dt = tt - prev[0]; v_obs = (z - prev[1]) / dt
                v_m += 0.5 * (v_obs - v_m)
            prev = (tt, z); x_m = z; t_m = tt; pend = None
        # what the law gets: last look's position, predicted forward by its speed (as the tracker does)
        age = min(0.6, t[i] - (prev[0] if prev else t[i]))
        if smith:
            # where he is now: where the picture showed him, plus his own (world) speed since, less how far the
            # camera has turned since that picture (known: it is what we asked of the head)
            xs = x_m + (v_m + cam_seen_v) * age - (est - est_at)
        else:
            xs = x_m + v_m * min(0.4, age)
        cmd = L.step(xs, v_m, cam_seen_v, lat, h)
        camv += (cmd - camv) * min(1, h / 0.15)     # the head eases into the speed asked
        est_rate += (cmd - est_rate) * min(1, h / 0.2); est += est_rate * h   # the plugin's own model of that
        cam += camv * h
        cams.append(cam); errs.append(px[i] - cam); cmds.append(camv)
    cams = np.array(cams); errs = np.array(errs); v = np.array(cmds)
    out = {}
    out['turned during sway/gesture (% width)'] = np.sum(np.abs(v)) * h * 100
    if stop is not None:
        after = t > stop + 0.0
        out['camera travel after he stopped (% width)'] = np.sum(np.abs(v[after])) * h * 100
        out['still moving 1 s after stop (% width/s)'] = abs(v[np.searchsorted(t, stop + 1.0)]) * 100
        mv = np.abs(v) > 0.01
        st_cam = t[np.argmax(mv)] if mv.any() else np.nan
        out['camera starts after he starts (s)'] = st_cam - (2.0)
        walking = (t > 2.0) & (t < stop)
        out['worst framing error while walking (% width)'] = np.max(np.abs(errs[walking])) * 100
        out['final offset (% width)'] = abs(errs[-1]) * 100
    else:
        out['worst framing error (% width)'] = np.max(np.abs(errs)) * 100
    return out

if __name__ == '__main__':
    for scen in ('step and stop', 'small step in box', 'walk across', 'lean and sway', 'gesturing'):
        print('\n== %s (looks every 250 ms, answers 250 ms late, as on the church PC)' % scen)
        a = run(False, scen); b = run(True, scen)
        for k in a: print('   %-46s now %7.2f   new %7.2f' % (k, a[k], b[k]))
