# Where is the person in the picture, and does the crop use its room?  The planner on a real service log (replay.cpp),
# one row per candidate of candidates.json, beside the camera alone.
#   python3 centring.py service.csv [news=-0.07] [name ...]        (no names: every candidate)
# Columns: off = mean distance from the middle, % of the width; >12 % = share of the time further off; walking = off
# while they go faster than 5 % of the width a second; after a stop = off 1.5 s after they have stopped, if they still
# stand; lag all / small and the rest as lag.py; begun after = s from the start of a move from standing until the picture
# moves (median); room = what the crop takes of the motor's error where the motor leaves them 8 to 12 % / over 12 % off.
import sys, os, json, subprocess, numpy as np
from felt import felt
from lag import score2, pool2

HERE = os.path.dirname(os.path.abspath(__file__))


def replay(csv, args):
    fn = 'centring-%d.bin' % os.getpid()
    r = subprocess.run([os.path.join(HERE, 'replay'), csv, fn] + list(args), stdout=subprocess.PIPE, text=True)
    st = dict(zip(r.stdout.split()[::2], map(float, r.stdout.split()[1::2])))
    D = np.fromfile(fn, np.float32).reshape(-1, 6).astype(float)[::2]
    os.remove(fn)
    return D, st


def smooth(x, n=11):
    k = np.hanning(n)[1:-1]
    k /= k.sum()
    return np.convolve(np.pad(x, (n - 2) // 2, 'edge'), k, 'valid')


def measure(D, st, col=4):
    off, walk, take, Lf, L2, begun, after = [], [], {0: [], 1: []}, [], [], [], []
    for s in np.unique(D[:, 0]):
        d = D[D[:, 0] == s]
        W = st['W%d' % int(s)]
        if len(d) < 150:
            continue
        him, cam, pic = d[:, 2], d[:, 3], d[:, col]
        em, ep = (him - cam) / W, (him - pic) / W
        vp = smooth(np.gradient(smooth(him)) * 30 / W)
        v = np.gradient(smooth(pic)) * 30 / W
        off.append(abs(ep))
        walk.append(abs(ep)[abs(vp) >= .05])
        tk = (pic - cam) / W * np.sign(em)
        take[0].append(tk[(abs(em) >= .08) & (abs(em) < .12)])
        take[1].append(tk[abs(em) >= .12])
        Lf.append((felt(d[:, [0, 1, 2, col, col]], W, st['body']), len(d)))
        L2.append((score2(d[:, [0, 1, 2, col]], W), len(d)))
        # their moves from standing that take them 5 % of the width or more
        n, i = len(d), 15
        while i < n - 90:
            if abs(vp[i]) > .04 and np.all(abs(vp[i - 15:i - 1]) < .025):
                sg, j = np.sign(vp[i]), i
                while j < n - 1 and sg * vp[j] > .02:
                    j += 1
                if abs(him[j] - him[i]) / W >= .05:
                    a = max(0, i - 9)
                    q = np.flatnonzero(sg * v[a:min(n, i + 60)] > .015)
                    begun.append((q[0] + a - i) / 30 if len(q) else 2.0)
                    if j + 45 < n and np.all(abs(vp[j:j + 45]) < .03):
                        after.append(abs(him[j + 45] - pic[j + 45]) / W)
                i = j + 1
            else:
                i += 1
    o = np.concatenate(off)
    f = {k: np.average([x[k] for x, _ in Lf], weights=[w for _, w in Lf]) for k in Lf[0][0]}
    g = pool2(L2)
    cat = lambda L: np.concatenate(L) if sum(len(x) for x in L) else np.zeros(1)
    return dict(off=100 * o.mean(), o12=100 * (o > .12).mean(), walk=100 * cat(walk).mean(), after=100 * np.mean(after) if after else 0.,
                begun=np.median(begun) if begun else 0., t8=100 * cat(take[0]).mean(), t12=100 * cat(take[1]).mean(), f=f, g=g)


HEAD = '| | off | >12 % | walking | after a stop | lag all / small | begun after | hard | standing | moves | push | back | room 8-12 / 12+ |'


def row(n, r):
    g, f = r['g'], r['f']
    return '| %s | %.2f | %.1f | %.1f | %.1f | %.2f / %.2f | %.2f | %.1f = %.1f + %.1f + %.1f | %.0f %%, %.2f / %.2f | %.0f | %.1f | %.1f | %.1f / %.1f |' % (
        n, r['off'], r['o12'], r['walk'], r['after'], g['lag'], g['lag_s'], r['begun'], g['hard'], g['h_with'], g['h_ag'], g['h_st'],
        g['stmv'], g['drift'], g['drift90'], g['moves'], f['push'], f['nb'], r['t8'], r['t12'])


if __name__ == '__main__':
    csv = sys.argv[1]
    extra = [a for a in sys.argv[2:] if '=' in a]
    C = json.load(open(os.path.join(HERE, 'candidates.json')))
    names = [a for a in sys.argv[2:] if '=' not in a] or list(C)
    print(HEAD)
    for i, n in enumerate(names):
        D, st = replay(csv, ['liveset=1'] + ['p.%s=%g' % kv for kv in C[n].items()] + extra)
        if i == 0:
            print(row('the camera alone', measure(D, st, 3)))
        print(row(n, measure(D, st)), flush=True)
