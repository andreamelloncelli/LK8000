#!/bin/bash
# One command on a Linux computer with KVM: starts the emulator without a window, runs the suite (which
# installs the APK), writes the reports to android-tests/out, and shuts the emulator down.
#   android-tests/run.sh [--api 35|23] [pytest arguments...]
# Needs: Android SDK (ANDROID_HOME or ANDROID_SDK_ROOT) with platform-tools, emulator and the system image
# "system-images;android-<api>;google_apis;x86_64"; python3 with requirements.txt; tesseract-ocr, zbar-tools,
# openssl, curl, a JDK (keytool). Nothing is installed by this script: it says what is missing and stops.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
API=35
if [ "${1:-}" = "--api" ]; then API=$2; shift 2; fi
SDK=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}}
IMAGE="system-images;android-$API;google_apis;x86_64"
AVD=lk8000-tests-$API
export PATH="$SDK/platform-tools:$SDK/emulator:$SDK/cmdline-tools/latest/bin:$PATH"

missing=""
for tool in adb emulator avdmanager tesseract zbarimg openssl curl keytool python3; do
  command -v $tool >/dev/null || missing="$missing $tool"
done
[ -d "$SDK/system-images/android-$API/google_apis/x86_64" ] || missing="$missing $IMAGE"
[ -w /dev/kvm ] || missing="$missing /dev/kvm(write access)"
if [ -n "$missing" ]; then
  echo "Missing:$missing"
  echo "Install with, for example: sdkmanager \"platform-tools\" \"emulator\" \"$IMAGE\"; apt install tesseract-ocr zbar-tools"
  echo "and: python3 -m pip install -r $HERE/requirements.txt"
  exit 2
fi

if ! avdmanager list avd -c | grep -qx "$AVD"; then
  echo no | avdmanager create avd -n "$AVD" -k "$IMAGE" -d pixel_6 >/dev/null
fi
emulator -avd "$AVD" -no-window -no-audio -no-boot-anim -no-snapshot -wipe-data -gpu swiftshader_indirect \
  -camera-back none -camera-front none -partition-size 8192 > "$HERE/out-emulator.log" 2>&1 &
EMU=$!
cleanup() { adb emu kill >/dev/null 2>&1; sleep 3; kill $EMU 2>/dev/null; }
trap cleanup EXIT
adb wait-for-device
until [ "$(adb shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = "1" ]; do sleep 2; done
"$HERE/suite.sh" "$@"
