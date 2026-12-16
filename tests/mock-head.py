#!/usr/bin/env python3
"""A stand-in for the X70 head's web interface (x70_head.ino), for tests and screenshots without the hardware.

Answers the same requests with the same status JSON as the real head: /s, /set, /p, /lim, /zero, /j, /go, /en, /trk,
/stop, /fw, /fwgo, /boxflip, /log, /diag and POST /wifisave. The motors are simulated: the stick turns the axes at the
top speed times the stick, /go and presets drive there, limits stop them. /fwgo goes through an update like the real
head: it restarts (refuses connections for a few seconds), downloads with a percentage, comes back on the newest build,
and the joystick box follows a few seconds later.

  python3 tests/mock-head.py --port 8080 [--state fresh|setup|ready] [--fw 47 --lat 48]
"""
import argparse
import json
import math
import random
import socketserver
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, HTTPServer

LOCK = threading.Lock()


class Head:
    def __init__(self, state, fw, lat):
        self.t = time.time()
        self.on = 1
        self.trk = 1
        self.gp = self.gt = 0.0
        self.pt = self.tt = 0.0  # motor turns, as the user sees them
        self.inv = [0, 0]
        self.lm = [0, 0, 0, 0]
        self.lv = [0.0, 0.0, 0.0, 0.0]
        self.max = 60
        self.ramp = 1.0
        self.jsc = 0.5
        self.sd = 0
        self.ps = [0] * 6
        self.pp = [[0.0, 0.0] for _ in range(6)]
        self.pn = [""] * 6
        self.fw, self.lat, self.jfw = fw, -1, fw
        self.newest = lat
        self.jon = 1
        self.autoupd = 0
        self.rssi = -58
        self.dpw = 1
        self.stick = [0.0, 0.0]
        self.stick_t = 0.0
        self.box_flip = [0, 0]
        self.goal = None
        self.msg = ""
        self.ust = 0
        self.upc = 0
        self.utry = 0
        self.down_until = 0.0
        self.update_t = None
        self.events = []
        self.wifi = {"s": "Church", "s2": ""}
        if state in ("setup", "ready"):
            self.gp, self.gt = 120.0, 80.0
            self.sd = 3
            self.lm = [1, 1, 0, 0]
            self.lv = [-20.0, 20.0, 0.0, 0.0]
        if state == "ready":
            self.sd = 7
            self.lm = [1, 1, 1, 1]
            self.lv = [-20.0, 20.0, -4.0, 6.0]
            self.max = 50
            self.ramp = 1.0
            self.dpw = 0
            self.ps = [1, 1, 1, 0, 0, 0]
            self.pp = [[0.0, 0.5], [-9.0, 1.2], [12.0, 0.0], [0, 0], [0, 0], [0, 0]]
            self.pn = ["Pulpit", "Choir", "Wide", "", "", ""]
            self.pt, self.tt = 0.0, 0.5
        self.ev("head started (build %d)" % fw)

    def ev(self, s):
        self.events.append("%7.1f s  %s" % (time.time() - self.t, s))
        self.events = self.events[-60:]

    # ---- motion, as the head does it, roughly
    def step(self):
        now = time.time()
        dt = min(0.2, now - getattr(self, "_last", now))
        self._last = now
        if self.update_t is not None:
            self.update_step(now)
            return
        rate = self.max / 60.0  # motor turns per second at full speed
        vx = vy = 0.0
        if now - self.stick_t < 0.5 and self.on:
            vx, vy = self.stick[0] * rate * self.jsc, self.stick[1] * rate * self.jsc
            self.goal = None
        elif self.goal and self.on:
            for i, cur in enumerate((self.pt, self.tt)):
                d = self.goal[i] - cur
                v = max(-rate, min(rate, d * 3))
                if i == 0:
                    vx = v
                else:
                    vy = v
            if abs(self.goal[0] - self.pt) < 0.01 and abs(self.goal[1] - self.tt) < 0.01:
                self.goal = None
        self.vn = [vx, vy]
        nx, ny = self.pt + vx * dt, self.tt + vy * dt
        if self.lm[0] and nx < self.lv[0]: nx = self.lv[0]
        if self.lm[1] and nx > self.lv[1]: nx = self.lv[1]
        if self.lm[2] and ny < self.lv[2]: ny = self.lv[2]
        if self.lm[3] and ny > self.lv[3]: ny = self.lv[3]
        self.pt, self.tt = nx, ny

    def moving(self):
        return abs(getattr(self, "vn", [0, 0])[0]) > 1e-3 or abs(getattr(self, "vn", [0, 0])[1]) > 1e-3

    def update_step(self, now):
        e = now - self.update_t
        if e < 3:
            self.down_until = self.update_t + 3  # restarting into the updater
        elif e < 4:
            self.ust, self.utry = 1, 1
        elif e < 9:
            self.ust, self.upc = 2, int((e - 4) / 5 * 100)
        elif e < 10:
            self.ust, self.upc = 3, 100
        elif e < 13:
            self.down_until = self.update_t + 13  # restarting on the new build
            self.ust = 0
        else:
            self.fw = self.newest
            self.ust = self.upc = self.utry = 0
            self.update_t = None
            self.box_t = now
            self.msg = ""
            self.ev("updated to build %d" % self.fw)
        if getattr(self, "box_t", None) and now - self.box_t > 6:
            self.jfw = self.fw
            self.box_t = None

    def status(self):
        now = time.time()
        if getattr(self, "box_t", None) and now - self.box_t > 6:
            self.jfw, self.box_t = self.fw, None
        deg = lambda g, v: v / g * 360 if g > 0 else 0
        why = [1 if abs(getattr(self, "vn", [0, 0])[i]) > 1e-3 else 0 for i in range(2)]
        st = {
            "on": self.on, "trk": self.trk, "src": 1 if now - self.stick_t < 0.5 else (2 if self.goal else 0),
            "pd": deg(self.gp, self.pt), "td": deg(self.gt, self.tt), "pt": round(self.pt, 3), "tt": round(self.tt, 3),
            "gp": self.gp, "gt": self.gt, "pl": int(self.lm[0] and self.lm[1]), "tl": int(self.lm[2] and self.lm[3]),
            "dp": 1, "dt": 1, "max": self.max, "ramp": self.ramp, "tsc": 0.2, "tramp": 0.2, "rssi": self.rssi,
            "ps": self.ps, "fw": self.fw, "auto": self.autoupd, "lat": self.lat, "jfw": self.jfw, "jon": self.jon,
            "ip": "head.test", "jip": "box.test" if self.jon else "", "ust": self.ust, "upc": self.upc,
            "utry": self.utry, "chk": 0, "obs": 1, "jsc": self.jsc, "heap": 140, "blk": 64, "msg": self.msg,
            "sd": self.sd, "inv": self.inv, "lm": self.lm, "lv": self.lv, "pp": self.pp, "pn": self.pn,
            "up": int(now - self.t), "why": why, "sk": [self.stick[0] if now - self.stick_t < 0.5 else 0,
                                                        self.stick[1] if now - self.stick_t < 0.5 else 0, 0, 0],
            "vn": getattr(self, "vn", [0, 0]), "dpw": self.dpw, "v2": 1, "tpro": [60.0, 40.0, 10.0],
            "ts": [11, 1, 2, 255, 255, 15, 1, 131, 120, 30, 200],  # "Following him ->", as the plugin sends it
            "jw": 9.0 if self.gp > 0 else 0, "jws": 2,  # the picture width the sticks work in, from OBS now
            "mv": getattr(self, "mv", 0),  # the motors were off for a while (cleared by /set?mvok=1)
        }
        if self.fw >= 53:  # the motor test switches (hold at full current, strong drive), not stored
            st["mt"] = getattr(self, "mt", [0, 0])
            st["mtm"] = getattr(self, "mtm", "")
        return st


