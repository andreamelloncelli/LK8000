# Install, first start and the start-up unit tests on the device: what packaging and the Android start path
# can break, and a Linux run cannot show.

import json
import os
import re
import subprocess
import urllib.request
import zipfile
from datetime import datetime, timedelta, timezone

import pytest

from conftest import APKS, apk, fatal_lines
from lktest import flows, lk, system


def test_apk_carries_native_libraries_for_phones_and_emulators():
    """Packaging: one native library set per ABI the APK claims (arm64 phones, x86_64 emulator)."""
    names = zipfile.ZipFile(apk("LK8000-ui")).namelist()
    abis = {n.split("/")[1] for n in names if n.startswith("lib/") and n.endswith(".so")}
    assert {"arm64-v8a", "armeabi-v7a", "x86_64"} <= abis, abis
    for abi in abis:
        assert f"lib/{abi}/libLK8000.so" in names or any(n.startswith(f"lib/{abi}/") and "LK8000" in n for n in names), abi


@pytest.mark.core
def test_first_start_asks_permissions_and_reaches_the_map(clean):
    """The main flow once: install state clean, permission dialogs allowed by touch, start screen, SIM, map;
    the data files are copied into the app's own folder; no crash."""
    dev = clean
    dev.start()
    answered = system.answer_permissions(dev, allow=True, timeout=90)
    assert answered, "no runtime permission dialog was shown on a first start"
    lk.enter_sim(dev)
    files = dev.sh(f"ls {dev.external_dir()}/_Configuration {dev.external_dir()}/_Polars")
    assert "DEMO.prf" in files, files
    log = dev.logcat()
    assert re.search(r"Program data directory :\s+<.*/Android/data/org\.lk8000\.ui/files/>", log), \
        "LK8000 did not use its own app folder"
    assert not fatal_lines(log)


@pytest.mark.xfail(strict=True, reason="AG-37: 3 of the app's own start-up tests are not adapted to Android")
def test_startup_unit_tests_pass_on_the_device(app):
    """Debug builds run every doctest test at start-up (Android/Main.cpp); here compiled for this ABI and with
    the Android paths (token store, certificate store). The Linux run of the same tests does not cover those."""
    dev = app
    dev.start()
    lk.wait_splash(dev)
    log = dev.logcat()
    summary = flows.doctest_summary(log)
    assert summary is not None, "no doctest summary in logcat"
    failed = [line for line in log.splitlines() if "ERROR:" in line and "LK8000" in line][:20]
    assert summary["failed"] == 0 and summary["success"], (summary, failed)
    assert summary["cases"] >= 90, summary


def test_reinstall_over_itself_keeps_data(app, installed):
    """Update path: `install -r` of the same package keeps profiles, logger files and the private files."""
    dev = app
    flows.start_to_map(dev)
    dev.stop()
    ext = dev.external_dir()
    dev.sh(f"echo marker > {ext}/_Logger/keep-01.igc")
    dev.run_as("echo fictitious > files/keep-01.txt")
    out = dev.install(installed, replace=True)
    assert "Success" in out, out
    assert "marker" in dev.sh(f"cat {ext}/_Logger/keep-01.igc")
    assert "fictitious" in dev.run_as("cat files/keep-01.txt")
    assert dev.run_as("cat files/soarsync-server.txt").strip().startswith("https://")


def _cert_not_before(path):
    """Start of validity of the APK's signing certificate (keytool -printcert)."""
    out = subprocess.run(["keytool", "-printcert", "-jarfile", str(path)], capture_output=True, text=True,
                         env={**os.environ, "LC_ALL": "C", "LANG": "C"}).stdout
    m = re.search(r"Valid from: (.+?) until:", out)
    return datetime.strptime(m.group(1).strip(), "%a %b %d %H:%M:%S %Z %Y") if m else None


@pytest.mark.xfail(strict=True, reason="AG-38: each CI build signs with a new debug key")
def test_published_test_apks_are_signed_with_one_key():
    """Same app across builds: a key kept from one build to the next was made before the build. The debug
    key a runner generates for itself starts its validity at the build, so the next build of the same app has
    another key and cannot be installed over this one (the pilot must uninstall: profiles, flights and the
    Soar Studio link are lost). Compared: the certificate's start of validity and the time the APK was
    published to its pre-release (GitHub API)."""
    repo = os.environ.get("GITHUB_REPOSITORY") or subprocess.run(
        ["git", "config", "--get", "remote.origin.url"], capture_output=True, text=True).stdout.strip()
    repo = re.sub(r"(\.git)?$", "", re.sub(r".*github\.com[:/]", "", repo))
    try:
        with urllib.request.urlopen(f"https://api.github.com/repos/{repo}/releases/tags/ui-test", timeout=20) as r:
            assets = json.load(r)["assets"]
    except Exception as e:
        pytest.skip(f"release information not reachable: {e}")
    published = next(datetime.strptime(a["updated_at"], "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=timezone.utc)
                     for a in assets if a["name"] == "LK8000-ui.apk")
    not_before = _cert_not_before(APKS / "LK8000-ui.apk")
    assert not_before is not None
    not_before = not_before.replace(tzinfo=timezone.utc) if not_before.tzinfo is None else not_before
    assert published - not_before > timedelta(days=2), \
        f"the signing key was made at build time ({not_before:%Y-%m-%d %H:%M} UTC, APK published {published:%Y-%m-%d %H:%M} UTC)"
