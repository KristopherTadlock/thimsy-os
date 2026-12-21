#!/usr/bin/env bash
# Builds Dolphin's Android app (the GameCube and Wii emulator in
# mods/added-apps.txt) from source: dolphin-emu/dolphin at DOLPHIN_COMMIT with
# the patches in tools/dolphin/patches (series), arm64-v8a only. Runs in
# tools/dolphin/Dockerfile's image:
#
#   docker compose run --rm dolphin                       # the side-by-side test build
#   docker compose run --rm -e VARIANT=release dolphin    # the release build
#
# VARIANT=debug (the default) is Dolphin's own debug build type: it installs
# as org.dolphinemu.dolphinemu.debug ("Dolphin Debug"), beside the installed
# org.dolphinemu.dolphinemu, with its own data. Its native code is built
# RelWithDebInfo, as the release's is. Gradle signs it with its debug key,
# made in work/dolphin/android-user on the first build and kept there, so a
# later test build installs over an earlier one. Never ship it.
#
# VARIANT=release is the build Thimsy would ship: org.dolphinemu.dolphinemu,
# minified, with Dolphin's baseline profile.
#
# Writes out/dolphin/:
#   dolphin-<version>-<commit>-thimsy<N>-debug.apk      VARIANT=debug
#   dolphin-<version>-<commit>-thimsy<N>-unsigned.apk   VARIANT=release, unsigned
#   dolphin-<version>-<commit>-thimsy<N>-testkey.apk    the same, signed with a
#       throwaway key (work/dolphin/testkey.jks) to try on a device; never ship it
#   dolphin-<version>-<commit>-thimsy<N>-source.tar.xz  the source it was built
#       from: Dolphin with the patches applied, its submodules, cubeb, tools/dolphin
#       and DOLPHIN_VERSION (what git said: the tarball has no .git) (GPL: ship
#       it with the APK)
#   dolphin-<version>-<commit>-thimsy<N>-build-manifest.json   every source
#       revision, patch, tool, the APK's package, versions and signer, and
#       output hashes
#
# KEY_PROPERTIES=<file in the checkout> (storeFile, storePassword, keyAlias,
# keyPassword; a relative storeFile is next to that file), with
# VARIANT=release, signs the release with that key instead, as
# dolphin-<version>-<commit>-thimsy<N>.apk. Keep the key outside
# tools/dolphin, which the source tarball packs (the build refuses one there),
# for example in keys/; .gitignore keeps key.properties and keystores out of
# git. The passwords reach apksigner through its environment, never a file.
#
# Sources, Gradle's cache and the native build stay in work/dolphin (a Docker
# volume), so a second build fetches no Dolphin source or Gradle dependencies
# again; cubeb and the native build are in the cleaned tree, so cubeb is cloned
# again and the native code rebuilt on every run. THIMSY_JOBS (12) and
# THIMSY_LINK_JOBS (2) cap the native build's compile and link jobs.
set -euo pipefail

DOLPHIN_REPO=https://github.com/dolphin-emu/dolphin.git
# master on 2026-12-01 (2609-332, committed 2026-11-29). It has a8fc326a6
# "Vulkan: Allow custom drivers on Mali devices".
DOLPHIN_COMMIT=c241bf33a3fcb8d675e05b45fca3cf0293fe373a
# Bump when the patch set (or what the build puts in the APK) changes, so each
# build has its own file name. 2: the APK carries Dolphin's Sys folder.
THIMSY_BUILD=2
# Submodules only Windows builds use (Qt, FFmpeg binaries, WIL): not fetched.
SKIP_SUBMODULES=(Externals/Qt Externals/FFmpeg-bin Externals/wil)

VARIANT="${VARIANT:-debug}"
case "$VARIANT" in
  debug | release) ;;
  *) echo "VARIANT: debug or release, not $VARIANT" >&2; exit 1 ;;
