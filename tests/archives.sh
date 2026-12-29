#!/usr/bin/env bash
# The File Explorer's zip and 7z: nothing of the player's lost or overwritten, whatever the archive. On the two
# libraries Android's Nano has and the Linux image's packages build, which tests/run.sh cxx lacks
# (scripts/ci_archive_sources.sh fetches their sources). A SKIP is a failure here.
# THIMSY_CXX_JOBS=<n>: n compilers at once (default 1, as in tests/run.sh).
set -euo pipefail
cd "$(dirname "$0")/.."
log="$(mktemp)"
trap 'rm -f "$log"' EXIT
bash scripts/ci_archive_sources.sh work/archive-src
# A build folder for each checkout, as in tests/run.sh cxx: make goes by time alone, and would take another checkout's
# newer objects for this one's.
key=$(printf '%s' "$PWD" | cksum | cut -d' ' -f1)
nice -n 19 make -C nano/test/host -j"${THIMSY_CXX_JOBS:-1}" O="$HOME/.cache/thimsy/nano-archive-$key" ARCHIVE_FUZZ_SECONDS=60 \
  check-archive check-archive-rar check-archive-fuzz | tee "$log"
if grep -q '^SKIP' "$log"; then
  echo "an archive suite was skipped" >&2
  exit 1
fi
