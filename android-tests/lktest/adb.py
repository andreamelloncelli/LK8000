# Thin wrapper around adb for the tests: shell commands, files, screenshots, taps, logcat.
# Taps go to points found on the screen (OCR or UI Automator bounds), never to hand-written coordinates.

import io
import os
import re
import subprocess
import time

from PIL import Image

PACKAGE = os.environ.get("LK_PACKAGE", "org.lk8000.ui")
ACTIVITY = "org.LK8000.LK8000"


class AdbError(RuntimeError):
    pass


class Device:
    def __init__(self, serial=None):
        self.serial = serial or os.environ.get("ANDROID_SERIAL")
        self.shots = []          # every screenshot taken in the current test: (label, PNG bytes)
        self._api = None

    # ---- basics ---------------------------------------------------------------------------------
    def adb(self, *args, timeout=120, check=True, binary=False, input=None):
        cmd = ["adb"] + (["-s", self.serial] if self.serial else []) + list(args)
        r = subprocess.run(cmd, capture_output=True, timeout=timeout, input=input)
        if check and r.returncode != 0:
            raise AdbError(f"{' '.join(cmd)} -> {r.returncode}: {r.stderr.decode(errors='replace')[-500:]}")
        return r.stdout if binary else r.stdout.decode(errors="replace")

    def sh(self, command, timeout=120, check=False):
        """Runs a shell command on the device; returns stdout (adb shell exit codes are unreliable on API 23)."""
        return self.adb("shell", command, timeout=timeout, check=check)

    def sh_rc(self, command, timeout=120):
        """Runs a command and returns (exit code, output), read from an echoed marker."""
        out = self.sh(f"{command}; echo __rc=$?", timeout=timeout)
        m = re.search(r"__rc=(\d+)\s*$", out)
        return (int(m.group(1)) if m else -1), out[:m.start()] if m else out

    @property
    def api(self):
        if self._api is None:
            self._api = int(self.sh("getprop ro.build.version.sdk").strip())
        return self._api

    def wait_boot(self, timeout=600):
        self.adb("wait-for-device", timeout=timeout)
        end = time.time() + timeout
        while time.time() < end:
            if self.sh("getprop sys.boot_completed").strip() == "1":
                return
            time.sleep(2)
        raise AdbError("emulator did not finish booting")

    # ---- app --------------------------------------------------------------------------------------
    def installed(self, package=PACKAGE):
        return f"package:{package}" in self.sh(f"pm list packages {package}")

    def uninstall(self, package=PACKAGE):
        if self.installed(package):
            self.adb("uninstall", package, check=False, timeout=180)

    def install(self, apk, grant=False, replace=False, tries=4):
        """adb install; returns its output with errors. Retried: the emulator's package manager sometimes
        refuses a large APK right after boot (a fault of the environment, not of the APK)."""
        flags = (["-r"] if replace else []) + (["-g"] if grant else [])
        cmd = ["adb"] + (["-s", self.serial] if self.serial else []) + ["install"] + flags + [str(apk)]
        out = ""
        for attempt in range(tries):
            if self.api < 24:
                # the API 23 image has a small data partition: the APK waits on shared storage instead of a
                # second copy in /data/local/tmp
                self.adb("push", str(apk), "/sdcard/lk-install.apk", timeout=600, check=False)
                out = self.sh(f"pm install {' '.join(flags)} /sdcard/lk-install.apk", timeout=600)
                self.sh("rm -f /sdcard/lk-install.apk")
            if "Success" not in out:
                r = subprocess.run(cmd, capture_output=True, timeout=600)
                out = (r.stdout + r.stderr).decode(errors="replace")
            if "Success" in out:
                return out
            self.wait_package_manager()
        return out

    def wait_package_manager(self, timeout=240):
        """Waits until the package manager answers (the API 23 image sometimes restarts its system server
        shortly after booting)."""
        self.adb("wait-for-device", timeout=timeout, check=False)
        end = time.time() + timeout
        while time.time() < end:
            if "package:" in self.sh("pm path android", timeout=30):
                return True
            time.sleep(3)
        return False

    def start(self, package=PACKAGE):
        self.sh(f"am start -W -n {package}/{ACTIVITY}", timeout=60)

    def stop(self, package=PACKAGE):
        self.sh(f"am force-stop {package}")

    def pid(self, package=PACKAGE):
        out = self.sh(f"pidof {package}").strip()
        if out:
            return int(out.split()[0])
        # API 23: pidof may be missing
        for line in self.sh("ps").splitlines():
            if line.rstrip().endswith(" " + package):
                return int(line.split()[1])
        return None

    def focused_package(self):
        """Package of the window that has the focus ("" when none can be read)."""
        out = self.sh("dumpsys window | grep -E 'mCurrentFocus|mFocusedApp'")
        m = re.search(r"mCurrentFocus=Window\{\S+ (?:u\d+ )?([a-zA-Z0-9_.]+)/", out) or \
            re.search(r"mFocusedApp=.*?([a-zA-Z0-9_.]+)/", out)
        return m.group(1) if m else ""

    def run_as(self, command, package=PACKAGE):
        """A shell command inside the app's private folder (debuggable APKs only)."""
        return self.sh(f"run-as {package} sh -c '{command}'")

    def external_dir(self, package=PACKAGE):
        return f"/sdcard/Android/data/{package}/files"

    # ---- screen -------------------------------------------------------------------------------------
    def screenshot(self, label="screen") -> Image.Image:
        png = self.adb("exec-out", "screencap", "-p", binary=True, timeout=60)
        self.shots.append((label, png))
        return Image.open(io.BytesIO(png)).convert("RGB")

    def tap(self, x, y, press_ms=120):
        # a press of about 120 ms, like a finger: LK8000 ignores some zero-length clicks
        self.sh(f"input swipe {int(x)} {int(y)} {int(x)} {int(y)} {press_ms}")

    def long_press(self, x, y, ms=1500):
        self.sh(f"input swipe {int(x)} {int(y)} {int(x)} {int(y)} {ms}")

    def key(self, name):
        self.sh(f"input keyevent {name}")

    # ---- emulator console ------------------------------------------------------------------------------
    def geo_fix(self, lon, lat, alt_m, knots, course=0.0):
        """A GPS fix through the emulator console, as NMEA (GGA for position and height, RMC for speed and
        course): what the phone's own GPS provider would report. Returns the console's answer."""
        now = time.gmtime()
        hms = time.strftime("%H%M%S.00", now)

        def dm(value, width):
            deg = int(value)
            return f"{deg:0{width}d}{(value - deg) * 60:07.4f}"

        def sentence(body):
            check = 0
            for ch in body:
                check ^= ord(ch)
            return f"${body}*{check:02X}"

        gga = sentence(f"GPGGA,{hms},{dm(lat, 2)},N,{dm(lon, 3)},E,1,09,0.9,{alt_m:.1f},M,0.0,M,,")
        rmc = sentence(f"GPRMC,{hms},A,{dm(lat, 2)},N,{dm(lon, 3)},E,{knots:.1f},{course:.1f},"
                       f"{time.strftime('%d%m%y', now)},,,A")
        # "geo fix" carries the speed as its fifth value (knots); the NMEA sentences add course and height
        out = self.adb("emu", "geo", "fix", f"{lon:.6f}", f"{lat:.6f}", f"{alt_m:.0f}", "9", f"{knots:.1f}",
                       timeout=20, check=False)
        for nmea in (gga, rmc):
            out += self.adb("emu", "geo", "nmea", nmea, timeout=20, check=False)
        return out

    # ---- logs ---------------------------------------------------------------------------------------
    def logcat_clear(self):
        self.adb("logcat", "-c", check=False)

    def logcat(self):
        return self.adb("logcat", "-d", "-v", "threadtime", timeout=120, check=False)
