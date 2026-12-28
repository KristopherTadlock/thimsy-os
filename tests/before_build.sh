#!/usr/bin/env bash
# The first step of every image build: all the tests of the image (tests/run.sh image-android, image-linux or
# image-both). It fails when one of them fails, when a library or tool they need is missing, or when a file
# changed while they ran, and the build stops there, before it makes or replaces anything.
#
# scripts/build.sh and scripts/build_144.sh run it for Android, linux/build.sh for Linux, and
# scripts/build_both.sh once for both. Where they already passed on exactly these files (tests/tested.py) it says
# so and runs nothing, so no build repeats another's tests. Nor does it where GitHub's passed on exactly these files,
# for a push to linux-next (tests/tested.py github), but for Android's few that GitHub skips and this machine may be
# able to run: those that need root, avbtool or the vendor's files under out/. Without a network, or with a change that is not committed, all run here.
#
# Usage: tests/before_build.sh android|linux|both
#
# THIMSY_TESTS_HERE=1: run them here, whatever GitHub's said. This machine's kernel and speed are not GitHub's.
# THIMSY_TEST_JOBS and THIMSY_CXX_JOBS: how many run and compile at once. By default as many as there are
# processors, at 2 GB of free memory each, up to 4 and 8: nothing else builds here meanwhile.
#
# The container of compose.yaml has every library, so a machine without them can run the tests there, and the
# build then finds that they passed (with no Android system compiling, which the container cannot see):
#   docker compose run --rm build tests/before_build.sh linux
set -euo pipefail
cd "$(dirname "$0")/.."
image="${1:-}"
case "$image" in
  android) name="Android's" ;;
  linux) name="the Linux image's" ;;
  both) name="both images'" ;;
  *) echo "usage: tests/before_build.sh android|linux|both" >&2; exit 2 ;;
esac

stop() {
  echo "before_build: $1" >&2
  echo "before_build: STOPPED: $name tests did not pass, so no image is made. Whatever is in out/ or work/ is an earlier build's." >&2
  exit 1
}

# Empty where git cannot tell (a checkout without it): the tests then run every time.
files="$(python3 -I tests/tested.py digest 2>/dev/null)" || files=""
if [ -n "$files" ] && python3 -I tests/tested.py passed "$image" "$files"; then
  echo "before_build: $name tests already passed on exactly these files (out/.tests-passed; delete it to run them again)"
  exit 0
fi
if [ -n "$files" ] && [ "${THIMSY_TESTS_HERE:-}" != 1 ] && run="$(python3 -I tests/tested.py github)"; then
  echo "before_build: GitHub ran both images' tests on exactly these files, and they passed: $run (THIMSY_TESTS_HERE=1 runs them here)"
  if [ "$image" != linux ]; then
    echo "before_build: here the tests that GitHub skips for want of root, avbtool or the vendor's files, where this machine has them"
    THIMSY_IMAGE="$image" bash tests/run.sh quick -k test_as_owner -k test_dtbo -k test_patch_vendor -k test_sprd_ \
      -k test_vendor_patches || stop "a test that GitHub skips failed; the lines above say which"
  fi
  [ "$(python3 -I tests/tested.py digest)" = "$files" ] || stop "files of the checkout changed meanwhile; start the build again"
  python3 -I tests/tested.py record "github-$image" "$files"
  exit 0
fi

cores="$(nproc 2>/dev/null || echo 1)"
free="$(awk '$1 == "MemAvailable:" { print int($2 / 2000000); exit }' /proc/meminfo 2>/dev/null || true)"
n=$((cores < ${free:-1} ? cores : ${free:-1}))
n=$((n > 1 ? n : 1))
export THIMSY_TEST_JOBS="${THIMSY_TEST_JOBS:-$((n < 4 ? n : 4))}" THIMSY_CXX_JOBS="${THIMSY_CXX_JOBS:-$((n < 8 ? n : 8))}"

# The tests ask linux/tools/build_guard.sh whether an Android build may be running. Here the load is their own, and
# so is the Android build when it is Android's that starts with them; the container sees neither WSL's lock nor
# its distros. What the guard says of memory and of other builds' containers holds.
export THIMSY_GUARD_LOAD_MAX="${THIMSY_GUARD_LOAD_MAX:-100000}"
if [ "$image" = android ] || [ -f /.dockerenv ]; then
  export THIMSY_GUARD_PROC_VERSION=/dev/null THIMSY_GUARD_WSL=no-wsl-here
fi

# The Linux image's tests need an ordinary user, as GitHub's: its servers and first-run writers refuse root, and a
# test of what a user may not do proves nothing as root. When root builds (a WSL distro's only user, the build's
# container) they run as nobody, on a copy of the checkout that nobody can read and that keeps its work/.
tests() {
  if [ "$(id -u)" != 0 ] || [ "$image" = android ]; then
    bash tests/run.sh "image-$image"
    return
  fi
  local own at more_of more=()
  own="${THIMSY_TESTS_COPY:-/var/tmp/thimsy-tests-$(printf '%s' "$PWD" | cksum | cut -d' ' -f1)}"
  at="$own/checkout"
  echo "before_build: as root, so they run as nobody, on a copy in $at"
  mkdir -p "$own/home" "$at"
  if [ -d "$at/work" ]; then mv "$at/work" "$own/work"; fi
  find "$at" -mindepth 1 -delete
  # Of out/ only the vendor's modules, which some tests read where they are.
  for more_of in ./out/.dock ./out/dp-evidence; do [ ! -d "$more_of" ] || more+=("$more_of"); done
  tar --exclude=./work --exclude=./out -cf - . | tar -C "$at" -xf - || return 1
  [ ${#more[@]} = 0 ] || tar -cf - "${more[@]}" | tar -C "$at" -xf - || return 1
  if [ -d "$own/work" ]; then mv "$own/work" "$at/work"; else mkdir "$at/work"; fi
  chown -R 65534:65534 "$own"
  chmod 755 "$own" "$at"
  (cd "$at" && unset XDG_CACHE_HOME XDG_RUNTIME_DIR &&
    HOME="$own/home" exec setpriv --reuid=65534 --regid=65534 --clear-groups --inh-caps=-all bash tests/run.sh "image-$image")
}

echo "before_build: $name tests, $THIMSY_TEST_JOBS at a time, $THIMSY_CXX_JOBS compilers"
SECONDS=0
tests || stop "a test failed or could not run; the lines above say which"
if [ -n "$files" ]; then
  [ "$(python3 -I tests/tested.py digest)" = "$files" ] || stop "files of the checkout changed while the tests ran; start the build again"
  python3 -I tests/tested.py record "$image" "$files"
fi
echo "before_build: $name tests passed in $((SECONDS / 60)) min"
