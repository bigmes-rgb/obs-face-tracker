# The made-up checks of tests/test-x70-shot.cpp as numbers, for a search: how far over its limit each check is.
# testlab is a copy of the test that takes the planner's settings from the environment (make-testlab.sh).
import subprocess, os, re


def checks(sets, mode=('live',), exe='./testlab', look=None):
    env = dict(os.environ, SHOT_SET=','.join('%s=%g' % kv for kv in sets.items()))
    if look is not None:
        env['SHOT_LOOK'] = '%g' % look
    r = subprocess.run([exe] + list(mode), env=env, stdout=subprocess.PIPE, text=True)
    out = []
    for l in r.stdout.split('\n'):
        if not l.startswith('#C '):
            continue
        head, what = l[3:].split(' | ', 1)
        ok, val, cond = head.split(' ', 2)
        ok, val = int(ok), float(val)
        m = re.match(r'\s*(<=|<|>)\s*([0-9.]+)', cond)
        over = 0.
        if not ok:
            if not m:
                over = 1.
            elif m.group(1) == '>':
                over = max(.02, float(m.group(2)) / max(val, 1e-9) - 1.)
            else:
                over = max(.02, val / float(m.group(2)) - 1.)
        out.append((what.strip(), val, cond, ok, over))
    return out


def penalty(sets, mode=('live',), cap=1.5, look=None):
    """sum over the checks of how far over the limit (as a share of it, at most 'cap' each); failed; all"""
    C = checks(sets, mode, look=look)
    return sum(min(cap, c[4]) for c in C), sum(1 for c in C if not c[3]), C


if __name__ == '__main__':
    import sys, json
    p, nf, C = penalty(json.loads(sys.argv[1]) if len(sys.argv) > 1 else {})
    for c in C:
        if not c[3]:
            print('FAIL %-70s %8.3f  %s' % (c[0][:70], c[1], c[2]))
    print('penalty %.2f, %d failed of %d' % (p, nf, len(C)))