esac

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/tools/dolphin"
WORK="$ROOT/work/dolphin"
OUT="$ROOT/out/dolphin"
SRC="$WORK/dolphin"
: "${ANDROID_NDK:?run it in the image of tools/dolphin/Dockerfile: docker compose run --rm dolphin}"
: "${ANDROID_CMAKE:?run it in the image of tools/dolphin/Dockerfile}"
: "${ANDROID_BUILD_TOOLS:?run it in the image of tools/dolphin/Dockerfile}"
export GRADLE_USER_HOME="$WORK/gradle"
# Gradle's debug key (debug.keystore) is made and kept here.
export ANDROID_USER_HOME="$WORK/android-user"
# work/ is inside the Thimsy checkout: git in a folder of work/dolphin that is
# no Dolphin checkout must not find Thimsy's repository instead.
export GIT_CEILING_DIRECTORIES="$WORK"
mkdir -p "$WORK" "$OUT" "$ANDROID_USER_HOME"
if [[ -n "${KEY_PROPERTIES:-}" ]]; then
  [[ "$VARIANT" == release ]] || { echo "KEY_PROPERTIES signs the release: add -e VARIANT=release" >&2; exit 1; }
  case "$(realpath "$KEY_PROPERTIES")/" in
    "$HERE"/*) echo "KEY_PROPERTIES: keep the key outside tools/dolphin, which the source tarball packs" >&2; exit 1 ;;
  esac
fi
start=$SECONDS

echo "== source"
# The whole history but no file contents until checked out (a blobless
# clone): Dolphin's Gradle build takes versionName from git describe and
# versionCode from the commit count.
if [[ ! -d "$SRC/.git" ]]; then
  rm -rf "$SRC"
  git clone -q --filter=blob:none --no-checkout "$DOLPHIN_REPO" "$SRC"
fi
git -C "$SRC" cat-file -e "$DOLPHIN_COMMIT^{commit}" 2>/dev/null \
  || git -C "$SRC" fetch -q --tags origin master
# On a branch named master, as Dolphin's own builds are: the app shows it.
git -C "$SRC" checkout -q -f -B master "$DOLPHIN_COMMIT"
git -C "$SRC" clean -qffdx
subs=()
while read -r _key path; do
  skip=
  for s in "${SKIP_SUBMODULES[@]}"; do [[ "$path" == "$s" ]] && skip=1; done
  [[ -n "$skip" ]] || subs+=("$path")
done < <(git -C "$SRC" config -f .gitmodules --get-regexp '^submodule\..*\.path$')
git -C "$SRC" submodule sync -q
git -C "$SRC" submodule update -q --init --force --recursive --depth 1 --jobs 8 -- "${subs[@]}"
git -C "$SRC" submodule foreach -q --recursive 'git clean -qffdx'
while read -r file _; do
  [[ -z "$file" || "$file" == \#* ]] && continue
  # A series entry names a patch in this folder, never a path out of it.
  case "$file" in
    [0-9][0-9][0-9][0-9]-[a-z0-9]*.patch) ;;
    *) echo "series: '$file' is not a patch name (NNNN-name.patch)" >&2; exit 1 ;;
  esac
  slug="${file#????-}"; slug="${slug%.patch}"
  case "$slug" in ''|*[!a-z0-9_-]*) echo "series: '$file' is not a patch name (NNNN-name.patch)" >&2; exit 1 ;; esac
  [[ ! -L "$HERE/patches/$file" && -f "$HERE/patches/$file" ]] || { echo "series: $file is missing or not a regular file" >&2; exit 1; }
  git -C "$SRC" apply "$HERE/patches/$file"
  echo "applied $file"
done < "$HERE/patches/series"
# cubeb, which Dolphin's CMake would clone while it configures
# (Externals/cubeb/CMakeLists.txt): fetched here at the commit named there,
# with Dolphin's cubeb.patch applied as its FetchContent does, so the source
# tarball has it. Dolphin's CMake uses a clone at that commit as it is.
cubeb_list="$SRC/Externals/cubeb/CMakeLists.txt"
cubeb_url="$(sed -n 's/^ *GIT_REPOSITORY \(https:[^ ]*\)$/\1/p' "$cubeb_list")"
cubeb_rev="$(sed -n 's/^ *GIT_TAG \([0-9a-f]\{40\}\)$/\1/p' "$cubeb_list")"
[[ -n "$cubeb_url" && "$cubeb_rev" =~ ^[0-9a-f]{40}$ ]] || { echo "no cubeb repository and commit in $cubeb_list" >&2; exit 1; }
cubeb="$SRC/.FetchContent/cubeb"
mkdir -p "$cubeb"
git -C "$cubeb" init -q
git -C "$cubeb" remote add origin "$cubeb_url"
git -C "$cubeb" fetch -q --depth 1 origin "$cubeb_rev"
git -C "$cubeb" checkout -q --detach FETCH_HEAD
git -C "$cubeb" apply "$SRC/Externals/cubeb/cubeb.patch"

gradle_file="$SRC/Source/Android/app/build.gradle.kts"
ndk="$(sed -n 's/^ *ndkVersion = "\(.*\)"/\1/p' "$gradle_file")"
[[ "$ndk" == "$(basename "$ANDROID_NDK")" ]] || {
  echo "Dolphin wants NDK $ndk; tools/dolphin/Dockerfile installs $(basename "$ANDROID_NDK"): update NDK_VERSION there" >&2
  exit 1; }
# What Dolphin's build.gradle.kts computes from git.
describe="$(git -C "$SRC" describe --always --long)"
version="$(sed -E 's/(-0)?-[^-]+$//' <<<"$describe")"
count="$(git -C "$SRC" rev-list --first-parent --count HEAD)"
name="dolphin-$version-${DOLPHIN_COMMIT:0:7}-thimsy$THIMSY_BUILD"

# The corresponding source, before anything is built in the checkout: Dolphin
# and its submodules as patched, and tools/dolphin as git has it (never a key
# or anything else left in the folder).
echo "== source tarball"
rm -f "$OUT"/dolphin-*
stage="$WORK/source-tools"
rm -rf "$stage"; mkdir -p "$stage"
git -C "$ROOT" ls-files -z tools/dolphin | (cd "$ROOT" && tar --null -T - -cf -) | tar -C "$stage" -xf -
printf 'DESCRIBE=%s\nCOMMIT_COUNT=%s\nCOMMIT=%s\nBRANCH=master\n' "$describe" "$count" "$DOLPHIN_COMMIT" > "$stage/DOLPHIN_VERSION"
tar -C "$WORK" --exclude=.git --exclude=__pycache__ --exclude="*.pyc" --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner \
    --mode=u+rw,go+r,go-w --transform "s,^dolphin,$name-source/dolphin," \
    --transform "s,^tools,$name-source/tools," --transform "s,^DOLPHIN_VERSION,$name-source/DOLPHIN_VERSION," \
    -cf - dolphin -C "$stage" tools DOLPHIN_VERSION | xz -T0 --memlimit-compress=50% -9 > "$OUT/$name-source.tar.xz"
rm -rf "$stage"

echo "== app ($VARIANT)"
# Gradle's SDK, and CMake at the version the image installs.
printf 'sdk.dir=%s\ncmake.dir=%s\n' "$ANDROID_HOME" "$ANDROID_CMAKE" > "$SRC/Source/Android/local.properties"
# Dolphin's Sys folder (the GameCube fonts, game settings, shaders) goes into
# the APK's assets/Sys, which the app unpacks to its files/Sys. Dolphin's own
# build copies it there only while CMake configures
# (Source/Android/jni/CMakeLists.txt), and Gradle, on the clean checkout this
# script makes (git clean above), merges the assets before that: the first
# 2609-332 test build had no assets at all, so its GameCube games had no
# fonts ("Trying to access Windows-1252 fonts but they are not loaded"). The
# same copy, done here first; CMake's own later copy is the same.
assets="$SRC/Source/Android/app/src/main/assets"
rm -rf "$assets/Sys"
mkdir -p "$assets"
cp -r "$SRC/Data/Sys" "$assets/"
rm -rf "$assets/Sys/Themes"   # not used on Android (CMakeLists.txt removes it too)
task="assemble${VARIANT^}"
(cd "$SRC/Source/Android" && ./gradlew --no-daemon --console=plain --warning-mode=none \
    -I "$HERE/thimsy.init.gradle" ":app:$task")
apks="$SRC/Source/Android/app/build/outputs/apk/$VARIANT"
bt="$ANDROID_BUILD_TOOLS"
if [[ "$VARIANT" == debug ]]; then
  apk="$OUT/$name-debug.apk"
  cp "$apks/app-debug.apk" "$apk"
else
  cp "$apks/app-release-unsigned.apk" "$OUT/$name-unsigned.apk"
  "$bt/zipalign" -f -p 4 "$OUT/$name-unsigned.apk" "$WORK/aligned.apk"
  if [[ -n "${KEY_PROPERTIES:-}" ]]; then
    props="$(realpath "$KEY_PROPERTIES")"
    prop() { sed -n "s/^[[:space:]]*$1[[:space:]]*=[[:space:]]*//p" "$props" | tr -d '\r' | tail -n 1; }
    ks="$(prop storeFile)"
    [[ "$ks" == /* ]] || ks="$(dirname "$props")/$ks"
    THIMSY_STOREPASS="$(prop storePassword)" THIMSY_KEYPASS="$(prop keyPassword)" \
      "$bt/apksigner" sign --ks "$ks" --ks-key-alias "$(prop keyAlias)" \
        --ks-pass env:THIMSY_STOREPASS --key-pass env:THIMSY_KEYPASS --out "$OUT/$name.apk" "$WORK/aligned.apk"
    rm -f "$OUT/$name-unsigned.apk"
    apk="$OUT/$name.apk"
  else
    # A copy signed with a throwaway key, to install on a test device.
    ks="$WORK/testkey.jks"
    [[ -f "$ks" ]] || keytool -genkeypair -keystore "$ks" -storepass testkey -alias testkey \
      -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Dolphin test build (not for release)" > /dev/null 2>&1
    "$bt/apksigner" sign --ks "$ks" --ks-pass pass:testkey --out "$OUT/$name-testkey.apk" "$WORK/aligned.apk"
    apk="$OUT/$name-testkey.apk"
  fi
  rm -f "$WORK/aligned.apk" "$apk.idsig"
fi

echo "== check"
"$bt/aapt2" dump badging "$apk" > "$WORK/badging.txt"
"$bt/apksigner" verify --print-certs "$apk" > "$WORK/certs.txt"
want_version="$version"; [[ "$VARIANT" == debug ]] && want_version="$version-debug"
grep -q "versionName='$want_version'" "$WORK/badging.txt" \
  || { echo "the APK's versionName is not $want_version:" >&2; head -n 1 "$WORK/badging.txt" >&2; exit 1; }
grep -qx "native-code: 'arm64-v8a'" "$WORK/badging.txt" \
  || { echo "the APK has native code for more than arm64-v8a:" >&2; grep native-code "$WORK/badging.txt" >&2; exit 1; }
# Dolphin's Sys folder, as Data/Sys has it: without it GameCube games have no
# fonts and Dolphin no game settings (see "== app").
unzip -Z1 "$apk" > "$WORK/apk-files.txt"
for want in assets/Sys/GC/font_western.bin assets/Sys/GC/font_japanese.bin assets/Sys/GC/dsp_rom.bin \
            assets/Sys/GC/dsp_coef.bin; do
  grep -qx "$want" "$WORK/apk-files.txt" || { echo "the APK has no $want (Dolphin's Sys folder is missing)" >&2; exit 1; }
done
# (aapt's default ignore list leaves out hidden files and backups; Data/Sys has none.)
want_sys="$(cd "$SRC/Data" && find Sys -path Sys/Themes -prune -o -type f ! -name '.*' ! -name '*~' -print | wc -l)"
have_sys="$(grep -c '^assets/Sys/' "$WORK/apk-files.txt" || true)"
[[ "$have_sys" -eq "$want_sys" ]] \
  || { echo "the APK has $have_sys files under assets/Sys, Data/Sys has $want_sys (Themes aside)" >&2; exit 1; }

echo "== manifest"
DOLPHIN_NAME="$name" python3 "$HERE/manifest.py" "$OUT/$name-build-manifest.json" "$SRC" "$HERE" "$OUT" \
  "$DOLPHIN_REPO" "$DOLPHIN_COMMIT" "$THIMSY_BUILD" "$VARIANT" "$WORK/badging.txt" "$WORK/certs.txt" "${SKIP_SUBMODULES[@]}"
ls -la "$OUT"
echo "built in $(( (SECONDS - start) / 60 )) min $(( (SECONDS - start) % 60 )) s"
