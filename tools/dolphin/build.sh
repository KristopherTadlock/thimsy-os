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
# VARIANT=release is the build Thimsy ships (mods/added-apps.txt):
# org.dolphinemu.dolphinemu, minified, with Dolphin's baseline profile. The
# copy Thimsy ships is signed with the project's key, which the owner holds:
# the owner (or the lead, with the owner's key) runs the release build with
# KEY_PROPERTIES (below). Without it the release comes out signed with a
# throwaway test key, only to try on a Cube.
#
# Writes out/dolphin/ (<commit> is the first 9 characters of DOLPHIN_COMMIT):
#   dolphin-<version>-<commit>-thimsy<N>-debug.apk      VARIANT=debug
#   dolphin-<version>-<commit>-thimsy<N>-unsigned.apk   VARIANT=release, unsigned
#   dolphin-<version>-<commit>-thimsy<N>-testkey.apk    the same, signed with a
#       throwaway key (work/dolphin/testkey.jks) to try on a device; never ship it
#   dolphin-<version>-<commit>-thimsy<N>-source.tar.xz  the source it was built
#       from: Dolphin with the patches applied, its submodules, the libraries its
#       CMake fetches (cubeb, mGBA), tools/dolphin
#       and DOLPHIN_VERSION (what git said: the tarball has no .git) (GPL: ship
#       it with the APK)
#   dolphin-<version>-<commit>-thimsy<N>-build-manifest.json   every source
#       revision, patch, tool, the APK's package, versions and signer, and
#       output hashes
#
# KEY_PROPERTIES=<file in the checkout> (storeFile, storePassword, keyAlias,
# keyPassword; a relative storeFile is next to that file), with
# VARIANT=release, signs the release with that key instead, as
# dolphin-<version>-<commit>-thimsy<N>.apk; it must be Thimsy's Dolphin key
# (DOLPHIN_CERT), or the build stops. Keep the key outside
# tools/dolphin, which the source tarball packs (the build refuses one there),
# for example in keys/; .gitignore keeps key.properties and keystores out of
# git. The passwords reach apksigner through its environment, never a file.
#
# Sources, Gradle's cache and the native build stay in work/dolphin (a Docker
# volume), so a second build fetches no Dolphin source or Gradle dependencies
# again; cubeb, mGBA and the native build are in the cleaned tree, so they are
# cloned again and the native code rebuilt on every run. THIMSY_JOBS (12) and
# THIMSY_LINK_JOBS (2) cap the native build's compile and link jobs.
set -euo pipefail

