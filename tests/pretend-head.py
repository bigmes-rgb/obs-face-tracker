#!/usr/bin/env python3
# A pretend X70 head for testing the plugin's camera link without hardware. It speaks VISCA over TCP the way the head
# firmware (x70-head, x70_head.ino: viscaHandle) does, moves its two axes with the same S-curve profile
# (x70_motion_profile.h), answers the protocol-2 angle report with its own millisecond clock (deliberately offset from
# the PC's), and can delay its replies to imitate Wi-Fi.
#   python3 tests/pretend-head.py --port 5678 [--legacy] [--delay-ms 3-15] [--blocked] [--late N] [--outage S:D] [--refuse S:D]
import argparse, math, random, socket, struct, sys, threading, time

ap = argparse.ArgumentParser()
ap.add_argument('--port', type=int, default=5678)
ap.add_argument('--legacy', action='store_true', help='an older head: does not know protocol 2')
ap.add_argument('--no-proto-first', action='store_true',
                help='no answer to the protocol question on the first connection (lost on a slow Wi-Fi spell)')
ap.add_argument('--delay-ms', default='2-12', help='reply delay range, like Wi-Fi')
ap.add_argument('--blocked', action='store_true', help='tracking blocked on the head (state 1)')
ap.add_argument('--log', default='', help='file to log received commands')
ap.add_argument('--late', type=int, default=0,
                help='answer N angle-report requests (from the 40th) 0.9 s late, after the plugin has stopped waiting '
                     '(a Wi-Fi stall; on the church PC a few of these put the link out of step for hours)')
ap.add_argument('--outage', default='',
                help='S:D - from S seconds after the first connection, answer nothing for D seconds (a Wi-Fi drop): '
                     'every request, also the version question on a new connection, goes unanswered')
ap.add_argument('--refuse', default='',
                help='S:D - from S seconds after the first connection, take no new connection for D seconds (the '
                     'head busy with the one it has, or Wi-Fi too slow to connect); the connection it has stays open')
ap.add_argument('--udp-port', type=int, default=0, help='also answer VISCA over IP (UDP) here, as the head does on 52381')
args = ap.parse_args()
outage = [float(v) for v in args.outage.split(':')] if args.outage else None
refuse = [float(v) for v in args.refuse.split(':')] if args.refuse else None
first_conn = [None]
conn_count = [0]  # connections taken so far
def in_window(w):
    if not w or first_conn[0] is None: return False
    t = time.monotonic() - first_conn[0]
    return w[0] <= t < w[0] + w[1]
def in_outage(): return in_window(outage)
dlo, dhi = [float(v) for v in args.delay_ms.split('-')]

t0 = time.monotonic()
CLOCK_OFFSET_MS = 7_654_321   # the head's millis() is not the PC's clock
def millis(): return int((time.monotonic() - t0) * 1000) + CLOCK_OFFSET_MS

class Profile:  # port of x70_motion_profile.h profile_step
    def __init__(s): s.v = 0.0; s.a = 0.0
    def step(s, vt, acc, dec, jerk, dt):
        dv = vt - s.v; sg = 1.0 if dv >= 0 else -1.0
        speeding_up = abs(vt) > abs(s.v) and vt * s.v >= 0
        amax = acc if speeding_up else dec
        a = s.a
        ease = a * a / (2 * jerk) * (1.0 if a * sg > 0 else -1.0)
        left = abs(dv) - 0.5 * abs(a) * dt - ease
        an = a + sg * jerk * dt if (a * sg <= 0 or left > 0) else a - sg * jerk * dt
        an = max(-amax, min(amax, an))
        cap = math.sqrt(2 * jerk * abs(dv))
        if an * sg > cap: an = sg * max(cap, abs(a) - jerk * dt)
        vn = s.v + 0.5 * (a + an) * dt
        if (dv >= 0 and vn >= vt) or (dv <= 0 and vn <= vt): vn = vt; an = 0.0
        s.v = vn; s.a = an

lock = threading.Lock()
state = dict(pan=0.0, tilt=0.0, want_p=0.0, want_t=0.0, acc=8.0, dec=14.0, jerk=60.0, last_cmd=0.0, n_v2=0,
             n_report=0, profile_msgs=0, fine=False)
TRACK_SCALE = 0.2  # the older law's exact speeds (06 7E) are speed-table units; the head turns them into deg/s
prof = [Profile(), Profile()]
log = open(args.log, 'w') if args.log else None

