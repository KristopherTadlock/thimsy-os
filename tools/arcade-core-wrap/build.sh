#!/usr/bin/env bash
# Builds Thimsy's names wrapper for the libretro MAME core (README.md here; arcade_controls_plan.md
# §15): wrap.cpp with Nano's NanoButtonMapArcade.cpp / .h, taken from the Thimsy patch series
# (new files there, so no AOSP tree is needed).
#
#   tools/arcade-core-wrap/build.sh test       # host: the wrapper, a fake core, wrap_test (g++)
#   tools/arcade-core-wrap/build.sh android    # the NDK build (ANDROID_NDK; the hakuX image has it):
#       tools/arcade-core-wrap/docker-build.sh   # from the host: checks for an AOSP build, then
#                                                # docker compose run --rm arcadewrap
#
# android writes out/arcade-wrap/:
#   mamearcade-names-thimsy<N>.so                    the wrapper, built twice and compared
#   mamearcade-names-thimsy<N>-source.tar.xz         what it was built from (this folder, the two Nano
#                                                    files, mame.tsv for the test, the licence); its
#                                                    own build.sh builds from it, in both modes
#   mamearcade-names-thimsy<N>-build-manifest.json   the inputs' and outputs' hashes, the NDK
# Not shipped (owner, 2026-12-02): no Thimsy build installs or pins the .so (README.md).
#
# Never beside an AOSP build (the build host's rule: no compiles beside one; WSL distros and Docker
# Desktop share one VM). aosp_guard.sh looks in this shell's distro and, through wsl.exe, in every
# running WSL distro; a container sees nothing of the host, so in one this refuses unless
# THIMSY_AOSP_IDLE=checked says the host was checked: docker-build.sh checks first and sets it.
set -euo pipefail

# Bump when wrap.cpp or the Nano files it takes change, so each build has its own file name.
THIMSY_BUILD=2
API=24

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/tools/arcade-core-wrap"
PATCH_DIR="$ROOT/patches/thimsy"
NANO=frameworks/base/cmds/gammaos-nano
NAME="mamearcade-names-thimsy$THIMSY_BUILD"
mode="${1:-}"

# shellcheck source=aosp_guard.sh
. "$HERE/aosp_guard.sh"
if where="$(aosp_busy)"; then
  echo "an AOSP build is running ($where): not compiling beside it" >&2
  exit 2
fi
if aosp_blind && [[ "${THIMSY_AOSP_IDLE:-}" != checked ]]; then
  echo "in a container an AOSP build on the host is invisible: run tools/arcade-core-wrap/docker-build.sh" >&2
  echo "from the host, or check by hand that none runs and set THIMSY_AOSP_IDLE=checked" >&2
  exit 2
fi

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

# Nano's two files: as the patch has them, or, in the source tarball (no patch there), its copies.
nano_sources() {
  local dir="$1"
  mkdir -p "$dir/$NANO"
  if [[ -f "$PATCH_DIR/series" || -f "$PATCH_DIR/0001-thimsy.patch" ]]; then
    . "$ROOT/tools/nano-tree/patch_series.sh"
    thimsy_patch_cat "$ROOT" > "$work/thimsy.patch"
    (cd "$dir" && git apply --include="$NANO/NanoButtonMapArcade.cpp" --include="$NANO/NanoButtonMapArcade.h" "$work/thimsy.patch")
  elif [[ -f "$ROOT/$NANO/NanoButtonMapArcade.cpp" && -f "$ROOT/$NANO/NanoButtonMapArcade.h" ]]; then
    cp "$ROOT/$NANO/NanoButtonMapArcade.cpp" "$ROOT/$NANO/NanoButtonMapArcade.h" "$dir/$NANO/"
  fi
  test -f "$dir/$NANO/NanoButtonMapArcade.cpp" -a -f "$dir/$NANO/NanoButtonMapArcade.h" ||
    { echo "no $NANO/NanoButtonMapArcade.cpp (neither in $PATCH_DIR nor beside this script)" >&2; exit 1; }
}

case "$mode" in
test)
  nano_sources "$work/src"
  n="$work/src/$NANO"
  # -fno-gnu-unique: glibc never unloads a library with unique symbols, and wrap_test unloads it.
  flags=(-std=c++17 -O1 -g -fPIC -Wall -Wextra -Werror -fvisibility=hidden -fno-gnu-unique -I"$n")
  g++ "${flags[@]}" -DTHIMSY_WRAP_TEST -shared -o "$work/wrap.so" "$HERE/wrap.cpp" "$n/NanoButtonMapArcade.cpp" -ldl
  gcc -std=c11 -O1 -fPIC -Wall -Wextra -Werror -shared -o "$work/fake_core.so" "$HERE/test/fake_core.c"
  g++ -std=c++17 -O1 -g -Wall -Wextra -Werror -o "$work/wrap_test" "$HERE/test/wrap_test.cpp" -ldl
  "$work/wrap_test" "$work/wrap.so" "$work/fake_core.so" "$ROOT/mods/buttonmap-arcade/mame.tsv"
  ;;