DOLPHIN_REPO=https://github.com/dolphin-emu/dolphin.git
# master on 2026-12-16 (2609-382, committed 2026-12-14), the newest official
# development build then. It has a8fc326a6 "Vulkan: Allow custom drivers on
# Mali devices" and 847ac88a9f "Android: Allow custom drivers regardless of GPU
# vendor".
DOLPHIN_COMMIT=a33da0457293a4eafff6f7f2aabd86c739f4b58c
# Its version as Dolphin's build takes it from git (git describe): the APK's
# versionName and the file names. The build stops if git says otherwise.
DOLPHIN_VERSION=2609-382
# Bump when the patch set (or what the build puts in the APK) changes, so each
# build has its own file name. 2: the APK carries Dolphin's Sys folder. 3:
# 2609-382, no state save before a game has started (patches/0002), VSync kept
# on while the speed limit is off (patches/0003), mGBA fetched before the build.
THIMSY_BUILD=3
# The certificate (SHA-256) of Thimsy's own Dolphin release key (README, "Dolphin
# from source"). Android updates an installed Dolphin only from an APK signed with
# the same key, and the owner holds a key per app: a release signed with another
# one stops the build ("== check").
DOLPHIN_CERT=1f7911be9580bde27d1214b593ebfad308b94d73dc7037b07fccc3b5e131d037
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
  # Now, not once everything is built.
  [[ -f "$KEY_PROPERTIES" ]] || { echo "KEY_PROPERTIES: no file $KEY_PROPERTIES" >&2; exit 1; }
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
while read -r file _ || [[ -n "$file" ]]; do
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
# The libraries Dolphin's CMake would clone while it configures
# (dolphin_fetchcontent_declare in Externals/*/CMakeLists.txt: cubeb, and mGBA
# since 8a4bd4bc21, no longer a submodule): each fetched here into
# .FetchContent/<name> at the commit named there, with the patch its
# PATCH_COMMAND applies (cubeb.patch), so the source tarball has them.
# Dolphin's CMake uses a clone at that commit as it is (DolphinLibraryTools.cmake).
while IFS= read -r list; do
  name="$(awk '/^dolphin_fetchcontent_declare\(/ { getline; gsub(/[ \t]/, ""); print; exit }' "$list")"
  url="$(sed -n 's/^ *GIT_REPOSITORY \(https:[^ ]*\)$/\1/p' "$list")"
  rev="$(sed -n 's/^ *GIT_TAG \([0-9a-f]\{40\}\)$/\1/p' "$list")"
  patch="$(sed -n 's/^ *PATCH_COMMAND .* apply \${CMAKE_CURRENT_LIST_DIR}\/\([^ ]*\)$/\1/p' "$list")"
  [[ "$name" =~ ^[a-z0-9_]+$ && -n "$url" && "$rev" =~ ^[0-9a-f]{40}$ ]] \
    || { echo "no name, repository and commit in $list" >&2; exit 1; }
  if grep -q '^ *PATCH_COMMAND' "$list" && [[ -z "$patch" ]]; then
    echo "$list patches $name in a way build.sh does not know" >&2; exit 1
  fi
  dest="$SRC/.FetchContent/$name"
  mkdir -p "$dest"
  git -C "$dest" init -q
  git -C "$dest" remote add origin "$url"
  git -C "$dest" fetch -q --depth 1 origin "$rev"
  git -C "$dest" checkout -q --detach FETCH_HEAD
  [[ -z "$patch" ]] || git -C "$dest" apply "$(dirname "$list")/$patch"
  echo "fetched $name"
done < <(grep -l '^dolphin_fetchcontent_declare(' "$SRC"/Externals/*/CMakeLists.txt)
[[ -d "$SRC/.FetchContent/cubeb" ]] || { echo "cubeb was not fetched (Externals/cubeb/CMakeLists.txt)" >&2; exit 1; }

gradle_file="$SRC/Source/Android/app/build.gradle.kts"
ndk="$(sed -n 's/^ *ndkVersion = "\(.*\)"/\1/p' "$gradle_file")"
[[ "$ndk" == "$(basename "$ANDROID_NDK")" ]] || {
  echo "Dolphin wants NDK $ndk; tools/dolphin/Dockerfile installs $(basename "$ANDROID_NDK"): update NDK_VERSION there" >&2
  exit 1; }
# What Dolphin's build.gradle.kts computes from git.
describe="$(git -C "$SRC" describe --always --long)"
version="$(sed -E 's/(-0)?-[^-]+$//' <<<"$describe")"
[[ "$version" == "$DOLPHIN_VERSION" ]] \
  || { echo "git describe gives version $version, DOLPHIN_VERSION is $DOLPHIN_VERSION" >&2; exit 1; }
count="$(git -C "$SRC" rev-list --first-parent --count HEAD)"
name="dolphin-$version-${DOLPHIN_COMMIT:0:9}-thimsy$THIMSY_BUILD"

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
if [[ -n "${KEY_PROPERTIES:-}" ]] && ! grep -q "certificate SHA-256 digest: $DOLPHIN_CERT\$" "$WORK/certs.txt"; then
  rm -f "$apk"   # it has the name of the APK Thimsy ships
  echo "the APK was signed with another key than Thimsy's Dolphin key ($DOLPHIN_CERT), so Android would not" \
    "update an installed Dolphin from it: deleted. KEY_PROPERTIES names the wrong key:" >&2
  grep "certificate SHA-256 digest" "$WORK/certs.txt" >&2 || true
  exit 1
fi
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
