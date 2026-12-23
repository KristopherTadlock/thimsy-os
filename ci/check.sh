# check.sh TARGET programs|gfx: what was built, put together as the image does it, checked and started.
# Every folder it makes is new (a fresh runner), so nothing is cleared.
. ci/env.sh
T=${1:?target} KIND=${2:?kind} O=/build/output-$1 bad=0
# The core the tier is compiled for (BR2_GCC_TARGET_CPU): the weakest of its devices.
CPU=$(sed -n 's/^BR2_GCC_TARGET_CPU="\(.*\)"$/\1/p' "$THIMSY_BUILD_DIR/output-$1/.config")
fail() { echo "FAIL: $*"; bad=1; }
say() { echo; echo "=== $*"; }
# The container's paths, which the build's tools and wrappers carry.
sudo ln -sfn "$THIMSY_BUILD_DIR" /build; sudo ln -sfn "$THIMSY_WORK/dl" /dl; sudo ln -sfn "$PWD/linux" /thimsy
exec > >(tee "$REPORT/check-$T.txt") 2>&1
HOST=$O/per-package/thimsy-gpu-pack/host
W=$(mktemp -d /home/runner/check.XXXXXX); R=$W/tier S=$W/card
sudo mkdir -p "$R"

say "The tier's root: every package's target folder over one another, as target-finalize does it"
for p in "$O"/per-package/*/target; do
  n=$(basename "$(dirname "$p")")
  # What target-finalize removes (headers, static libraries, documents) is left out.
  sudo rsync -a --checksum --itemize-changes --exclude=/usr/include --exclude=/usr/man --exclude=/usr/doc --exclude=/usr/info \
    --exclude=/usr/share/aclocal --exclude=/usr/share/man --exclude=/usr/share/info --exclude=/usr/share/doc --exclude=/usr/share/gtk-doc \
    --exclude=/usr/share/pkgconfig --exclude=/usr/share/bash-completion --exclude=/usr/lib/pkgconfig --exclude=/usr/lib/cmake \
    --exclude='*.a' --exclude='*.la' "$p/" "$R/" | grep -E '^>f\S*c' | sed "s|^|  $n changes |" || true
done
export SOURCE_DATE_EPOCH=1700000000
pv() { sudo make -s -C "$O" printvars VARS="$1" TARGET_DIR="$R" HOST_DIR="$HOST" THIMSY_GIT_SHA="$GITHUB_SHA" THIMSY_SRC_DIR=/dl/thimsy-src; }

say "The GPU pack's own finalize hook"
pv THIMSY_GPU_PACK_FINALIZE | sed 's/^THIMSY_GPU_PACK_FINALIZE=//' >"$W/hook.sh"; cat "$W/hook.sh"
grep -q gpu_pack.py "$W/hook.sh" || fail "no hook"
sudo mkdir -p "$O/images"; sudo -E bash -eu "$W/hook.sh" >"$W/hook.log" 2>&1 || fail "the GPU pack's hook"
grep -v ^Processing "$W/hook.log" || true
ls -l "$O"/images/gpu-*.erofs

say "Stripped as target-finalize strips"
pv STRIP_FIND_CMD | sed 's/^STRIP_FIND_CMD=//' >"$W/find.sh"; STRIP=$(pv STRIPCMD | sed 's/^STRIPCMD=//'); echo "$STRIP"
# shellcheck disable=SC2086
sudo bash "$W/find.sh" | sudo xargs -0 $STRIP 2>/dev/null || true

say "Run paths sanitized as target-finalize does it (Buildroot's own fix-rpath)"
PE=$(ls "$O"/per-package/*/host/bin/patchelf | head -1); "$PE" --version
sudo env PATCHELF="$PE" HOST_DIR="$HOST" STAGING_DIR="$HOST/aarch64-buildroot-linux-gnu/sysroot" TARGET_DIR="$R" \
  PER_PACKAGE_DIR="$O/per-package" PARALLEL_JOBS="$(nproc)" "$(ls -d /build/buildroot-*/support/scripts/fix-rpath | head -1)" target 2>&1 | sort | uniq -c | sed -n 1,40p || fail fix-rpath
P=$O/build/thimsy-gpu-pack-work/gpu-panfrost
sudo cp -a "$R" "$S"; sudo rsync -a "$P/" "$S/"

