#!/usr/bin/env python3
"""The X70 tracker's log receiver: the OBS plugin sends its log files here as they grow.

One small program, Python's standard library only. It listens on this machine alone (127.0.0.1); the web server in
front of it (Caddy) adds HTTPS. It only ever appends bytes to files under its own folder, and it is built to stay out
of the way of everything else on the machine: one request at a time, small requests, a disk limit.

  POST /x70/v1/append?dev=<device>&name=<file>&off=<n>   write key   the file's bytes from offset n
       200 {"size": N} appended; 409 {"size": N} the file here is N bytes long: send from there
  POST /x70/v1/event?dev=<device>                         write key   one JSON object: something worth a look
  POST /x70/v1/enrol?dev=<device>                         its own key a PC asks to be accepted
       202 {"code": "4F2A9C"} waiting: accept it here with --accept; 200 accepted
  GET  /x70/v1/list?dev=<device>                          read key    the files, their sizes and times
  GET  /x70/v1/file?dev=<device>&name=<file>&from=<n>     read key    the file's bytes from offset n
  GET  /x70/v1/events?dev=<device>&from=<n>               read key    the events file from offset n
  GET  /x70/v1/health                                     no key      "ok"

Nobody types a key. Each PC makes its own and asks to be accepted (enrol); whoever wants to read does the same with
&role=read. The asker shows a short code, and whoever runs this machine accepts it:
      x70_telemetry.py --dir <dir> --pending                 who is asking, and their codes
      x70_telemetry.py --dir <dir> --accept <name> <code>    a PC "OBS-PC", a reader "read.<name>"
      x70_telemetry.py --dir <dir> --forget <name>
Or name a PC beforehand (--auto-accept <device>): the first key that asks under that name is accepted by itself
(writing only; a reader is always accepted by hand). Only the SHA-256 of a key is kept here. A PC's key writes
under its own name and reads nothing; a reader's key writes nothing. Keys go as "Authorization: Bearer <key>".

Run:  x70_telemetry.py --dir /var/lib/x70-telemetry --auto-accept <the OBS PC's name>
"""

import argparse
import hashlib
import hmac
import json
import os
import re
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

MAX_APPEND = 1 << 20  # one request carries at most 1 MiB
MAX_EVENT = 8 << 10
MAX_READ = 8 << 20  # one read answers with at most 8 MiB
MAX_FILE = 600 << 20  # one file grows to at most 600 MiB
DEV_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_-]{0,31}$")
MAX_PENDING = 8  # PCs waiting to be accepted
NAME_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9 ._()-]{0,119}$")


