# Closed-loop pan simulation for the audit.
# Units: pixels of a 1920-wide picture, seconds. The presenter moves on the stage (x_w); the camera turns (cam);
# the picture shows x_w - cam. Everything the real chain does between the stage and the motor is modelled:
#   video path delay (camera -> switcher -> capture -> OBS), follower / detector timing, the presenter Kalman
#   (picture coordinates, as presenter-tracker.cpp), the zone law (tick_filter, build 40, ported line by line),
#   VISCA sending (<= 25 a second), and the head's own easing (critically damped, trackRamp).
# "cur"  = current design.  "pro" = proposed design (stage coordinates from the head's own position, one motion
#          profile, follow / hold / reframe states).
import numpy as np

SIZE = 1920.0
class Cfg:
    def __init__(s, **k):
        s.video_delay = 0.10     # s, picture leaves the lens -> plugin gets it (NOT measured yet; 0.06-0.20 plausible)
        s.follower = True        # NanoTrack every frame (build 40)
        s.fps_in = 30.0          # frames the plugin analyses while following
        s.proc = 0.012           # follower compute + hand-over, s
        s.look = 0.25            # detector period when not following
        s.look_proc = 0.09       # detector + pose compute on the church PC (log: 50-87 ms)
        s.meas_noise = 0.004     # follower jitter, share of width (0.3-0.4 % measured)
        s.tick = 1 / 60.0        # OBS at 60 fps
        s.track_ramp = 0.5       # head trackRamp, s (95 % of a speed change)
        s.zone = 0.20            # tolerance box width (Medium)
        s.strength = 1.0
        s.lead = 0.05
        s.bh = 0.45 * SIZE       # body height in the picture (pixels) -> Kalman noise scale
        s.wifi = 0.008           # s
        s.delay_error = 0.0      # s, error of the calibrated video delay (proposed design only)
        for a, b in k.items(): setattr(s, a, b)

class KF:  # constant-velocity Kalman (presenter-tracker.cpp ax_predict / ax_update)
    def __init__(s, p, r):
        s.p = p; s.v = 0.0; s.pp = r * r; s.pv = 0.0; s.vv = 0.0
    def predict(s, dt, q):
        s.p += s.v * dt; dt2 = dt * dt
        s.pp += dt * (2 * s.pv + dt * s.vv) + q * q * dt2 * dt2 * 0.25
        s.pv += dt * s.vv + q * q * dt2 * dt * 0.5; s.vv += q * q * dt2
    def update(s, z, r):
        S = s.pp + r * r; kp = s.pp / S; kv = s.pv / S; y = z - s.p
        s.p += kp * y; s.v += kv * y; pp, pv = s.pp, s.pv
        s.pp = (1 - kp) * pp; s.pv = (1 - kp) * pv; s.vv -= kv * pv

