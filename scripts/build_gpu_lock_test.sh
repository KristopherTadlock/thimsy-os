#!/usr/bin/env bash
# Builds the GPU Lock Test app (tools/gpu-lock-test) into OUT_APK. It is a test
# app for Nano's overlay suspend and the CPU Quick Menu (PLAN.md sections 4 to
# 6): it hogs, hangs or stalls the GPU, or freezes its UI thread, on purpose.
# It is not part of the image.
#
# KEYSTORE is optional. Without it the APK is signed with a throwaway key made
# in a temporary folder; a KEYSTORE that does not exist yet is made. Unlike
# Android Games (build_android_games.sh, NEW_KEYSTORE) this app is never
# updated in place on users' devices, so no key has to be kept. To reinstall
# over a build signed with another key, `adb uninstall org.thimsy.gpulocktest`
# first, or pass the same KEYSTORE each time.
#
# Needs javac and keytool (JDK 11 or later), the Android build tools aapt2,
# d8, zipalign and apksigner, and zip, on PATH, and ANDROID_JAR set to an
# android.jar for API 34 (for example platforms/android-34/android.jar in the
# Android SDK).
#
# Install and start a mode (hog, hang, stall or ui-freeze), then choose Start on the device (a mode
# from an intent never starts without it):
#   adb install -r OUT_APK
#   adb shell am start -n org.thimsy.gpulocktest/.Main --es mode hog
#
# Usage: build_gpu_lock_test.sh OUT_APK [KEYSTORE]
set -euo pipefail

if [[ $# -lt 1 || $# -gt 2 ]]; then
  echo "usage: build_gpu_lock_test.sh OUT_APK [KEYSTORE]" >&2
  exit 2
fi
SRC="$(cd "$(dirname "$0")/../tools/gpu-lock-test" && pwd)"
out="$(realpath -m "$1")"
keystore="${2:+$(realpath -m "$2")}"
: "${ANDROID_JAR:?set ANDROID_JAR to an API 34 android.jar}"
for tool in javac keytool aapt2 d8 zipalign apksigner zip; do
  command -v "$tool" >/dev/null || { echo "$tool is required" >&2; exit 1; }
done

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/classes" "$work/dex"
mapfile -d '' sources < <(find "$SRC/src" -name '*.java' -print0)
javac -source 11 -target 11 -nowarn -classpath "$ANDROID_JAR" -d "$work/classes" "${sources[@]}"
mapfile -d '' classes < <(find "$work/classes" -name '*.class' -print0)
d8 --release --min-api 25 --lib "$ANDROID_JAR" --output "$work/dex" "${classes[@]}"
aapt2 link -o "$work/unsigned.apk" -I "$ANDROID_JAR" --manifest "$SRC/AndroidManifest.xml"
(cd "$work/dex" && zip -q -j "$work/unsigned.apk" classes.dex)
zipalign -f -p 4 "$work/unsigned.apk" "$work/aligned.apk"

if [[ -z "$keystore" ]]; then
  keystore="$work/debug.keystore"
fi
if [[ ! -f "$keystore" ]]; then
  mkdir -p "$(dirname "$keystore")"
  keytool -genkeypair -keystore "$keystore" -storepass android -alias gpulocktest \
    -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Thimsy GPU Lock Test" >/dev/null 2>&1
fi
mkdir -p "$(dirname "$out")"
apksigner sign --ks "$keystore" --ks-pass pass:android --out "$out" "$work/aligned.apk"
echo "built $out"
