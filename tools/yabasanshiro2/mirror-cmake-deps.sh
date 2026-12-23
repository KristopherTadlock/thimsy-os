#!/usr/bin/env bash
# Writes the source of the two components the project's CMake downloads while building
# (libchdr, libpng), so the mirror holds the source of everything linked into the APK:
#   out/yabasanshiro2/YabaSanshiro2-<version>-thimsy<N>-cmake-deps-source.tar.xz
# (build.sh's version and build number, or the name given as the argument).
# The revisions and the libpng sha256 are the ones build.sh records in the manifest.
# Nothing in the archive is built or run here. Add the file to SHA256SUMS and the mirror release.
set -euo pipefail
LIBCHDR_URL=https://github.com/devmiyax/libchdr.git
LIBCHDR_REV=5a642352731a5abb1322bf0749b0e1822ebb393a
LIBPNG_URL=https://download.sourceforge.net/libpng/libpng-1.6.37.tar.gz
LIBPNG_SHA256=daeb2620d829575513e35fecc83f0d3791a620b9b93d800b763542ece9390fb4
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$ROOT/out/yabasanshiro2"
pin() { sed -n "s/^$1=//p" "$ROOT/tools/yabasanshiro2/build.sh"; }
name="${1:-YabaSanshiro2-$(pin YABA_VERSION)-thimsy$(pin THIMSY_BUILD)}-cmake-deps-source.tar.xz"
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/deps/libchdr" "$OUT"
git -C "$tmp" init -q chdr
git -C "$tmp/chdr" fetch -q --depth 1 "$LIBCHDR_URL" "$LIBCHDR_REV"
git -C "$tmp/chdr" archive --format=tar "$LIBCHDR_REV" 2>/dev/null | tar -x -C "$tmp/deps/libchdr" \
  || { git -C "$tmp/chdr" checkout -q FETCH_HEAD && cp -r "$tmp/chdr/." "$tmp/deps/libchdr/" && rm -rf "$tmp/deps/libchdr/.git"; }
curl -fsSL "$LIBPNG_URL" -o "$tmp/deps/libpng-1.6.37.tar.gz"
echo "$LIBPNG_SHA256  $tmp/deps/libpng-1.6.37.tar.gz" | sha256sum -c -
printf 'libchdr %s %s\nlibpng %s sha256 %s\n' "$LIBCHDR_URL" "$LIBCHDR_REV" "$LIBPNG_URL" "$LIBPNG_SHA256" > "$tmp/deps/SOURCES.txt"
tar -C "$tmp" --sort=name --mtime=@0 --owner=0 --group=0 -cJf "$OUT/$name" deps
(cd "$OUT" && sha256sum "$name")
