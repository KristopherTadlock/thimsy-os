#!/bin/bash
# grid_pull.sh OUTDIR FILTERS: pulls the Cube's pixel-grid recordings (sys.gammaos.shader.crop.record)
# into OUTDIR, builds grid_replay against FILTERS (frameworks/native/libs/renderengine/skia/filters of
# the tree whose grid code to replay: the build on the device to check the replay, or a change to test
# it on the same frames), and replays each recording.
#
# On the device (adb root, userdebug): setprop sys.gammaos.shader.crop.record on, play, then
# setprop sys.gammaos.shader.crop.record off. A layer's file is closed at its next analysed frame
# after that, or when the layer goes away; a reboot also ends recording. Recordings need either a
# custom preset or Sharpen Pixels (crop.reconstruct) on, as only then is the grid looked for. All recordings
# in the folder together stop at 2 GiB (switching it on again counts what is already there). The files
# stay in /data/misc/wmtrace until removed (0777 on a userdebug build, init.rc; SELinux lets SurfaceFlinger,
# dumpstate, Traceur and system_server in), and every bugreport zips that folder:
# pass --delete (after OUTDIR FILTERS) to remove them from the device once they are pulled, or as
# root: rm /data/misc/wmtrace/thimsy_grid_*.tgr
set -euo pipefail
OUT=${1:?usage: grid_pull.sh OUTDIR FILTERS [--delete]}
FILTERS=${2:?usage: grid_pull.sh OUTDIR FILTERS [--delete]}
DELETE=0
case "${3:-}" in --delete) DELETE=1 ;; "") ;; *) echo "usage: grid_pull.sh OUTDIR FILTERS [--delete]" >&2; exit 1 ;; esac
HERE="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$OUT"
# The directory is root/system only.
[ "$(adb shell id -u | tr -d '\r')" = 0 ] || { adb root >/dev/null; adb wait-for-device; }
[ "$(adb shell id -u | tr -d '\r')" = 0 ] || { echo "adb isn't root: can't read /data/misc/wmtrace" >&2; exit 1; }
LIST=$(adb shell 'ls /data/misc/wmtrace/' | tr -d '\r') || { echo "can't list /data/misc/wmtrace" >&2; exit 1; }
for name in $LIST; do
  case "$name" in
    thimsy_grid_*.tgr)
      adb pull "/data/misc/wmtrace/$name" "$OUT/" >/dev/null
      # Deleted only once its copy is here at the device's size.
      if [ "$DELETE" = 1 ]; then
        want=$(adb shell stat -c %s "/data/misc/wmtrace/$name" | tr -d '\r')
        have=$(wc -c < "$OUT/$name" | tr -d ' ')
        if [ -n "$want" ] && [ "$want" = "$have" ]; then adb shell rm "/data/misc/wmtrace/$name"
        else echo "kept $name on the device (pulled $have of $want bytes)" >&2; fi
      fi ;;
  esac
done
[ "$DELETE" = 1 ] || echo "the recordings stay on the device (bugreports include them); --delete removes them after pulling" >&2
BIN="$OUT/grid_replay"
SOURCES=("$FILTERS/ThimsyPixelGrid.cpp")
BORDER=
# Older grid code has no border reader.
if [ -e "$FILTERS/ThimsyBorderGrid.cpp" ]; then
  SOURCES+=("$FILTERS/ThimsyBorderGrid.cpp" "$FILTERS/ThimsyGridBorder.c")
  BORDER=1
fi
g++ -std=c++17 -O2 -ffp-contract=off -iquote "$FILTERS" -I "$FILTERS" "$HERE/grid_replay.cpp" \
    "${SOURCES[@]}" -o "$BIN"
for f in "$OUT"/thimsy_grid_*.tgr; do
  [ -e "$f" ] || { echo "no recordings on the device"; exit 0; }
  "$BIN" "$f" --quiet || true
  [ -z "$BORDER" ] || "$BIN" "$f" --border --quiet || true
done
