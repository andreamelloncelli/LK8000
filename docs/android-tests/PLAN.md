# Android emulator tests: plan (steps 1-6)

Jira AG-25. Branch `android-tests`, based on `ui` at 60d8139cb. Written on 2026-12-29.
Step 7, approval: The maintainer's decisions of 2026-12-29 (14:31-16:00), recorded in the section "Decisions" at the end,
replace the proposals of sections 5 and 7. The suite is in `android-tests/` (see its README).

Selection rule used for every row: "If it passes on Linux, can I trust it works on Android?"
Yes: it stays a Linux test. No: it goes into the Android suite. In doubt: Android only if the Android code or interface differs, with the reason.

## 1. What LK8000 does

LK8000 is a flight computer for gliders, hang gliders and paragliders. It reads position, altitude and vario from the
phone's GPS or from external instruments (Bluetooth, USB serial, IOIO), computes glide, wind, thermals, task and airspace,
draws a moving map with infoboxes, and records the flight as an IGC file in `_Logger`.

Main flows:
1. Install and first start: permissions, copy of the distribution files into the app folder, profile choice, map.
2. Flight: GPS or instrument data in, calculations, map and infoboxes, logger on take-off, file closed after landing.
3. Configuration: setup dialogs, profiles, devices (Bluetooth/USB ports).
4. Soar Studio sync (this fork): pairing by the OAuth device flow (code, QR, "Open link" in the browser), refresh
   token kept outside the profiles, flights and aircraft uploaded after landing and by "Send flights".
5. Edit mode on branch `ui` (AG-23): on the ground, a long press on a bottom-bar box opens the setup page of that box.

## 2. Shared, Android-only and Linux-only code

