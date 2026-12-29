#!/usr/bin/env bash
# Builds YabaSanshiro 2 (the Sega Saturn emulator in mods/added-apps.txt) from
# source: the GPL source distribution devMiyax publishes on
# https://www.yabasanshiro.com/download (the free build, package
# org.devmiyax.yabasanshioro2, Gradle's "release" variant), with the patches in
# tools/yabasanshiro2/patches (series). The source tarball has no git history
# and leaves out its two submodules (oboe, rcheevos; .gitmodules names them),
# so those are fetched at the revisions below (the mirrored build's
# -build-manifest.json records them). Runs in tools/yabasanshiro2/Dockerfile's
# image:
#
#   docker compose run --rm yabasanshiro2
#
# Writes out/yabasanshiro2/:
#   YabaSanshiro2-<version>-thimsy<N>.apk   the release build (minified),
#       signed with a THROWAWAY debug key generated in work/yabasanshiro2: not
#       this project's key, which the owner holds. Re-signing it with that key
#       (apksigner sign, as the owner) is the owner's step and changes the
#       sha256 pinned in mods/added-apps.txt.
#   YabaSanshiro2-<version>-thimsy<N>-source.tar.xz   the source it was built
#       from (the distribution as patched, oboe, rcheevos, the licence texts)
#       and tools/yabasanshiro2 (GPL: ship it with the APK)
#   YabaSanshiro2-<version>-thimsy<N>-build-manifest.json   every source
#       revision, patch, tool and output hash
#   SHA256SUMS
#
# Sources and Gradle's cache stay in work/yabasanshiro2, so a second build
# downloads nothing it has. SOURCE_DIR=<an unpacked -source.tar.xz, in the
# checkout> builds that source as it is (fetching no source; libchdr and
# libpng, which the project's CMake downloads, and Gradle's dependencies are
# still fetched), to the same native libraries and, with the same key, APK
# contents (apk signatures differ per key).
#
# The downloaded source is untrusted: this script only runs the project's
# CMake and Gradle build files inside the container; read them first.
set -euo pipefail

YABA_VERSION=1.20.55
YABA_URL=https://d1t36rsydvwkyk.cloudfront.net/yabasanshiro-src-1.20.55.tar.gz
YABA_SHA256=94915a227d9f770b1a3bd1cf3dc739df1e28a7f19343c796b2726f4a3ae4523f
# Bump when the patch set or the build recipe changes, so each build has its own file name.
THIMSY_BUILD=8
# path in the source, repository, commit, tag: the submodules .gitmodules
# names, at the newest releases that built (the official history that says
# which revision devMiyax uses was not reachable).
SUBMODULES=(
  "yabause/src/android/oboe https://github.com/google/oboe.git a81bb9f87d4105b84b682685d3bfbb5beca371d1 1.10.0"
  "yabause/src/retroachievements/rcheevos https://github.com/RetroAchievements/rcheevos.git 1433173220a7eaede6a9ed7a18e94117be1821e0 v12.5.0"
)
# What the project's CMake downloads (external_libchdr.cmake, external_libpng.cmake),
# recorded in the manifest.
DOWNLOADED_BY_CMAKE="libchdr https://github.com/devmiyax/libchdr.git 5a642352731a5abb1322bf0749b0e1822ebb393a; libpng https://download.sourceforge.net/libpng/libpng-1.6.37.tar.gz sha256 daeb2620d829575513e35fecc83f0d3791a620b9b93d800b763542ece9390fb4"
ABI=arm64-v8a
API=24   # the app's minSdkVersion

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/tools/yabasanshiro2"
WORK="$ROOT/work/yabasanshiro2"
OUT="$ROOT/out/yabasanshiro2"
TREE="$WORK/tree"          # the source as built: $TREE/yabasanshiro-<version>
SRC="$TREE/yabasanshiro-$YABA_VERSION"
: "${ANDROID_NDK:?run it in the image of tools/yabasanshiro2/Dockerfile: docker compose run --rm yabasanshiro2}"
mkdir -p "$WORK" "$OUT"
name="YabaSanshiro2-$YABA_VERSION-thimsy$THIMSY_BUILD"

