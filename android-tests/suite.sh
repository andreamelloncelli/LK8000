#!/bin/bash
# Runs the whole suite on an emulator that is already booted (CI calls this inside android-emulator-runner;
# run.sh calls it after starting one). Steps: APKs, throw-away certificates, test CA into the emulator's
# system store, fake Soar Studio, pytest with JUnit and HTML reports.
#
# Environment: LK_OUT (default android-tests/out), LK_APKS (default $LK_OUT/apks), PYTHON (default python3).
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${LK_OUT:-$HERE/out}
APKS=${LK_APKS:-$OUT/apks}
PY=${PYTHON:-python3}
# the repository's own pre-releases (GITHUB_REPOSITORY on Actions, else the origin remote)
REPO=${GITHUB_REPOSITORY:-$(git -C "$HERE" config --get remote.origin.url | sed -E 's#(\.git)?$##; s#.*github\.com[:/]##')}
RELEASES=${LK_RELEASES:-https://github.com/$REPO/releases/download}
mkdir -p "$OUT" "$APKS"
export LK_OUT=$OUT LK_APKS=$APKS

log() { echo "[suite] $*"; }

# 1. APKs: the published test builds, unless already there
for pair in ui-test/LK8000-ui sync-test/LK8000-sync debug/LK8000-debug; do
  name=${pair#*/}
  if [ ! -s "$APKS/$name.apk" ]; then
    log "download $name.apk"
    curl -fsSL -o "$APKS/$name.apk" "$RELEASES/$pair.apk" || log "could not download $name.apk"
  fi
done
sha256sum "$APKS"/*.apk > "$OUT/apks.sha256" 2>/dev/null || true

# 2. certificates
"$HERE/fake_soar/make_certs.sh" "$OUT/certs" >/dev/null
CA_FILE=$(ls "$OUT"/certs/*.0 | head -1)
CA_NAME=$(basename "$CA_FILE")

# 3. the test CA into the system store LK8000 reads (http_session.cpp android_ca_bundle reads every file
#    in /system/etc/security/cacerts): a tmpfs over that folder with the original files plus ours, root only
#    for this step. Nothing on the emulator's disk changes.
adb wait-for-device
API=$(adb shell getprop ro.build.version.sdk | tr -d '\r')
log "API level $API"
adb root >/dev/null 2>&1
for i in $(seq 1 30); do
  adb wait-for-device
  [ "$(adb shell id -u 2>/dev/null | tr -d '\r')" = "0" ] && break
  sleep 1
done
adb push "$CA_FILE" /data/local/tmp/ >/dev/null
adb shell "
  set -e
  d=/system/etc/security/cacerts
  rm -rf /data/local/tmp/lk-ca && mkdir -p /data/local/tmp/lk-ca
  cp \$d/* /data/local/tmp/lk-ca/
  mount -t tmpfs tmpfs \$d
  cp /data/local/tmp/lk-ca/* \$d/
  cp /data/local/tmp/$CA_NAME \$d/
  chown root:root \$d/*
  chmod 644 \$d/*
  chmod 755 \$d
  chcon u:object_r:system_file:s0 \$d \$d/* || true
  cp /data/local/tmp/$CA_NAME /data/local/tmp/lk-ca/
  chmod 755 /data/local/tmp/lk-ca; chmod 644 /data/local/tmp/lk-ca/*
  chcon -R u:object_r:system_file:s0 /data/local/tmp/lk-ca || true
" && log "test CA mounted" || log "test CA mount FAILED"
for z in $(adb shell 'ps -A 2>/dev/null || ps' | tr -d '\r' | awk '$NF ~ /^zygote(64)?$/ {print $2}'); do
  if adb shell "nsenter --mount=/proc/$z/ns/mnt -- ls /system/etc/security/cacerts/$CA_NAME" >/dev/null 2>&1; then
    log "test CA visible to zygote $z"
  else
    log "test CA not visible to zygote $z; binding it there"
    adb shell "nsenter --mount=/proc/$z/ns/mnt -- mount --bind /data/local/tmp/lk-ca /system/etc/security/cacerts" 2>&1 | head -2
  fi
done
adb shell "ls /system/etc/security/cacerts/$CA_NAME" | tee "$OUT/ca-check.txt"
adb unroot >/dev/null 2>&1
for i in $(seq 1 30); do
  adb wait-for-device
  [ "$(adb shell id -u 2>/dev/null | tr -d '\r')" != "0" ] && break
  sleep 1
done
# the package manager must answer before anything is installed
for i in $(seq 1 60); do
  adb shell pm path android 2>/dev/null | grep -q package: && break
  sleep 2
done
adb shell df /data | tail -1 | sed 's/^/[suite] data partition: /'
log "adb runs as uid $(adb shell id -u | tr -d '\r')"

# 4. fake Soar Studio
$PY "$HERE/fake_soar/server.py" --cert "$OUT/certs/chain.pem" --key "$OUT/certs/server.key" \
  --origin https://10.0.2.2:8443 > "$OUT/fake-soar.out" 2>&1 &
FAKE=$!
trap 'kill $FAKE 2>/dev/null' EXIT
for i in $(seq 1 30); do
  curl -s --noproxy 127.0.0.1 http://127.0.0.1:8444/log >/dev/null && break
  sleep 1
done

# 5. tests, at the one resolution the button positions were calibrated for (lktest/screens.py)
adb shell wm size 1080x2400
adb shell wm density 420
if ! adb shell wm size | grep -q 1080x2400 || ! adb shell wm density | grep -q 420; then
  log "screen is not 1080x2400 at 420 dpi: the calibrated positions would be wrong"; exit 2
fi
adb shell settings put global window_animation_scale 0
adb shell settings put global transition_animation_scale 0
adb shell settings put global animator_duration_scale 0
adb shell svc power stayon true
# location on, as on a phone in use (the flight test feeds the GPS provider through the emulator console)
adb shell cmd location set-location-enabled true >/dev/null 2>&1
# a slow emulator makes the launcher "not responding": the dialog would cover LK8000. Hidden; ANRs of
# LK8000 itself are still caught in logcat ("ANR in org.lk8000.ui") by every test
adb shell settings put global hide_error_dialogs 1
# Android's one-time "Viewing full screen" hint would cover LK8000 (immersive mode) in every test
adb shell settings put secure immersive_mode_confirmations confirmed
cd "$HERE"
$PY -m pytest tests -v -rA --timeout=1200 \
  --junitxml="$OUT/junit.xml" --html="$OUT/report.html" --self-contained-html "$@"
RC=$?
log "pytest exit code $RC"
exit $RC
