# Android lifecycle: background and return, rotation, process death, Back, the foreground-service notification.
# The activity handles configuration changes itself (manifest configChanges) and has no saved state.

import time

import pytest

from conftest import PACKAGE, fatal_lines
from lktest import lk, ocr


@pytest.fixture
def on_map(app):
    app.start()
    lk.enter_sim(app)
    return app


def test_background_and_return_keeps_the_same_process(on_map):
    dev = on_map
    pid = dev.pid()
    dev.key("KEYCODE_HOME")
    end = time.time() + 15
    while time.time() < end and dev.focused_package() == PACKAGE:
        time.sleep(1)
    assert dev.focused_package() != PACKAGE
    dev.start()
    lk.wait_map(dev, timeout=60)
    assert dev.pid() == pid, "the app restarted instead of resuming"
    assert not fatal_lines(dev.logcat())


def test_rotation_is_handled_in_place(on_map):
    """LK8000 asks for SCREEN_ORIENTATION_SENSOR by default: the phone is turned through the emulator's
    accelerometer (gravity along x = landscape)."""
    dev = on_map
    pid = dev.pid()
    try:
        dev.adb("emu", "sensor", "set", "acceleration", "9.77622:0:0.813417", check=False)
        end = time.time() + 30
        image = dev.screenshot("landscape")
        while time.time() < end and image.width < image.height:
            time.sleep(1)
            image = dev.screenshot("landscape")
        assert image.width > image.height, "screen did not turn"
        lk.wait_map(dev, timeout=60)
        assert dev.pid() == pid, "activity was restarted by the rotation"
    finally:
        dev.adb("emu", "sensor", "set", "acceleration", "0:9.77622:0.813417", check=False)
    lk.wait_map(dev, timeout=60)
    assert not fatal_lines(dev.logcat())


def test_back_does_not_close_the_app(on_map):
    dev = on_map
    pid = dev.pid()
    dev.key("KEYCODE_BACK")
    time.sleep(2)
    assert dev.pid() == pid
    assert dev.focused_package() == PACKAGE, dev.focused_package()


def test_process_death_in_background_then_clean_start(on_map):
    """Android ends background processes under memory pressure; LK8000's foreground service protects it from
    `am kill`, so the end is simulated with a kill from inside the app's own user (run-as)."""
    dev = on_map
    dev.run_as("echo fictitious > files/keep-02.txt")
    dev.key("KEYCODE_HOME")
    pid = dev.pid()
    # as the app's own user; on images where adb is root (API 23) directly
    dev.sh(f"kill -9 {pid}") if dev.sh("id -u").strip() == "0" else dev.run_as(f"kill -9 {pid}")
    end = time.time() + 20
    while time.time() < end and dev.pid() == pid:
        time.sleep(1)
    # the sticky foreground service may bring a new process up by itself: either way the old one is gone
    assert dev.pid() != pid, "the process survived kill -9"
    dev.start()
    # a new process started by the sticky service shows the start screen or, if already past it, the map
    end = time.time() + 240
    while time.time() < end:
        image = dev.screenshot("after restart")
        if lk.menu_icon(image):
            break
        if ocr.find(image, "SIM", exact=True):
            lk.enter_sim(dev)
            break
        time.sleep(2)
    lk.wait_map(dev, timeout=60)
    assert "fictitious" in dev.run_as("cat files/keep-02.txt")
    assert not fatal_lines(dev.logcat())


def test_foreground_service_notification_shown(on_map):
    dev = on_map
    out = dev.sh(f"dumpsys activity services {PACKAGE}")
    assert "MyService" in out and "isForeground=true" in out, out[-1500:]
    notes = dev.sh("dumpsys notification --noredact")
    assert "LK8000 is running" in notes or f"pkg={PACKAGE}" in notes


def test_screen_off_and_on_resumes(on_map):
    dev = on_map
    pid = dev.pid()
    dev.key("KEYCODE_POWER")
    time.sleep(3)
    dev.key("KEYCODE_WAKEUP")
    dev.sh("wm dismiss-keyguard")
    dev.key("KEYCODE_MENU")
    lk.wait_map(dev, timeout=60)
    assert dev.pid() == pid
    assert ocr.find(dev.screenshot("after wake"), "FATAL") is None
