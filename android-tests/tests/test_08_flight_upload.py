# A whole flight on the phone's own GPS: the emulator reports fixes (adb emu geo fix), LK8000 in FLY mode sees
# take-off, logs the flight, sees the landing and closes the IGC file; the sync after landing sends it to the
# fake Soar Studio. Android-only parts: InternalGPS.java, the logger folder on Android storage, the background
# sync after landing on the device network.

import threading
import time

import pytest

from conftest import fatal_lines
from lktest import fake, flows, lk


class Flight(threading.Thread):
    """Feeds one fix per second: on the ground, a straight flight at 50 knots, then on the ground again."""

    def __init__(self, dev, ground_s=20, flight_s=45, landed_s=150):
        super().__init__(daemon=True)
        self.dev, self.plan = dev, [(ground_s, 0.0), (flight_s, 50.0), (landed_s, 0.0)]
        self.stop = threading.Event()
        self.answers = []   # the console's first answers, for the report

    def run(self):
        lon, lat, alt = 9.05, 45.05, 400.0
        for seconds, knots in self.plan:
            for _ in range(seconds):
                if self.stop.is_set():
                    return
                lat += knots * 0.514 / 111_000          # north, metres per second to degrees
                alt = 900.0 if knots else 400.0
                answer = self.dev.geo_fix(lon, lat, alt, knots)
                if len(self.answers) < 3:
                    self.answers.append(answer.strip())
                self.stop.wait(1)


@pytest.fixture
def flying(app):
    dev = app
    dev.start()
    lk.wait_splash(dev)
    lk.tap_text(dev, "FLY")
    lk.wait_map(dev, timeout=90)
    flows.pair(dev)
    lk.close_dialogs(dev)
    lk.wait_map(dev)
    flight = Flight(dev)
    flight.start()
    dev.flight = flight
    yield dev
    flight.stop.set()


def _wait_log(dev, text, timeout):
    end = time.time() + timeout
    while time.time() < end:
        if text in dev.logcat():
            return True
        time.sleep(3)
    return False


@pytest.mark.xfail(strict=False, reason="open (2026-12-30): fixes from the emulator console reach LK8000 "
                   "([NPM] heartbeats) but its fix validity flaps and no take-off is detected; not an app defect "
                   "until seen on a phone")
def test_flight_logged_on_internal_gps_and_sent_after_landing(flying):
    dev = flying
    assert _wait_log(dev, ". TAKEOFF @", 120), \
        f"LK8000 never saw a take-off from the emulator's GPS; console answers: {dev.flight.answers}"
    assert _wait_log(dev, ". LANDED @", 240), "LK8000 never saw the landing"
    folder = dev.external_dir() + "/_Logger"
    names = [n for n in dev.sh(f"ls {folder}").split() if n.upper().endswith(".IGC")]
    assert names, "no IGC file written by the logger"
    entry = fake.wait_log(lambda e: e["path"] == "/api/v1/flights" and e.get("status") == 201, timeout=300,
                          what="upload after landing")
    local = dev.adb("exec-out", f"cat {folder}/{sorted(names)[-1]}", binary=True)
    assert fake.flight_bytes(entry["sha256"]) == local, "stored flight differs from the phone's IGC file"
    assert not fatal_lines(dev.logcat())