def motion():
    last = time.monotonic()
    while True:
        time.sleep(0.01)
        now = time.monotonic(); dt = now - last; last = now
        with lock:
            # deadman: protocol-2 speeds stop 0.6 s after the last command, the older law's exact speeds after 3 s
            # (the head's VISCA_DEADMAN_MS), so a link that keeps repeating a speed keeps the camera turning
            if now - state['last_cmd'] > (3.0 if state['fine'] else 0.6): state['want_p'] = state['want_t'] = 0.0
            if args.blocked: state['want_p'] = state['want_t'] = 0.0
            prof[0].step(state['want_p'], state['acc'], state['dec'], state['jerk'], dt)
            prof[1].step(state['want_t'], state['acc'], state['dec'], state['jerk'], dt)
            state['pan'] += prof[0].v * dt; state['tilt'] += prof[1].v * dt
threading.Thread(target=motion, daemon=True).start()

def nib(v, halves):  # value as half-bytes, most significant first
    return bytes(((v >> (4 * (halves - 1 - i))) & 15) for i in range(halves))
def unnib(b):
    v = 0
    for x in b: v = (v << 4) | (x & 15)
    return v
def s16(v): return v - 65536 if v >= 32768 else v

def report():
    with lock:
        st = 1 if args.blocked else 0
        a_p = int(round(state['pan'] * 1000)) & 0xFFFFFFFF; a_t = int(round(state['tilt'] * 1000)) & 0xFFFFFFFF
        v_p = int(round(prof[0].v * 100)) & 0xFFFF; v_t = int(round(prof[1].v * 100)) & 0xFFFF
        state['n_report'] += 1
    flags = 1 | 2 | (0 if args.blocked else 4) | 8
    return bytes([0x90, 0x50]) + nib(a_p, 8) + nib(a_t, 8) + nib(v_p, 4) + nib(v_t, 4) + bytes([st, st]) + \
        nib(millis() & 0xFFFFFFFF, 8) + bytes([flags, 0xFF])

def speeds(q):
    pv = s16(unnib(q[0:4])); tv = s16(unnib(q[4:8]))
    with lock:
        state['want_p'] = pv * 0.01; state['want_t'] = tv * 0.01; state['last_cmd'] = time.monotonic(); state['n_v2'] += 1
        state['fine'] = False
    if log: log.write('%.4f speeds %.2f %.2f\n' % (time.monotonic() - t0, pv * 0.01, tv * 0.01)); log.flush()

def fine(q):  # the older law's exact speeds, 8x 01 06 7E pppp tttt FF: hundredths of a table unit, tilt + = down
    pv = s16(unnib(q[0:4])); tv = s16(unnib(q[4:8]))
    with lock:
        state['want_p'] = pv * 0.01 * TRACK_SCALE; state['want_t'] = -tv * 0.01 * TRACK_SCALE
        state['last_cmd'] = time.monotonic(); state['fine'] = True
    if log: log.write('%.4f fine %.2f %.2f\n' % (time.monotonic() - t0, pv * 0.01, tv * 0.01)); log.flush()

DONE = bytes([0x90, 0x41, 0xFF, 0x90, 0x51, 0xFF])
def handle(p):
    n = len(p)
    if n < 3 or p[-1] != 0xFF: return b''
    if p[1] == 0x09:
        if n >= 5 and p[2] == 0x00 and p[3] == 0x02: return bytes([0x90, 0x50, 0x00, 0x01, 0x58, 0x70, 0x02, 0x00, 0x02, 0xFF])
        if n >= 5 and p[2] == 0x7E and p[3] == 0x00 and args.no_proto_first and conn_count[0] <= 1: return b''
        if n >= 5 and p[2] == 0x7E and p[3] == 0x00 and not args.legacy: return bytes([0x90, 0x50, 0x02, 0xFF])
        if n >= 5 and p[2] == 0x7E and p[3] == 0x01: st = 1 if args.blocked else 0; return bytes([0x90, 0x50, st, st, 0xFF])
        if not args.legacy and n >= 13 and p[2] == 0x7E and p[3] == 0x03: speeds(p[4:12])
        if not args.legacy and n >= 5 and p[2] == 0x7E and (p[3] == 0x02 or (p[3] == 0x03 and n >= 13)): return report()
        return bytes([0x90, 0x60, 0x02, 0xFF])
    if p[1] == 0x01:
        if not args.legacy and n >= 13 and p[2] == 0x06 and p[3] == 0x7F: speeds(p[4:12])
        elif n >= 13 and p[2] == 0x06 and p[3] == 0x7E: fine(p[4:12])  # older heads know it too
        elif not args.legacy and n >= 17 and p[2] == 0x7E and p[3] == 0x03:
            a = s16(unnib(p[4:8])) * 0.1; d = s16(unnib(p[8:12])) * 0.1; j = unnib(p[12:16])
            with lock:
                state['acc'] = min(200, max(0.5, a)); state['dec'] = min(300, max(0.5, d)); state['jerk'] = min(3000, max(5, j))
                state['profile_msgs'] += 1
            if log: log.write('%.4f profile %.1f %.1f %.0f\n' % (time.monotonic() - t0, a, d, j)); log.flush()
        elif not args.legacy and n >= 24 and p[2] == 0x7E and p[3] == 0x04:
            # what the tracker is doing (for the phone pages): id, level, direction, countdown, progress, ...
            st = [unnib(p[4:6]), unnib(p[6:7]), unnib(p[7:8]), unnib(p[8:10]), unnib(p[10:12]), unnib(p[12:14]),
                  unnib(p[14:15]), unnib(p[15:18]), unnib(p[18:21]), unnib(p[21:23])]
            with lock:
                state['trk'] = st
                state['trk_msgs'] = state.get('trk_msgs', 0) + 1
            if log: log.write('%.4f trkstatus %s\n' % (time.monotonic() - t0, ' '.join(str(v) for v in st))); log.flush()
        return DONE
    return bytes([0x90, 0x50, 0xFF])