class CurrentLaw:
    """tick_filter, zone mode, pan axis, build 40 (face-tracker-ptz.cpp lines 1307-1578)."""
    def __init__(s, c):
        s.c = c; s.rate = 0; s.v = 0; s.lead = 0; s.xf = 0; s.xd = 0; s.out = 0; s.walk = 0; s.moving = False
        s.u = 0; s.ud = 0; s.cmd = 0; s.found_last = False; s.gain = 1.0
    def step(s, found, x_err, v_seen, cam_meas_v, lat, fresh, second):
        c = s.c; size = SIZE; outer = c.zone / 2 * size; K = 1.0
        s.rate += (K * s.gain * s.cmd - s.rate) * min(1, second / 0.2)
        v_camera = cam_meas_v
        s.v += (v_seen + (s.rate if fresh else v_camera) - s.v) * min(1, second / (0.12 if fresh else 0.25))
        x = x_err
        want = 0.0
        if found: want = c.lead * size * max(-1, min(1, s.v / (0.15 * size)))
        s.lead += (want - s.lead) * min(1, second / 0.8); x += s.lead
        w_cmd = 7.0 if c.strength < 0.8 else 14.0 if c.strength > 1.3 else 10.0
        dwell = 1.0 if c.strength < 0.8 else 0.3 if c.strength > 1.3 else 0.6
        t_walk = 0.5; v_pace = 0.10 * size
        n_sub = max(1, min(8, int(np.ceil(second / 0.012)))); h = second / n_sub
        if not found:
            s.moving = False; s.v = 0; s.xf = s.xd = 0; s.out = s.walk = 0
        else:
            if not s.found_last: s.xf = x; s.xd = 0
            wf = 2 / 0.06
            for _ in range(n_sub):
                a = wf * wf * (x - s.xf) - 2 * wf * s.xd; s.xd += a * h; s.xf += s.xd * h
        xf = s.xf; ax = abs(xf)
        must = False
        if found:
            if ax > outer: s.out += second * (1 + 3 * (ax - outer) / max(1, outer))
            else: s.out = max(0, s.out - 2 * second)
            if abs(s.v) > v_pace: s.walk += second
            else: s.walk = max(0, s.walk - second)
            if not s.moving and (must or s.out > dwell or ax > 0.3 * size or s.walk > t_walk): s.moving = True
            elif s.moving and not must and ax < 0.25 * outer and abs(s.v) < 0.03 * size and abs(s.u) < 0.03 * size:
                s.moving = False; s.out = 0
        tgt = 0.0
        if s.moving:
            ff = 1.0  # anticipation 1, background measured
            pull = c.strength * (1.6 if ax > 0.3 * size else 1.0)
            pull = min(pull, 0.35 / (lat + 0.30)); ff_keep = max(0, min(1, (0.45 - lat) / 0.25))
            v = s.v; vv = v - np.sign(v) * 0.02 * size if abs(v) > 0.02 * size else 0.0
            tgt = pull * xf + ff * ff_keep * vv
            tgt = max(-0.6 * size, min(0.6 * size, tgt))
        for _ in range(n_sub):
            a = w_cmd * w_cmd * (tgt - s.u) - 2 * w_cmd * s.ud; s.ud += a * h; s.u += s.ud * h
        if tgt == 0 and abs(s.u) < 0.002 * size: s.u = s.ud = 0
        s.cmd = s.u / (K * s.gain); s.found_last = found
        return s.cmd, s.moving

class ProposedLaw:
    """Stage-coordinate follower with explicit states.
    REST: camera still. Leaves REST when the person has really gone somewhere: sustained stage speed AND a
          displacement from where they stood that a sway does not reach - or when they leave the comfort box.
    FOLLOW: camera speed = their stage speed (predicted to 'now' + head delay) + a gentle trim toward the
          framing point with lead room. Ends when their speed has dropped for a short moment.
    HOLD: camera decelerates on its own profile and stays still; nothing is re-centred while they stand
          inside the comfort box. REFRAME: only if they stand outside it for a while, a slow, eased move."""
    def __init__(s, c, v_on=0.22, v_off=0.10, disp=0.10, t_on=0.12, t_off=0.15, kp=1.2, comfort=None,
                 reframe_after=1.5, reframe_speed=0.04, horizon=0.6):
        s.c = c; s.mode = 'rest'; s.anchor = None; s.on = 0; s.off = 0; s.outside = 0
        s.v_on = v_on * c.bh; s.v_off = v_off * c.bh; s.disp = disp * c.bh; s.t_on = t_on; s.t_off = t_off
        s.kp = kp; s.comfort = (comfort if comfort is not None else c.zone / 2) * SIZE
        s.reframe_after = reframe_after; s.horizon = horizon; s.reframe_speed = reframe_speed * SIZE; s.lead = 0; s.dir = 0
    def step(s, found, x_err, xs, v_stage, second):
        if not found:
            s.mode = 'rest'; s.anchor = None; return 0.0, False
        if s.anchor is None: s.anchor = xs
        ax = abs(x_err)
        fast = abs(v_stage) > s.v_on
        s.on = s.on + second if fast and (s.dir == 0 or np.sign(v_stage) == s.dir) else 0.0
        if fast: s.dir = np.sign(v_stage)
        s.off = s.off + second if abs(v_stage) < s.v_off else 0.0
        tgt = 0.0
        if s.mode in ('rest', 'reframe'):
            moved = abs(xs - s.anchor)
            # operator rule: follow when he is really travelling AND where he is heading leaves the comfort box
            heading_out = abs(x_err + v_stage * s.horizon) > s.comfort and np.sign(v_stage) == np.sign(x_err + v_stage * s.horizon)
            if (s.on > s.t_on and moved > s.disp and heading_out) or ax > 0.30 * SIZE:
                s.mode = 'follow'
            s.outside = s.outside + second if ax > s.comfort else 0.0
            if s.mode == 'rest' and s.outside > s.reframe_after: s.mode = 'reframe'
        if s.mode == 'follow':
            want_lead = s.c.lead * SIZE * max(-1, min(1, v_stage / (0.15 * SIZE)))
            s.lead += (want_lead - s.lead) * min(1, second / 0.6)
            tgt = v_stage + s.kp * (x_err + s.lead)
            if s.off > s.t_off and ax < 0.30 * SIZE:
                s.mode = 'rest'; s.anchor = xs; s.dir = 0; s.lead = 0; tgt = 0.0
        elif s.mode == 'reframe':
            tgt = float(np.clip(1.0 * x_err, -s.reframe_speed, s.reframe_speed))
            if ax < 0.3 * s.comfort: s.mode = 'rest'; s.anchor = xs; tgt = 0.0
        if s.mode == 'rest' and s.on == 0: s.anchor += (xs - s.anchor) * min(1.0, second / 1.5)
        return tgt, s.mode != 'rest'