android)
  : "${ANDROID_NDK:?set ANDROID_NDK (the hakuX image sets it)}"
  cxx="$ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android$API-clang++"
  [[ -x "$cxx" ]] || { echo "no $cxx" >&2; exit 1; }
  ndk_version="$(sed -n 's/^Pkg.Revision *= *//p' "$ANDROID_NDK/source.properties")"
  out="$ROOT/out/arcade-wrap"
  mkdir -p "$out"
  # The source tarball first; the build compiles what it holds.
  src="$work/$NAME-source"
  mkdir -p "$src/tools"
  nano_sources "$src"
  cp -r "$HERE" "$src/tools/arcade-core-wrap"
  mkdir -p "$src/mods/buttonmap-arcade"
  cp "$ROOT/mods/buttonmap-arcade/mame.tsv" "$src/mods/buttonmap-arcade/"
  cp "$ROOT/LICENSE" "$ROOT/NOTICE" "$src/"
  find "$src" -name '__pycache__' -prune -exec rm -rf {} +
  epoch="$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null || echo 0)"
  tar --sort=name --mtime="@$epoch" --owner=0 --group=0 --numeric-owner -C "$work" -cf - "$NAME-source" |
    xz -9e -T1 >"$out/$NAME-source.tar.xz"
  build_once() {
    local o="$1" n="$src/$NANO"
    (cd "$src" && "$cxx" -std=c++17 -O2 -fPIC -shared -fvisibility=hidden -fvisibility-inlines-hidden \
      -ffunction-sections -fdata-sections -ffile-prefix-map="$src"=. -I"$n" \
      -Wall -Wextra -Werror -static-libstdc++ \
      -Wl,--gc-sections -Wl,--build-id=none -Wl,--version-script="$src/tools/arcade-core-wrap/exports.map" \
      -Wl,-soname,mamearcade_libretro_android.so \
      -o "$o" tools/arcade-core-wrap/wrap.cpp "$NANO/NanoButtonMapArcade.cpp")
    "$(dirname "$cxx")/llvm-strip" --strip-unneeded "$o"
  }
  build_once "$work/a.so"
  build_once "$work/b.so"
  cmp "$work/a.so" "$work/b.so" || { echo "two builds differ: not reproducible" >&2; exit 1; }
  install -m 644 "$work/a.so" "$out/$NAME.so"
  # Only libretro's functions leave the library.
  exports="$("$(dirname "$cxx")/llvm-nm" -D --defined-only "$out/$NAME.so" | awk '{print $3}' | sort | paste -sd' ')"
  python3 -I - "$out" "$NAME" "$ndk_version" "$API" "$exports" "$(git -C "$ROOT" rev-parse HEAD 2>/dev/null || echo unknown)" \
    "$src/$NANO/NanoButtonMapArcade.cpp" "$src/$NANO/NanoButtonMapArcade.h" "$src/tools/arcade-core-wrap/wrap.cpp" <<'PY'
import hashlib, json, os, sys
out, name, ndk, api, exports, commit = sys.argv[1:7]
sha = lambda p: hashlib.sha256(open(p, "rb").read()).hexdigest()
so = os.path.join(out, name + ".so")
tarball = os.path.join(out, name + "-source.tar.xz")
want = sorted("retro_" + f for f in (
    "api_version cheat_reset cheat_set deinit get_memory_data get_memory_size get_region get_system_av_info "
    "get_system_info init load_game load_game_special reset run serialize serialize_size "
    "set_audio_sample set_audio_sample_batch set_controller_port_device set_environment set_input_poll "
    "set_input_state set_video_refresh unload_game unserialize").split())
got = sorted(exports.split())
if got != want:
    sys.exit("exports differ from libretro's 25: %s" % sorted(set(got) ^ set(want)))
manifest = {
    "name": name, "thimsyCommit": commit, "ndk": ndk, "api": int(api), "target": "aarch64-linux-android",
    "sources": {os.path.basename(p): sha(p) for p in sys.argv[7:]},
    "exports": got,
    "outputs": {os.path.basename(so): {"sha256": sha(so), "size": os.path.getsize(so)},
                os.path.basename(tarball): {"sha256": sha(tarball), "size": os.path.getsize(tarball)}},
}
with open(os.path.join(out, name + "-build-manifest.json"), "w") as f:
    json.dump(manifest, f, indent=2, sort_keys=True)
    f.write("\n")
print("%s: %s (%d bytes)" % (so, sha(so), os.path.getsize(so)))
PY
  ;;
*)
  echo "usage: $0 test|android" >&2
  exit 2
  ;;
esac
