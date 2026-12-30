# LK8000 Android emulator tests

Automatic tests of the LK8000-ui APK on the official Android emulator, for what a Linux run of LK8000 cannot
prove: install and start on Android, permissions, lifecycle, storage and isolation from the other builds,
backup rules, the touch path of edit mode, and the Soar Studio connection as Android runs it (certificate
store, private folder, "Open link", device network, background upload). The plan, the Linux/Android table
and the reasons are in [docs/android-tests/PLAN.md](../docs/android-tests/PLAN.md).

The suite lives outside the app: it changes nothing in LK8000's code and drives the real APK from outside.

## How it sees the app

LK8000 draws its whole window itself (OpenGL), so Android's view tools cannot see its buttons.

- The emulator always runs at 1080x2400, 420 dpi (pixel_6 profile; `suite.sh` sets and checks it). At one
  resolution LK8000 puts each button in the same place, so `lktest/screens.py` keeps one map per screen,
  button name to position, calibrated once from screenshots. Before every tap the screen is identified by
  its own text (OCR, tesseract), so a layout that moved fails with "not on screen" instead of a blind tap.
- OCR finds what moves: list items, the Soar Studio row, the bottom-bar boxes. The menu icon and the
  bottom bar are found by their look (the round icon at the bottom right, the flat band around it).
- Android's own screens (permission dialogs) through UI Automator (`uiautomator dump`, resource ids).
- Checks read logcat, the app's private files through `run-as` (the APK is debuggable), its folder on shared
  storage, `dumpsys`, and the request log of the fake Soar Studio.

## Fake Soar Studio

`fake_soar/server.py` is a small HTTPS server written from the API description (OAuth device flow, bearer
tokens, flights and aircraft check and upload). It never uses Soar Studio's code. The app is pointed at it
without any build flag: the server address is an app setting stored in `files/soarsync-server.txt`, written with
`run-as` before each test (`https://10.0.2.2:8443`, the host as the emulator sees it). Its certificate comes from
a throw-away test authority made for each run (`fake_soar/make_certs.sh`), which `suite.sh` adds to the
emulator's system certificate folder by mounting a temporary copy of it; the emulator's disk is not changed.

A control port on `127.0.0.1:8444` (not reachable from the emulator) lets tests approve or refuse a code, cut an
upload after N bytes, answer busy, expire tokens, and read what the app sent. Tokens are never logged.

## Requirements

- Linux with KVM (`/dev/kvm` writable), or GitHub Actions (ubuntu runners have KVM).
- Android SDK with `platform-tools`, `emulator` and `system-images;android-35;google_apis;x86_64`.
  Only recent Android is tested: Android 6 (API 23, the APK's minimum) is out of scope by decision of
  2026-12-30. `google_apis` images, not Play Store ones: `adb root` is
  needed once per run to mount the test certificate folder.
- `tesseract-ocr`, `zbar-tools`, `openssl`, `curl`, a JDK (`keytool`), Python 3.10+ with
  `pip install -r android-tests/requirements.txt`.

Nothing is installed by the scripts: `run.sh` lists what is missing and stops.

## Usage

One command on a computer with KVM: starts a headless emulator, downloads the published APKs, installs the
APK, runs every test, writes the reports, and shuts the emulator down:

    android-tests/run.sh               # API 35
    android-tests/run.sh -k soar       # only some tests (any pytest argument)

On an emulator that is already running: `android-tests/suite.sh`.

To test another APK, put it in `android-tests/out/apks/LK8000-ui.apk` before running (the sync and debug APKs
are only used by the isolation tests).

On GitHub Actions the workflow `.github/workflows/android-emulator-tests.yml` runs on every push to
`android-tests` and by hand (Actions, "Android emulator tests", Run workflow), on API 35. The manual run
has a "pytest_args" field to run only some tests while working on them, for example `-m core` (the core
tests: first start, permissions, foreground service, isolation, Soar Studio pairing, upload, network loss)
or `-k soar`.

The reports of the last run are also attached to the pre-release `emulator-tests` of the repository
(`report-api-35.zip`).

## Reports

`android-tests/out/` (an artifact per API level on Actions):

- `report.html`: the HTML report, with the screenshot at the failure and the logcat inside each failed test.
- `junit.xml`: JUnit results.
- `failures/<test>/`: the last screenshots, `logcat.txt` and the fake server's request log of each failure.
- `shots/<test>/`: every screenshot of passing tests when `LK_SHOTS_ALWAYS=1` (on in CI).

## Adding a test

1. Pick the file by topic in `tests/` (or a new `test_NN_topic.py`). First check it needs Android: if a Linux
   run of LK8000 would prove the same thing, it belongs to the Linux tests, not here.
2. Use the `app` fixture for a clean state (data cleared, permissions granted, fake server reset and
   selected) or `clean` when the test answers the permission dialogs itself.
3. Drive LK8000 with `lktest.lk` (`tap_text`, `wait_for`, `open_menu`, `open_soar_panel`, `bar_boxes`) and
   `lktest.flows` (`start_to_map`, `pair`, `make_igc`, `push_flight`). Wait on conditions (`wait_for`,
   `fake.wait_log`), never with fixed pauses.
4. Use fictitious data only: neutral names like `flight-01`, no real credentials.
5. A test that finds a defect stays failing and the defect is reported; the app is not fixed from here.
