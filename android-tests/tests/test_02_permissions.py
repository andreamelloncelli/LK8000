# Runtime permissions: Android's own dialogs (UI Automator) and what LK8000 does with each answer.
# LK8000.java: onRequestPermissionsResult says "exit the app if one permission is not granted", but the native
# side (lk8000.cpp Startup) only waits for an answer and carries on; LKDistribution is copied only when all
# are granted. MyService catches the exception of startForeground, which Android 14+ throws without location.

import time

import pytest

from conftest import fatal_lines, grant_all
from lktest import lk, ocr, system


def _app_state(dev, seconds=40):
    """After the answers: is the process alive, what is on screen, are the data files there."""
    end = time.time() + seconds
    shown = ""
    while time.time() < end:
        image = dev.screenshot("after answers")
        shown = ocr.all_text(image)
        if ocr.find(image, "SIM"):
            break
        time.sleep(3)
    files = dev.sh(f"ls {dev.external_dir()}/_Configuration 2>&1")
    return dev.pid() is not None, shown, "DEMO.prf" in files


@pytest.mark.core
@pytest.mark.xfail(strict=True, reason="AG-29 item 3: after a refusal the app runs without its data files")
def test_all_permissions_denied_the_app_exits_or_starts_with_its_data(clean):
    """Expected (comment in LK8000.java): with a permission refused the app exits. Not acceptable: it keeps
    running without its data files (no profiles, polars, waypoints), or crashes."""
    dev = clean
    dev.start()
    answered = system.answer_permissions(dev, allow=False, timeout=90)
    assert answered, "no permission dialog shown"
    alive, shown, data = _app_state(dev)
    log = dev.logcat()
    assert not fatal_lines(log), fatal_lines(log)[:2]
    assert "ForegroundServiceDidNotStartInTimeException" not in log
    assert (not alive) or data, f"app running without its data files after refusal; screen: {shown[:200]!r}"


@pytest.mark.core
def test_location_denied_others_allowed_no_crash(clean):
    """Location refused, the rest allowed: on Android 14+ the foreground service of type location cannot start;
    the app must not be killed for it (ForegroundServiceDidNotStartInTimeException) within a minute."""
    dev = clean
    dev.start()
    system.answer_permissions(dev, allow=True, timeout=90, only=lambda msg: "location" not in msg.lower())
    alive, shown, data = _app_state(dev, seconds=70)
    log = dev.logcat()
    assert "ForegroundServiceDidNotStartInTimeException" not in log, "killed: foreground service not started"
    assert not fatal_lines(log), fatal_lines(log)[:2]
    assert alive, "the app process is gone"


@pytest.mark.xfail(strict=True, reason="AG-29 item 3: after a refusal the app runs without its data files")
def test_notification_permission_denied_alone(clean):
    """Android 13+: only the notification permission refused (a common choice). The app should still start
    normally: the notification is not needed to fly."""
    dev = clean
    if dev.api < 33:
        pytest.skip("notification permission exists from Android 13")
    grant_all(dev, except_=("android.permission.POST_NOTIFICATIONS",))
    dev.start()
    answered = system.answer_permissions(dev, allow=False, timeout=60)
    alive, shown, data = _app_state(dev)
    log = dev.logcat()
    assert not fatal_lines(log)
    assert alive and data, f"answers {answered}; alive={alive} data files={data}; screen {shown[:200]!r}"


def test_permission_revoked_while_running_restarts_clean(app):
    """Android kills the process when a permission is revoked; the next start must work."""
    dev = app
    dev.start()
    lk.enter_sim(dev)
    dev.sh("pm revoke org.lk8000.ui android.permission.ACCESS_FINE_LOCATION")
    end = time.time() + 20
    while time.time() < end and dev.pid() is not None:
        time.sleep(1)
    grant_all(dev)
    dev.start()
    lk.enter_sim(dev)
    assert not fatal_lines(dev.logcat())
