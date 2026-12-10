#!/bin/bash
# grid_pull.sh OUTDIR FILTERS: pulls the Cube's pixel-grid recordings (sys.gammaos.shader.crop.record)
# into OUTDIR, builds grid_replay against FILTERS (frameworks/native/libs/renderengine/skia/filters of
# the tree whose grid code to replay: the build on the device to check the replay, or a change to test
# it on the same frames), and replays each recording.
#
# On the device (adb root, userdebug): setprop sys.gammaos.shader.crop.record on, play, then
# setprop sys.gammaos.shader.crop.record off. A layer's file is closed at its next analysed frame
# after that, or when the layer goes away; a reboot also ends recording. Recordings need either a
# custom preset or Sharpen Pixels (crop.reconstruct) on, as only then does Pass A run. All layers
# together stop at 2 GiB per time recording is switched on. The files stay in /data/misc/wmtrace
# (mode 0700 system) until removed, as root: rm /data/misc/wmtrace/thimsy_grid_*.tgr
set -euo pipefail
OUT=${1:?usage: grid_pull.sh OUTDIR FILTERS}
FILTERS=${2:?usage: grid_pull.sh OUTDIR FILTERS}
HERE="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$OUT"
# The directory is root/system only.
[ "$(adb shell id -u | tr -d '\r')" = 0 ] || { adb root >/dev/null; adb wait-for-device; }
[ "$(adb shell id -u | tr -d '\r')" = 0 ] || { echo "adb isn't root: can't read /data/misc/wmtrace" >&2; exit 1; }
LIST=$(adb shell 'ls /data/misc/wmtrace/' | tr -d '\r') || { echo "can't list /data/misc/wmtrace" >&2; exit 1; }
for name in $LIST; do
  case "$name" in thimsy_grid_*.tgr) adb pull "/data/misc/wmtrace/$name" "$OUT/" >/dev/null ;; esac
done
BIN="$OUT/grid_replay"
g++ -std=c++17 -O2 -ffp-contract=off -iquote "$FILTERS" -I "$FILTERS" "$HERE/grid_replay.cpp" \
    "$FILTERS/ThimsyPixelGrid.cpp" -o "$BIN"
for f in "$OUT"/thimsy_grid_*.tgr; do
  [ -e "$f" ] || { echo "no recordings on the device"; exit 0; }
  "$BIN" "$f" --quiet || true
done
