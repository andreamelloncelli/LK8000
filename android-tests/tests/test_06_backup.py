# Backup and phone-to-phone transfer rules (res/xml/data_extraction_rules.xml, backup_rules.xml): the Soar
# Studio refresh token must not move to another phone, where reuse detection would revoke the device.
# Simulated on one emulator with Android's own test transports, as in developer.android.com "Test backup and
# restore": back up, uninstall, reinstall (which restores), and look at what came back.

import time

import pytest

from conftest import PACKAGE, apk

D2D = "com.google.android.gms/.backup.migrate.service.D2dTransport"
LOCAL = "com.android.localtransport/.LocalTransport"
FICTITIOUS_LINK = '{"account_name":"pilot-01","origin":"https://10.0.2.2:8443","refresh_token":"sst_r_fictitious"}'


def _seed(dev):
    dev.run_as(f"mkdir -p files && echo '{FICTITIOUS_LINK}' > files/soarsync-link.json && chmod 600 files/soarsync-link.json")
    dev.run_as("echo fictitious > files/keep-06.txt")


def _backup_and_reinstall(dev, transport, setup):
    dev.sh("bmgr enable true")
    for command in setup:
        dev.sh(command)
    dev.sh(f"bmgr transport {transport}")
    dev.sh(f"bmgr init {transport}", timeout=120)
    if f"* {transport}" not in dev.sh("bmgr list transports"):
        pytest.skip(f"transport {transport} not available on this image")
    out = dev.sh(f"bmgr backupnow {PACKAGE}", timeout=300)
    if "Success" not in out:
        pytest.skip(f"backup did not run: {out.strip()[-300:]}")
    dev.sh(f"pm uninstall --user 0 {PACKAGE}")
    out = dev.adb("install", "-t", str(apk("LK8000-ui")), timeout=600, check=False)
    assert "Success" in out, out
    end = time.time() + 60
    while time.time() < end and "keep-06" not in dev.run_as("ls files 2>/dev/null"):
        time.sleep(2)
    return dev.run_as("ls files 2>/dev/null")


@pytest.fixture
def seeded(app):
    if app.api < 31:
        pytest.skip("data extraction rules apply from Android 12")
    _seed(app)
    yield app
    app.sh("settings put secure backup_enable_d2d_test_mode 0")


def test_phone_to_phone_transfer_does_not_carry_the_token(seeded):
    files = _backup_and_reinstall(seeded, D2D, ["settings put secure backup_enable_d2d_test_mode 1"])
    if "keep-06" not in files:
        pytest.skip(f"nothing was restored by the D2D test transport: {files!r}")
    assert "soarsync-link.json" not in files, "the refresh token file was restored by a phone-to-phone transfer"


def test_cloud_backup_does_not_carry_the_token(seeded):
    files = _backup_and_reinstall(seeded, LOCAL, ["settings put secure backup_local_transport_parameters 'is_encrypted=true'"])
    assert "soarsync-link.json" not in files, "the refresh token file was restored from a cloud backup"
