#!/usr/bin/env bash
# Builds the Linux image and Thimsy on Android from one checkout, as for a release of both, and runs their tests
# once: tests/run.sh image-both has what the two share a single time, where a build of each on its own runs all of
# its image's.
#
#   scripts/build_both.sh [--publish] [--pac-only] LINUX_TARGET [LINUX_TARGET ...]
#   scripts/build_both.sh thimsy_v8_2 thimsy_rk3566_hw
#
# 1. linux/build.sh for each target (--publish is its own option), holding the build lock. Before the first one makes
#    anything all the tests run, and one that fails stops everything here: neither image is made.
# 2. scripts/build_144.sh (--pac-only: on out/aosp, without compiling the system). It finds that the tests passed on
#    these files (out/.tests-passed). When a file has changed since, Android's run again first.
#
# On Linux, or in a WSL distro with the checkout on its own disk, as linux/build.sh needs; AOSP_DIR says where the
# system is compiled (not with --pac-only, which takes the out/aosp of an earlier build_144.sh --system-only). What
# both scripts read from the environment reaches them (THIMSY_RELEASE, THIMSY_BUILD_DIR ...).
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
usage() { sed -n '6,7p' "$0" >&2; exit 2; }
publish=() android=() targets=()
for arg in "$@"; do
  case "$arg" in
    --publish) publish=(--publish) ;;
    --pac-only) android=(--pac-only) ;;
    -*) usage ;;
    *) targets+=("$arg") ;;
  esac
done
((${#targets[@]})) || usage
[[ $(uname -s) == Linux ]] || { echo "build_both.sh: run it on Linux or inside WSL: linux/build.sh builds only there" >&2; exit 1; }
# What the second build stops without, before the hours of the first.
if ((${#android[@]})); then
  [[ -f $ROOT/out/aosp/manifest.txt ]] || { echo "build_both.sh: --pac-only needs out/aosp (scripts/build_144.sh --system-only)" >&2; exit 1; }
else
  [[ -n ${AOSP_DIR:-} ]] || { echo "build_both.sh: set AOSP_DIR to GammaOS's source tree, or pass --pac-only" >&2; exit 1; }
fi

first=1
for target in "${targets[@]}"; do
  if ((!first)); then
    # The build before leaves a load that the next one's guard refuses (above 8): up to 10 minutes for it to pass.
    for ((i = 0; i < 60; i++)); do
      awk '{ exit !($1 > 8) }' "${THIMSY_GUARD_LOADAVG:-/proc/loadavg}" || break
      sleep 10
    done
  fi
  first=0
  THIMSY_TEST_IMAGE=both sh "$ROOT/linux/build.sh" "${publish[@]}" "$target" || {
    echo "build_both.sh: STOPPED at the Linux image ($target); Android was not built" >&2; exit 1; }
done
bash "$ROOT/scripts/build_144.sh" "${android[@]}" || {
  echo "build_both.sh: STOPPED at Android; the Linux image is finished" >&2; exit 1; }
echo "build_both.sh: both images are built"