patches=()
while read -r file _ || [[ -n "$file" ]]; do
  [[ -z "$file" || "$file" == \#* ]] && continue
  # A series entry names a patch or script in this folder, never a path out
  # of it (a .sh entry is run, so a traversal would run another file).
  case "$file" in
    [0-9][0-9][0-9][0-9]-[a-z0-9]*.patch|[0-9][0-9][0-9][0-9]-[a-z0-9]*.sh) ;;
    *) echo "series: '$file' is not a patch name (NNNN-name.patch or .sh)" >&2; exit 1 ;;
  esac
  slug="${file#????-}"; slug="${slug%.*}"
  case "$slug" in ''|*[!a-z0-9_-]*) echo "series: '$file' is not a patch name (NNNN-name.patch or .sh)" >&2; exit 1 ;; esac
  [[ ! -L "$HERE/patches/$file" && -f "$HERE/patches/$file" ]] || { echo "series: $file is missing or not a regular file" >&2; exit 1; }
  patches+=("$file")
done < "$HERE/patches/series"

# checkout DIR URL COMMIT: DIR at exactly COMMIT, clean, without .git.
fetch_rev() {
  local dir="$1" url="$2" rev="$3" tmp
  tmp="$(mktemp -d)"
  git -C "$tmp" init -q
  git -C "$tmp" remote add origin "$url"
  git -C "$tmp" fetch -q --depth 1 origin "$rev"
  git -C "$tmp" checkout -q --detach FETCH_HEAD
  [[ "$(git -C "$tmp" rev-parse HEAD)" == "$rev" ]]
  rm -rf "$dir"; mkdir -p "$dir"
  git -C "$tmp" archive HEAD | tar -x -C "$dir"
  rm -rf "$tmp"
}

if [[ -n "${SOURCE_DIR:-}" ]]; then
  SOURCE_DIR="$(realpath "$SOURCE_DIR")"
  [[ -d "$SOURCE_DIR/yabasanshiro-$YABA_VERSION" && -d "$SOURCE_DIR/tools/yabasanshiro2" ]] \
    || { echo "SOURCE_DIR: no yabasanshiro-$YABA_VERSION/ and tools/yabasanshiro2/ in $SOURCE_DIR" >&2; exit 1; }
  diff -rq --exclude=__pycache__ "$SOURCE_DIR/tools/yabasanshiro2" "$HERE" > /dev/null || {
    echo "SOURCE_DIR: its tools/yabasanshiro2 differs from this checkout's; check out the Thimsy commit that made it" >&2
    exit 1; }
  echo "== source: $SOURCE_DIR (as it is)"
  rm -rf "$TREE"; mkdir -p "$TREE"
  cp -a "$SOURCE_DIR/yabasanshiro-$YABA_VERSION" "$SRC"
  # Build output a run in that folder left (none in a fresh tarball).
  rm -rf "$SRC/yabause/src/android/app/build" "$SRC/yabause/src/android/.gradle" \
         "$SRC/yabause/src/android/app/src/main/jniLibs"
else
  echo "== sources"
  mkdir -p "$WORK/dl"
  tarball="$WORK/dl/$(basename "$YABA_URL")"
  if ! echo "$YABA_SHA256  $tarball" | sha256sum -c - > /dev/null 2>&1; then
    curl -fsSLo "$tarball" "$YABA_URL"
  fi
  echo "$YABA_SHA256  $tarball" | sha256sum -c -
  # A new, empty folder each time: the source is untrusted and never touched
  # by an earlier build.
  rm -rf "$TREE"; mkdir -p "$TREE"
  tar -xzf "$tarball" -C "$TREE" --no-same-owner --no-same-permissions
  [[ -d "$SRC" ]] || { echo "the tarball has no yabasanshiro-$YABA_VERSION/" >&2; exit 1; }
  for d in "${SUBMODULES[@]}"; do
    read -r path url rev _ <<<"$d"
    fetch_rev "$SRC/$path" "$url" "$rev"
  done
  for p in "${patches[@]}"; do
    case "$p" in
      *.patch) patch -p1 -d "$SRC" --no-backup-if-mismatch < "$HERE/patches/$p" ;;
      *.sh) bash "$HERE/patches/$p" "$SRC" ;;
      *) echo "series: $p is neither .patch nor .sh" >&2; exit 1 ;;
    esac
    echo "applied $p"
  done
