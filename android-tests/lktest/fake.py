# Client for the fake Soar Studio's control port (see fake_soar/server.py): approve codes, arm faults,
# read what the app sent. Talks to 127.0.0.1 only.

import json
import os
import time
import urllib.request

CONTROL = os.environ.get("FAKE_SOAR_CONTROL", "http://127.0.0.1:8444")
ORIGIN = os.environ.get("FAKE_SOAR_ORIGIN", "https://10.0.2.2:8443")

_opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))  # never through a proxy


def _call(path, body=None):
    data = None if body is None else json.dumps(body).encode()
    req = urllib.request.Request(CONTROL + path, data=data, method="GET" if body is None else "POST",
                                 headers={"Content-Type": "application/json"})
    with _opener.open(req, timeout=10) as r:
        raw = r.read()
    try:
        return json.loads(raw)
    except ValueError:
        return raw


def reset():
    return _call("/reset", {})


def log():
    return _call("/log")


def grants():
    return _call("/grants")


def flights():
    return _call("/flights")


def flight_bytes(sha256):
    return _call("/flight/" + sha256)


def tokens():
    return _call("/tokens")


def approve(user_code=None):
    return _call("/approve", {"user_code": user_code} if user_code else {})


def deny(user_code=None):
    return _call("/deny", {"user_code": user_code} if user_code else {})


def fault(name, count=1, **params):
    return _call("/fault", {"name": name, "count": count, **params})


def expire_access():
    return _call("/expire_access", {})


def wait_log(predicate, timeout=120, what="request"):
    """Waits until a request matching predicate is in the log; returns it."""
    end = time.time() + timeout
    while time.time() < end:
        for entry in log():
            if predicate(entry):
                return entry
        time.sleep(2)
    raise AssertionError(f"fake Soar Studio never received the {what} within {timeout}s; "
                         f"log: {[(e.get('path'), e.get('status')) for e in log()][-20:]}")


def wait_pending_grant(timeout=60):
    end = time.time() + timeout
    while time.time() < end:
        pending = [g for g in grants() if g["status"] == "pending"]
        if pending:
            return pending[-1]
        time.sleep(1)
    raise AssertionError("the app never asked the fake Soar Studio for a pairing code")
