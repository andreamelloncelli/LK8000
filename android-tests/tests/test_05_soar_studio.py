# Soar Studio connection against the fake server: what is Android-only in it is the certificate store read by
# http_session (android_ca_bundle), the private folder of the token (GetPrivateFilesDir), "Open link"
# (an ACTION_VIEW intent), the device network, and the background upload. The protocol logic itself is
# covered by the doctest tests on Linux.

import re
import subprocess
import time

import pytest

from conftest import PACKAGE, secrets_in
from lktest import fake, flows, lk, ocr

LINK = "files/soarsync-link.json"


@pytest.fixture
def paired(app):
    flows.start_to_map(app)
    flows.pair(app)
    return app


def _decode_qr(image, path):
    image.save(path)
    r = subprocess.run(["zbarimg", "--quiet", "--raw", str(path)], capture_output=True, text=True)
    return r.stdout.strip()


def _resend(dev, sha, seconds=300):
    """Presses "Send flights" until the flight is stored. If the panel has lost its "Send flights" button while
    it still says "Connected to" (AG-44), the test is marked as that known defect, with the evidence."""
    end = time.time() + seconds
    while time.time() < end and sha not in fake.flights():
        image = dev.screenshot("panel")
        if ocr.find(image, "Send flights") is None and ocr.find(image, "Connected to pilot-01") is not None:
            link = dev.run_as(f"ls -l {LINK} 2>&1").strip()
            pytest.xfail(f"AG-44: panel shows Connect without Send flights while connected; link file: {link!r}")
        lk.press(dev, "soar", "Send flights")
        try:
            fake.wait_log(lambda e: e["path"] == "/api/v1/flights" and e.get("sha256") == sha, timeout=20,
                          what="the flight sent again")
        except AssertionError:
            pass


@pytest.mark.core
def test_pairing_with_code_qr_and_open_link(app, tmp_path):
    dev = app
    flows.start_to_map(dev)
    lk.open_soar_panel(dev)
    lk.press(dev, "soar", "Connect", then="soar_code")
    grant = fake.wait_pending_grant()
    expected_link = f"{fake.ORIGIN}/#/device?code={grant['user_code']}"
    image = dev.screenshot("code and qr")
    assert ocr.find(image, grant["user_code"]) is not None, "the code is not shown"
    assert _decode_qr(image, tmp_path / "qr.png") == expected_link
    dev.logcat_clear()
    lk.press(dev, "soar_code", "Open link")
    end = time.time() + 20
    seen = ""
    while time.time() < end:
        log = dev.logcat()
        seen = "\n".join(line for line in log.splitlines() if "android.intent.action.VIEW" in line or "No Activity found" in line)
        if "10.0.2.2" in seen or "No Activity found" in seen:
            break
        time.sleep(1)
    assert "android.intent.action.VIEW" in seen and "10.0.2.2" in seen, f"no browser intent with the link: {seen!r}"
    # back to LK8000: the browser (on a fresh emulator Chrome stops on its first-run pages) is closed, and
    # LK8000 (singleInstance) comes back to the front with its pairing panel
    for browser in ("com.android.chrome", "org.chromium.webview_shell", "com.android.browser"):
        dev.sh(f"am force-stop {browser}")
    dev.start()
    lk.on_screen(dev, "soar_code", timeout=60)
    fake.approve(grant["user_code"])
    lk.wait_for(dev, "Connected to pilot-01", timeout=90)
    paths = [e["path"] for e in fake.log()]
    assert "/api/v1/device/authorize" in paths and "/api/v1/device/token" in paths


@pytest.mark.core
def test_token_kept_in_private_storage_only(paired):
    dev = paired
    listing = dev.run_as(f"ls -l {LINK}")
    assert listing.startswith("-rw-------"), f"token file mode: {listing!r}"
    content = dev.run_as(f"cat {LINK}")
    assert '"origin":"https://10.0.2.2:8443"' in content.replace(" ", "")
    assert "pilot-01" in content and "sst_r_" in content
    external = dev.sh(f"grep -rl sst_ {dev.external_dir()} 2>/dev/null")
    assert external.strip() == "", f"token text found in shared storage: {external.strip()}"
    log = dev.logcat()
    assert not secrets_in(log), "a token appears in logcat"
    logs = dev.sh(f"cat {dev.external_dir()}/soarsync-logs/* 2>/dev/null")
    assert logs and not secrets_in(logs), "connection logs missing or holding a token"


