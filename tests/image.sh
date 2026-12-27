#!/usr/bin/env bash
# Every test one image needs, or both: tests/run.sh image-android, image-linux and image-both (its header says
# what they are). GitHub runs the same commands, in jobs side by side (.github/workflows/host-tests.yml;
# tests/unit/test_images.py holds the two together).
#
# Usage: tests/image.sh android|linux|both [--list]     --list only prints the commands
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
image="${1:-}"
case "$image" in
  android | linux | both) ;;
  *) echo "usage: tests/image.sh android|linux|both [--list]" >&2; exit 2 ;;
esac
if [ "$(uname -s)" != Linux ] && [ "${2:-}" != --list ]; then
  # Git Bash and the like: again inside WSL, on the same checkout, as tests/run.sh cxx does.
  win=$(cd "$ROOT" && { pwd -W 2>/dev/null || pwd; })
  drive=$(printf '%s' "$win" | cut -c1 | tr 'A-Z' 'a-z')
  WSLENV="${WSLENV:+$WSLENV:}THIMSY_TEST_JOBS:THIMSY_CXX_JOBS" MSYS_NO_PATHCONV=1 \
    exec wsl.exe -d "${THIMSY_WSL_DISTRO:-Ubuntu}" -- bash "/mnt/$drive$(printf '%s' "$win" | cut -c3- | tr '\\' '/')/tests/image.sh" "$image"
fi
cd "$ROOT"
export THIMSY_IMAGE="$image"
list=""
[ "${2:-}" != --list ] || list=1
failed=""
run() {   # run [NAME=VALUE ...] COMMAND...
  echo "##### $*"
  [ -z "$list" ] || return 0
  env "$@" || { failed="$failed
  $*"; return 1; }
}

if [ ! -d work/nano-composed ]; then
  run python3 tools/nano-tree/nano_tree.py fetch && run python3 tools/nano-tree/nano_tree.py compose work/nano-composed || true
fi
[ -d work/test-fonts ] || run bash scripts/ci_fonts.sh work/test-fonts || true

# cxx first: the Python tests read what Nano's unit programs printed there, and check-unit-0 is part of its
# check-unit. When cxx fails they build the programs themselves.
logs=(THIMSY_NANO_UNIT_LOGS=cxx)
run tests/run.sh cxx || logs=()
run "${logs[@]}" tests/run.sh quick || true
run "${logs[@]}" tests/run.sh slow -k padmerge56 || true
if [ ${#logs[@]} -gt 0 ]; then run THIMSY_NANO_HOST=0 tests/run.sh nano || true; else run tests/run.sh nano || true; fi
run tests/run.sh linux || true
run tests/run.sh scenarios || true
run tests/archives.sh || true
if [ "$image" != android ]; then
  run make -C linux/src/libthimsy-shade -j"${THIMSY_CXX_JOBS:-1}" check-gl O="$HOME/.cache/thimsy/shade-gl" || true
  run tests/cmake.sh all || true
fi
if [ -n "$failed" ]; then
  echo "tests/run.sh image-$image: FAILED:$failed" >&2
  exit 1
fi
[ -n "$list" ] || echo "tests/run.sh image-$image: every test passed"
