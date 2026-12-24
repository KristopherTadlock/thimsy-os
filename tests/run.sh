#!/usr/bin/env bash
# Runs the build's tests: quick (the default; build.sh runs these first), slow, or all.
#
# Usage: tests/run.sh [quick|slow|all] [unittest options, such as -v or -k NAME]
#
# THIMSY_TEST_CACHE=<the build's work/cache> adds the tests of the mods that
# need its downloads; they copy what they use and never write to it.
# AOSP=<tree>, THIMSY_TEST_AOSP=1, AOSP_GIT=<checkout>, THIMSY_REQUIRE_AOSP=1: the AOSP tree some tests read, see below.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
mode="${1:-quick}"
case "$mode" in
  quick | slow | all) ;;
  *) echo "usage: tests/run.sh [quick|slow|all] [unittest options]" >&2; exit 2 ;;
esac
shift $(($# ? 1 : 0))
cd "$ROOT"
# Tests that read an AOSP tree (the NanoHotkeys engine fixture, the daemon compile, the policy and Settings Java,
# the Nano host programs that build files the patch only changes, git apply of the patch on BASE) skip without one.
# THIMSY_TEST_AOSP=1 makes a small tree first from an AOSP git repository ($AOSP_GIT, /aosp/gammaos, ~/gammaos-src):
# BASE plus the patch, cut down to what the tests read (scripts/make_test_aosp_tree.py; seconds, cached by the
# patch's hash) and runs them on it; those tests then run, which adds minutes to quick. THIMSY_REQUIRE_AOSP=1 does the
# same and stops here when it cannot (no repository, or the patch does not apply to BASE), and makes the tests whose
# evidence needs a tree fail instead of skip. Already set AOSP, or a synced ~/gammaos-src: used as it is.
if [[ -z "${AOSP:-}" && ! -d "$HOME/gammaos-src/frameworks" ]]; then
  want="${THIMSY_TEST_AOSP:-${THIMSY_REQUIRE_AOSP:+1}}"
  if [[ "$want" == 1 ]]; then
    status=0
    tree="$(python3 -I "$ROOT/scripts/make_test_aosp_tree.py")" || status=$?
    if [[ $status == 0 ]]; then
      export AOSP="$tree"
    elif [[ $status != 3 || -n "${THIMSY_REQUIRE_AOSP:-}" ]]; then
      echo "tests/run.sh: no AOSP tree for the tests that need one (make_test_aosp_tree.py exit $status)" >&2
      exit 1
    fi
  fi
  if [[ -z "${AOSP:-}" ]]; then
    echo "tests/run.sh: NOTE no AOSP tree: the tests that read one (engine fixture, daemon compile, Java policy, apply on BASE) skip;" \
      "THIMSY_TEST_AOSP=1 makes a test tree from an AOSP git repository (AOSP_GIT=<checkout>)" >&2
  fi
fi
# The scripts under test leave files to the garbage collector when they exit early.
THIMSY_TEST_MODE="$mode" exec python3 -I -W ignore::ResourceWarning -m unittest discover -s tests -t "$ROOT" "$@"
