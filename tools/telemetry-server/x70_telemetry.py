#!/usr/bin/env python3
"""The X70 tracker's log receiver: the OBS plugin sends its log files here as they grow.

One small program, Python's standard library only. It listens on this machine alone (127.0.0.1); the web server in
front of it (Caddy) adds HTTPS. It only ever appends bytes to files under its own folder, and it is built to stay out
of the way of everything else on the machine: one request at a time, small requests, a disk limit.

  POST /x70/v1/append?dev=<device>&name=<file>&off=<n>   write key   the file's bytes from offset n
       200 {"size": N} appended; 409 {"size": N} the file here is N bytes long: send from there
  POST /x70/v1/event?dev=<device>                         write key   one JSON object: something worth a look
  GET  /x70/v1/list?dev=<device>                          read key    the files, their sizes and times
  GET  /x70/v1/file?dev=<device>&name=<file>&from=<n>     read key    the file's bytes from offset n
  GET  /x70/v1/events?dev=<device>&from=<n>               read key    the events file from offset n
  GET  /x70/v1/health                                     no key      "ok"

Keys: two files, one line each, 24 characters or more (--write-key-file, --read-key-file), sent as
"Authorization: Bearer <key>". Never on the command line, never in a repository.

Run:  x70_telemetry.py --dir /var/lib/x70-telemetry --write-key-file /etc/x70/write_key --read-key-file /etc/x70/read_key
"""

import argparse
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
DEV_RE = re.compile(r"^[A-Za-z0-9_-]{1,32}$")
NAME_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9 ._()-]{0,119}$")


class Store:
    def __init__(self, root, quota_mb):
        self.root = os.path.abspath(root)
        self.quota = quota_mb << 20
        self.lock = threading.Lock()  # one writer at a time
        self.appends = 0
        os.makedirs(self.root, exist_ok=True)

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
        for d, _, names in os.walk(self.root):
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

        def allowed(self, key):
            got = self.headers.get("Authorization", "")
            return got.startswith("Bearer ") and hmac.compare_digest(got[7:].strip().encode(), key)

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
            if not self.allowed(read_key_):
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
            if path not in ("/x70/v1/append", "/x70/v1/event"):
                return self.answer(404, {"error": "no such page"})
            try:
                n = int(self.headers.get("Content-Length", ""))
            except ValueError:
                return self.answer(411, {"error": "length"})
            limit = MAX_APPEND if path.endswith("append") else MAX_EVENT
            if n < 0 or n > limit:
                self.close_connection = True
                return self.answer(413, {"error": "too large", "max": limit})
            if not self.allowed(write_key):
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
    ap.add_argument("--write-key-file", required=True)
    ap.add_argument("--read-key-file", required=True)
    ap.add_argument("--port", type=int, default=8091)
    ap.add_argument("--quota-mb", type=int, default=3000, help="disk limit; the oldest files go first")
    a = ap.parse_args()
    store = Store(a.dir, a.quota_mb)
    srv = ThreadingHTTPServer(("127.0.0.1", a.port), make_handler(store, read_key(a.write_key_file), read_key(a.read_key_file)))
    srv.daemon_threads = True
    print("x70 telemetry: listening on 127.0.0.1:%d, files in %s" % (a.port, store.root), flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
