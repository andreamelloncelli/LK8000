#!/usr/bin/env python3
# A pretend Soar Studio for the emulator tests: the /api/v1 device and file-sync endpoints over HTTPS,
# written from the API description (device flow RFC 8628, bearer tokens, flights/aircraft check and upload).
#
# Standard library only. Two ports:
#   API      https on --port (default 8443), what LK8000 talks to.
#   control  http on 127.0.0.1:--control-port (default 8444), what the tests use: approve or deny a code,
#            arm a fault, read the request log and the stored files. Never reachable from the emulator.
# All data is fictitious; tokens are random and never written to the log.

import argparse
import gzip
import hashlib
import json
import secrets
import ssl
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

USER_CODE_ALPHABET = "BCDFGHJKLMNPQRSTVWXZ"  # no vowels, as in RFC 8628 examples
ACCOUNT_NAME = "pilot-01"
ACCESS_LIFETIME_S = 3600
MAX_UPLOAD = 8 * 1024 * 1024


class State:
    """Everything the server knows, behind one lock."""

    def __init__(self, interval):
        self.lock = threading.Lock()
        self.interval = interval
        self.reset()

    def reset(self):
        self.grants = {}        # device_code -> {user_code, status, expires, scope, name}
        self.access = {}        # access token -> scope
        self.refresh = {}       # refresh token -> scope
        self.revoked = 0
        self.flights = {}       # sha256 -> {"bytes": n, "filename": str, "gzip": bool}
        self.aircraft = {}      # (name, sha256) -> {"bytes": n}
        self.log = []           # one dict per request, no secrets
        self.faults = {}        # name -> parameter (see control /fault)

    def take_fault(self, name):
        """Consume one use of a fault; returns its parameter or None."""
        f = self.faults.get(name)
        if f is None:
            return None
        f["count"] -= 1
        if f["count"] <= 0:
            del self.faults[name]
        return f


STATE = None
ORIGIN = None


def user_code():
    pick = lambda: "".join(secrets.choice(USER_CODE_ALPHABET) for _ in range(4))
    return pick() + "-" + pick()


def new_tokens(scope):
    access = "sst_a_" + secrets.token_urlsafe(32)
    refresh = "sst_r_" + secrets.token_urlsafe(32)
    STATE.access[access] = scope
    STATE.refresh[refresh] = scope
    return {"access_token": access, "token_type": "Bearer", "expires_in": ACCESS_LIFETIME_S,
            "refresh_token": refresh, "scope": scope, "account_name": ACCOUNT_NAME}


