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
# A freshly wiped API 23 image reports "booted" while /data is still the small temporary filesystem of its
# first-boot encryption step; then the framework restarts on the real partition. Wait for that.
for i in $(seq 1 150); do
  [ "$API" -ge 24 ] && break
  size=$(adb shell df /data 2>/dev/null | tail -1 | awk '{print $2}' | tr -d '\r')
  case "$size" in *G) break ;; esac
  sleep 2
done
until [ "$(adb shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = "1" ]; do sleep 2; done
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
if [ "$API" -ge 24 ]; then
  adb unroot >/dev/null 2>&1
  for i in $(seq 1 30); do
    adb wait-for-device
    [ "$(adb shell id -u 2>/dev/null | tr -d '\r')" != "0" ] && break
    sleep 1
  done
fi  # API 23 emulator images run adbd as root by default: left as it is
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

# 5. tests
adb shell settings put global window_animation_scale 0
adb shell settings put global transition_animation_scale 0
adb shell settings put global animator_duration_scale 0
adb shell svc power stayon true
# location on, as on a phone in use (the flight test feeds the GPS provider through the emulator console)
adb shell settings put secure location_providers_allowed +gps >/dev/null 2>&1
adb shell settings put secure location_providers_allowed +network >/dev/null 2>&1
adb shell settings put secure location_mode 3 >/dev/null 2>&1
adb shell cmd location set-location-enabled true >/dev/null 2>&1
# Android's one-time "Viewing full screen" hint would cover LK8000 (immersive mode) in every test
adb shell settings put secure immersive_mode_confirmations confirmed
cd "$HERE"
$PY -m pytest tests -v -rA --timeout=1200 \
  --junitxml="$OUT/junit.xml" --html="$OUT/report.html" --self-contained-html "$@"
RC=$?
log "pytest exit code $RC"
exit $RC