H = None


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def reply(self, code, body, kind="application/json"):
        b = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def do_POST(self):
        with LOCK:
            if time.time() < H.down_until:
                self.close_connection = True
                return
            n = int(self.headers.get("Content-Length", 0))
            f = urllib.parse.parse_qs(self.rfile.read(n).decode(), keep_blank_values=True)
            g = lambda k: f.get(k, [""])[0]
            if self.path.startswith("/wifisave"):
                if g("s"):
                    H.wifi["s"] = g("s")
                if "s2" in f:
                    H.wifi["s2"] = g("s2")
                if len(g("d")) >= 8:
                    H.dpw = 0
                H.ev("Wi-Fi saved: %s / %s" % (H.wifi["s"], H.wifi["s2"]))
                H.down_until = time.time() + 4
                self.reply(200, "<html>Saved. Restarting</html>", "text/html")
                return
            self.reply(404, "{}")

    def do_GET(self):
        with LOCK:
            H.step()  # first: a restart that starts now answers nothing, as on the real head
            if time.time() < H.down_until:  # restarting: nobody answers
                self.close_connection = True
                try:
                    self.connection.shutdown(2)
                except OSError:
                    pass
                return
            u = urllib.parse.urlparse(self.path)
            q = {k: v[0] for k, v in urllib.parse.parse_qs(u.query, keep_blank_values=True).items()}
            p = u.path
            if p == "/log":
                return self.reply(200, "\n".join(H.events) + "\n", "text/plain")
            if p == "/diag":
                return self.reply(200, "build %d\nmotors %s\nWi-Fi %d dBm\nfree memory 140 KB\n" %
                                  (H.fw, "on" if H.on else "off", H.rssi), "text/plain")
            if p == "/set":
                for k, attr, conv in (("jsc", "jsc", float), ("max", "max", int), ("ramp", "ramp", float),
                                      ("gp", "gp", float), ("gt", "gt", float)):
                    if k in q:
                        setattr(H, attr, conv(float(q[k])))
                if "sd" in q:
                    H.sd = int(q["sd"]) & 7
                if "invp" in q:
                    H.inv[0] ^= 1
                if "invt" in q:
                    H.inv[1] ^= 1
                if "auto" in q:
                    H.autoupd ^= 1
                if "mvok" in q:
                    H.mv = 0
                if "mth" in q or "mts" in q:
                    mt = list(getattr(H, "mt", [0, 0]))
                    if "mth" in q:
                        mt[0] = 1 if int(q["mth"]) else 0
                    if "mts" in q:
                        mt[1] = 1 if int(q["mts"]) else 0
                    H.mt = mt
                H.ev("settings changed: %s" % u.query)
            elif p == "/j":
                H.stick = [float(q.get("x", 0)), float(q.get("y", 0))]
                H.stick_t = time.time()
            elif p == "/stop":
                H.stick, H.goal = [0, 0], None
                H.ev("STOP pressed")
            elif p == "/en":
                H.on = int(q.get("on", "1"))
                H.ev("motors %s" % ("on" if H.on else "off"))
            elif p == "/trk":
                H.trk ^= 1
            elif p == "/go":
                H.goal = [float(q.get("p", 0)), float(q.get("t", 0))]
            elif p == "/p":
                n = int(q.get("n", "0"))
                if "name" in q:
                    H.pn[n] = q["name"][:27]
                if "save" in q:
                    H.ps[n] = 1
                    H.pp[n] = [round(H.pt, 3), round(H.tt, 3)]
                    H.ev("preset %d saved" % (n + 1))
                elif "clear" in q:
                    H.ps[n], H.pn[n] = 0, ""
                elif "name" not in q and H.ps[n]:
                    H.goal = list(H.pp[n])
                    H.ev("preset %d asked for" % (n + 1))
            elif p == "/lim":
                a = 0 if q.get("a") == "p" else 1
                e = q.get("e", "")
                if e == "c":
                    H.lm[a * 2] = H.lm[a * 2 + 1] = 0
                else:
                    hi = e in ("r", "u")
                    k = a * 2 + (1 if hi else 0)
                    H.lm[k] = 1
                    H.lv[k] = H.pt if a == 0 else H.tt
            elif p == "/zero":
                for i, cur in ((0, H.pt), (1, H.tt)):
                    H.lv[i * 2] -= cur
                    H.lv[i * 2 + 1] -= cur
                    for n in range(6):
                        H.pp[n][i] -= cur
                H.pt = H.tt = 0.0
            elif p == "/boxflip":
                H.box_flip[0 if q.get("a") == "l" else 1] ^= 1
            elif p == "/fw":
                H.lat = H.newest
            elif p == "/fwgo":
                if H.moving():
                    H.msg = "Stop the head first"
                else:
                    H.msg = "Restarting to update"
                    H.update_t = time.time()
                    H.lat = H.newest
                    H.ev("update asked for")
            elif p != "/s":
                return self.reply(404, "{}")
            return self.reply(200, json.dumps(H.status()))


class Server(socketserver.ThreadingMixIn, HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def main():
    global H
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--state", default="ready", choices=["fresh", "setup", "ready"])
    ap.add_argument("--fw", type=int, default=47)
    ap.add_argument("--lat", type=int, default=48)
    ap.add_argument("--moved", action="store_true", help="the motors were off for a while (mv=1)")
    a = ap.parse_args()
    H = Head(a.state, a.fw, a.lat)
    H.mv = 1 if a.moved else 0
    Server(("127.0.0.1", a.port), Handler).serve_forever()


if __name__ == "__main__":
    main()
