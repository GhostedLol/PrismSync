#!/usr/bin/env python3
"""Tiny stand-in for the Koofr REST API, enough to exercise PrismSync's KoofrBackend.
Follows the behaviour of github.com/koofr/go-koofrclient: token login, one primary mount,
files/list|info|folder|remove, content put/get with overwrite / overwriteIfHash / autorename."""
import hashlib, json, sys, time, io
from email.parser import BytesParser
from email import policy
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

FILES = {}      # path -> (bytes, mtime_ms)
DIRS = {"/"}
TOKEN = "tok-123"
EMAIL, PASSWORD = "test@example.com", "app-pass"
LOGIN_FAILS = [0]

def parent(p):
    return "/" if p.count("/") <= 1 else p.rsplit("/", 1)[0]

def info(p):
    if p in FILES:
        data, mt = FILES[p]
        return {"name": p.rsplit("/", 1)[-1], "type": "file", "modified": mt, "size": len(data),
                "contentType": "application/octet-stream", "hash": hashlib.md5(data).hexdigest()}
    return {"name": p.rsplit("/", 1)[-1], "type": "dir", "modified": 0, "size": 0, "contentType": "", "hash": ""}

class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def send(self, code, obj=None, raw=None):
        body = raw if raw is not None else (json.dumps(obj).encode() if obj is not None else b"")
        self.send_response(code)
        self.send_header("Content-Length", str(len(body)))
        if obj is not None: self.send_header("Content-Type", "application/json")
        self.end_headers()
        self.wfile.write(body)
    def authed(self):
        if self.headers.get("Authorization") != "Token token=" + TOKEN:
            self.send(401, {"error": "unauthorized"}); return False
        return True
    def q(self):
        u = urlparse(self.path)
        return u.path, {k: v[0] for k, v in parse_qs(u.query, keep_blank_values=True).items()}
    def body(self):
        n = int(self.headers.get("Content-Length") or 0)
        return self.rfile.read(n)

    def do_POST(self):
        path, q = self.q()
        if path == "/token":
            d = json.loads(self.body() or b"{}")
            if d.get("email") == EMAIL and d.get("password") == PASSWORD:
                self.send_response(200); b = json.dumps({"token": TOKEN}).encode()
                self.send_header("X-User-ID", "u1"); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
            else:
                LOGIN_FAILS[0] += 1; self.send(401, {"error": "bad"})
            return
        if not self.authed(): return
        if path.endswith("/files/folder"):
            d = json.loads(self.body()); par = q["path"]
            if par not in DIRS: return self.send(404, {"error": "parent"})
            p = (par.rstrip("/") + "/" + d["name"])
            # real Koofr answers 400 when the folder already exists
            if p in DIRS or p in FILES: return self.send(400, {"error": {"code": "BadRequest", "message": "Folder already exists"}})
            DIRS.add(p); return self.send(200, {})
        if path.endswith("/files/put"):
            d = q["path"]
            if d not in DIRS: return self.send(404, {"error": "dir"})
            raw = b"Content-Type: " + self.headers["Content-Type"].encode() + b"\r\n\r\n" + self.body()
            msg = BytesParser(policy=policy.HTTP).parsebytes(raw)
            data = None
            for part in msg.iter_parts():
                if part.get_param("name", header="content-disposition") == "file":
                    data = part.get_payload(decode=True)
            if data is None: return self.send(400, {"error": "no file"})
            p = d.rstrip("/") + "/" + q["filename"]
            if p in FILES:
                cur = hashlib.md5(FILES[p][0]).hexdigest()
                if q.get("overwrite") == "true": pass
                elif "overwriteIfHash" in q:
                    if q["overwriteIfHash"] != cur: return self.send(409, {"error": "hash mismatch"})
                else:
                    if q.get("autorename", "true") != "false": p = p + " (1)"
                    else: return self.send(409, {"error": "exists"})
            elif "overwriteIfHash" in q:
                return self.send(409, {"error": "not existing"})
            FILES[p] = (data, int(time.time() * 1000))
            return self.send(200, info(p))
        self.send(404, {"error": "nope"})

    def do_GET(self):
        path, q = self.q()
        if not self.authed(): return
        if path == "/api/v2/mounts":
            return self.send(200, {"mounts": [{"id": "m1", "isPrimary": True, "type": "device", "spaceTotal": 10240, "spaceUsed": 1}]})
        p = q.get("path", "/")
        if path.endswith("/files/list"):
            if p not in DIRS: return self.send(404, {"error": "nf"})
            kids = [x for x in list(FILES) + list(DIRS) if x != "/" and parent(x) == p]
            return self.send(200, {"files": [info(k) for k in kids]})
        if path.endswith("/files/info"):
            if p not in DIRS and p not in FILES: return self.send(404, {"error": "nf"})
            return self.send(200, info(p))
        if path.endswith("/files/get"):
            if p not in FILES: return self.send(404, {"error": "nf"})
            return self.send(200, raw=FILES[p][0])
        self.send(404, {"error": "nope"})

    def do_DELETE(self):
        path, q = self.q()
        if not self.authed(): return
        p = q["path"]
        if p not in FILES and p not in DIRS: return self.send(404, {"error": "nf"})
        for k in [k for k in FILES if k == p or k.startswith(p + "/")]: del FILES[k]
        for k in [k for k in DIRS if k == p or k.startswith(p + "/")]: DIRS.discard(k)
        self.send(200, {})

ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1]) if len(sys.argv) > 1 else 8765), H).serve_forever()