Almost everything is shared C++ in `Common/Source`: calculations, the logger, the dialogs (XML forms in
`Common/Data/Dialogs`, drawn by LK8000's own window toolkit), SoarSync, UiEdit. The window is a single native surface
(`NativeView.java` + EGL/OpenGL ES 2), so there are no Android Views to inspect.

### Android-only code relevant to testing

| Area | File and function | Why it matters on Android |
|---|---|---|
| Native library load | `android/src/org/LK8000/Loader.java`; `LK8000.onCreate` shows a text view with the error when `Loader.loaded` is false | ABI and packaging: the APK must carry a library for the device ABI |
| Permissions | `LK8000.java`: `REQUIRED_SDK_PERMISSIONS`, `checkPermissions`, `onRequestPermissionsResult`; native `LK8000Activity::PermissionDenied/PermissionGranted/WaitPermission`; `lk8000.cpp` `Startup` waits, then carries on whatever the answer | The list changes with API level (Bluetooth 31+, notifications 33+). On denial the Java comment says "exit", but the native side only records it and goes on, and `LKDistribution.copyLKDistribution` is skipped |
| First-start data copy | `LKDistribution.copyLKDistribution`, `getLegacyStorage`, `isOtherVersionInstalled` | Copies assets into `getExternalFilesDir()`. The `sync` and `ui` builds never touch `/sdcard/LK8000`; other builds may migrate and delete it |
| Data folder | `LocalPath.cpp` `LKGetLocalPath` (`#ifdef ANDROID`: external files dir, fallback `/sdcard`) | Per-package folder; the fallback would be shared |
| Private files | `LK8000.getPrivateFilesDir`, `LK8000Activity::GetPrivateFilesDir`, `SoarSync/TokenStore.cpp` `PrivatePathImpl` | Token, server address, sync state and hash cache live in the app-internal folder on Android, in the LK8000 home folder on Linux |
| Certificates | `Tracking/Curl/http_session.cpp` `android_ca_bundle` (reads `/apex/com.android.conscrypt/cacerts` and `/system/etc/security/cacerts` into one PEM blob) | Linux and Kobo use other stores; this is the code that decides whether HTTPS to Soar Studio works on a phone |
| Open link | `LK8000.openUrl` (https only, `ACTION_VIEW`, `CATEGORY_BROWSABLE`), `LK8000Activity::OpenUrl`, called from `Dialogs/dlgSoarSync.cpp` (`cmdOpen`, Android only) | Intent to the browser; no Linux equivalent |
| Metered network | `NetUtil.java` `isMetered`, `Android/NetUtil.cpp`, used by `SoarSync/FlightSync.cpp` (`env.on_wifi`) | "Send flights" whole archive only on a not-metered network |
| Network state | `NetUtil.getNetState` | Network loss and return |
| Foreground service | `MyService.java` `onStartCommand` (`startForeground` with type location + connected device, exception caught), started in `LK8000.onResume` | API 31+ requires `startForeground` within a few seconds; API 34+ requires the location permission for that type |
| Lifecycle | `LK8000.onPause/onResume/onDestroy`, `configChanges` covers orientation, size, font scale, ui mode: no activity recreation; `launchMode="singleInstance"`; no `onSaveInstanceState` | Rotation is handled in place; process death restarts from scratch |
| Back key | `LK8000.onCreate`: `OnBackInvokedCallback` on API 33+ swallows Back | Back must not close the app |
| Screen | `ImmersiveFullScreenMode.java`, `EdgeTouchFilter.java` (gesture insets), `WindowCompat.enableEdgeToEdge` | Touches near the screen edge, where the bottom bar is, can be filtered; matters for the edit mode long press |
| Sensors and ports | `InternalGPS.java`, `NonGPSSensors.java`, `BluetoothHelper.java`, `UsbSerialHelper.java`, `IOIOHelper.java`, `QRCode/QRCodeScannerActivity` (camera) | Must not crash when the hardware is absent |
| Files to other apps | `LKFileProvider` (`${applicationId}.file_provider`, not exported), `AllFilesDocumentsProvider` (`${applicationId}.allfiles`, exported, `MANAGE_DOCUMENTS`), `LK8000.shareFile` | Isolation between the side-by-side builds; sharing an IGC |
| Backup | `AndroidManifest.xml` `allowBackup`, `res/xml/backup_rules.xml`, `res/xml/data_extraction_rules.xml` | `device-transfer` includes the whole `file` domain (`path="."`), so the Soar Studio refresh token would move to a new phone (see "Possible defects") |
| Network security | `res/xml/network_security_config.xml` (cleartext only for two upstream domains) | Java side only; curl in native code does not read it |
| Start-up tests | `Android/Main.cpp` `Java_org_LK8000_NativeView_initializeNative`: debug builds run all doctest tests on the device and write the result through `StartupStore` (`MessageLog.cpp`, logcat tag `LK8000`) | The same unit tests as on Linux, but compiled for the device ABI with the `ANDROID` paths |

### Linux-only code

`Common/Source/xcs/Screen/*` X11/SDL/Wayland back ends and `lk8000.cpp` `main` with command-line size (`-x -y`),
`LocalPath` home folder, `TokenStore` 0600 file in the LK8000 home folder, `http_session` without a CA blob (system store),
`Thread/test/*`. Kobo code (`kobo/`, `kobo_ca_file`) is out of scope.

### Existing tests

1. doctest unit tests inside the sources (about 104 in the sync work: SoarSync, http_session, UiEdit `Targets.cpp`,
   Waypoints, GDL90, TimeGates, Radio, ...). They run at start-up of every debug build, Linux and Android. No CI job
   runs them: the workflows `android-debug-apk.yml`, `android-sync-apk.yml`, `android-ui-apk.yml` only build and
   publish APKs, `codeql.yml` only scans.
2. The manual Linux GUI check (vault rule since 2026-12-25): Linux build at phone size under Xvfb, real menus with clicks
   and screenshots, against a local Soar Studio behind TLS with a test CA. Not in the repository.
3. `lktest.sh`: an interactive script for Linux screen sizes. No Android instrumented tests exist (`android-studio/app/src`
   has no `androidTest`).

The Android suite must not repeat 1 or 2; it reuses 1 by reading its result from logcat on each emulator image.

## 3. Environment

This workspace has no KVM and cannot reach dl.google.com, so nothing can run here. The suite runs on GitHub Actions
(Linux runners expose `/dev/kvm` after a udev rule), free on the public fork, and with the same script on a Linux (Xfce)
computer with KVM.

What the existing workflows already install (`android-ui-apk.yml`, identical in the other two): `ubuntu-24.04` runner,
apt `xsltproc imagemagick fonts-dejavu zip`, Temurin JDK 17 with Gradle cache, `sdkmanager "ndk;30.0.16248370" "cmake;4.1.2"`
on top of the runner's preinstalled SDK (cmdline-tools, platform-tools with adb). Build: `./gradlew --no-daemon app:assembleUi`.
Not installed: emulator, system images, AVDs.

Proposed job: build the APK as today, then `reactivecircus/android-emulator-runner@v2` (installs emulator and image,
creates the AVD, boots headless with `-no-window -no-audio -gpu swiftshader_indirect`, runs one script, shuts down).
A matrix over the two API levels below. Plain `sdkmanager` + `emulator` is the fallback, and is what the local script uses.
Cache the AVD snapshot to save boot time. Reports and artifacts uploaded with `actions/upload-artifact`.

## 4. Package, permissions, versions, ABIs

From `android-studio/app/build.gradle` and `android/AndroidManifest.xml`:

- Package under test: `org.lk8000.ui` (build type `ui`, `initWith(debug)`, debuggable, own data), the
  published APK itself (release `ui-test`), tested as it is.
- minSdk 23 (Android 6), targetSdk 36, compileSdk 37, versionName 7.6.9.
- Runtime permissions requested: fine location, coarse location (31+), Bluetooth scan and connect (31+), notifications
  (33+); install-time: internet, network state, wake lock, vibrate, foreground service (+ location, connected device on 34+),
  Wi-Fi multicast, camera (requested by the QR scanner), legacy Bluetooth (max 34), write external storage (legacy).
- Requires OpenGL ES 2.0. Bluetooth, GPS, camera, USB, Wi-Fi declared not required.
- ABIs: no `abiFilters`, so the NDK default set is built (arm64-v8a, armeabi-v7a, x86, x86_64); `CMakeLists.txt` only adds
  NEON flags on ARM. To confirm in the first CI build that the prefab packages (openssl, curl, zziplib, boost, oboe)
  ship x86_64, with `unzip -l` on the APK.

Emulator images (x86_64, `google_apis`, not Play Store, so `adb root` and a writable system work):
1. API 23, the minimum: old permission model, no notification permission, legacy storage, no apex CA folder.
2. API 35 (or 36 if the runner action offers it stable): notifications permission, foreground service types, predictive
   Back, apex CA store, scoped storage.
Optional third (later): API 29 for the storage transition; API 30 for "only this time" location.
Device profile: `pixel_6` at 1080x2400 with gesture navigation, plus one run at 480x800 equivalent (`wm size`) only for
edge-inset checks.

## 5. Tool choice

LK8000 draws everything itself on one OpenGL surface. Espresso and Compose Test see one `NativeView` and nothing inside it,
so they cannot be the main tool. What can be asserted, and how:

| Means | What it gives | Stable? |
|---|---|---|
| UI Automator (instrumentation in `android-studio/app/src/androidTest`, run by `connectedEmutestAndroidTest`) | System screens: permission dialogs (grant, deny, "don't ask again"), notification shade (the "LK8000 is running" notification), launcher, recents, the browser or a fake browser activity, DocumentsUI, the share sheet | Yes: system resource ids and text |
| adb shell from the test script | `pm`, `am`, `cmd package`, `run-as org.lk8000.ui` (read private files: token file, server file, sync state, mode bits), `dumpsys activity/package/notification/deviceidle`, `svc wifi/data`, `cmd connectivity airplane-mode`, `settings`, `wm size/density`, `bmgr` | Yes |
| logcat assertions (tag `LK8000`, `AndroidRuntime`, `ActivityTaskManager`) | Start-up doctest summary, `. Starting ...`, `. Program data directory : <...>`, crash and ANR lines, the `START ... act=android.intent.action.VIEW dat=https://...` line of "Open link" | Yes for markers already in the code |
| Fake server log | Every request the app made, in order, with headers (never tokens printed): authorize, token polls, check, upload with gzip and hash, revoke | Yes: the most precise oracle for sync |
| Screenshots (`adb exec-out screencap -p`) | Evidence for each failure; the QR code can be decoded (`zbarimg`) and compared with the link the fake server issued; the magenta bar of edit mode by colour sampling of a region found by colour, not coordinates | QR decode is stable; colour checks are coarse |
| Input by adb (`input tap/swipe/keyevent`) | Taps inside LK8000 | Only stable with the hook of section 7 that gives each named control its rectangle; long press and edge swipes need coordinates by nature |

Choice (as approved): pytest driving adb from outside, OCR (tesseract) for LK8000's captions, UI Automator
(`uiautomator dump`) for Android's own screens, logcat, `run-as` and the fake server's log for the checks.

## 6. Table: where each function is tested

Priority: P1 must be in the first suite; P2 next; P3 only if cheap.

| Function | Where | Reason | Priority |
|---|---|---|---|
| Calculations (glide, wind, thermal, turn radius, task, airspace) | Linux | Shared C++, no Android code | - |
| SoarSync logic (pairing state machine, FileSync, FlightIndex, TokenStore format, QR matrix, back-off, Retry-After) | Linux | Shared; doctests on a fake transport | - |
| Dialog layout and contents at phone size | Linux | Same toolkit, same XML; Xvfb at 480x800 / 1080x2400 | - |
| UiEdit target lookup and setup page opening | Linux | Shared; doctests in `UiEdit/Targets.cpp` | - |
| Start-up doctests pass on the device ABI | Android | Same tests, but compiled for x86_64 with the `ANDROID` paths (TokenStore, http_session); read from logcat | P1 |
| Install, first start, map reached, no crash | Android | Packaging, native library load, permission flow, distribution copy | P1 (the one main-flow test) |
| Update over the previous `ui` APK keeps profiles, logger and the Soar Studio link | Android | `adb install -r`, app-internal and external folders | P1 |
| Side-by-side isolation: `ui`, `sync`, `debug` installed together, distinct UIDs, data folders, provider authorities, notification channels; uninstalling one leaves the others' data | Android | Package manager behaviour; the user asked for this check | P1 |
| `ui` build never reads or deletes `/sdcard/LK8000` (seed it on API 23, start, compare) | Android | `LKDistribution` legacy branch, Android-only | P1 |
| Permissions all granted | Android | System dialogs differ per API | P1 |
| A permission denied (location; notifications on 33+): no crash, behaviour recorded | Android | Java says "exit", native carries on and skips the data copy; result to report | P1 |
| Permission revoked while running (`pm revoke`): process killed by Android, restart clean | Android | System behaviour | P2 |
| Foreground service and its notification appear; no `ForegroundServiceDidNotStartInTimeException` when location is denied on API 34+ | Android | `MyService` catches the exception then never calls `startForeground` | P1 |
| Background and return, screen off/on: map resumes, no second instance | Android | `onPause/onResume`, `singleInstance` | P2 |
| Rotation: handled in place (`configChanges`), no restart, map redrawn | Android | Android-only configuration path | P2 |
| Process death in background (`am kill`) and relaunch: clean start, sync state intact | Android | No saved state; files must survive | P2 |
| Back key / back gesture does not close the app (API 33+); old Back on API 23 | Android | `OnBackInvokedCallback` | P2 |
| Soft keyboard: LK8000 uses its own keyboard; system IME must not cover or steal input | Doubt, Android | Own keyboard is shared code, but `setHasKeyboard` and focus are Android | P3 |
| Screen sizes, density, cutout and gesture insets: bottom bar reachable, long press near the bottom edge reaches edit mode | Android | `EdgeTouchFilter` and insets are Android-only; layout itself is Linux | P1 for edit mode (AG-23) |
| Dark theme, large fonts: no crash, no restart | Android | Own drawing; only the configuration change path | P3 |
| Share an IGC (`shareFile`, FileProvider) opens the share sheet | Android | Android-only | P3 |
| Files app sees the LK8000 folder through `AllFilesDocumentsProvider`; another app cannot read it without the user | Android | Exported provider, isolation | P2 |
| Bluetooth, USB, IOIO, camera, barometer absent: no crash at start and when opening device setup | Android | Emulator has no such hardware; out of scope beyond "does not crash" | P2 |
| Internal GPS fed by `adb emu geo nmea`: position reaches LK8000, take-off and landing detected, IGC closed | Android | `InternalGPS.java` path; needed by "upload after landing" | P1 |
| Battery saver and Doze (`settings put global low_power 1`, `dumpsys deviceidle force-idle`): logger and service keep running | Android | Android-only power policy | P3 |
| Network loss and return (`svc wifi/data`, airplane mode) during sync | Android | `NetUtil` state and curl on the emulator network | P1 (in the Soar Studio rows) |
| Backup rules: cloud backup excludes the token; device transfer | Android | Rule files are Android-only; `bmgr` with the local transport can show what a backup contains | P2 |
| Minimum vs recent Android | Android | Every P1 row runs on API 23 and API 35 | P1 |
| Edit mode drawing and logic | Linux | Shared | - |

### Soar Studio connection (fake server in the job)

The fake server is a small standard-library Python HTTPS server in the test folder, written from the API description in the
vault (`projects/soar-studio/sync-design-2026-12-22.md`, sections 4-6) and from LK8000's own public client constants
(`SoarSync/DevicePairing.h`, `FlightSync.h`, `AircraftSync.h`). It never uses Soar Studio code. Endpoints:

- `POST /api/v1/device/authorize` (form: `client_id=lk8000`, `scope=files:write`, `device_name`) -> `device_code`,
  `user_code`, `verification_uri`, `verification_uri_complete` (`https://<fake>/#/device?code=...`), `expires_in`, `interval`.
- `POST /api/v1/device/token`, grant `device_code` (`authorization_pending`, `slow_down`, `access_denied`, `expired_token`)
  and grant `refresh_token` (rotation; `invalid_grant`); success gives `access_token`, `refresh_token`, `expires_in`,
  `scope`, `account_name` (a fictitious "pilot-01").
- `POST /api/v1/device/revoke` -> always 200.
- `POST /api/v1/flights/check` `{"hashes": [...]}` -> `{"missing": [...]}`; `POST /api/v1/flights` raw IGC, optional gzip,
  `X-Soar-Sha256`, `X-Soar-Filename`.
- `POST /api/v1/aircraft/check` `{"files": [{"name","sha256"}]}`; `POST /api/v1/aircraft` with `X-Soar-Name`.
- Errors in the documented shapes: 401 `invalid_token`, 429 and 503 `busy` with `Retry-After`, 507 `quota_exceeded`.
- Test-only control routes (on a second port, not under `/api`): approve or deny a pending code, arm a fault for the next
  request (drop the connection after N body bytes, busy, expired token), read the request log.

How the APK reaches it, without changing the app: the server address is already a setting, stored in
`files/soarsync-server.txt` (`TokenStore.cpp` `LoadServer`), and `NormaliseServer` accepts `https://10.0.2.2:8443`
(the host as seen from the emulator). The test writes that file with `run-as` before start. TLS: the app verifies against the
system CA store it reads itself, so the job adds a throw-away test CA to `/system/etc/security/cacerts` of the emulator
(`-writable-system`, `adb root`, `adb remount`; that folder is read on every API level by `android_ca_bundle`). The
certificate has the IP SAN 10.0.2.2. No build flag is needed. Fallback if `-writable-system` proves unreliable on API 35:
none inside the app (declined); the CA step is retried by mounting the folder in the zygote's namespace.

| Function | Where | Reason | Priority |
|---|---|---|---|
| Pairing: code and QR shown; QR decodes to the fake link; "Open link" fires `ACTION_VIEW` with that https link; a fake browser test app (UI Automator target) receives it and approves through the control route; app shows "Connected to pilot-01" | Android | `openUrl` intent, Android CA store, private folder; Linux already covers the state machine | P1 |
| Token storage: `soarsync-link.json` in `/data/data/<pkg>/files`, not under `Android/data/.../_Configuration`; mode 0600; not readable by `adb shell` without `run-as`; never in logcat; survives update; removed on uninstall | Android | `GetPrivateFilesDir` and Android sandbox | P1 |
| Refused pairing (`access_denied`) and expired code: message shown, nothing stored | Linux, plus one Android run | Logic shared; one Android run because the poll worker resumes after `onPause` (resume rule "never early") | P2 |
| Flight upload after landing: NMEA take-off and landing, IGC closed, upload 75 s later; fake server stores identical bytes, gzip, hash header | Android | Internal GPS, logger folder on external storage, background job with the app in background | P1 |
| Aircraft upload (polar file) with `files:write` | Linux | Same code path as flights once the transport works on Android | P3 |
| Network drop mid-upload (fake server cuts after N bytes; or `svc wifi disable` during a slowed upload): retried later whole, no duplicate, no crash | Android | Real socket loss on the device network stack and `NetUtil` | P1 |
| Busy server (503 + `Retry-After`): next try not before the delay | Linux | Timing logic shared; already doctested | - |
| Expired access token: refresh then upload; refresh refused (`invalid_grant`): "pair again" shown, token dropped | Linux, plus one Android run | Logic shared; Android run checks the rotated token is written atomically in the private folder | P2 |
| Metered network: "Send flights" whole archive refused on mobile data, allowed on Wi-Fi | Android | `NetUtil.isMetered`; on the emulator via `cmd netpolicy set metered-network` or cellular-only | P2 |
| Revoke on Disconnect sent; offline Disconnect does not block the UI | Linux | Shared | - |

## 7. App changes

None. The proposal of a test build type, a test bridge and new control names was declined (see "Decisions").

## Possible defects seen while reading (to confirm by a test, not to fix here)

1. `data_extraction_rules.xml` `device-transfer` includes `file` domain `path="."`, so on Android 12+ a phone-to-phone
   transfer copies `soarsync-link.json` (the refresh token) to the new phone. The token design in the vault says the token
   must not travel between devices, because reuse detection then revokes the device. Test: P2 row "Backup rules".
2. `MyService.onStartCommand` catches the exception of `startForeground`; on API 31+ the system then kills the app for not
   starting the foreground service in time. Likely when location is denied on API 34+.
3. `LK8000.onRequestPermissionsResult` comment says the app exits on any denied permission; the native side carries on
   without copying the distribution files. On API 33+ denying notifications alone triggers this path.
4. `LKGetLocalPath` falls back to `/sdcard` when the external files dir is unavailable: that folder is shared by all builds.

## What needs a real phone

Real GPS fix quality and baro sensors; Bluetooth and BLE instruments (e.g. the LXNAV S100), USB serial, IOIO; real
mobile networks and captive Wi-Fi; Railway's real certificate chain on vendor CA stores; vendor battery killers
(Xiaomi, Samsung) and long Doze in flight; real browser and account login on the real Soar Studio (excluded by the
2026-12-29 decision: fake server only); sunlight readability and touch with gloves; e-ink devices.

## Decisions (maintainer, 2026-12-29, 14:31-16:00)

1. No app changes at all: no `emutest` build type, no test bridge, no names added to app controls.
2. Tests live in this repository in their own top-level folder `android-tests/`, outside the app code; the
   workflow is `.github/workflows/android-emulator-tests.yml`.
3. The tests drive the real LK8000-ui APK from outside. UI Automator only for Android's own screens
   (permissions, notification, browser). LK8000's buttons are found by OCR of their visible text on
   screenshots (tesseract), never by hand-written coordinates; picture buttons and bar boxes are located from
   text or from the bar found on the screenshot. Checks: logcat, `run-as` reads of private files, the fake
   server's request log.
4. Fake Soar Studio as planned: `files/soarsync-server.txt` written with `run-as`, and a throw-away test CA
   added to the emulator's system certificate folder; written from the API description only.

Consequences for section 5: the "test bridge" row of the tool table is gone; LK8000's controls are reached by
OCR (caption match, tolerant to one or two misread letters) and by colour for the menu icon and the bar.

## Decision (maintainer, 2026-12-30)

Only recent Android is tested (API 35). Android 6 (API 23) is out of scope: its job is removed from the
workflow, with the workarounds it needed. Order of work: the core tests green and stable first (first start,
permissions, foreground service, isolation, Soar Studio pairing, upload and network drop), then the others
one at a time, then the full suite three times in a row.

## Decision (maintainer, 2026-12-30, 08:33)

At one screen resolution LK8000's buttons are always in the same places, so the tests may tap them by
position. The emulator runs at one fixed resolution and density (1080x2400, 420 dpi); one file
(`android-tests/lktest/screens.py`) maps, per screen, button names to positions calibrated once from a
screenshot; before each tap the expected screen is recognised by its text, so a moved layout fails clearly.
OCR remains only where positions vary (lists, the Soar Studio row, bottom-bar boxes). Waits stay on
conditions.
