#!/usr/bin/env python3
# A TCP proxy between the camera link and the pretend head that imitates a Wi-Fi spell on the reply direction.
#   lag-proxy.py LISTEN_PORT HEAD_PORT --drop START:SECONDS --lag START:SECONDS:MS [--jitter MS] [--hold T1,T2,..:MS,MS,..]
# Times are seconds from the first connection. During --drop every reply is thrown away (TCP itself would keep them,
# but the effect on the link is the same: no answer within 700 ms, so it gives up and connects again). During --lag each
# reply is held MS ms (+ up to --jitter), in order: late replies then answer the wrong question. With --hold, at each
# time Ti the replies stop for MSi ms and then come all at once, in order: what TCP does when one packet from the head
# is lost and the head sends it again a second later (requests still reach the head meanwhile).
import argparse, random, socket, threading, time
ap = argparse.ArgumentParser()
ap.add_argument('listen', type=int); ap.add_argument('head', type=int)
ap.add_argument('--drop', default=''); ap.add_argument('--lag', default=''); ap.add_argument('--jitter', type=float, default=0.0)
ap.add_argument('--hold', default='')
a = ap.parse_args()
drop = [float(x) for x in a.drop.split(':')] if a.drop else None
lag = [float(x) for x in a.lag.split(':')] if a.lag else None
holds = list(zip(*[[float(x) for x in part.split(',')] for part in a.hold.split(':')])) if a.hold else []
t_first = [None]
def t(): return -1 if t_first[0] is None else time.monotonic() - t_first[0]
def dropping(): return drop is not None and drop[0] <= t() < drop[0] + drop[1]
def lag_s():
    for start, ms in holds:
        if start <= t() < start + ms / 1000.0: return start + ms / 1000.0 - t()
    if lag is None or not (lag[0] <= t() < lag[0] + lag[1]): return 0.0
    return lag[2] / 1000.0 + random.uniform(0, a.jitter / 1000.0)
def up(c, h):
    try:
        while True:
            d = c.recv(4096)
            if not d: break
            h.sendall(d)
    except OSError: pass
    for s in (c, h):
        try: s.close()
        except OSError: pass
def down(h, c):
    q = []; cv = threading.Condition(); done = [False]
    def sender():
        while True:
            with cv:
                while not q and not done[0]: cv.wait()
                if not q: return
                due, d = q[0]
                now = time.monotonic()
                if due > now: cv.wait(due - now); continue
                q.pop(0)
            try: c.sendall(d)
            except OSError: return
    threading.Thread(target=sender, daemon=True).start()
    try:
        while True:
            d = h.recv(4096)
            if not d: break
            if dropping(): continue
            with cv:
                due = time.monotonic() + lag_s()
                if q and due < q[-1][0]: due = q[-1][0]
                q.append((due, d)); cv.notify()
    except OSError: pass
    with cv: done[0] = True; cv.notify()
srv = socket.socket(); srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(('127.0.0.1', a.listen)); srv.listen(4)
n = 0
while True:
    c, _ = srv.accept(); n += 1
    if t_first[0] is None: t_first[0] = time.monotonic()
    print('%.3f proxy: connection %d' % (t(), n), flush=True)
    h = socket.create_connection(('127.0.0.1', a.head))
    for s in (c, h): s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    threading.Thread(target=up, args=(c, h), daemon=True).start()
    threading.Thread(target=down, args=(h, c), daemon=True).start()