class Api(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "fake-soar/1"

    def log_message(self, *args):  # quiet: the request log is the record
        pass

    # ---- plumbing -------------------------------------------------------------------------------
    def read_body(self, limit=MAX_UPLOAD, stop_after=None):
        """Body bytes, chunked or with Content-Length. stop_after: read that many bytes, then None (cut)."""
        out = bytearray()
        if self.headers.get("Transfer-Encoding", "").lower() == "chunked":
            while True:
                size_line = self.rfile.readline(100)
                if not size_line:
                    return None
                size = int(size_line.split(b";")[0].strip() or b"0", 16)
                if size == 0:
                    while self.rfile.readline(1000) not in (b"\r\n", b"\n", b""):
                        pass
                    break
                out += self.rfile.read(size)
                self.rfile.readline(10)
                if stop_after is not None and len(out) >= stop_after:
                    return None
                if len(out) > limit:
                    return bytes(out)
        else:
            n = int(self.headers.get("Content-Length") or 0)
            if stop_after is not None and n > stop_after:
                self.rfile.read(stop_after)
                return None
            out += self.rfile.read(min(n, limit + 1))
        return bytes(out)

    def answer(self, status, body=None, headers=None):
        data = b"" if body is None else json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(data)))
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(data)
        self.entry["status"] = status
        if isinstance(body, dict) and "error" in body:
            self.entry["error"] = body["error"]

    def bearer(self):
        auth = self.headers.get("Authorization", "")
        token = auth[7:] if auth.startswith("Bearer ") else ""
        self.entry["bearer"] = bool(token)
        if token in STATE.access:
            return STATE.access[token]
        self.answer(401, {"error": "invalid_token", "message": "unknown, expired or revoked token"},
                    {"WWW-Authenticate": 'Bearer error="invalid_token"'})
        return None

    def form(self, body):
        return {k: v[0] for k, v in urllib.parse.parse_qs(body.decode("utf-8", "replace")).items()}

    # ---- routes ---------------------------------------------------------------------------------
    def do_POST(self):
        path = urllib.parse.urlsplit(self.path).path
        self.entry = {"t": round(time.time(), 3), "method": "POST", "path": path,
                      "content_encoding": self.headers.get("Content-Encoding"),
                      "transfer_encoding": self.headers.get("Transfer-Encoding"),
                      "user_agent": self.headers.get("User-Agent")}
        try:
            with STATE.lock:
                route = {
                    "/api/v1/device/authorize": self.authorize,
                    "/api/v1/device/token": self.token,
                    "/api/v1/device/revoke": self.revoke,
                    "/api/v1/flights/check": lambda: self.check("flights"),
                    "/api/v1/flights": lambda: self.upload("flights"),
                    "/api/v1/aircraft/check": lambda: self.check("aircraft"),
                    "/api/v1/aircraft": lambda: self.upload("aircraft"),
                }.get(path)
                if route is None:
                    self.answer(404, {"error": "not_found", "message": "no such route"})
                else:
                    route()
        finally:
            with STATE.lock:
                STATE.log.append(self.entry)

    def do_GET(self):
        self.entry = {"t": round(time.time(), 3), "method": "GET", "path": self.path}
        self.answer(404, {"error": "not_found", "message": "no such route"})
        with STATE.lock:
            STATE.log.append(self.entry)

    def authorize(self):
        f = self.form(self.read_body(4096) or b"")
        self.entry["device_name"] = f.get("device_name")
        self.entry["scope"] = f.get("scope")
        busy = STATE.take_fault("authorize_busy")
        if busy:
            return self.answer(503, {"error": "busy", "message": "try later"}, {"Retry-After": str(busy["retry_after"])})
        if f.get("client_id") != "lk8000":
            return self.answer(400, {"error": "invalid_client", "error_description": "unknown client"})
        if f.get("scope") not in ("files:write", "flights:write"):
            return self.answer(400, {"error": "invalid_scope", "error_description": "scope"})
        if not f.get("device_name"):
            return self.answer(400, {"error": "invalid_request", "error_description": "device_name"})
        code = secrets.token_urlsafe(32)
        uc = user_code()
        STATE.grants[code] = {"user_code": uc, "status": "pending", "expires": time.time() + 600,
                              "scope": f["scope"], "name": f["device_name"]}
        self.answer(200, {"device_code": code, "user_code": uc,
                          "verification_uri": ORIGIN + "/#/device",
                          "verification_uri_complete": ORIGIN + "/#/device?code=" + uc,
                          "expires_in": 600, "interval": STATE.interval})

    def token(self):
        f = self.form(self.read_body(4096) or b"")
        grant = f.get("grant_type", "")
        self.entry["grant_type"] = grant
        if f.get("client_id") != "lk8000":
            return self.answer(400, {"error": "invalid_client", "error_description": "unknown client"})
        if grant == "urn:ietf:params:oauth:grant-type:device_code":
            g = STATE.grants.get(f.get("device_code", ""))
            if g is None:
                return self.answer(400, {"error": "invalid_grant", "error_description": "unknown code"})
            if time.time() > g["expires"] or g["status"] == "expired":
                del STATE.grants[f["device_code"]]
                return self.answer(400, {"error": "expired_token", "error_description": "code expired"})
            if g["status"] == "denied":
                del STATE.grants[f["device_code"]]
                return self.answer(400, {"error": "access_denied", "error_description": "refused"})
            if g["status"] == "pending":
                return self.answer(400, {"error": "authorization_pending", "error_description": "waiting"})
            del STATE.grants[f["device_code"]]
            return self.answer(200, new_tokens(g["scope"]))
        if grant == "refresh_token":
            old = f.get("refresh_token", "")
            if STATE.take_fault("refuse_refresh") or old not in STATE.refresh:
                return self.answer(400, {"error": "invalid_grant", "error_description": "refresh refused"})
            scope = STATE.refresh.pop(old)
            return self.answer(200, new_tokens(scope))
        return self.answer(400, {"error": "unsupported_grant_type", "error_description": grant})

    def revoke(self):
        f = self.form(self.read_body(4096) or b"")
        t = f.get("token", "")
        if t in STATE.refresh or t in STATE.access:
            STATE.revoked += 1
        STATE.refresh.pop(t, None)
        STATE.access.pop(t, None)
        self.answer(200, {})

    def check(self, kind):
        if self.bearer() is None:
            return
        body = self.read_body(64 * 1024) or b"{}"
        try:
            req = json.loads(body)
        except ValueError:
            return self.answer(400, {"error": "invalid", "message": "not json"})
        if kind == "flights":
            hashes = req.get("hashes", [])
            self.entry["count"] = len(hashes)
            return self.answer(200, {"missing": [h for h in hashes if h not in STATE.flights]})
        files = req.get("files", [])
        self.entry["count"] = len(files)
        return self.answer(200, {"missing": [f for f in files if (f.get("name"), f.get("sha256")) not in STATE.aircraft]})

    def upload(self, kind):
        if self.bearer() is None:
            return
        busy = STATE.take_fault("busy")
        if busy:
            self.read_body()
            return self.answer(503, {"error": "busy", "message": "server busy"}, {"Retry-After": str(busy["retry_after"])})
        drop = STATE.take_fault("drop_upload")
        if drop:
            # read part of the body, then cut the connection without an answer: a network drop mid-upload
            self.read_body(stop_after=drop["after_bytes"])
            self.entry["status"] = "dropped"
            self.close_connection = True
            self.connection.shutdown(2)
            return
        raw = self.read_body()
        if raw is None:
            return
        self.entry["bytes_on_wire"] = len(raw)
        if self.headers.get("Content-Encoding", "") == "gzip":
            try:
                raw = gzip.decompress(raw)
            except OSError:
                return self.answer(400, {"error": "invalid", "message": "bad gzip"})
        elif self.headers.get("Content-Encoding"):
            return self.answer(415, {"error": "unsupported_encoding", "message": "gzip only"})
        if len(raw) > MAX_UPLOAD:
            return self.answer(413, {"error": "too_large", "message": "too large"})
        digest = hashlib.sha256(raw).hexdigest()
        claimed = self.headers.get("X-Soar-Sha256", "")
        self.entry["sha256"] = digest
        self.entry["bytes"] = len(raw)
        if claimed != digest:
            return self.answer(422, {"error": "hash_mismatch", "message": "hash differs"})
        if kind == "flights":
            if not raw.startswith(b"A"):
                return self.answer(400, {"error": "invalid_igc", "message": "not an IGC file"})
            known = digest in STATE.flights
            STATE.flights.setdefault(digest, {"bytes": len(raw), "filename": self.headers.get("X-Soar-Filename"),
                                              "gzip": self.headers.get("Content-Encoding") == "gzip", "data": raw})
            return self.answer(200 if known else 201, {"created": not known, "sha256": digest})
        name = urllib.parse.unquote(self.headers.get("X-Soar-Name", ""))
        self.entry["name"] = name
        known = (name, digest) in STATE.aircraft
        STATE.aircraft.setdefault((name, digest), {"bytes": len(raw)})
        return self.answer(200 if known else 201, {"created": not known, "sha256": digest})