fi

# The corresponding source, before anything is built in the tree: the
# distribution as patched with its submodules, and tools/yabasanshiro2 (never a
# key or anything else left in the folder: only what git, or a clean copy, has).
if [[ -z "${SOURCE_DIR:-}" ]]; then
  rm -f "$OUT"/YabaSanshiro2-*-source.tar.xz
  stage="$WORK/source-tools"
  rm -rf "$stage"; mkdir -p "$stage/tools"
  cp -a "$HERE" "$stage/tools/yabasanshiro2"
  rm -rf "$stage/tools/yabasanshiro2/__pycache__"
  tar -C "$TREE" --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner --mode=u+rw,go+r,go-w \
      --transform "s,^yabasanshiro-$YABA_VERSION,$name-source/yabasanshiro-$YABA_VERSION," \
      --transform "s,^tools,$name-source/tools," \
      -cf - yabasanshiro-"$YABA_VERSION" -C "$stage" tools | xz -T0 -6 > "$OUT/$name-source.tar.xz"
  rm -rf "$stage"
fi

ANDROID_DIR="$SRC/yabause/src/android"
echo "== native core ($ABI)"
# The project's own CMake build (the arguments its android/CMakeLists.txt header
# and its Android.mk.in name: the devMiyax SH-2 dynarec, no C68K, ARM7 sound CPU; and no
# old SH-2 dynarec, which on arm64 would only add a -DSH2_DYNAREC=0 that yui.cpp's #ifdef reads as on),
# with the NDK's toolchain file; it writes libyabause_native.so to
# yabause/src/android/app/src/main/jniLibs/<abi>.
rm -rf "$WORK/build/native"   # a fresh build folder: the source is a new tree each time
cmake -S "$SRC/yabause" -B "$WORK/build/native" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI="$ABI" -DANDROID_PLATFORM="android-$API" -DANDROID_NATIVE_API_LEVEL="$API" \
  -DCMAKE_BUILD_TYPE=Release \
  -DYAB_PORTS=android -DYAB_WANT_C68K=FALSE -DYAB_WANT_ARM7=TRUE -DYAB_WANT_DYNAREC_DEVMIYAX=TRUE -DSH2_DYNAREC=OFF \
  -DANDROID_STL=c++_static
ninja -C "$WORK/build/native" yabause_native
so="$ANDROID_DIR/app/src/main/jniLibs/$ABI/libyabause_native.so"
[[ -f "$so" ]] || { echo "no $so" >&2; exit 1; }

echo "== app"
export GRADLE_USER_HOME="$WORK/gradle"
export ANDROID_HOME ANDROID_SDK_ROOT="$ANDROID_HOME"
# The throwaway key, kept between builds so a rebuild signs the same.
ks="$WORK/debugkey.jks"
[[ -f "$ks" ]] || keytool -genkeypair -keystore "$ks" -storepass thimsy-throwaway -alias debugkey \
  -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=YabaSanshiro 2 Thimsy build (throwaway debug key)" > /dev/null 2>&1