class Store:
    def __init__(self, root, quota_mb, auto_accept=()):
        self.auto_accept = set(auto_accept)
        self.root = os.path.abspath(root)
        self.quota = quota_mb << 20
        self.lock = threading.Lock()  # one writer at a time
        self.appends = 0
        self.last_enrol = 0.0
        os.makedirs(self.root, exist_ok=True)

    # ---- which PCs may write: <root>/_devices/<device> holds the SHA-256 of the key that PC made for itself
    def home(self, who):
        """Where the accepted key of a PC ("OBS-PC") or of a reader ("read.<name>") is kept; None: not a name."""
        kind, name = ("_readers", who[5:]) if (who or "").startswith("read.") else ("_devices", who or "")
        return os.path.join(self.root, kind, name) if DEV_RE.match(name) else None

    def paired(self, who, key):
        p = self.home(who)
        if not p or not key:
            return False
        try:
            with open(p, "r", encoding="ascii") as f:
                want = f.read().strip()
        except (OSError, UnicodeDecodeError):
            return False
        return hmac.compare_digest(want.encode(), hashlib.sha256(key).hexdigest().encode())

    def reader(self, key):
        """This key belongs to a reader that was accepted."""
        rd = os.path.join(self.root, "_readers")
        try:
            names = os.listdir(rd)
        except OSError:
            return False
        return any(self.paired("read." + n, key) for n in names)

    def enrol(self, dev, key):
        """A PC asks to be accepted. Returns (True accepted / False waiting / None not now, its code)."""
        h = hashlib.sha256(key).hexdigest()
        code = h[:6].upper()
        if not self.home(dev):
            return None, code
        if self.paired(dev, key):
            return True, code
        pd = os.path.join(self.root, "_pending")
        with self.lock:
            os.makedirs(pd, exist_ok=True)
            mine = os.path.join(pd, dev)
            try:
                with open(mine, "r", encoding="ascii") as f:
                    if f.read().strip() == h:
                        return False, code  # still waiting
            except (OSError, UnicodeDecodeError):
                pass
            if dev in self.auto_accept and not os.path.exists(self.home(dev)):
                # the owner named this PC beforehand: the first key that asks under its name is the PC's
                os.makedirs(os.path.dirname(self.home(dev)), exist_ok=True)
                with open(self.home(dev), "w", encoding="ascii") as f:
                    f.write(h + "\n")
                return True, code
            now = time.time()
            if now - self.last_enrol < 2.0:  # strangers cannot keep this busy
                return None, code
            self.last_enrol = now
            waiting = []
            for n in os.listdir(pd):
                p = os.path.join(pd, n)
                if now - os.path.getmtime(p) > 86400:
                    os.unlink(p)  # asked a day ago and nobody accepted
                elif n != dev:
                    waiting.append((os.path.getmtime(p), p))
            for _, p in sorted(waiting)[: max(0, len(waiting) - (MAX_PENDING - 1))]:
                os.unlink(p)
            tmp = os.path.join(self.root, ".enrol.tmp")
            with open(tmp, "w", encoding="ascii") as f:
                f.write(h + "\n")
            os.replace(tmp, mine)
        return False, code

    def pending(self):
        pd, out = os.path.join(self.root, "_pending"), []
        if os.path.isdir(pd):
            for n in sorted(os.listdir(pd)):
                try:
                    with open(os.path.join(pd, n), "r", encoding="ascii") as f:
                        out.append((n, f.read().strip(), time.time() - os.path.getmtime(os.path.join(pd, n))))
                except (OSError, UnicodeDecodeError):
                    pass
        return out

    def accept(self, dev, code):
        for n, h, _ in self.pending():
            if n == dev and self.home(dev):
                if h[:6].upper() != (code or "").strip().upper():
                    return "the code of %s is not %s" % (dev, code)
                dd = os.path.dirname(self.home(dev))
                os.makedirs(dd, exist_ok=True)
                with open(self.home(dev), "w", encoding="ascii") as f:
                    f.write(h + "\n")
                os.chmod(self.home(dev), 0o644)
                os.chmod(dd, 0o755)
                os.unlink(os.path.join(self.root, "_pending", dev))
                return None
        return "nobody named %s is asking" % dev

    def path(self, dev, name):
        if not DEV_RE.match(dev or "") or not NAME_RE.match(name or "") or ".." in name or name.endswith("."):
            return None
        return os.path.join(self.root, dev, name)

    def append(self, dev, name, off, data):
        """(appended, size now). Appends only when off is the file's size, so a repeat or a gap changes nothing."""
        p = self.path(dev, name)
        if p is None:
            return None, 0
        with self.lock:
            os.makedirs(os.path.dirname(p), exist_ok=True)
            size = os.path.getsize(p) if os.path.exists(p) else 0
            if off != size or size + len(data) > MAX_FILE:
                return False, size
            with open(p, "ab") as f:
                f.write(data)
            self.appends += 1
            if self.appends % 200 == 1:
                self.trim()
            return True, size + len(data)

    def trim(self):
        """Over the disk limit: the files longest untouched go first, never one written in the last day."""
        files = []
        for d, dirs, names in os.walk(self.root):
            dirs[:] = [x for x in dirs if not x.startswith("_")]  # not the accepted PCs, nor what is waiting
            for n in names:
                p = os.path.join(d, n)
                try:
                    st = os.stat(p)
                    files.append((st.st_mtime, st.st_size, p))
                except OSError:
                    pass
        total = sum(f[1] for f in files)
        day_ago = time.time() - 86400
        for mtime, size, p in sorted(files):
            if total <= self.quota or mtime > day_ago:
                break
            try:
                os.remove(p)
                total -= size
            except OSError:
                pass

    def event(self, dev, obj):
        if not DEV_RE.match(dev or ""):
            return False
        obj = dict(obj)
        obj["received"] = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
        obj["dev"] = dev
        line = (json.dumps(obj, ensure_ascii=False, separators=(",", ":")) + "\n").encode()
        with self.lock:
            os.makedirs(os.path.join(self.root, dev), exist_ok=True)
            with open(os.path.join(self.root, dev, "events.jsonl"), "ab") as f:
                f.write(line)
            # one file per event for whatever passes it on (see README: the notify folder)
            nd = os.path.join(self.root, "_notify")
            os.makedirs(nd, exist_ok=True)
            tmp = os.path.join(nd, ".%d.tmp" % time.time_ns())
            with open(tmp, "wb") as f:
                f.write(line)
            os.replace(tmp, os.path.join(nd, "%d-%s.json" % (time.time_ns(), dev)))
            waiting = sorted(n for n in os.listdir(nd) if n.endswith(".json"))
            for n in waiting[:-200]:  # nobody collects them: the newest 200 stay
                os.unlink(os.path.join(nd, n))
        return True

    def list(self, dev):
        if not DEV_RE.match(dev or ""):
            return None
        d = os.path.join(self.root, dev)
        out = []
        if os.path.isdir(d):
            for n in sorted(os.listdir(d)):
                p = os.path.join(d, n)
                if os.path.isfile(p):
                    st = os.stat(p)
                    out.append({"name": n, "size": st.st_size, "mtime": int(st.st_mtime)})
        return out