class Control(BaseHTTPRequestHandler):
    """Test-only routes on localhost: GET /log, /flights, /aircraft, /grants; POST /approve, /deny, /expire,
    /fault (JSON {"name", "count", ...}), /expire_access, /reset."""
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def reply(self, body, status=200):
        data = json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        with STATE.lock:
            if self.path == "/log":
                return self.reply(STATE.log)
            if self.path == "/flights":
                return self.reply({h: {k: v for k, v in f.items() if k != "data"} for h, f in STATE.flights.items()})
            if self.path == "/aircraft":
                return self.reply([{"name": n, "sha256": h, **v} for (n, h), v in STATE.aircraft.items()])
            if self.path == "/grants":
                return self.reply([{"user_code": g["user_code"], "status": g["status"], "name": g["name"],
                                    "scope": g["scope"]} for g in STATE.grants.values()])
            if self.path == "/tokens":
                return self.reply({"access": len(STATE.access), "refresh": len(STATE.refresh), "revoked": STATE.revoked})
            if self.path.startswith("/flight/"):
                f = STATE.flights.get(self.path[8:])
                if f is None:
                    return self.reply({}, 404)
                self.send_response(200)
                self.send_header("Content-Length", str(len(f["data"])))
                self.end_headers()
                return self.wfile.write(f["data"])
        self.reply({"error": "not found"}, 404)

    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        body = json.loads(self.rfile.read(n) or b"{}")
        with STATE.lock:
            if self.path in ("/approve", "/deny", "/expire"):
                code = body.get("user_code")
                hits = [g for g in STATE.grants.values() if g["status"] == "pending" and (code is None or g["user_code"] == code)]
                for g in hits:
                    g["status"] = {"/approve": "approved", "/deny": "denied", "/expire": "expired"}[self.path]
                return self.reply({"changed": len(hits)})
            if self.path == "/fault":
                STATE.faults[body["name"]] = {"count": int(body.get("count", 1)), **body}
                return self.reply({"armed": body["name"]})
            if self.path == "/expire_access":
                n = len(STATE.access)
                STATE.access.clear()
                return self.reply({"expired": n})
            if self.path == "/reset":
                STATE.reset()
                return self.reply({"reset": True})
        self.reply({"error": "not found"}, 404)


def main():
    global STATE, ORIGIN
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--host", default="0.0.0.0")
    p.add_argument("--port", type=int, default=8443)
    p.add_argument("--control-port", type=int, default=8444)
    p.add_argument("--origin", default="https://10.0.2.2:8443", help="public address as the app sees it")
    p.add_argument("--cert", required=True)
    p.add_argument("--key", required=True)
    p.add_argument("--interval", type=int, default=5)
    a = p.parse_args()
    STATE = State(a.interval)
    ORIGIN = a.origin.rstrip("/")
    api = ThreadingHTTPServer((a.host, a.port), Api)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(a.cert, a.key)
    api.socket = ctx.wrap_socket(api.socket, server_side=True)
    control = ThreadingHTTPServer(("127.0.0.1", a.control_port), Control)
    threading.Thread(target=control.serve_forever, daemon=True).start()
    print(f"fake Soar Studio on {ORIGIN} (control http://127.0.0.1:{a.control_port})", flush=True)
    api.serve_forever()


if __name__ == "__main__":
    main()