say "The image's driver check"
G=linux/board/common/post-image.d/lib/gpu_check.py
if python3 $G "$R" panfrost >"$W/no-pack" 2>&1; then fail "gpu_check accepts a root without its pack"; fi
echo "the tier without its pack is refused: $(head -1 "$W/no-pack")"
python3 $G "$S" panfrost || fail "gpu_check"
cat "$S"/usr/share/vulkan/icd.d/*.json; ls -lL "$S"/usr/lib/libgallium* "$S"/usr/lib/libvulkan*

say "Every ELF file: AArch64, run paths, needed libraries"
python3 ci/elfscan.py "$S" || fail elfscan
for f in usr/lib/libSDL2-2.0.so.0 usr/lib/libSDL3.so.0; do
  readelf -d "$S/$f" | grep -E 'RPATH|RUNPATH|thimsy-plane' | sed "s|^ *|$f: |" || true
  [ "$(readelf -d "$S/$f" | sed -n 's/.*(\(RPATH\|RUNPATH\)).*\[\(.*\)\]/\2/p')" = /usr/lib/thimsy ] || fail "$f's run path is not the plane hook's folder"
done
for v in 2 3; do
  f=$(ls "$O"/per-package/thimsy-sdl$v/target/usr/lib/libSDL$v*.so.0)
  readelf -Ws "$f" | grep -E 'KMSDRM_Thimsy_VulkanLetGo|KMSDRM_Vulkan_CreateSurface' || fail "SDL$v has no Vulkan window on KMSDRM"
done
grep -rhE 'define (SDL_USE_LIBUDEV|SDL_UDEV_DYNAMIC|HAVE_INOTIFY|HAVE_LIBUDEV_H|SDL_VIDEO_DRIVER_KMSDRM|SDL_VIDEO_VULKAN)\b' --include='SDL*config*.h' "$O"/build/thimsy-sdl[23]-*/ 2>/dev/null | sort | uniq -c || true

say "Sizes"
img() { sudo "$HOST/bin/mkfs.erofs" -zlz4hc,12 -C16384 -T1700000000 --all-root "$2" "$1" >/dev/null 2>&1; stat -c %s "$2"; }
n=0; line() { n=$((n + 1)); printf '%-42s %12s bytes, %12s in EROFS\n' "$1" "$(sudo du -sb --apparent-size "$2" | cut -f1)" "$(img "$2" "$W/$n.erofs")"; }
part() {
  local name=$1 d f; shift; d=$(mktemp -d "$W/part.XXXXXX")
  # The names may have a pattern of their own.
  # shellcheck disable=SC2086
  for f in "$@"; do (cd "$S" && sudo cp -a --parents $f "$d/"); done
  line "  of it: $name" "$d"
}
line "the card's root with what was built" "$S"; line "  of it: the Panfrost pack" "$P"
part "the Vulkan loader" 'usr/lib/libvulkan.so*'; part "SDL2" 'usr/lib/libSDL2*'; part "SDL3" 'usr/lib/libSDL3*'
if [ "$KIND" = programs ]; then
  part "SeedlessDS" usr/bin/seedlessds usr/share/seedlessds; part "YabaSanshiro 2" usr/bin/yabasanshiro2
  part "Joey64" usr/lib/joey64 usr/share/thimsy/joey64; part "thimsy-session" usr/libexec/thimsy/session
fi
echo "the root slot: 1073741824 bytes; this root has only the packages named in ci/sets and what they need"

say "The probes, with the build's compiler"
CCB() {
  local pk=$1 src=$2; shift 2
  sudo "$(ls "$O/per-package/$pk/host/bin/"aarch64-*-gcc | head -1)" -O1 -Wl,--allow-shlib-undefined -o "$S/usr/bin/${src%.c}" "ci/$src" "$@" || fail "$src does not compile"
}
CCB thimsy-sdl2 sdlprobe2.c -lSDL2; CCB thimsy-sdl3 sdlprobe3.c -lSDL3; CCB vulkan-loader vkprobe.c -lvulkan; CCB mesa3d eglprobe.c -lEGL -lGLESv2

