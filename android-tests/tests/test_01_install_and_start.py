# Install, first start and the start-up unit tests on the device: what packaging and the Android start path
# can break, and a Linux run cannot show.

import re
import subprocess
import zipfile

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


def _cert(path):
    out = subprocess.run(["keytool", "-printcert", "-jarfile", str(path)], capture_output=True, text=True).stdout
    m = re.search(r"SHA256:\s*([0-9A-F:]+)", out)
    return m.group(1) if m else None


def test_published_test_apks_are_signed_with_one_key():
    """The workflows sign with the runner's debug key, created fresh on every run: then each new APK of the
    same package cannot be installed over the previous one (INSTALL_FAILED_UPDATE_INCOMPATIBLE) and the pilot
    must uninstall it, losing profiles, flights and the Soar Studio link. The three published test APKs come
    from three runs of the same signing setup, so their certificates show whether the key is fixed."""
    certs = {name: _cert(APKS / f"{name}.apk") for name in ("LK8000-ui", "LK8000-sync", "LK8000-debug")
             if (APKS / f"{name}.apk").exists()}
    if len(certs) < 2:
        import pytest
        pytest.skip("needs at least two published APKs")
    assert len(set(certs.values())) == 1, f"signing certificates differ between runs: {certs}"
