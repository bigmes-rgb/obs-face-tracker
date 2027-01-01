# The planner on the tracker's own log of a real service (replay.cpp): what a viewer notices, for the camera alone as it
# moved that day and for the picture the planner would have made. Every stretch is measured with its own width.
#   python3 real.py service.csv [key=value ...]     e.g.  liveset=1   |   liveset=1 news=-0.07   |   hold=2.12
#   ... path=crop.csv also writes the crop's path (time and offset of every outgoing frame) for a before/after clip
#   ... set=<name> takes a candidate's settings from candidates.json on top of the live preset: "with-them" is the
#   preset itself, "waits" the earlier live settings (the picture waits until they have left the still zone)
import sys, subprocess, json, os, numpy as np
from felt import felt
from lag import score2, line2, HEAD2, pool2


def run(csv, args):
    a2 = []
    for a in args:  # set=<name>: a candidate's settings
        if a.startswith('set='):
            C = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'candidates.json')))
            a2 += ['liveset=1'] + ['p.%s=%g' % kv for kv in C[a[4:]].items()]
        else:
            a2.append(a)
    args = a2
    r = subprocess.run(['./replay', csv, 'real.bin'] + list(args), stdout=subprocess.PIPE, text=True)
    st = dict(zip(r.stdout.split()[::2], map(float, r.stdout.split()[1::2])))
    return np.fromfile('real.bin', np.float32).reshape(-1, 6).astype(float)[::2], st


def measure(D, st, col):
    Lf, L2 = [], []
    for s in np.unique(D[:, 0]):
        d = D[D[:, 0] == s]
        W = st['W%d' % int(s)]
        Lf.append((felt(d[:, [0, 1, 2, col, col]], W, st['body']), len(d)))
        L2.append((score2(d[:, [0, 1, 2, col]], W), len(d)))
    f = {k: np.average([x[k] for x, _ in Lf], weights=[w for _, w in Lf]) for k in Lf[0][0]}
    return f, pool2(L2)


def show(name, fg):
    f, g = fg
    print(line2(name, g), '|| push %.1f  out-and-back %.1f  calm %.1f  r8 %.1f' % (f['push'], f['nb'], f['calm'], f['r8']))


if __name__ == '__main__':
    D, st = run(sys.argv[1], sys.argv[2:])
    print(HEAD2)
    show('the camera alone', measure(D, st, 3))
    show('with the planner', measure(D, st, 4))
    print('over_margin %.4f' % st['over_margin'])
