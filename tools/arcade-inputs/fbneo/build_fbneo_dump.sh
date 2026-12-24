#!/usr/bin/env bash
# Builds and runs the FinalBurn Neo input dump (fbneo_dump.cpp) at the commit the shipped fbneo core
# was built from (pins.txt), for merge.py's fbneo table (arcade_controls_plan.md §9).
#
# Usage: tools/arcade-inputs/fbneo/build_fbneo_dump.sh [WORK]
#   WORK defaults to work/arcade-inputs (never committed); a Linux file system builds much faster
#   than a Windows mount. Writes WORK/fbneo_dump.txt, then:
#   python3 tools/arcade-inputs/merge.py fbneo WORK mods/buttonmap-arcade/fbneo.tsv
#
# Build host only. It compiles all of FBNeo's drivers (tens of minutes), so it refuses to start
# while an AOSP build runs, and stops if one starts (the WSL distros share one VM). Never run it from
# an AOSP build or from refresh_cores.sh. Needs git, make, g++, perl and network for the clone.
# JOBS sets make's parallelism (default: nproc).
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="${1:-$HERE/../../../work/arcade-inputs}"
mkdir -p "$WORK"
WORK="$(cd "$WORK" && pwd)"
COMMIT="$(awk '!/^#/ && $1 == "fbneo" { print $3 }' "$HERE/../pins.txt")"
[[ "$COMMIT" =~ ^[0-9a-f]{40}$ ]] || { echo "pins.txt has no fbneo commit" >&2; exit 1; }
JOBS="${JOBS:-$(nproc)}"

# By process name, not command line: FBNeo's own sources (d_ninjakd2.cpp ...) would match "ninja".
aosp_busy() { pgrep -x 'soong_ui|ninja' >/dev/null 2>&1 || pgrep -f 'soong_ui\.bash' >/dev/null 2>&1; }
if aosp_busy; then
  echo "an AOSP build is running (soong_ui/ninja): not compiling now" >&2
  exit 2
fi

SRC="$WORK/fbneo"
if [[ ! -d "$SRC/.git" ]]; then
  git clone -q --filter=blob:none --no-checkout https://github.com/libretro/FBNeo "$SRC"
fi
if ! git -C "$SRC" cat-file -e "$COMMIT^{commit}" 2>/dev/null; then
  git -C "$SRC" fetch -q origin
fi
git -C "$SRC" -c advice.detachedHead=false checkout -q --detach "$COMMIT"
[[ "$(git -C "$SRC" rev-parse HEAD)" == "$COMMIT" ]] || { echo "checkout failed" >&2; exit 1; }

LR="$SRC/src/burner/libretro"
cp "$HERE/fbneo_dump.cpp" "$LR/thimsy_fbneo_dump.cpp"
# The core's own Makefile and flags; the dump links every object but retro_input.o (the dump
# includes that file) and leaves out the shared-library flags and link.T.
cat > "$LR/thimsy_dump.mk" <<'EOF'
include Makefile
DUMP_OBJS := thimsy_fbneo_dump.o $(filter-out %/retro_input.o retro_input.o,$(OBJS))
thimsy_fbneo_dump: $(DUMP_OBJS)
	$(CXX) -o $@ $^ $(LDFLAGS) $(LIBS)
EOF

# make in its own process group, so the watchdog can stop all of it.
setsid make -C "$LR" -f thimsy_dump.mk -j"$JOBS" thimsy_fbneo_dump >"$WORK/fbneo_build.log" 2>&1 &
MAKE_PID=$!
while kill -0 "$MAKE_PID" 2>/dev/null; do
  if aosp_busy; then
    kill -TERM -- "-$MAKE_PID" 2>/dev/null || true
    wait "$MAKE_PID" 2>/dev/null || true
    echo "an AOSP build started: compile stopped (rerun later; finished objects are kept)" >&2
    exit 2
  fi
  sleep 10
done
if ! wait "$MAKE_PID"; then
  tail -n 30 "$WORK/fbneo_build.log" >&2
  echo "build failed (log: $WORK/fbneo_build.log)" >&2
  exit 1
fi

OUT="$WORK/fbneo_dump.txt"
"$LR/thimsy_fbneo_dump" >"$OUT.partial" 2>"$WORK/fbneo_dump.err"
# The same output twice, or the harness depends on something it should not.
"$LR/thimsy_fbneo_dump" >"$OUT.again" 2>/dev/null
if ! cmp -s "$OUT.partial" "$OUT.again"; then
  echo "two runs gave different output ($OUT.partial, $OUT.again)" >&2
  exit 1
fi
rm -f "$OUT.again"
# GIT_VERSION is "GIT" and git's short hash (7 or more digits, depending on the clone).
got="$(awk -F'\t' '$1 == "V" { print $2; exit }' "$OUT.partial")"
[[ "$got" =~ ^GIT[0-9a-f]{7,40}$ && "$COMMIT" == "${got#GIT}"* ]] ||
  { echo "the dump says $got, pins.txt $COMMIT" >&2; exit 1; }
mv "$OUT.partial" "$OUT"
echo "$(grep -c '^E' "$OUT") drivers, $(grep -c '^X' "$OUT" || true) failed: $OUT"
