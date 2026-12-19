#!/usr/bin/env bash
# Runs the build's tests: quick (the default; build.sh runs these first), slow, or all; and on the
# fork's linux branch (docs/linux/IMPLEMENTATION.md D) the fork-only suites, which quick never runs:
#   nano    tools/nano-tree/tests (the patch tools, sources.txt, the Android surface, the ratchets,
#           and check-unit-0 through tools/nano-tree/tests/test_nano_host.py)
#   linux   linux/tests (linux/tests/run.sh)
#   cxx     the small C++ suites with g++ and make, each behind linux/tools/build_guard.sh --light and
#           the lock /tmp/thimsy-cxx.lock: libthimsy, Nano's compat shims, layer-2 stubs
#           (check-stubs), check-unit (check-unit-0 while the guard holds the heavy target back) and
#           check-headless-0, the Linux platform's shell gate and
#           control keys (platform/linux/tests/platform.mk), thimsy-shaderc's check (nano/shaderc:
#           the bundle manifest and the front end, no glslang), thimsy-padd, libthimsy-audioroute,
#           thimsy-session, thimsy-update (its unit tests and tools/mkupdate.py's), thimsy-eq,
#           thimsy-btagent (and its program, where pkg-config finds dbus-1; skipped and said so
#           elsewhere), thimsy-pdf-render, thimsy-charge, thimsy-sharefs, thimsy-stage,
#           libthimsy-shade (check: the grid, the core and the crop; not check-gl), libthimsy-plane
#           (check, and check-shell, the hook over its fake libdrm, GBM, EGL and GLES, which its
#           Makefile skips where pkg-config finds none of their headers) and overlay-z (check: the
#           core's tests, no libdrm, GL or SDL; MEM_FLOOR_KB=0, as the guard replaces its own
#           memory floor). The stubs, headless and
#           shaderc suites run under check-unit-0's guard class, the platform one under
#           check-compat's, thimsy-btagent's, thimsy-pdf-render's, thimsy-charge's, libthimsy-shade's,
#           libthimsy-plane's and overlay-z's under thimsy-padd's, thimsy-update, thimsy-sharefs and
#           thimsy-stage under thimsy-session's. On Linux directly; elsewhere in WSL (THIMSY_WSL_DISTRO,
#           default Ubuntu), on a copy under ~/.cache/thimsy/cxx-src-<key> when the checkout is on /mnt.
#           The whole run holds the lock, and every checkout builds under its own
#           ~/.cache/thimsy/cxx-<key> (<key>: cksum of the checkout's path).
#           A suite the guard refuses is reported as refused, and the mode fails. check-unit held
#           back is the one exception (CU-W40-A3-3): check-unit-0 runs in its place and the last
#           line says that the reduced unit set ran; under GitHub Actions (GITHUB_ACTIONS=true),
#           where no Android build shares the machine, that too is a refusal and fails the mode.
#
# Usage: tests/run.sh [quick|slow|all|nano|linux|cxx] [unittest options, such as -v or -k NAME]
#
# THIMSY_TEST_CACHE=<the build's work/cache> adds the tests of the mods that
# need its downloads; they copy what they use and never write to it.
# THIMSY_PYTHON picks the interpreter of the nano and linux modes (default python3; "py -3.12" on
# Windows).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
mode="${1:-quick}"
case "$mode" in
  quick | slow | all | nano | linux | cxx) ;;
  *) echo "usage: tests/run.sh [quick|slow|all|nano|linux|cxx] [unittest options]" >&2; exit 2 ;;