class HeadEase:   # x70_head.ino motionTick, tracking ease (critically damped, 95 % in trackRamp)
    def __init__(s, ramp): s.w = 4.74 / ramp; s.v = 0; s.a = 0
    def step(s, target, dt):
        acc = s.w * s.w * (target - s.v) - 2 * s.w * s.a; s.a += acc * dt; s.v += s.a * dt
        if abs(s.v) < 0.5 and target == 0: s.v = s.a = 0
        return s.v

class HeadProfile:  # proposed: one jerk-limited velocity profile on the head
    def __init__(s, amax=0.5 * SIZE, jmax=4.0 * SIZE): s.v = 0; s.a = 0; s.amax = amax; s.jmax = jmax
    def step(s, target, dt):
        # pick the acceleration that reaches 'target' without overshoot given the jerk limit
        dv = target - s.v
        a_want = np.sign(dv) * min(s.amax, np.sqrt(2 * s.jmax * abs(dv)))
        da = np.clip(a_want - s.a, -s.jmax * dt, s.jmax * dt); s.a += da; s.v += s.a * dt
        if (dv > 0 and s.v > target) or (dv < 0 and s.v < target): s.v = target; s.a = 0
        return s.v

def run(xw, dt, cfg, design='cur', seed=1, trace=False, law_kw=None):
    """xw: presenter stage position (pixels of a 1920 picture) sampled every dt. Returns metrics (and trace)."""
    rng = np.random.default_rng(seed); n = len(xw); t = np.arange(n) * dt
    cam = 0.0; cam_hist = np.zeros(n); vhead = 0.0
    head = HeadEase(cfg.track_ramp) if design == 'cur' else HeadProfile()
    law = CurrentLaw(cfg) if design == 'cur' else ProposedLaw(cfg, **(law_kw or {}))
    kf = None; t_state = 0.0; next_frame = 0.0; pend = []   # pending measurements: (ready_time, capture_time, z)
    next_tick = 0.0; cmd = 0.0; next_send = 0.0; sent = 0.0; recv_q = []
    out_cam_v = np.zeros(n); moving = np.zeros(n, bool); err = np.zeros(n)
    lat_est = cfg.proc + 0.5 / cfg.fps_in + 0.008 if cfg.follower else cfg.look_proc + 0.04 + 0.5 * cfg.look
    bg_v = 0.0; last_cap = None
    period = 1 / cfg.fps_in if cfg.follower else cfg.look; proc = cfg.proc if cfg.follower else cfg.look_proc
    q = 3.0 * cfg.bh; r = (0.015 if cfg.follower else 0.03) * cfg.bh
    cam_at_capture = {}
    for i in range(n):
        now = t[i]
        # a picture is taken by the lens at 'now - video_delay' and reaches the plugin at 'now'
        if now >= next_frame:
            next_frame += period
            cap_t = now - cfg.video_delay; j = max(0, int(round(cap_t / dt)))
            z_pic = xw[j] - (cam_hist[j] if j < i else cam) + rng.normal(0, cfg.meas_noise * SIZE)
            je = min(i, max(0, int(round((cap_t + cfg.delay_error) / dt))))
            pend.append((now + proc, now, z_pic, cam_hist[je] if je < i else cam))
        while pend and pend[0][0] <= now:
            _, recv_t, z, cam_cap = pend.pop(0)
            if last_cap is not None and recv_t > last_cap[0]: bg_v = (cam_cap - last_cap[1]) / (recv_t - last_cap[0])
            last_cap = (recv_t, cam_cap)
            if design == 'cur':
                if kf is None: kf = KF(z, r); t_state = recv_t
                else: kf.predict(max(0.0, recv_t - t_state), q); t_state = recv_t; kf.update(z, r)
            else:
                zs = z + cam_cap     # stage place: picture place + where the head pointed when the lens took it
                if kf is None: kf = KF(zs, r); t_state = recv_t - cfg.video_delay
                else:
                    tc = recv_t - cfg.video_delay
                    kf.predict(max(0.0, tc - t_state), q); t_state = tc; kf.update(zs, r)
        # OBS tick: the law
        if now >= next_tick and kf is not None:
            second = cfg.tick; next_tick += cfg.tick
            if design == 'cur':
                age = min(0.4, now - t_state)
                x_pic = kf.p + kf.v * age               # presenter.predict(t_now): picture place now (as the plugin thinks)
                x_err = x_pic - SIZE * 0.5 + SIZE * 0.5  # framing point at the middle (x_err relative to it)
                cmd, mv = law.step(True, x_pic, kf.v, bg_v, lat_est, cfg.follower, second)
            else:
                lead_t = min(0.6, now - t_state) + 0.12   # to now, plus the head's own response
                xs_now = kf.p + kf.v * lead_t
                x_err = xs_now - (cam + vhead * 0.12)
                cmd, mv = law.step(True, x_err, xs_now, kf.v, second)
            moving[i] = mv
        elif now >= next_tick:
            next_tick += cfg.tick
        # VISCA: at most every 40 ms when changed, a few ms on Wi-Fi
        if now >= next_send and abs(cmd - sent) > 1e-6:
            sent = cmd; next_send = now + 0.04; recv_q.append((now + cfg.wifi, sent))
        while recv_q and recv_q[0][0] <= now: _, head_target = recv_q.pop(0); head.target = head_target
        tgt = getattr(head, 'target', 0.0)
        vhead = head.step(tgt, dt); cam += vhead * dt; cam_hist[i] = cam; out_cam_v[i] = vhead
        err[i] = xw[i] - cam
    res = dict(t=t, cam=cam_hist, v=out_cam_v, err=err, moving=moving)
    return res

