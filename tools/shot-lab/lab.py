# The shot planner's lab: runs shotsim on movement recordings and prints what a viewer notices (felt.py), pooled
# over recordings, for the motor alone and with the planner.
#
# The recordings are not in the repository. sets.json (see sets.example.json) names them:
#   {"sets": {"name": ["file.csv", width_deg], ...}, "tune": [...], "held": [...], "weight": {"name": 1.0, ...}}
# Use from python:  from lab import *;  table([("live", "lively", -0.12, {"margin": .08}, ("camlead=0.1", "liveset=1"), 30)])
# A row is (name, motor feel, L, planner settings, other shotsim keys[, readings a second]).
import subprocess, os, json, hashlib, numpy as np
from concurrent.futures import ThreadPoolExecutor
from felt import felt

BIN = os.environ.get('SHOTSIM', './shotsim')
_c = json.load(open(os.environ.get('SHOT_SETS', 'sets.json')))
SETS = {k: tuple(v) for k, v in _c['sets'].items()}
TUNE, HELD, WK = tuple(_c.get('tune', ())), tuple(_c.get('held', ())), _c.get('weight', {})
BHS = {k: float(np.median(np.genfromtxt(v[0], delimiter=',', skip_header=1)[:, 3])) for k, v in SETS.items()}
COLS = ('off', 'big', 'un', 'push', 'hard', 'nb', 'r8', 'calm')
os.makedirs('sw', exist_ok=True)


def shot(key, feel='lively', L=1.0, par={}, stress=(), seed=1, fps=17):
    """one run: rows of rec, t, him, motor, picture, offset (60 a second); width; his height; shotsim's own numbers"""
    f0, W = SETS[key]
    fn = 'sw/s-%s.bin' % hashlib.md5(repr((key, feel, L, sorted(par.items()), stress, seed, fps, os.getpid())).encode()).hexdigest()[:12]
    a = [BIN, f0, str(W), feel, fn, 'noise=0.003', 'wifi=0.11', 'delay_error=-0.02', 'seed=%d' % seed, 'fps=%d' % fps, 'L=%g' % L]
    a += ['p.%s=%g' % k for k in par.items()] + list(stress)
    r = subprocess.run(a, stdout=subprocess.PIPE, text=True)
    if r.returncode:
        raise SystemExit(r.stdout + ' '.join(a))
    D = np.fromfile(fn, np.float32).reshape(-1, 6).astype(float)
    os.remove(fn)
    return D, W, BHS[key], dict(zip(r.stdout.split()[::2], map(float, r.stdout.split()[1::2])))


def motor(D): return D[::2][:, [0, 1, 2, 3, 3]]
def pic(D): return D[::2][:, [0, 1, 2, 4, 4]]


def fair(P, W, BH):
    """felt.py's two timing-sensitive numbers, split.
    calm_i: the part of calm while he has been standing and goes on standing for 0.7 s either side
    un_f: late travel, taking as his own speed the most he does within 0.4 s either side"""
    S = dict(ci=0., st=0., unf=0., T=0.)
    for r in np.unique(P[:, 0]):
        d = P[P[:, 0] == r]
        if len(d) < 90:
            continue
        t, s, c = d[:, 1], d[:, 2], d[:, 3]
        dt = np.median(np.diff(t))
        sm = lambda x, n: np.convolve(np.pad(x, n // 2, 'edge'), np.ones(n) / n, 'valid')
        n = int(round(.2 / dt)) // 2 * 2 + 1
        v = sm(np.gradient(c, t), n) / W
        vs = sm(np.gradient(s, t), 2 * n + 1) / W
        st = np.abs(sm(np.gradient(s, t), n)) < .08 * BH
        k = int(round(.7 / dt))
        near = np.convolve((~st).astype(float), np.ones(2 * k + 1), 'same') > 0
        S['ci'] += (st & ~near & (np.abs(np.gradient(c, t)) > .02 * BH)).sum() * dt
        S['st'] += st.sum() * dt
        k4 = int(round(.4 / dt))
        vp = np.max(np.lib.stride_tricks.sliding_window_view(np.pad(np.sign(v) * vs, k4, 'edge'), 2 * k4 + 1), axis=1)
        unf = np.maximum(0, np.abs(v) - np.maximum(.025, 1.1 * vp))
        unf[np.abs(v) < .025] = 0
        S['unf'] += unf.sum() * dt
        S['T'] += (t[-1] - t[0]) / 60
    return dict(calm_i=100 * S['ci'] / max(1, S['st']), un_f=100 * S['unf'] / S['T'])


def pool(L):
    ks = set().union(*[set(f) for f, _ in L])
    return {k: np.average([f[k] for f, _ in L], weights=[w for _, w in L]) for k in ks if all(k in f for f, _ in L)}


def one(a):
    key, feel, L, par, stress, fps = a
    D, W, BH, st = shot(key, feel, L, par, stress, fps=fps)
    fm, fp = felt(motor(D), W, BH), felt(pic(D), W, BH)
    fm.update(fair(motor(D), W, BH))
    fp.update(fair(pic(D), W, BH))
    fp.update(st)
    return fm, fp


HEAD = '%-44s |  off >12%% |   un | push hard |   nb |   r8 |  calm' % ''
def line(n, f, more=()):
    return '%-44s | %4.1f %4.1f | %4.0f | %4.1f %4.1f | %4.1f | %4.1f | %5.1f' % ((n,) + tuple(f[c] for c in COLS)) + ''.join(' %s %.3g' % (m, f[m]) for m in more if m in f)


def table(R, keys=None, more=('calm_i', 'un_f'), show_motor=True, per_key=False, workers=4):
    keys = keys or HELD
    R = [r if len(r) > 5 else tuple(r) + (17,) for r in R]
    J = [(j, k) for j in range(len(R)) for k in keys]
    with ThreadPoolExecutor(workers) as ex:
        O = dict(zip(J, ex.map(one, [(k,) + tuple(R[j][1:6]) for j, k in J])))
    print(HEAD)
    out = []
    for j, r in enumerate(R):
        fm = pool([(O[j, k][0], WK.get(k, 1.)) for k in keys])
        fp = pool([(O[j, k][1], WK.get(k, 1.)) for k in keys])
        if show_motor:
            print(line(r[0] + ' [motor]', fm, ('calm_i', 'un_f')))
        print(line(r[0], fp, more), flush=True)
        if per_key:
            for k in keys:
                print(line('    %s' % k, O[j, k][1], more))
        out.append((r[0], fm, fp, {k: O[j, k] for k in keys}))
    return out