esac
shift $(($# ? 1 : 0))
cd "$ROOT"

case "$mode" in
  nano)
    # shellcheck disable=SC2086 # THIMSY_PYTHON may carry arguments
    exec ${THIMSY_PYTHON:-python3} -I -B -W ignore::ResourceWarning -m unittest discover \
      -s tools/nano-tree/tests -t tools/nano-tree/tests "$@" ;;
  linux)
    exec sh linux/tests/run.sh "$@" ;;
  cxx)
    if [ "$(uname -s)" != Linux ]; then
      # Git Bash and the like: run this mode again inside WSL, on the same checkout.
      win=$(pwd -W 2>/dev/null || pwd)
      drive=$(printf '%s' "$win" | cut -c1 | tr 'A-Z' 'a-z')
      wslroot="/mnt/$drive$(printf '%s' "$win" | cut -c3- | tr '\\' '/')"
      # MSYS_NO_PATHCONV: Git Bash would turn the /mnt/... argument into a Windows path.
      MSYS_NO_PATHCONV=1 exec wsl.exe -d "${THIMSY_WSL_DISTRO:-Ubuntu}" -- bash "$wslroot/tests/run.sh" cxx "$@"
    fi
    # One run at a time holds /tmp/thimsy-cxx.lock from the copy below through the last suite, so a
    # run from another worktree can neither replace the copy under this one's suites nor build into
    # the same objects meanwhile (test-quality-2). Fd 9 keeps it; children inherit it.
    if command -v flock >/dev/null; then
      : >>/tmp/thimsy-cxx.lock 2>/dev/null || true
      exec 9</tmp/thimsy-cxx.lock
      echo "=== waiting for /tmp/thimsy-cxx.lock"
      flock 9
    fi
    # Every checkout gets its own copy and its own build trees, keyed by its path: make decides by
    # mtime alone, and the copy keeps the sources' mtimes, so a shared tree would take another
    # worktree's newer objects as up to date (test-quality-1).
    key=$(printf '%s' "$ROOT" | cksum | cut -d' ' -f1)
    out="$HOME/.cache/thimsy/cxx-$key"
    nano_data="$ROOT/work/nano-composed"
    case "$ROOT" in
      /mnt/*)
        # A Windows checkout seen through WSL's /mnt (9p): slow, and timing-sensitive tests (the
        # session E2E) time out there. Build and test a copy on the Linux side instead.
        copy="$HOME/.cache/thimsy/cxx-src-$key"
        echo "=== copying the sources to $copy"
        rm -rf "$copy" && mkdir -p "$copy"
        # libthimsy-shade's check also reads Android's files out of the patch and the GoogleTest
        # stand-in under tests/fixtures.
        tar -C "$ROOT" -cf - nano libthimsy linux patches/thimsy/0001-thimsy.patch tests/fixtures/nano_gtest |
          tar -C "$copy" -xf -
        cd "$copy"
        ROOT="$copy" ;;
    esac
    echo "=== building under $out"
    [ -d "$nano_data" ] || nano_data=""
    guard="$ROOT/linux/tools/build_guard.sh"
    failed=""
    suite() {  # suite NAME GUARD-TARGET MAKE-ARGS...
      local name="$1" target="$2"
      shift 2
      echo "=== $name"
      if ! sh "$guard" --light --target "$target"; then
        echo "=== $name: refused by the memory guard" >&2
        failed="$failed $name(refused)"
        return 0
      fi
      nice -n 19 make --no-print-directory -j1 "$@" || failed="$failed $name"
    }
    suite libthimsy libthimsy -C libthimsy check O="$out/libthimsy"
    # check-compat would run libthimsy's tests again; they ran just above.
    host="O=$out/nano-host"
    suite nano-compat check-compat -C nano/test/host check-compat COMPAT_WITH_LIBTHIMSY=0 "$host"
    suite nano-stubs check-unit-0 -C nano/test/host check-stubs "$host"
    # The whole unit set (check-unit: the programs that need curl, EGL, FFmpeg, libarchive and the
    # image libraries too, each skipped where its headers are missing) when the guard allows the
    # heavy target; check-unit-0 while it doesn't, as while an Android build runs (CU-W40-A3-3),
    # and the last line then says that the reduced set ran. A CI runner shares its kernel with no
    # Android build and its job is there for the whole set, so there the suite asks for check-unit
    # whatever the guard says, and a refusal is reported and fails the mode like any other suite's.
    reduced=""
    if [ "${GITHUB_ACTIONS:-}" = true ] || sh "$guard" --light --target check-unit >/dev/null 2>&1; then
      suite nano-unit check-unit -C nano/test/host check-unit "$host" ${nano_data:+NANO_DATA="$nano_data"}
    else
      echo "=== nano-unit: the guard holds check-unit back now; running check-unit-0"
      reduced=1
      suite nano-unit-0 check-unit-0 -C nano/test/host check-unit-0 "$host" ${nano_data:+NANO_DATA="$nano_data"}
    fi
    suite nano-headless-0 check-unit-0 -C nano/test/host check-headless-0 "$host"
    suite nano-platform-linux check-compat -f nano/platform/linux/tests/platform.mk check COMPAT_WITH_LIBTHIMSY=0 \
      PLAT_O="$out/nano-host/platform-linux" COMPAT_O="$out/nano-host/compat"
    suite nano-media-apps check-compat -f nano/test/unit/media_apps/media_apps.mk check COMPAT_WITH_LIBTHIMSY=0 \
      MA_O="$out/nano-host/media-apps" COMPAT_O="$out/nano-host/compat"
    suite thimsy-shaderc check-unit-0 -C nano/shaderc check O="$out/shaderc"
    suite thimsy-padd thimsy-padd -C linux/src/thimsy-padd check O="$out/thimsy-padd"
    suite libthimsy-audioroute libthimsy-audioroute -C linux/src/libthimsy-audioroute check O="$out/libthimsy-audioroute"
    suite thimsy-session thimsy-session -C linux/src/thimsy-session check O="$out/thimsy-session"
    suite thimsy-eq thimsy-eq -C linux/src/thimsy-eq check O="$out/thimsy-eq"
    suite thimsy-btagent thimsy-padd -C linux/src/thimsy-btagent check O="$out/thimsy-btagent"
    # Its check builds the cores' tests only, which need no libdbus. The program itself, with
    # io/DbusBus.cpp, builds where pkg-config finds libdbus-1's development files (as on CI).
    if pkg-config --exists dbus-1 2>/dev/null; then
      suite thimsy-btagent-program thimsy-padd -C linux/src/thimsy-btagent all O="$out/thimsy-btagent"
    else
      echo "=== thimsy-btagent-program: skipped: no libdbus-1 development files (pkg-config dbus-1)"
    fi
    # thimsy-pdf-render (CU-PDF): render_test only where poppler-cpp's development files are.
    suite thimsy-pdf-render thimsy-padd -C linux/src/thimsy-pdf-render check O="$out/thimsy-pdf-render"
    # thimsy-charge (CU-CHARGE-SCREEN): the charge screen's core, about thimsy-btagent's size.
    suite thimsy-charge thimsy-padd -C linux/src/thimsy-charge check O="$out/thimsy-charge"
    # thimsy-update (CU-UPDATER) is about thimsy-session's size and runs under its guard class.
    suite thimsy-update thimsy-session -C linux/src/thimsy-update check O="$out/thimsy-update"
    # thimsy-sharefs (CU-WEBDAV) likewise: its cores' tests, and the program where libcurl's and
    # libfuse3's headers are installed.
    suite thimsy-sharefs thimsy-session -C linux/src/thimsy-sharefs check O="$out/thimsy-sharefs"
    # thimsy-stage: thimsy-session's pattern and size (its unit tests and the Python E2E).
    suite thimsy-stage thimsy-session -C linux/src/thimsy-stage check O="$out/thimsy-stage"
    # libthimsy-shade and libthimsy-plane are C, about thimsy-padd's size. check-gl (llvmpipe) is
    # not run here. The plane's check-shell builds the hook against the fakes of tests/fake and
    # needs the libdrm, GBM, EGL and GLES headers; without them the Makefile says so and skips it.
    suite libthimsy-shade thimsy-padd -C linux/src/libthimsy-shade check O="$out/libthimsy-shade"
    suite libthimsy-plane thimsy-padd -C linux/src/libthimsy-plane check O="$out/libthimsy-plane"
    suite libthimsy-plane-shell thimsy-padd -C linux/src/libthimsy-plane check-shell O="$out/libthimsy-plane"
    # overlay-z's core tests (no libdrm/GL/SDL); the guard above replaces its own memory floor.
    suite overlay-z thimsy-padd -C linux/tools/overlay-z check O="$out/overlay-z" MEM_FLOOR_KB=0
    if [ -n "$failed" ]; then
      echo "tests/run.sh cxx: FAILED:$failed" >&2
      exit 1
    fi
    if [ -n "$reduced" ]; then
      echo "tests/run.sh cxx: every suite passed, with the reduced unit set: the guard held check-unit back, so check-unit-0 ran in its place"
    else
      echo "tests/run.sh cxx: every suite passed"
    fi
    exit 0 ;;
esac
# The scripts under test leave files to the garbage collector when they exit early.
THIMSY_TEST_MODE="$mode" exec python3 -I -W ignore::ResourceWarning -m unittest discover -s tests -t "$ROOT" "$@"
