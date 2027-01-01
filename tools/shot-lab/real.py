# The planner on the tracker's own log of a real service (replay.cpp): what a viewer notices, for the camera alone as it
# moved that day and for the picture the planner would have made.
#   python3 real.py service.csv [key=value ...]     e.g.  liveset=1   |   liveset=1 hold=0.5   |   hold=2.12
import sys, subprocess, numpy as np
from felt import felt

COLS = ('off', 'big', 'un', 'push', 'hard', 'nb', 'r8', 'calm')


def run(csv, args):
    r = subprocess.run(['./replay', csv, 'real.bin'] + list(args), stdout=subprocess.PIPE, text=True)
    st = dict(zip(r.stdout.split()[::2], map(float, r.stdout.split()[1::2])))
    D = np.fromfile('real.bin', np.float32).reshape(-1, 6).astype(float)[::2]
    return felt(D[:, [0, 1, 2, 4, 4]], st['W'], st['body']), felt(D[:, [0, 1, 2, 3, 3]], st['W'], st['body']), st


if __name__ == '__main__':
    fp, fm, st = run(sys.argv[1], sys.argv[2:])
    print('%-22s' % '', ' '.join('%6s' % c for c in COLS))
    print('%-22s' % 'the camera alone', ' '.join('%6.1f' % fm[c] for c in COLS))
    print('%-22s' % 'with the planner', ' '.join('%6.1f' % fp[c] for c in COLS), '  over_margin %.4f' % st['over_margin'])
