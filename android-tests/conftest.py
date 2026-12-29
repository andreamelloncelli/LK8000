# pytest fixtures for the emulator suite: one device, the APK installed once per run, a clean app state for
# every test, and on failure a screenshot plus the logcat attached to the HTML report and saved to disk.

import base64
import os
import re
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).parent))
from lktest import fake  # noqa: E402
from lktest.adb import PACKAGE, Device  # noqa: E402

HERE = Path(__file__).parent
OUT = Path(os.environ.get("LK_OUT", HERE / "out"))
APKS = Path(os.environ.get("LK_APKS", OUT / "apks"))

RUNTIME_PERMISSIONS = [
    ("android.permission.ACCESS_FINE_LOCATION", 23),
    ("android.permission.ACCESS_COARSE_LOCATION", 23),
    ("android.permission.WRITE_EXTERNAL_STORAGE", 23),
    ("android.permission.BLUETOOTH_SCAN", 31),
    ("android.permission.BLUETOOTH_CONNECT", 31),
    ("android.permission.POST_NOTIFICATIONS", 33),
]


def apk(name):
    path = APKS / f"{name}.apk"
    if not path.exists():
        pytest.skip(f"{path} not present")
    return path


@pytest.fixture(scope="session")
def dev():
    d = Device()
    d.wait_boot()
    return d


@pytest.fixture(scope="session")
def installed(dev):
    """The LK8000-ui APK under test, installed once for the run (tests clear its data instead)."""
    path = apk("LK8000-ui")
    dev.wait_package_manager()
    dev.uninstall()
    out = dev.install(path, grant=True)
    assert "Success" in out, f"install failed: {out}"
    return path


def clear_data(dev, package=PACKAGE):
    """Private and external app data removed: the next start is a first start."""
    dev.sh(f"pm clear {package}")
    dev.sh(f"rm -rf /sdcard/Android/data/{package}")


def revoke_all(dev, package=PACKAGE):
    for perm, since in RUNTIME_PERMISSIONS:
        if dev.api >= since:
            dev.sh(f"pm revoke {package} {perm}")
    if dev.api >= 30:
        dev.sh(f"pm clear-permission-flags {package} android.permission.ACCESS_FINE_LOCATION user-set user-fixed")


def grant_all(dev, package=PACKAGE, except_=()):
    for perm, since in RUNTIME_PERMISSIONS:
        if dev.api >= since and perm not in except_:
            dev.sh(f"pm grant {package} {perm}")


def set_server(dev, origin=None):
    """Points the app at the fake Soar Studio: the address setting lives in files/soarsync-server.txt."""
    origin = origin or fake.ORIGIN
    dev.run_as(f"mkdir -p files && echo {origin} > files/soarsync-server.txt")


@pytest.fixture
def app(dev, installed):
    """Clean app state: data cleared, all runtime permissions granted, fake server reset and selected."""
    dev.stop()
    clear_data(dev)
    grant_all(dev)
    dev.shots.clear()
    dev.logcat_clear()
    fake.reset()
    set_server(dev)
    yield dev
    dev.stop()


@pytest.fixture
def clean(dev, installed):
    """Clean app state with no permission granted (permission tests answer the dialogs themselves)."""
    dev.stop()
    clear_data(dev)
    revoke_all(dev)
    dev.shots.clear()
    dev.logcat_clear()
    yield dev
    dev.stop()


def fatal_lines(logcat_text, package=PACKAGE):
    """Crash lines for the package: Java exceptions, native aborts, ANRs."""
    bad = []
    lines = logcat_text.splitlines()
    for i, line in enumerate(lines):
        if "FATAL EXCEPTION" in line or "ANR in " + package in line or \
                ("Fatal signal" in line) or ("DEBUG" in line and "pid:" in line and package in line):
            bad.append("\n".join(lines[i:i + 12]))
    return bad


def secrets_in(text):
    return re.findall(r"sst_[ar]_[A-Za-z0-9_-]{8,}", text)


@pytest.hookimpl(hookwrapper=True)
def pytest_runtest_makereport(item, call):
    outcome = yield
    report = outcome.get_result()
    if report.when != "call":
        return
    d = item.funcargs.get("dev") or item.funcargs.get("app") or item.funcargs.get("clean")
    keep_all = os.environ.get("LK_SHOTS_ALWAYS") == "1"
    if d is None or not (report.failed or keep_all):
        return
    folder = OUT / ("failures" if report.failed else "shots") / item.name
    folder.mkdir(parents=True, exist_ok=True)
    extras = getattr(report, "extras", [])
    try:
        from pytest_html import extras as html
    except ImportError:
        html = None
    try:
        d.screenshot("at end")
    except Exception as e:  # the emulator may be gone; the report still says why the test failed
        report.sections.append(("screenshot", f"no screenshot: {e}"))
    for i, (label, png) in enumerate(d.shots[-12:] if report.failed else d.shots):
        name = f"{i:02d}-{re.sub(r'[^a-zA-Z0-9]+', '-', label)[:40]}.png"
        (folder / name).write_bytes(png)
    if d.shots and html and report.failed:
        extras.append(html.png(base64.b64encode(d.shots[-1][1]).decode(), "screen at failure"))
    try:
        log = d.logcat()
        (folder / "logcat.txt").write_text(log)
        if html and report.failed:
            extras.append(html.text(log[-60000:], "logcat"))
    except Exception:
        pass
    try:
        (folder / "fake-soar-log.json").write_text(str(fake.log()))
    except Exception:
        pass
    report.extras = extras