def serve(conn):
    buf = b''
    while True:
        try: d = conn.recv(256)
        except OSError: return
        if not d: return
        buf += d
        while 0xFF in buf:
            i = buf.index(0xFF); pkt = buf[:i + 1]; buf = buf[i + 1:]
            if in_outage():
                if log: log.write('%.4f outage: not answered\n' % (time.monotonic() - t0)); log.flush()
                continue
            r = handle(pkt)
            if r:
                time.sleep(random.uniform(dlo, dhi) / 1000.0)
                with lock:
                    nrep = state['n_report']
                if args.late and len(r) > 20 and 40 <= nrep < 40 + args.late:
                    time.sleep(0.9)
                try: conn.sendall(r)
                except OSError: return

def listen():
    s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(('127.0.0.1', args.port)); s.listen(2); s.settimeout(0.1)
    return s
srv = listen()
def udp(u):  # an 8-byte header (type, length, the sender's number) and the message; one datagram back per answer
    while True:
        pk, who = u.recvfrom(64)
        if len(pk) < 9 or len(pk) > 40 or in_outage(): continue
        r = handle(pk[8:])
        time.sleep(random.uniform(dlo, dhi) / 1000.0)
        while r:
            i = r.index(0xFF); one = r[:i + 1]; r = r[i + 1:]
            u.sendto(bytes([0x01, 0x11, 0, len(one)]) + pk[4:8] + one, who)
if args.udp_port:
    us = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    # (bound here, not in the thread: the head's port is in the range Windows hands out to anybody, or keeps for itself)
    try: us.bind(('127.0.0.1', args.udp_port))
    except OSError as e: print('UDP port %d is not to be had: %s' % (args.udp_port, e), flush=True); sys.exit(3)
    threading.Thread(target=udp, args=(us,), daemon=True).start()
print('pretend head on port %d (%s)' % (args.port, 'legacy' if args.legacy else 'protocol 2'), flush=True)
def status():
    while True:
        time.sleep(1.0)
        with lock:
            if log: log.write('%.4f status pan %.3f tilt %.3f v2 %d reports %d profiles %d\n' % (time.monotonic() - t0, state['pan'], state['tilt'], state['n_v2'], state['n_report'], state['profile_msgs'])); log.flush()
threading.Thread(target=status, daemon=True).start()
while True:
    # --refuse: the listening socket is closed, so a new connection is refused; the open one carries on
    if in_window(refuse):
        if srv is not None:
            srv.close(); srv = None
            if log: log.write('%.4f refusing new connections\n' % (time.monotonic() - t0)); log.flush()
        time.sleep(0.05); continue
    if srv is None:
        srv = listen()
        if log: log.write('%.4f taking new connections again\n' % (time.monotonic() - t0)); log.flush()
    try: c, _ = srv.accept()
    except socket.timeout: continue
    c.settimeout(None); c.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    if first_conn[0] is None: first_conn[0] = time.monotonic()
    conn_count[0] += 1
    threading.Thread(target=serve, args=(c,), daemon=True).start()
