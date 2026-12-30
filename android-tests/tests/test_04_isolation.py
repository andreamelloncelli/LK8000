# Separation from the other LK8000 builds and from the rest of the phone: own package, user id, folders,
# providers; uninstalling one build leaves the others' data; the ui build never touches /sdcard/LK8000.

import re

import pytest

from conftest import PACKAGE, apk, clear_data, grant_all
from lktest import lk

OTHERS = {"org.lk8000.sync": "LK8000-sync", "org.lk8000.debug": "LK8000-debug"}


def _uid(dev, package):
    m = re.search(r"(?:userId|appId)=(\d+)", dev.sh(f"dumpsys package {package}"))
    return int(m.group(1)) if m else None


@pytest.fixture
def side_by_side(app):
    dev = app
    for package, name in OTHERS.items():
        dev.uninstall(package)
        out = dev.install(apk(name), grant=True)
        assert "Success" in out, f"{name}: {out}"
    yield dev
    for package in OTHERS:
        dev.uninstall(package)


@pytest.mark.core
def test_builds_install_side_by_side_with_separate_ids_and_providers(side_by_side):
    dev = side_by_side
    packages = [PACKAGE] + list(OTHERS)
    uids = {p: _uid(dev, p) for p in packages}
    assert None not in uids.values() and len(set(uids.values())) == len(packages), uids
    for p in packages:
        info = dev.sh(f"dumpsys package {p}")
        authorities = set(re.findall(r"authority=([\w.]+)", info)) | set(re.findall(r"\[([\w.]+\.(?:file_provider|allfiles))\]", info))
        foreign = [a for a in authorities if (a.endswith("file_provider") or a.endswith("allfiles")) and not a.startswith(p + ".")]
        assert not foreign, f"{p} declares another build's provider: {foreign}"


@pytest.mark.core
def test_uninstalling_another_build_keeps_this_one_data(side_by_side):
    dev = side_by_side
    dev.start()
    lk.wait_splash(dev)
    dev.stop()
    dev.run_as("echo fictitious > files/keep-03.txt")
    dev.sh(f"echo marker > {dev.external_dir()}/_Logger/keep-03.igc")
    dev.uninstall("org.lk8000.sync")
    assert not dev.installed("org.lk8000.sync")
    assert "fictitious" in dev.run_as("cat files/keep-03.txt")
    assert "marker" in dev.sh(f"cat {dev.external_dir()}/_Logger/keep-03.igc")


@pytest.mark.core
def test_private_files_are_not_readable_by_other_users(app):
    dev = app
    dev.start()
    lk.wait_splash(dev)
    dev.run_as("echo fictitious > files/keep-04.txt")
    if dev.sh("id -u").strip() == "0":
        pytest.skip("adb shell runs as root on this image (adb unroot not effective): cannot act as another user")
    rc, out = dev.sh_rc(f"cat /data/data/{PACKAGE}/files/keep-04.txt")
    assert "fictitious" not in out, "the shell user (another uid) can read the app's private files"
    if dev.api >= 30:
        # since Android 11 other apps cannot list this app's external folder; the shell is exempt, so the
        # check uses the package manager's view instead: no storage permission that would open it
        info = dev.sh(f"dumpsys package {PACKAGE}")
        assert "MANAGE_EXTERNAL_STORAGE: granted=true" not in info


@pytest.mark.core
def test_ui_build_never_touches_the_shared_legacy_folder(dev, installed):
    """/sdcard/LK8000 belongs to older LK8000 installs; LKDistribution migrates and may delete it, but the
    sync and ui test builds must leave it alone (LKDistribution.copyLKDistribution, testBuild)."""
    dev.stop()
    clear_data(dev)
    grant_all(dev)
    legacy = "/sdcard/LK8000"
    dev.sh(f"rm -rf {legacy}; mkdir -p {legacy}/_Configuration {legacy}/_Logger")
    dev.sh(f"echo fictitious > {legacy}/_Configuration/flight-01.prf; echo marker > {legacy}/_Logger/flight-01.igc")
    before = dev.sh(f"ls -lR {legacy}")
    try:
        dev.logcat_clear()
        dev.start()
        lk.wait_splash(dev)
        after = dev.sh(f"ls -lR {legacy}")
        assert after == before, "the legacy folder changed"
        assert "flight-01" not in dev.sh(f"ls -R {dev.external_dir()}"), "legacy files copied into the ui build"
    finally:
        dev.stop()
        dev.sh(f"rm -rf {legacy}")
