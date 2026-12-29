# Backup and phone-to-phone transfer rules (res/xml/data_extraction_rules.xml): the Soar Studio refresh token
# must not move to another phone, where reuse detection would revoke the device.
# Simulated on one emulator with Android's test transports ("Test backup and restore", developer.android.com):
# back up, uninstall, reinstall (which restores), and look at what came back.

import time

import pytest

from conftest import PACKAGE, apk

LOCAL = "com.android.localtransport/.LocalTransport"
D2D = "com.google.android.gms/.backup.migrate.service.D2dTransport"
FICTITIOUS_LINK = '{"account_name":"pilot-01","origin":"https://10.0.2.2:8443","refresh_token":"sst_r_fictitious"}'


def _seed(dev):
    """A fictitious token file, a file only the transfer rules include, a file every rule includes."""
    dev.run_as(f"mkdir -p files/_Configuration && echo '{FICTITIOUS_LINK}' > files/soarsync-link.json "
               "&& chmod 600 files/soarsync-link.json && echo fictitious > files/keep-06.txt "
               "&& echo fictitious > files/_Configuration/flight-01.prf")


def _backup_and_reinstall(dev, transport, setup):
    """Returns the restored file list ("" when the transport is missing or the backup did not run)."""
    dev.sh("bmgr enable true")
    for command in setup:
        dev.sh(command)
    dev.sh(f"bmgr transport {transport}")
    if f"* {transport}" not in dev.sh("bmgr list transports"):
        return ""
    dev.sh(f"bmgr init {transport}", timeout=120)
    out = dev.sh(f"bmgr backupnow {PACKAGE}", timeout=300)
    if "Success" not in out:
        return ""
    dev.sh(f"pm uninstall --user 0 {PACKAGE}")
    out = dev.adb("install", "-t", str(apk("LK8000-ui")), timeout=600, check=False)
    assert "Success" in out, out
    # restore at install may not run on a test transport: ask for it from the newest backup set
    sets = dev.sh("bmgr list sets")
    token = next((line.split(":")[0].strip() for line in sets.splitlines() if ":" in line), None)
    if token:
        dev.sh(f"bmgr restore {token} {PACKAGE}", timeout=180)
    end = time.time() + 60
    files = ""
    while time.time() < end:
        files = dev.run_as("ls -R files 2>/dev/null")
        if "flight-01.prf" in files or "keep-06" in files:
            break
        time.sleep(2)
    return files


@pytest.fixture
def seeded(app):
    if app.api < 31:
        pytest.skip("data extraction rules apply from Android 12")
    _seed(app)
    yield app
    app.sh("settings put secure backup_enable_d2d_test_mode 0")
    app.sh("settings delete secure backup_local_transport_parameters")


def test_cloud_backup_does_not_carry_the_token(seeded):
    files = _backup_and_reinstall(seeded, LOCAL, ["settings put secure backup_local_transport_parameters 'is_encrypted=true'"])
    if "flight-01.prf" not in files:
        pytest.skip(f"the local transport restored nothing: {files!r}")
    assert "soarsync-link.json" not in files, "the refresh token file was restored from a cloud backup"


def test_phone_to_phone_transfer_does_not_carry_the_token(seeded):
    """Device-to-device rules: the local transport in device-transfer mode, else Google's D2D test transport."""
    files = _backup_and_reinstall(seeded, LOCAL, [
        "settings put secure backup_local_transport_parameters 'is_encrypted=true,is_device_transfer=true'"])
    if "keep-06" not in files:
        _seed(seeded)
        files = _backup_and_reinstall(seeded, D2D, ["settings put secure backup_enable_d2d_test_mode 1"])
    if "keep-06" not in files:
        pytest.skip(f"no transport applied the device-transfer rules on this image; restored: {files!r}")
    assert "soarsync-link.json" not in files, "the refresh token file was restored by a phone-to-phone transfer"
