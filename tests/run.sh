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
#           libthimsy-shade (check: the grid, the border ring, the core and the crop; host-tests.yml
#           runs check-gl), libthimsy-plane
#           (check, and check-shell, the hook over its fake libdrm, GBM, EGL and GLES, which its
#           Makefile skips where pkg-config finds none of their headers), overlay-z and gpu-lock-test
#           (check: the core's tests, no libdrm, GL or SDL; MEM_FLOOR_KB=0, as the guard replaces their
#           own memory floor; and both tools' programs, compiled and not run, where pkg-config finds
#           SDL 2 and the graphics libraries; skipped and said so elsewhere). The stubs, headless and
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
#           where no Android build shares the machine, and with THIMSY_NEED_ALL=1, that too is a refusal and
#           fails the mode.
#   scenarios  the host scenarios (nano/test/host/scenarios/*.jsonl): builds nano-headless
#           (nano/test/host's headless target, under the guard's headless class) and
#           libthimsy-shade's thimsy-shade-settings (the expect_shader steps read through it), then
#           plays every scenario (but scenarios/pending.json's, which cannot pass yet) through
#           tests/e2e/test_nano_headless.py's NanoHeadless, as slow
#           mode does where the binary happens to be built. That file's tests of the jail and of the
#           runner (with a stand-in for Nano: a crash, a hang, a sanitizer report must each fail) run
#           beside them. Unlike slow, this mode never skips:
#           a guard refusal, a headless build the Makefile SKIPs for missing headers
#           (nano/test/host/DEPS.md), or a jail the machine cannot make (unprivileged user
#           namespaces) fails it, so a green run means the scenarios ran. It shares cxx's lock,
#           build trees and WSL copy, and holds the lock while playing, so no other run rebuilds
#           the binary under a scenario. Assets: THIMSY_NANO_ASSETS as given, else exported from
#           work/nano-composed when that exists; fonts: THIMSY_NANO_FONTS as given.
#           THIMSY_SCENARIO=<name>.jsonl plays one scenario, without those tests.
#   rust    rust/ (tests/rust.sh): its format, clippy, its tests, nano/NanoFfi.h called from C++, and the
#           library compiled for each image. Downloads the pinned compiler the first time (rust/toolchain.sh).
#
#   image-android  every test the Android image needs, and none that is only the Linux image's
#   image-linux    every test the Linux image needs, and none that is only the Android image's
#   image-both     every test, each once, for a release of both. GitHub runs these, in jobs side by side.
#           Each runs the modes above, tests/archives.sh and, for Linux, tests/cmake.sh and libthimsy-shade's
#           check-gl, all of them even when one fails, and neither single one relies on the other. The Python
#           tests read the results of Nano's unit programs from cxx instead of building them again. A test is
#           both images' unless tests/images.txt says otherwise. Left to GitHub: what needs root (padd on the
#           kernel's input devices, how the session gives up root).
#
# Usage: tests/run.sh [quick|slow|all|nano|linux|cxx|scenarios|rust|image-android|image-linux|image-both]
#        [unittest options, such as -v or -k NAME; not with rust or image-*]
#
# THIMSY_IMAGE=android|linux leaves the other image's own tests out of any mode (default both).
# THIMSY_NANO_UNIT_LOGS=cxx has the Python tests read what the last cxx run of this checkout printed; only for a
# run right after it, on the same files. THIMSY_TEST_PART=nano-units runs the files that do, rest the others.
# THIMSY_TEST_CACHE=<the build's work/cache> adds the tests of the mods that
# need its downloads; they copy what they use and never write to it.
# THIMSY_NEED_VENDOR_MODULES=1 fails the tests that need the vendor's own modules and images under out/
# (not in git) where they are missing; without it they are skipped, and the last line names the files.
# THIMSY_NEED_FFMPEG=1 (as on GitHub) fails cxx where the media tests cannot be built (FFmpeg 6.1's
# development files) or lack an encoder; without it they are left out or skipped.
# THIMSY_NEED_SHARE_SERVERS=1 (as on GitHub) fails cxx where thimsy-sharefs's requests cannot be tried
# against real servers (Ubuntu's apache2-bin and proftpd-core); without it that test is skipped.
# THIMSY_NEED_USERNS=1 (as on GitHub) fails the tests that need unprivileged user namespaces where there are none
# (the network shares' mounts in cxx, the mods' in quick); without it those tests are skipped.
# THIMSY_NEED_NANO_BASE=1 (as on GitHub) fails gammapad's tests where a file of its base is missing
# (tools/nano-tree/nano_tree.py fetch gets them); without it those tests are skipped.
# THIMSY_NEED_HISTORY=1 (as on GitHub) fails nano where the clone lacks the commits that
# test_android_surface.py reads (a shallow clone); without it that test is skipped.
# THIMSY_NEED_ALL=1 (as on GitHub, and in image-*) fails the Python tests where one is skipped for a reason that
# tests/skips.txt does not have, and cxx where the guard holds check-unit back.
# THIMSY_TEST_JOBS=<n> (as on GitHub) runs n test files at once in quick, slow, all, nano and linux
# (tests/parallel.py), and fails where they ran another number of tests than one after another would.
# THIMSY_CXX_JOBS=<n> (as on GitHub) compiles n files at once in cxx, scenarios and nano's check-unit-0; the
# C++ tests still run one after another. Both default to 1: elsewhere an Android build may share the machine.
# THIMSY_TEST_TMP=<folder>, for example /dev/shm/thimsy, keeps the files that Nano's unit programs write there.
# They sync each one, and on a USB hard disk that alone takes a program past its time limit.
# THIMSY_CXX_PART=nano|services|screen runs one part of cxx's suites; GitHub runs each in a job of its own.
# THIMSY_PYTHON picks the interpreter of the nano and linux modes (default python3; "py -3.12" on
# Windows).
# AOSP=<tree>, THIMSY_TEST_AOSP=1, AOSP_GIT=<checkout>, THIMSY_REQUIRE_AOSP=1: the AOSP tree some tests read, see below.
#
# From Git Bash, cxx, scenarios, image-* and nano's check-unit-0 run in WSL, and what they read of these settings
# crosses with them; THIMSY_TEST_TMP is a folder of WSL's there too. Not the folders AOSP, AOSP_GIT, THIMSY_TEST_CACHE
# and, with image-*, THIMSY_NANO_ASSETS and THIMSY_NANO_FONTS: for those start the run inside WSL.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
mode="${1:-quick}"
case "$mode" in
  quick | slow | all | nano | linux | cxx | scenarios) ;;
  rust) exec bash "$ROOT/tests/rust.sh" ;;
  image-android | image-linux | image-both) exec bash "$ROOT/tests/image.sh" "${mode#image-}" ;;
  *) echo "usage: tests/run.sh [quick|slow|all|nano|linux|cxx|scenarios|rust|image-android|image-linux|image-both] [unittest options]" >&2
     exit 2 ;;