def read_key(path):
    try:
        with open(path, "r", encoding="utf-8") as f:
            k = f.read().strip()
    except OSError as e:
        sys.exit("cannot read the key file %s: %s" % (path, e))
    if len(k) < 24:
        sys.exit("the key in %s is shorter than 24 characters" % path)
    return k.encode()


def make_handler(store, write_key, read_key_):
    class H(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        timeout = 20
        server_version = "x70-telemetry"
        sys_version = ""

        def log_message(self, fmt, *args):  # quiet: no line per request
            pass

        def answer(self, code, body=b"", ctype="application/json", extra=None):
            if isinstance(body, (dict, list)):
                body = json.dumps(body).encode()
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            for k, v in (extra or {}).items():
                self.send_header(k, v)
            self.end_headers()
            self.wfile.write(body)

        def bearer(self):
            got = self.headers.get("Authorization", "")
            return got[7:].strip().encode() if got.startswith("Bearer ") else b""

        def allowed(self, key):
            return bool(key) and hmac.compare_digest(self.bearer(), key)

        def may_write(self, dev):
            return self.allowed(write_key) or store.paired(dev, self.bearer())

        def parts(self):
            u = urlparse(self.path)
            q = {k: v[0] for k, v in parse_qs(u.query, keep_blank_values=True).items()}
            return u.path, q

        def number(self, q, k, default=0):
            try:
                n = int(q.get(k, default))
                return n if n >= 0 else None
            except ValueError:
                return None

        def do_GET(self):
            path, q = self.parts()
            if path == "/x70/v1/health":
                return self.answer(200, b"ok\n", "text/plain")
            if path not in ("/x70/v1/list", "/x70/v1/file", "/x70/v1/events"):
                return self.answer(404, {"error": "no such page"})
            if not self.allowed(read_key_) and not store.reader(self.bearer()):
                return self.answer(401, {"error": "key"})
            if path == "/x70/v1/list":
                files = store.list(q.get("dev"))
                return self.answer(200, {"files": files}) if files is not None else self.answer(400, {"error": "dev"})
            name = "events.jsonl" if path == "/x70/v1/events" else q.get("name")
            p, start = store.path(q.get("dev"), name), self.number(q, "from")
            if p is None or start is None:
                return self.answer(400, {"error": "dev, name or from"})
            if not os.path.isfile(p):
                return self.answer(404, {"error": "no such file"})
            size = os.path.getsize(p)
            with open(p, "rb") as f:
                f.seek(min(start, size))
                data = f.read(MAX_READ)
            self.answer(200, data, "application/octet-stream", {"X-Size": str(size), "X-From": str(min(start, size))})

        def do_POST(self):
            path, q = self.parts()
            if path not in ("/x70/v1/append", "/x70/v1/event", "/x70/v1/enrol"):
                return self.answer(404, {"error": "no such page"})
            try:
                n = int(self.headers.get("Content-Length", ""))
            except ValueError:
                return self.answer(411, {"error": "length"})
            limit = MAX_APPEND if path.endswith("append") else MAX_EVENT if path.endswith("event") else 1024
            if n < 0 or n > limit:
                self.close_connection = True
                return self.answer(413, {"error": "too large", "max": limit})
            if path.endswith("enrol"):
                self.rfile.read(n)
                key, dev = self.bearer(), q.get("dev") or ""
                if not DEV_RE.match(dev) or not 24 <= len(key) <= 200:
                    return self.answer(400, {"error": "dev or key"})
                ok, code = store.enrol("read." + dev if q.get("role") == "read" else dev, key)
                return self.answer(429 if ok is None else 200 if ok else 202, {"accepted": bool(ok), "code": code})
            if not self.may_write(q.get("dev")):
                self.close_connection = True
                return self.answer(401, {"error": "key"})
            data = self.rfile.read(n)
            if len(data) != n:
                self.close_connection = True
                return
            if path.endswith("event"):
                try:
                    obj = json.loads(data.decode("utf-8"))
                    ok = isinstance(obj, dict) and store.event(q.get("dev"), obj)
                except (ValueError, UnicodeDecodeError):
                    ok = False
                return self.answer(200 if ok else 400, {"ok": bool(ok)})
            off = self.number(q, "off", None)
            if off is None:
                return self.answer(400, {"error": "off"})
            done, size = store.append(q.get("dev"), q.get("name"), off, data)
            if done is None:
                return self.answer(400, {"error": "dev or name"})
            self.answer(200 if done else 409, {"size": size})

    return H


def main():
    ap = argparse.ArgumentParser(description="The X70 tracker's log receiver")
    ap.add_argument("--dir", required=True, help="where the files go")
    ap.add_argument("--write-key-file", help="optional: one key that may write as any device")
    ap.add_argument("--read-key-file", help="optional: one key that may read")
    ap.add_argument("--auto-accept", action="append", default=[], metavar="DEVICE",
                    help="accept the first PC that asks under this name by itself (may be given more than once)")
    ap.add_argument("--pending", action="store_true", help="list the PCs asking to be accepted, then exit")
    ap.add_argument("--accept", nargs=2, metavar=("DEVICE", "CODE"), help="accept that PC, then exit")
    ap.add_argument("--forget", metavar="DEVICE", help="that PC may no longer write, then exit")
    ap.add_argument("--port", type=int, default=8091)
    ap.add_argument("--quota-mb", type=int, default=3000, help="disk limit; the oldest files go first")
    a = ap.parse_args()
    for d in a.auto_accept:
        if not DEV_RE.match(d):
            sys.exit("--auto-accept %s: not a device name" % d)
    store = Store(a.dir, a.quota_mb, a.auto_accept)
    if a.pending:
        rows = store.pending()
        for n, h, age in rows:
            print("%-32s code %s   asked %d min ago" % (n, h[:6].upper(), age // 60))
        if not rows:
            print("nobody is asking")
        return
    if a.accept:
        err = store.accept(a.accept[0], a.accept[1])
        sys.exit(err) if err else print("accepted %s: it may send its logs now" % a.accept[0])
        return
    if a.forget:
        if not store.home(a.forget):
            sys.exit("not a name")
        for p in (store.home(a.forget), os.path.join(store.root, "_pending", a.forget)):
            try:
                os.unlink(p)
            except OSError:
                pass
        print("forgot %s (its files stay)" % a.forget)
        return
    wk = read_key(a.write_key_file) if a.write_key_file else b""
    rk = read_key(a.read_key_file) if a.read_key_file else b""
    srv = ThreadingHTTPServer(("127.0.0.1", a.port), make_handler(store, wk, rk))
    srv.daemon_threads = True
    print("x70 telemetry: listening on 127.0.0.1:%d, files in %s" % (a.port, store.root), flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