say "Started under qemu-user in the card's root (chroot), as a $CPU, as user 1000"
sudo apt-get update -q >/dev/null; sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -q qemu-user-static binfmt-support >/dev/null 2>&1
head -3 /proc/sys/fs/binfmt_misc/qemu-aarch64
for d in proc dev sys tmp storage run/thimsy; do sudo mkdir -p "$S/$d"; done
sudo chmod 1777 "$S/tmp" "$S/storage"; echo rk3566 | sudo tee "$S/run/thimsy/family" >/dev/null
sudo mount -t proc proc "$S/proc"; sudo mount --bind /dev "$S/dev"
trap 'sudo umount "$S/proc" "$S/dev" || true' EXIT
sudo cp ci/inroot.sh "$S/usr/bin/inroot"
inroot() { sudo --preserve-env=THIMSY_PANEL_ROTATION QEMU_CPU="$CPU" timeout "${LIMIT:-120}" chroot --userspec=1000:1000 "$S" /bin/sh /usr/bin/inroot "$@" </dev/null; }
# expect NAME PATTERN CODE command...: the output has PATTERN and the command exits with CODE ("any": not
# by a signal, not by the time limit).
expect() {
  local name=$1 pat=$2 want=$3 out rc=0; shift 3
  out=$(inroot "$@" 2>&1) || rc=$?
  echo "--- $name (exit $rc)"; printf '%s\n' "$out" | grep -v '^$' | head -"${LINES_MAX:-14}" || true
  printf '%s\n' "$out" | grep -E "$pat" >/dev/null || fail "$name: no \"$pat\""
  if [ "$want" = any ]; then { [ $rc -lt 124 ]; } || fail "$name: exit $rc"; else [ "$rc" = "$want" ] || fail "$name: exit $rc, not $want"; fi
}
symbols() {
  local f out
  for f in "$@"; do
    out=$(inroot symbols "$f" 2>&1) || true
    if printf '%s\n' "$out" | grep -E 'not found|undefined symbol|rror|uncaught' || ! printf '%s\n' "$out" | grep -q '=>'; then fail "$f"; else echo "  $f: $(printf '%s\n' "$out" | grep -c '=>') libraries, every symbol found"; fi
  done
}
echo "--- every symbol bound (ldd -r)"
symbols /usr/lib/libSDL2-2.0.so.0 /usr/lib/libSDL3.so.0 "/usr/lib/$(basename "$(ls "$S"/usr/lib/libgallium-*.so | head -1)")" \
  /usr/lib/libEGL.so.1 /usr/lib/libGLESv2.so.2 /usr/lib/libgbm.so.1 /usr/lib/gbm/dri_gbm.so /usr/lib/libvulkan.so.1 \
  /usr/lib/libvulkan_panfrost.so /usr/lib/thimsy/libthimsy-plane.so
expect "SDL2" 'KMSDRM' 0 run /usr/bin/sdlprobe2
expect "SDL3" 'kmsdrm' 0 run /usr/bin/sdlprobe3
LINES_MAX=80 expect "Vulkan: the loader takes PanVK" 'libvulkan_panfrost' 0 run /usr/bin/vkprobe
if [ -f "$O/images/gpu-swrast.erofs" ]; then expect "EGL and GLES 3 on Mesa's softpipe" 'softpipe' 0 run /usr/bin/eglprobe; fi

if [ "$KIND" = programs ]; then
  symbols /usr/bin/seedlessds /usr/bin/yabasanshiro2 /usr/libexec/thimsy/session
  expect "SeedlessDS, no game" 'usage: seedlessds' any run /usr/bin/seedlessds
  expect "SeedlessDS, a missing game" '.' any run /usr/bin/seedlessds /storage/none.nds
  expect "YabaSanshiro 2, no game" 'usage: yabasanshiro2' any run /usr/bin/yabasanshiro2
  expect "YabaSanshiro 2, a missing game" '.' any run /usr/bin/yabasanshiro2 /storage/none.cue
  expect "thimsy-session" 'fake-hw' 0 run /usr/libexec/thimsy/session --help
  grep -aq SDL_JOYSTICK_DISABLE_UDEV "$S/usr/libexec/thimsy/session" || fail "thimsy-session does not name SDL_JOYSTICK_DISABLE_UDEV"
  say "SeedlessDS's files"
  D=$S/usr/share/seedlessds; cat "$D/prefs-version"; echo
  for f in game_database.xml config/LC_default.dat system/nds_bios_arm7_replacement.bin system/nds_bios_arm9_replacement.bin; do [ -s "$D/$f" ] || fail "$f is missing"; done
  echo "$(find "$D/shaders" -type f | wc -l) shader files"
  say "Joey64: its launcher, its libraries (the recipe's own check) and its Java runtime"
  J=$S/usr/lib/joey64
  python3 linux/tools/elf_deps.py --tree "$J" --target "$S" || fail "elf_deps"
  head -12 "$J/share/joey64/SOURCE.txt"; readlink "$S/usr/bin/joey64"; file -b "$J/bin/joey64" | cut -c1-90
  find "$J" -name '*.so*' -type f -printf '%s %P\n' | sort -rn | head -14 || true
  expect "joey64 --version" '0\.2\.18' 0 run /usr/bin/joey64 --version
  LINES_MAX=30 expect "joey64 --help" 'joey64 --probe' 0 run /usr/bin/joey64 --help
  expect "joey64, a wrong option" 'unknown option' 2 run /usr/bin/joey64 --nonsense
  expect "joey64, a missing game" '.' any run /usr/bin/joey64 /storage/none.z64
  expect "its Java runtime" 'OpenJDK|Temurin' 0 run /usr/lib/joey64/jre/bin/java -version
  LIMIT=600 LINES_MAX=80 expect "joey64 --probe" '\{' 0 run /usr/bin/joey64 --probe
  export THIMSY_PANEL_ROTATION=90
  expect "joey64-run on a turned panel, first run" '0\.2\.18' 0 run /usr/share/thimsy/joey64/joey64-run --version
  sudo find "$S/storage" -type f -printf '  %s %U %m /storage/%P\n'
fi
[ $bad = 0 ] && echo "ALL CHECKS PASSED ($T)"
exit $bad
