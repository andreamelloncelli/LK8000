# Multi-step flows shared by several tests: start to the map, pair with the fake Soar Studio,
# make a fictitious IGC flight.

import hashlib
import random
import re
import time

from . import fake, lk, ocr

DOCTEST_SUMMARY = re.compile(r"test cases:\s*(\d+)\s*\|\s*(\d+) passed\s*\|\s*(\d+) failed")


def start_to_map(dev):
    dev.start()
    return lk.enter_sim(dev)


def pair(dev, approve=True):
    """Map > Soar Studio panel > Connect; the fake server approves (or refuses) the code.
    Returns the user code shown. Leaves the panel open."""
    lk.open_soar_panel(dev)
    lk.tap_text(dev, "Connect", until="Confirm this code")
    grant = fake.wait_pending_grant()
    if approve:
        fake.approve(grant["user_code"])
        lk.wait_for(dev, "Connected to pilot-01", timeout=60)
    else:
        fake.deny(grant["user_code"])
        lk.wait_for(dev, "Refused on the website", timeout=60)
    return grant["user_code"]


def make_igc(seed, points=600):
    """A fictitious IGC flight (no real pilot, glider or place names), different for every seed."""
    rnd = random.Random(seed)
    lines = ["AXLKT01 emulator test flight", "HFDTEDATE:010126,01", "HFPLTPILOTINCHARGE:flight-01",
             "HFGTYGLIDERTYPE:test-glider", "HFGIDGLIDERID:TEST-01", f"LXLKTSEED{seed}"]
    lat, lon, alt = 45.0 + rnd.random() / 10, 9.0 + rnd.random() / 10, 1000
    t = 10 * 3600

    def dm(value, width):
        deg = int(value)
        minutes = (value - deg) * 60
        return f"{deg:0{width}d}{int(minutes):02d}{int(minutes % 1 * 1000):03d}"

    for _ in range(points):
        lat += rnd.uniform(-0.0003, 0.0003)
        lon += rnd.uniform(-0.0003, 0.0003)
        alt = max(300, alt + rnd.randint(-3, 4))
        hh, mm, ss = t // 3600, t // 60 % 60, t % 60
        lines.append(f"B{hh:02d}{mm:02d}{ss:02d}{dm(lat, 2)}N{dm(lon, 3)}EA{alt:05d}{alt:05d}")
        t += 1
    data = ("\r\n".join(lines) + "\r\n").encode()
    return data, hashlib.sha256(data).hexdigest()


def push_flight(dev, tmp_path, name, data):
    """Copies a flight into the app's logger folder; returns the time it was written."""
    local = tmp_path / name
    local.write_bytes(data)
    folder = dev.external_dir() + "/_Logger"
    dev.sh(f"mkdir -p {folder}")
    dev.adb("push", str(local), f"{folder}/{name}", timeout=120)
    return time.time()


def wait_settled(written_at, settle_s=62):
    """LK8000 leaves a logger file alone until it is 60 s old (SoarSync/FlightIndex.h kSettleSeconds)."""
    while time.time() < written_at + settle_s:
        time.sleep(1)


def doctest_summary(logcat_text):
    m = None
    for m in DOCTEST_SUMMARY.finditer(logcat_text):
        pass
    if m is None:
        return None
    return {"cases": int(m.group(1)), "passed": int(m.group(2)), "failed": int(m.group(3)),
            "success": "Status: SUCCESS" in logcat_text}


def screen_has(dev, caption):
    return ocr.find(dev.screenshot("check " + caption), caption) is not None