# The project's release signing reads these (its signingConfigs).
export KEY_FILE_NAME="$ks" STORE_PASSWORD=thimsy-throwaway KEY_ALIAS=debugkey KEY_PASSWORD=thimsy-throwaway
# The image's Gradle (the version the wrapper names), not the tree's gradlew and its unverified jar.
want="$(sed -n 's/.*gradle-\([0-9.]*\)-bin\.zip.*/\1/p' "$ANDROID_DIR/gradle/wrapper/gradle-wrapper.properties")"
[[ "$want" == "${GRADLE_HOME##*gradle-}" ]] || { echo "the project wants Gradle $want, the image has ${GRADLE_HOME##*gradle-}" >&2; exit 1; }
(cd "$ANDROID_DIR" && gradle --no-daemon -q assembleRelease)
apk="$(find "$ANDROID_DIR/app/build/outputs/apk/release" -name '*.apk' | head -n1)"
[[ -n "$apk" ]] || { echo "no release APK" >&2; exit 1; }
rm -f "$OUT"/YabaSanshiro2-*.apk
cp "$apk" "$OUT/$name.apk"

echo "== checks"
bt="$ANDROID_HOME/build-tools/36.0.0"
badging="$("$bt/aapt2" dump badging "$OUT/$name.apk")"
grep -q "^package: name='org.devmiyax.yabasanshioro2' versionCode='372' versionName='$YABA_VERSION'" <<<"$badging"   || { echo "the APK is not the free build $YABA_VERSION (package, version)" >&2; exit 1; }
libs="$(unzip -Z1 "$OUT/$name.apk")"
grep -qx "lib/$ABI/libyabause_native.so" <<<"$libs" || { echo "the APK has no native core" >&2; exit 1; }
tree="$("$bt/aapt2" dump xmltree --file AndroidManifest.xml "$OUT/$name.apk")"
grep -q 'org.uoyabause.android.Yabause"' <<<"$tree" || { echo "the APK has no org.uoyabause.android.Yabause activity" >&2; exit 1; }
# The Mobile Ads SDK refuses a placeholder app ID as the process starts (patches/0004).
"$bt/aapt2" dump resources "$OUT/$name.apk" | grep -A2 'string/ad_app_id' | grep -q '"ca-app-pub-[0-9]\{16\}~[0-9]\{10\}"' \
  || { echo "the APK's ad_app_id is not of the form ca-app-pub-<16 digits>~<10 digits>: the app would die at start" >&2; exit 1; }
"$bt/apksigner" verify --print-certs "$OUT/$name.apk" | grep -E "^(Verified using v2|Signer #1 certificate (DN|SHA-256))"
# The licence texts the mirror release carries beside the APK: the tree's LICENSE (GPLv3 text) and
# yabause/COPYING.txt (GPLv2 text; the source headers say version 2 or, at your option, any later).
{ echo "YabaSanshiro $YABA_VERSION (YabaSanshiro 2): the source files say GPL version 2 or any later version."
  echo "The distribution's LICENSE (GPL version 3) and yabause/COPYING.txt (GPL version 2) follow."
  echo; echo "===== LICENSE ====="; cat "$SRC/LICENSE"
  echo; echo "===== yabause/COPYING.txt ====="; cat "$SRC/yabause/COPYING.txt"
} | tr -d '\r' > "$OUT/YabaSanshiro2-LICENSE.txt"

echo "== manifest"
rm -f "$OUT"/YabaSanshiro2-*build-manifest.json
YABA_NAME="$name" python3 "$HERE/manifest.py" "$OUT/$name-build-manifest.json" "$SRC" "$HERE" "$OUT"   "$YABA_URL" "$YABA_SHA256" "$THIMSY_BUILD" "$ABI" "$API" "$DOWNLOADED_BY_CMAKE" "${SUBMODULES[@]}"
(cd "$OUT" && sha256sum "$name.apk" "$name-source.tar.xz" "$name-build-manifest.json" YabaSanshiro2-LICENSE.txt > SHA256SUMS)   || { [[ -n "${SOURCE_DIR:-}" ]] && (cd "$OUT" && sha256sum "$name.apk" "$name-build-manifest.json" > SHA256SUMS); }
ls -la "$OUT"