def walk_metrics(xw, dt, res, bh):
    """Per walk found in xw: camera start delay, camera motion after the stop, framing error during the walk."""
    v = np.gradient(xw) / dt
    vs = np.convolve(v, np.ones(9) / 9, 'same')
    walking = np.abs(vs) > 0.25 * bh
    cv = res['v']; n = len(xw); out = []
    i = 0
    while i < n:
        if walking[i]:
            j = i
            while j < n and (walking[j] or (j + int(0.3 / dt) < n and walking[j:j + int(0.3 / dt)].any())): j += 1
            if (j - i) * dt >= 0.4:
                a, b = i, j
                moving = np.abs(cv) > 0.05 * bh
                pre = max(0, a - int(1.5 / dt))
                st = np.where(moving[pre:b])[0]
                d0 = (pre + st[0] - a) * dt if len(st) else np.nan
                post = min(n, b + int(5 / dt))
                k2 = np.where(~moving[b:post])[0]
                t_after = k2[0] * dt if len(k2) else (post - b) * dt
                trav_after = np.sum(np.abs(cv[b:b + int(t_after / dt)])) * dt
                trav_walk = abs(xw[min(b, n - 1)] - xw[a])
                e = np.abs(res['err'][a:b] - np.median(res['err'][max(0, a - int(1 / dt)):a]))
                out.append(dict(dur=(b - a) * dt, dist=trav_walk, start=d0, after_s=t_after, after_frac=trav_after / max(1, trav_walk),
                                after_pct=100 * trav_after / SIZE, err_max_pct=100 * np.max(np.abs(res['err'][a:b])) / SIZE))
            i = j
        else: i += 1
    return out

def calm_metrics(xw, dt, res, bh):
    v = np.convolve(np.gradient(xw) / dt, np.ones(15) / 15, 'same')
    still = np.abs(v) < 0.08 * bh
    cm = np.abs(res['v']) > 0.02 * bh
    starts = np.sum(cm[1:] & ~cm[:-1])
    return dict(cam_moving_while_still_pct=100 * np.mean(cm[still]) if still.any() else np.nan,
                cam_moving_pct=100 * np.mean(cm), starts_per_min=starts / (len(xw) * dt / 60),
                off_median_pct=100 * np.median(np.abs(res['err'])) / SIZE, off_p99_pct=100 * np.percentile(np.abs(res['err']), 99) / SIZE)
