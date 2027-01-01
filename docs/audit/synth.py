# Synthetic scenarios (units: pixels of a 1920 picture). Body height 0.45 of the width (full-body, about 1.8 m).
import numpy as np, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import loopsim as L
S = L.SIZE; dt = 1 / 240.
def scen(name, T=14.0):
    t = np.arange(0, T, dt)
    if name == 'step and stop':   # 0.35 of the width in 1.2 s (about 1.4 m), then stands
        a, b = 2.0, 3.2; x = np.clip((t - a) / (b - a), 0, 1); x = 0.35 * S * (3 * x**2 - 2 * x**3); stop = b
    elif name == 'short step':    # 0.12 of the width in 0.8 s, then stands
        a, b = 2.0, 2.8; x = np.clip((t - a) / (b - a), 0, 1); x = 0.12 * S * (3 * x**2 - 2 * x**3); stop = b
    elif name == 'walk across':   # 1.2 widths in 6 s
        a, b = 2.0, 8.0; s = np.clip((t - a) / (b - a), 0, 1); x = 1.2 * S * s; stop = b
    elif name == 'sway':          # +/- 2.5 % of the width at 0.5 Hz
        x = 0.025 * S * np.sin(2 * np.pi * 0.5 * t) * (t > 2); stop = None
    return t, x, stop
def report(name, cfg_kw={}, law_kw=None):
    t, x, stop = scen(name); out = {}
    for d in ('cur', 'pro'):
        cfg = L.Cfg(**cfg_kw); r = L.run(x, dt, cfg, d, law_kw=law_kw)
        v = r['v']; m = np.abs(v) > 0.005 * S
        if stop is not None:
            after = t > stop
            st = np.where(m)[0]
            last = np.where(m)[0][-1] if m.any() else 0
            out[d] = dict(start=(t[st[0]] - 2.0) if len(st) else np.nan, after_s=t[last] - stop,
                          after_pct=100 * np.sum(np.abs(v[after])) * dt / S, moved_pct=100 * abs(x[-1] - x[0]) / S,
                          err_max=100 * np.max(np.abs(r['err'][(t > 2) & (t < stop + 0.5)])) / S,
                          final=100 * abs(r['err'][-1]) / S)
        else:
            out[d] = dict(cam_travel_pct=100 * np.sum(np.abs(v)) * dt / S, moving_pct=100 * np.mean(m))
    return out
if __name__ == '__main__':
    for vd in (0.06, 0.10, 0.16):
        print('\n##### video path delay %.0f ms' % (vd * 1000))
        for name in ('step and stop', 'short step', 'walk across', 'sway'):
            o = report(name, dict(video_delay=vd))
            print(' %-14s' % name, ' | '.join('%s: ' % d + ', '.join('%s %.2f' % (k, v) for k, v in o[d].items()) for d in o))
