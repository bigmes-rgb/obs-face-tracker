# What the hard pushes are (over 0.35 widths / s2): for each one on a real service log, what the person and the camera
# do at that moment and where the crop is.      python3 hard.py service.csv [key=value ...]
import sys, collections, numpy as np
from centring import replay, smooth

if __name__ == '__main__':
    D, st = replay(sys.argv[1], ['liveset=1'] + sys.argv[2:])
    c, T = collections.Counter(), len(D) / 30 / 60
    for s in np.unique(D[:, 0]):
        d = D[D[:, 0] == s]
        W = st['W%d' % int(s)]
        if len(d) < 90:
            continue
        him, cam, pic, o = d[:, 2], d[:, 3], d[:, 4], d[:, 5] / W
        v, vp = np.gradient(smooth(pic)) * 30 / W, smooth(np.gradient(smooth(him)) * 30 / W)
        a = np.gradient(smooth(v)) * 30
        for i in np.flatnonzero((abs(a)[1:] > .35) & (abs(a)[:-1] <= .35)) + 1:
            w = slice(max(0, i - 12), i + 13)
            if abs(o[max(0, i - 10):i + 10]).max() > .06:
                k = 'the crop is at its margin (over 6 % of the width out)'
            elif abs(np.diff(him[w])).max() / W > .012:
                k = 'their recorded place moves over 1.2 % of the width between two frames (36 % a second)'
            elif abs(np.diff(cam[w], 2)).max() * 900 / W > 1.0 and abs(o[i]) > .02:
                k = 'the camera jolts (over 1 width / s2) with the crop already out'
            elif a[i] * vp[i] > 0 and abs(vp[i]) > .08:
                k = 'with them: they are going that way faster than 8 % a second'
            elif abs(vp[i]) < .03:
                k = 'they stand'
            else:
                k = 'other'
            c[k] += 1
    print('%d hard pushes in %.1f minutes (%.1f a minute)' % (sum(c.values()), T, sum(c.values()) / T))
    for k, n in c.most_common():
        print('  %4d  %.1f a minute  %s' % (n, n / T, k))