esac
shift $(($# ? 1 : 0))
cd "$ROOT"
test_jobs="${THIMSY_TEST_JOBS:-1}"
image="${THIMSY_IMAGE:-both}"
images_txt="$ROOT/tests/images.txt"
case "$image" in
  android | linux | both) ;;
  *) echo "tests/run.sh: THIMSY_IMAGE=$image: android, linux or both" >&2; exit 2 ;;
esac
# tests/parallel.py also picks one image's files, and one part's, and looks at what was skipped.
if [ "$image" != both ] || [ -n "${THIMSY_TEST_PART:-}" ] || [ "${THIMSY_NEED_ALL:-}" = 1 ]; then by_file=1; else by_file=""; fi
# left_out WHAT: tests/images.txt gives WHAT to the other image alone.
left_out() {
  [ "$image" != both ] || return 1
  local of what _
  while read -r of what _; do
    if [ "$what" = "$1" ]; then
      case "$of" in "$image" | shared) return 1 ;; *) return 0 ;; esac
    fi
  done <"$images_txt"
  return 1
}

case "$mode" in
  nano)
    # Git Bash would give Windows' Python this Linux path as a Windows one, and test_nano_host.py hands it on to WSL.
    export MSYS2_ENV_CONV_EXCL="${MSYS2_ENV_CONV_EXCL:+$MSYS2_ENV_CONV_EXCL;}THIMSY_TEST_TMP"
    # shellcheck disable=SC2086 # THIMSY_PYTHON may carry arguments
    if [ "$test_jobs" -gt 1 ] || [ -n "$by_file" ]; then
      exec ${THIMSY_PYTHON:-python3} -I -B -W ignore::ResourceWarning tests/parallel.py "$test_jobs" \
        tools/nano-tree/tests tools/nano-tree/tests "$@"
    fi
    # shellcheck disable=SC2086
    exec ${THIMSY_PYTHON:-python3} -I -B -W ignore::ResourceWarning -m unittest discover \
      -s tools/nano-tree/tests -t tools/nano-tree/tests "$@" ;;
  linux)
    exec sh linux/tests/run.sh "$@" ;;
  cxx | scenarios)
    if [ "$(uname -s)" != Linux ]; then
      # Git Bash and the like: run this mode again inside WSL, on the same checkout.
      win=$(pwd -W 2>/dev/null || pwd)
      drive=$(printf '%s' "$win" | cut -c1 | tr 'A-Z' 'a-z')
      wslroot="/mnt/$drive$(printf '%s' "$win" | cut -c3- | tr '\\' '/')"
      # MSYS_NO_PATHCONV: Git Bash would turn the /mnt/... argument, and THIMSY_TEST_TMP's Linux path in
      # the environment, into Windows paths. WSL passes on only the variables that WSLENV names (/p
      # translates a Windows path): a setting missing here is ignored without a word.
      settings=THIMSY_NANO_ASSETS/p:THIMSY_NANO_FONTS/p:THIMSY_SCENARIO:THIMSY_HEADLESS_TIME_SCALE
      settings=$settings:THIMSY_IMAGE:THIMSY_CXX_PART:THIMSY_CXX_JOBS:THIMSY_TEST_TMP
      settings=$settings:THIMSY_NEED_ALL:THIMSY_NEED_FFMPEG:THIMSY_NEED_SHARE_SERVERS:THIMSY_NEED_USERNS
      WSLENV="${WSLENV:+$WSLENV:}$settings" \
        MSYS_NO_PATHCONV=1 exec wsl.exe -d "${THIMSY_WSL_DISTRO:-Ubuntu}" -- bash "$wslroot/tests/run.sh" "$mode" "$@"
    fi
    # A relative assets or fonts folder is the checkout's, wherever the copy below plays from.
    for v in THIMSY_NANO_ASSETS THIMSY_NANO_FONTS; do
      if [ -n "${!v:-}" ]; then
        case "${!v}" in /*) ;; *) export "$v=$ROOT/${!v}" ;; esac
      fi
    done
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
        # libthimsy-shade's check also reads Android's files out of the patch. The scenarios mode also
        # plays from the copy: its runner (tests/e2e, tests/util.py) and the asset exporter
        # (tools/nano-tree). tests/cxx-data.txt: what else the C++ tests read.
        data="$(grep -v '^#' "$ROOT/tests/cxx-data.txt")"
        # shellcheck disable=SC2086 # one path a word
        tar -C "$ROOT" -cf - nano libthimsy linux rust patches/thimsy \
          tests/__init__.py tests/util.py tests/e2e tools/nano-tree $data |
          tar -C "$copy" -xf -
        cd "$copy"
        ROOT="$copy" ;;
    esac
    echo "=== building under $out"
    [ -d "$nano_data" ] || nano_data=""
    guard="$ROOT/linux/tools/build_guard.sh"
    failed=""
    jobs="${THIMSY_CXX_JOBS:-1}"
    only="${THIMSY_CXX_PART:-}"
    [ "$mode" != scenarios ] || only=""   # the parts are cxx's; what scenarios builds is in none of them
    parts=""
    part=""
    # part NAME: the suites from here to the next part belong to it (THIMSY_CXX_PART).
    part() { part="$1"; parts="$parts $1"; }
    in_part() { [ -z "$only" ] || [ "$only" = "$part" ]; }
    suite() {  # suite NAME GUARD-TARGET MAKE-ARGS...
      local name="$1" target="$2" arg
      shift 2
      in_part || return 0
      if left_out "suite:$name"; then
        echo "=== $name: left out, only the other image's (THIMSY_IMAGE=$image)"
        return 0
      fi
      echo "=== $name"
      if ! sh "$guard" --light --target "$target"; then
        echo "=== $name: refused by the memory guard" >&2
        failed="$failed $name(refused)"
        return 0
      fi
      if [ "$jobs" -gt 1 ]; then
        # First every program, with several compilers at once: a check goal's come from its
        # <goal>-programs, which runs no test. What does not compile is reported by the make below, which
        # tries it again and then runs the tests as ever: one after another, nothing else running.
        local build=()
        for arg; do
          case "$arg" in check | check-*) build+=("$arg-programs") ;; *) build+=("$arg") ;; esac
        done
        nice -n 19 make --no-print-directory -k -j"$jobs" --output-sync=target "${build[@]}" || true
      fi
      nice -n 19 make --no-print-directory -j1 "$@" || failed="$failed $name"
    }
    host="O=$out/nano-host"
    if [ "$mode" = scenarios ]; then
      # nano-headless is a heavy target (nano/test/host/Makefile), so it asks the guard for its
      # own class; thimsy-shade-settings is libthimsy-shade's, under thimsy-padd's, as its check
      # is in cxx. The headless Makefile SKIPs (and succeeds) where the libraries of DEPS.md are
      # missing, so the binary's presence is checked here: no binary, no scenarios, and the mode
      # fails rather than passing on a skip. Both products are removed first, so a stale one from
      # an earlier build cannot mask a SKIP (the objects stay; only the link is redone).
      rm -rf "$out/nano-host/headless/nano-headless" "$out/libthimsy-shade/rel/thimsy-shade-settings"
      suite nano-headless headless -C nano/test/host headless "$host"
      if [ -z "$failed" ] && [ ! -x "$out/nano-host/headless/nano-headless" ]; then
        echo "=== nano-headless: not built (the Makefile SKIPs it without the libraries of nano/test/host/DEPS.md)" >&2
        failed="$failed nano-headless(not-built)"
      fi
      # Only with a binary to play: a refused or unbuilt headless has already failed the
      # mode, and building the shade tool then is work under the same memory pressure.
      if [ -z "$failed" ]; then
        suite thimsy-shade-settings thimsy-padd -C linux/src/libthimsy-shade tools O="$out/libthimsy-shade"
        if [ -z "$failed" ] && [ ! -x "$out/libthimsy-shade/rel/thimsy-shade-settings" ]; then
          echo "=== thimsy-shade-settings: not built" >&2
          failed="$failed thimsy-shade-settings(not-built)"
        fi
      fi
      if [ -n "$failed" ]; then
        echo "tests/run.sh scenarios: FAILED:$failed" >&2
        exit 1
      fi
      # The jail's /system/etc: the caller's assets, else exported from the composed tree cxx
      # reads NANO_DATA from. Without either the scenarios still play, on an empty /system/etc.
      if [ -z "${THIMSY_NANO_ASSETS:-}" ] && [ -n "$nano_data" ]; then
        echo "=== exporting Nano's assets from $nano_data"
        rm -rf "$out/scenario-assets"
        if nice -n 19 python3 tools/nano-tree/nano_tree.py export-assets "$out/scenario-assets" \
            --from "$nano_data"; then
          THIMSY_NANO_ASSETS="$out/scenario-assets"
          export THIMSY_NANO_ASSETS
        else
          echo "tests/run.sh scenarios: FAILED: nano-assets" >&2
          exit 1
        fi
      fi
      echo "=== playing nano/test/host/scenarios/*.jsonl"
      # What tells a failed scenario from a passed one, tested in the same jail.
      own=(-k JailRun -k RunnerWithAFakeNano)
      if [ -n "${THIMSY_SCENARIO:-}" ]; then own=(); fi
      # THIMSY_SCENARIOS_REQUIRED: these classes fail instead of skipping where the binary or
      # the jail is missing, so this mode cannot pass with no scenario played.
      if THIMSY_TEST_MODE=slow THIMSY_SCENARIOS_REQUIRED=1 \
          THIMSY_NANO_HEADLESS="$out/nano-host/headless/nano-headless" \
          THIMSY_SHADE_SETTINGS="$out/libthimsy-shade/rel/thimsy-shade-settings" \
          nice -n 19 python3 -I -B -W ignore::ResourceWarning -m unittest discover \
            -s tests/e2e -t "$ROOT" -p test_nano_headless.py -k NanoHeadless "${own[@]}" -v "$@"; then
        echo "tests/run.sh scenarios: every scenario played passed"
        exit 0
      fi
      echo "tests/run.sh scenarios: FAILED: scenarios" >&2
      exit 1
    fi
    part nano   # libthimsy, and what Nano's own Makefiles build
    suite libthimsy libthimsy -C libthimsy check O="$out/libthimsy"
    # check-compat would run libthimsy's tests again; they ran just above.
    suite nano-compat check-compat -C nano/test/host check-compat COMPAT_WITH_LIBTHIMSY=0 "$host"
    suite nano-stubs check-unit-0 -C nano/test/host check-stubs "$host"
    # The whole unit set (check-unit: the programs that need curl, EGL, FFmpeg, libarchive and the
    # image libraries too, each skipped where its headers are missing) when the guard allows the
    # heavy target; check-unit-0 while it doesn't, as while an Android build runs (CU-W40-A3-3),
    # and the last line then says that the reduced set ran. A CI runner shares its kernel with no
    # Android build and its job is there for the whole set, so there the suite asks for check-unit
    # whatever the guard says, and a refusal is reported and fails the mode like any other suite's.
    reduced=""
    # The unit programs that are this image's: all but the other's.
    programs=()
    if [ "$image" != both ]; then
      while IFS=$'\t' read -r name _; do
        case "$name" in "" | \#*) continue ;; esac
        left_out "program:$name" || programs+=("$name")
      done <nano/build/unit-closure.txt
      programs=("PROGRAMS=${programs[*]}")
    fi
    if ! in_part; then
      :
    elif [ "${GITHUB_ACTIONS:-}" = true ] || [ "${THIMSY_NEED_ALL:-}" = 1 ] || sh "$guard" --light --target check-unit >/dev/null 2>&1; then
      suite nano-unit check-unit -C nano/test/host check-unit "$host" ${nano_data:+NANO_DATA="$nano_data"} \
        "${programs[@]}"
    else
      echo "=== nano-unit: the guard holds check-unit back now; running check-unit-0"
      reduced=1
      suite nano-unit-0 check-unit-0 -C nano/test/host check-unit-0 "$host" ${nano_data:+NANO_DATA="$nano_data"} \
        "${programs[@]}"
    fi
    suite nano-headless-0 check-unit-0 -C nano/test/host check-headless-0 "$host"
    suite nano-media-apps check-compat -f nano/test/unit/media_apps/media_apps.mk check COMPAT_WITH_LIBTHIMSY=0 \
      MA_O="$out/nano-host/media-apps" COMPAT_O="$out/nano-host/compat"
    suite thimsy-shaderc check-unit-0 -C nano/shaderc check O="$out/shaderc"
    part services   # the image's programs
    suite thimsy-padd thimsy-padd -C linux/src/thimsy-padd check O="$out/thimsy-padd"
    suite libthimsy-audioroute libthimsy-audioroute -C linux/src/libthimsy-audioroute check O="$out/libthimsy-audioroute"
    suite thimsy-session thimsy-session -C linux/src/thimsy-session check O="$out/thimsy-session"
    suite thimsy-eq thimsy-eq -C linux/src/thimsy-eq check O="$out/thimsy-eq"
    suite thimsy-btagent thimsy-padd -C linux/src/thimsy-btagent check O="$out/thimsy-btagent"
    # Its check builds the cores' tests only, which need no libdbus. The program itself, with
    # io/DbusBus.cpp, builds where pkg-config finds libdbus-1's development files (as on CI), and
    # check-bus then runs that file against a bus and a bluetoothd of the test's own.
    if ! in_part; then
      :
    elif pkg-config --exists dbus-1 2>/dev/null; then
      suite thimsy-btagent-program thimsy-padd -C linux/src/thimsy-btagent all check-bus O="$out/thimsy-btagent"
    else
      echo "=== thimsy-btagent-program: skipped: no libdbus-1 development files (pkg-config dbus-1)"
    fi
    # thimsy-pdf-render (CU-PDF): render_test only where poppler-cpp's development files are.
    suite thimsy-pdf-render thimsy-padd -C linux/src/thimsy-pdf-render check O="$out/thimsy-pdf-render"
    # thimsy-charge (CU-CHARGE-SCREEN): the charge screen's core, about thimsy-btagent's size.
    suite thimsy-charge thimsy-padd -C linux/src/thimsy-charge check O="$out/thimsy-charge"
    # thimsy-update (CU-UPDATER) is about thimsy-session's size and runs under its guard class.
    suite thimsy-update thimsy-session -C linux/src/thimsy-update check O="$out/thimsy-update"
    # thimsy-sharefs (CU-WEBDAV) likewise: its cores' tests, and where libcurl's and libfuse3's headers
    # are installed the program, and its requests against servers of the test's own.
    suite thimsy-sharefs thimsy-session -C linux/src/thimsy-sharefs check O="$out/thimsy-sharefs"
    # thimsy-stage: thimsy-session's pattern and size (its unit tests and the Python E2E).
    suite thimsy-stage thimsy-session -C linux/src/thimsy-stage check O="$out/thimsy-stage"
    part screen   # the Linux platform's half of Nano, the shaders' and the plane's libraries, the screen tools
    suite nano-platform-linux check-compat -f nano/platform/linux/tests/platform.mk check COMPAT_WITH_LIBTHIMSY=0 \
      PLAT_O="$out/nano-host/platform-linux" COMPAT_O="$out/nano-host/compat"
    # libthimsy-shade and libthimsy-plane are C, about thimsy-padd's size. check-gl (llvmpipe) is
    # not run here: host-tests.yml has a step for it. The plane's check-shell builds the hook against
    # the fakes of tests/fake and needs the libdrm, GBM, EGL and GLES headers; without them the
    # Makefile says so and skips it.
    suite libthimsy-shade thimsy-padd -C linux/src/libthimsy-shade check O="$out/libthimsy-shade"
    suite libthimsy-plane thimsy-padd -C linux/src/libthimsy-plane check O="$out/libthimsy-plane"
    suite libthimsy-plane-shell thimsy-padd -C linux/src/libthimsy-plane check-shell O="$out/libthimsy-plane"
    # overlay-z's, gpu-lock-test's and boot-clock's core tests (no libdrm/GL/SDL); the guard above
    # replaces their own memory floor.
    suite overlay-z thimsy-padd -C linux/tools/overlay-z check O="$out/overlay-z" MEM_FLOOR_KB=0
    suite gpu-lock-test thimsy-padd -C linux/tools/gpu-lock-test check O="$out/gpu-lock-test" MEM_FLOOR_KB=0
    suite boot-clock thimsy-padd -C linux/tools/boot-clock check O="$out/boot-clock" MEM_FLOOR_KB=0
    # The programs themselves are only compiled and linked, where SDL 2's and the graphics libraries'
    # development files are (as on CI): they need a device's screen, and gpu-lock-test locks up the GPU.
    if ! in_part; then
      :
    elif pkg-config --exists sdl2 libdrm gbm egl glesv2 2>/dev/null; then
      suite overlay-z-programs thimsy-padd -C linux/tools/overlay-z all O="$out/overlay-z" MEM_FLOOR_KB=0
    else
      echo "=== overlay-z-programs: skipped: no SDL 2, libdrm, GBM, EGL and GLES development files (pkg-config sdl2 libdrm gbm egl glesv2)"
    fi
    if ! in_part; then
      :
    elif pkg-config --exists sdl2 egl glesv2 2>/dev/null; then
      suite gpu-lock-test-program thimsy-padd -C linux/tools/gpu-lock-test all O="$out/gpu-lock-test" MEM_FLOOR_KB=0
    else
      echo "=== gpu-lock-test-program: skipped: no SDL 2, EGL and GLES development files (pkg-config sdl2 egl glesv2)"
    fi
    if [ -n "$only" ]; then
      case "$parts " in
        *" $only "*) ;;
        *) echo "tests/run.sh cxx: FAILED: no part $only (THIMSY_CXX_PART); the parts:$parts" >&2; exit 1 ;;
      esac
    fi
    if [ -n "$failed" ]; then
      echo "tests/run.sh cxx: FAILED:$failed" >&2
      exit 1
    fi
    if [ -n "$reduced" ]; then
      echo "tests/run.sh cxx: every suite passed, with the reduced unit set: the guard held check-unit back, so check-unit-0 ran in its place"
    else
      echo "tests/run.sh cxx: every suite passed${only:+ of the part $only}"
    fi
    exit 0 ;;
esac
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
export THIMSY_TEST_MODE="$mode"
if [ "${THIMSY_NANO_UNIT_LOGS:-}" = cxx ]; then
  THIMSY_NANO_UNIT_LOGS="$HOME/.cache/thimsy/cxx-$(printf '%s' "$ROOT" | cksum | cut -d' ' -f1)/nano-host/unit/log"
  export THIMSY_NANO_UNIT_LOGS
fi
if [ "$test_jobs" -gt 1 ] || [ -n "$by_file" ]; then
  exec python3 -I -W ignore::ResourceWarning tests/parallel.py "$test_jobs" tests "$ROOT" "$@"
fi
exec python3 -I -W ignore::ResourceWarning -m unittest discover -s tests -t "$ROOT" "$@"
