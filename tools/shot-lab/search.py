# Search of the planner's settings on the tuning recordings, with the made-up checks as conditions.
#   python3 search.py <tag> <hold s> <seed> <weight of the checks> <off> <big> <un> <push> <nb> <calm> [start.json]
# The six numbers are what is wanted on the tuning recordings (felt.py's measures); a result over its wanted value
# costs the square of how far over, and each made-up check over its limit costs in proportion (checks.py).
# Every candidate is written to sw/<tag>.log; the best and the mean of the search are printed at the end.
# hold 0: the stream is not held back (the news of him is 0.12 s old when the picture goes out).
import sys, json, numpy as np
from concurrent.futures import ThreadPoolExecutor
from lab import *
import checks

EX = ThreadPoolExecutor(4)


def cma(f, x0, lo, hi, sig=.2, lam=16, iters=25, seed=0):
    """a plain covariance-matrix evolution strategy on the unit box; f takes a list of settings and returns their costs"""
    rng = np.random.default_rng(seed)
    names = list(x0)
    n = len(names)
    lo = np.array([lo[k] for k in names])
    hi = np.array([hi[k] for k in names])
    m = (np.array([x0[k] for k in names]) - lo) / (hi - lo)
    C, pc, ps = np.eye(n), np.zeros(n), np.zeros(n)
    mu = lam // 2
    w = np.log(mu + .5) - np.log(np.arange(1, mu + 1))
    w /= w.sum()
    me = 1 / (w ** 2).sum()
    cc, cs = 4 / (n + 4), (me + 2) / (n + me + 3)
    c1 = 2 / ((n + 1.3) ** 2 + me)
    cm = min(1 - c1, 2 * (me - 2 + 1 / me) / ((n + 2) ** 2 + me))
    ds, ch = 1 + cs, np.sqrt(n) * (1 - 1 / (4 * n) + 1 / (21 * n * n))
    best = (1e9, None)
    dec = lambda z: dict(zip(names, (lo + np.clip(z, 0, 1) * (hi - lo)).tolist()))
    for it in range(iters):
        ew, V = np.linalg.eigh(C)
        A = V * np.sqrt(np.maximum(ew, 1e-12))
        Y = rng.normal(size=(lam, n)) @ A.T
        X = m + sig * Y
        F = np.array(f([dec(x) for x in X])) + 10 * ((X - np.clip(X, 0, 1)) ** 2).sum(1)
        o = np.argsort(F)
        if F[o[0]] < best[0]:
            best = (F[o[0]], dec(X[o[0]]))
            print('  %d %.3f' % (it, best[0]), flush=True)
        y = (w[:, None] * Y[o[:mu]]).sum(0)
        m = m + sig * y
        ps = (1 - cs) * ps + np.sqrt(cs * (2 - cs) * me) * (V @ (V.T @ y / np.sqrt(np.maximum(ew, 1e-12))))
        sig *= np.exp(cs / ds * (np.linalg.norm(ps) / ch - 1))
        h = np.linalg.norm(ps) / np.sqrt(1 - (1 - cs) ** (2 * (it + 1))) < (1.4 + 2 / (n + 1)) * ch
        pc = (1 - cc) * pc + h * np.sqrt(cc * (2 - cc) * me) * y
        C = (1 - c1 - cm) * C + c1 * np.outer(pc, pc) + cm * (w[:, None] * Y[o[:mu]]).T @ Y[o[:mu]]
    return best[0], best[1], dec(m)


def J(f, tgt, lin=.15, quad=3.):
    j = 0.
    for k, t in tgt.items():
        r = f[k] / t
        j += lin * r + quad * max(0., r - 1.) ** 2
    return j + quad * max(0., f['r8'] - .3) ** 2


def evalp(P, base, L, stress, fps, keys):
    jobs = [(i, k) for i in range(len(P)) for k in keys]
    def one(q):
        i, k = q
        D, W, BH, st = shot(k, 'lively', L, dict(base, **P[i]), stress, fps=fps)
        return felt(pic(D), W, BH)
    R = dict(zip(jobs, EX.map(one, jobs)))
    return [pool([(R[i, k], WK.get(k, 1.)) for k in keys]) for i in range(len(P))]


if __name__ == '__main__':
    tag, hold, seed, lam_pen = sys.argv[1], float(sys.argv[2]), int(sys.argv[3]), float(sys.argv[4])
    tg = dict(off=float(sys.argv[5]), big=float(sys.argv[6]), un=float(sys.argv[7]), push=float(sys.argv[8]), hard=.4,
              nb=float(sys.argv[9]), calm=float(sys.argv[10]))
    x0 = dict(slack=.045, centre=.5, still_price=.25, ride_price=.002, stand=.07, ride=.2, creep=.004, push=.02, push_l1=.004,
              hard_price=.25, jerk=.0002, jerk_l1=.0001, smooth=.08, speed_span=.15, tail_fade=.3, tail_weight=1.2, span=1.8)
    lo = dict(slack=.01, centre=.0, still_price=.0, ride_price=.0, stand=.0, ride=.0, creep=.001, push=.002, push_l1=.0,
              hard_price=.0, jerk=.00005, jerk_l1=.0, smooth=.05, speed_span=.08, tail_fade=.02, tail_weight=.1, span=.8)
    hi = dict(slack=.08, centre=1.5, still_price=.6, ride_price=.08, stand=.15, ride=1.3, creep=.0045, push=.15, push_l1=.03,
              hard_price=.8, jerk=.004, jerk_l1=.004, smooth=.35, speed_span=.5, tail_fade=1.0, tail_weight=3., span=2.4)
    if len(sys.argv) > 11:
        x0.update({k: v for k, v in json.load(open(sys.argv[11])).items() if k in x0})
    L, stress = hold - 0.12, ('camlead=%g' % (0.1 + hold),)
    fixed = {'cam_guess': .5, 'margin_plan': .7, 'lost_pull': .5}
    base = dict(fixed, margin=.08, step_ms=50)  # the search plans in the cheaper steps; the checks run in the finer ones
    log = open('sw/%s.log' % tag, 'a')

    def f(P):
        F = evalp(P, base, L, stress, 30, TUNE)
        pens = list(EX.map(lambda p: checks.penalty(dict(p, step_ms=25, **fixed), look=L)[:2], P))
        js = [J(x, tg) + lam_pen * pe[0] for x, pe in zip(F, pens)]
        for p, x, j, pe in zip(P, F, js, pens):
            log.write(json.dumps(dict(p=p, f={k: x[k] for k in COLS}, j=j, pen=pe[0], nfail=pe[1])) + '\n')
        log.flush()
        return js

    b = cma(f, x0, lo, hi, sig=.18, lam=16, iters=32, seed=seed)
    print('best %.3f' % b[0])
    print(json.dumps(b[1]))
    print('mean', json.dumps(b[2]))
