# The plugin's loop on recorded movement (looprec.cpp): the camera alone, the live crop, and the crop with the motor
# following the picture, with the measures of centring.py.
#   python3 loop.py <stage.csv> <outgoing width, degrees> [body height, degrees]
import sys, os, subprocess, shutil, glob, numpy as np
from centring import measure, row, HEAD

HERE = os.path.dirname(os.path.abspath(__file__))


def run(csv, W, body, led):
    fn = 'loop-%d-%d.bin' % (os.getpid(), led)
    subprocess.run([os.path.join(HERE, 'looprec'), csv, str(W), fn, 'led=%d' % led], stdout=subprocess.DEVNULL)
    D = np.fromfile(fn, np.float32).reshape(-1, 6).astype(float)[::2]
    os.remove(fn)
    for d in glob.glob(fn + '.d*'):
        shutil.rmtree(d, ignore_errors=True)
    st = {'W%d' % i: W for i in range(int(D[:, 0].max()) + 1)}
    st['body'] = body
    return D, st


if __name__ == '__main__':
    csv, W = sys.argv[1], float(sys.argv[2])
    body = float(sys.argv[3]) if len(sys.argv) > 3 else 8.0
    print(HEAD)
    D, st = run(csv, W, body, 0)
    print(row('the camera alone (the law)', measure(D, st, 3)))
    print(row('the live crop', measure(D, st)), flush=True)
    D, st = run(csv, W, body, 1)
    print(row('the motor follows the picture', measure(D, st)))
