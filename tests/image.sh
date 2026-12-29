#!/usr/bin/env bash
# Every test one image needs, or both: tests/run.sh image-android, image-linux and image-both (its header says
# what they are). GitHub runs the same commands, in jobs side by side (.github/workflows/host-tests.yml;
# tests/unit/test_images.py holds the two together), and an image build runs them first (tests/before_build.sh).
# A library or tool that is missing fails the run, up front or where a test would be skipped for it.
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
  # What WSLENV does not name is ignored there; the THIMSY_NEED_* that every run sets are below. MSYS_NO_PATHCONV also
  # keeps THIMSY_TEST_TMP the Linux path it is.
  settings=THIMSY_TEST_JOBS:THIMSY_CXX_JOBS:THIMSY_TEST_TMP:THIMSY_NEED_VENDOR_MODULES:THIMSY_TEST_AOSP:THIMSY_REQUIRE_AOSP
  WSLENV="${WSLENV:+$WSLENV:}$settings" MSYS_NO_PATHCONV=1 \
    exec wsl.exe -d "${THIMSY_WSL_DISTRO:-Ubuntu}" -- bash "/mnt/$drive$(printf '%s' "$win" | cut -c3- | tr '\\' '/')/tests/image.sh" "$image"
fi
cd "$ROOT"
export THIMSY_IMAGE="$image"
# Left set in the caller's shell to repeat one of GitHub's jobs or one scenario, these would leave tests out unseen.
unset THIMSY_CXX_PART THIMSY_TEST_PART THIMSY_SCENARIO
list=""
[ "${2:-}" != --list ] || list=1
failed=""
run() {   # run [NAME=VALUE ...] COMMAND...
  echo "##### $*"
  [ -z "$list" ] || return 0
  env "$@" || { failed="$failed
  $*"; return 1; }
}

# What GitHub's jobs set, each in the steps that read it: a test that cannot run fails.
export THIMSY_NEED_ALL=1 THIMSY_NEED_FFMPEG=1 THIMSY_NEED_FONTS=1 THIMSY_NEED_HISTORY=1 THIMSY_NEED_JAVA=1 \
  THIMSY_NEED_NANO_BASE=1 THIMSY_NEED_SHARE_SERVERS=1 THIMSY_NEED_USERNS=1
if [ -z "$list" ] && ! bash scripts/ci_host_libraries.sh --check; then
  how="On Ubuntu, scripts/ci_host_libraries.sh installs all of it; or run them in the build's container (tests/before_build.sh says how)"
  [ ! -f /.dockerenv ] || how="The container's image is older than this checkout's .devcontainer/Dockerfile: docker compose build"
  echo "tests/run.sh image-$image: FAILED: no test ran. $how" >&2
  exit 1
fi
# The build's container runs them as root. A test then gives its files to a user without rights and goes on as that
# user, who cannot reach root's own home, where the suites build.
if [ -z "$list" ] && [ "$(id -u)" = 0 ]; then
  export HOME=/var/tmp/thimsy-tests-home
  mkdir -p "$HOME"
fi
# Every time: work/ outlives a build, and may hold another commit's. Only what is missing is downloaded.
run python3 tools/nano-tree/nano_tree.py fetch && run python3 tools/nano-tree/nano_tree.py compose work/nano-composed || true
fonts="$(cksum <linux/package/thimsy-fonts/thimsy-fonts.hash) $(cksum <scripts/ci_fonts.sh)"
if [ -n "$list" ] || [ "$(cat work/test-fonts/.from 2>/dev/null)" != "$fonts" ]; then
  if run bash scripts/ci_fonts.sh work/test-fonts && [ -z "$list" ]; then printf '%s\n' "$fonts" >work/test-fonts/.from; fi
fi

# cxx first: the Python tests read what Nano's unit programs printed there, and check-unit-0 is part of its
# check-unit. When cxx fails they build the programs themselves.
logs=(THIMSY_NANO_UNIT_LOGS=cxx)
said="$(mktemp)"
trap 'rm -f "$said"' EXIT
if ! run tests/run.sh cxx 2>&1 | tee "$said"; then   # in a pipe, run can't add to failed
  logs=()
  failed="$failed
  tests/run.sh cxx"
fi
# What a Makefile or tests/run.sh leaves out where a header is missing: all are here, so it is a fault.
if [ -z "$list" ] && grep -E '^SKIP |: skipped: no |test is skipped$|the program is not built$|\(decoding tests skip\)' "$said" >&2; then
  failed="$failed
  tests/run.sh cxx (skipped what the lines above say)"
fi
run tests/run.sh rust || true
run "${logs[@]}" tests/run.sh quick || true
run "${logs[@]}" tests/run.sh slow -k padmerge56 || true
if [ ${#logs[@]} -gt 0 ]; then run THIMSY_NANO_HOST=0 tests/run.sh nano || true; else run tests/run.sh nano || true; fi
run tests/run.sh linux || true
run tests/run.sh scenarios || true
run tests/archives.sh || true
if [ "$image" != android ]; then
  # A build folder for each checkout, as in tests/run.sh cxx: make goes by time alone, and would take another
  # checkout's newer objects for this one's.
  key=$(printf '%s' "$ROOT" | cksum | cut -d' ' -f1)
  run make -C linux/src/libthimsy-shade -j"${THIMSY_CXX_JOBS:-1}" check-gl O="$HOME/.cache/thimsy/shade-gl-$key" || true
  run tests/cmake.sh all || true
fi
if [ -n "$failed" ]; then
  echo "tests/run.sh image-$image: FAILED:$failed" >&2
  exit 1
fi
[ -n "$list" ] || echo "tests/run.sh image-$image: every test passed"