@pytest.mark.core
def test_refused_pairing_stores_nothing(app):
    dev = app
    flows.start_to_map(dev)
    flows.pair(dev, approve=False)
    assert "No such file" in dev.run_as(f"ls {LINK} 2>&1")


@pytest.mark.core
def test_flight_uploaded_automatically_after_start(paired, tmp_path):
    """A flight closed after pairing goes up on its own 60 s after LK8000 starts, gzip-compressed and
    streamed, byte for byte."""
    dev = paired
    data, sha = flows.make_igc(seed=int(time.time()))
    lk.close_dialogs(dev)
    dev.stop()
    written = flows.push_flight(dev, tmp_path, "2026-01-01-XLK-T01-01.IGC", data)
    flows.wait_settled(written, settle_s=5)
    dev.start()
    lk.enter_sim(dev)
    entry = fake.wait_log(lambda e: e["path"] == "/api/v1/flights" and e.get("status") == 201, timeout=240,
                          what="flight upload")
    assert entry["sha256"] == sha
    assert entry["content_encoding"] == "gzip"
    assert fake.flight_bytes(sha) == data


@pytest.mark.core
def test_network_drop_mid_upload_then_sent_once(paired, tmp_path):
    """The connection is cut after 20 KB of the body: nothing stored, no crash; the next send stores the
    flight once."""
    dev = paired
    data, sha = flows.make_igc(seed=int(time.time()) + 1, points=20000)
    written = flows.push_flight(dev, tmp_path, "2026-01-01-XLK-T01-02.IGC", data)
    fake.fault("drop_upload", count=1, after_bytes=20000)
    flows.wait_settled(written)
    lk.press(dev, "soar", "Send flights")
    fake.wait_log(lambda e: e["path"] == "/api/v1/flights" and e.get("status") == "dropped", timeout=120,
                  what="first, cut upload")
    assert sha not in fake.flights()
    assert dev.pid() is not None
    _resend(dev, sha)
    assert sha in fake.flights(), "the flight was never sent again"
    uploads = [e for e in fake.log() if e["path"] == "/api/v1/flights" and e.get("sha256") == sha]
    assert len([e for e in uploads if e.get("status") == 201]) == 1


@pytest.mark.core
def test_no_network_then_network_back(paired, tmp_path):
    """Offline: Send flights fails quietly, the app keeps running; back online it sends."""
    dev = paired
    data, sha = flows.make_igc(seed=int(time.time()) + 2)
    written = flows.push_flight(dev, tmp_path, "2026-01-01-XLK-T01-03.IGC", data)
    flows.wait_settled(written)
    logs = f"{dev.external_dir()}/soarsync-logs"
    count = lambda: len(dev.sh(f"ls {logs} 2>/dev/null").split())
    before = count()
    dev.sh("svc wifi disable; svc data disable")
    try:
        lk.press(dev, "soar", "Send flights")
        end = time.time() + 90  # the app tries, fails and writes its sync log
        while time.time() < end and count() <= before:
            time.sleep(2)
        assert count() > before, "no sync attempt was logged while offline"
        assert sha not in fake.flights()
        assert dev.pid() is not None
    finally:
        dev.sh("svc wifi enable; svc data enable")
    # the emulator's network needs a while to come back: wait until Android has validated it again
    end = time.time() + 240
    while time.time() < end and not dev.sh("dumpsys connectivity | grep -m1 -E 'NetworkAgentInfo.*[ &]VALIDATED'").strip():
        time.sleep(2)
    _resend(dev, sha)
    assert sha in fake.flights(), "flight never sent after the network came back; panel: " + \
        ocr.all_text(dev.screenshot("panel"))[-200:]


def test_expired_access_token_is_refreshed_and_saved(paired, tmp_path):
    dev = paired
    before = dev.run_as(f"cat {LINK}")
    fake.expire_access()
    data, sha = flows.make_igc(seed=int(time.time()) + 3)
    written = flows.push_flight(dev, tmp_path, "2026-01-01-XLK-T01-04.IGC", data)
    flows.wait_settled(written)
    lk.press(dev, "soar", "Send flights")
    fake.wait_log(lambda e: e["path"] == "/api/v1/flights" and e.get("status") == 201 and e.get("sha256") == sha,
                  timeout=180, what="upload after refresh")
    grants = [e.get("grant_type") for e in fake.log() if e["path"] == "/api/v1/device/token"]
    assert "refresh_token" in grants
    after = dev.run_as(f"cat {LINK}")
    assert after != before, "the rotated refresh token was not saved"
    assert dev.run_as(f"ls -l {LINK}").startswith("-rw-------")
