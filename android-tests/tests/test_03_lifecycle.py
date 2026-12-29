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
    dev = on_map
    pid = dev.pid()
    dev.sh("settings put system accelerometer_rotation 0")
    try:
        dev.sh("settings put system user_rotation 1")
        end = time.time() + 30
        image = dev.screenshot("landscape")
        while time.time() < end and image.width < image.height:
            time.sleep(1)
            image = dev.screenshot("landscape")
        assert image.width > image.height, "screen did not turn"
        lk.wait_map(dev, timeout=60)
        assert dev.pid() == pid, "activity was restarted by the rotation"
    finally:
        dev.sh("settings put system user_rotation 0")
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
    dev = on_map
    dev.run_as("echo fictitious > files/keep-02.txt")
    dev.key("KEYCODE_HOME")
    time.sleep(2)
    dev.sh(f"am kill {PACKAGE}")
    end = time.time() + 20
    while time.time() < end and dev.pid() is not None:
        time.sleep(1)
    assert dev.pid() is None, "background process was not killed"
    dev.start()
    lk.enter_sim(dev)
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
