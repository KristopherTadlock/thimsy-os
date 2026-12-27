#!/usr/bin/env bash
# The fonts that the button map's layout test (nano/CMakeLists.txt, NANO_TEST_FONTS) and the text width
# tests (tests/unit/test_text_fit.py) need, put in the folder given: the files the Linux image installs, from
# the archives and hashes of linux/package/thimsy-fonts. A version changed there and not here stops on the hash.
#   scripts/ci_fonts.sh work/test-fonts
# Needs curl, unzip and sha256sum.
set -euo pipefail

out=${1:?usage: ci_fonts.sh FOLDER}
hashes=$(dirname "${BASH_SOURCE[0]}")/../linux/package/thimsy-fonts/thimsy-fonts.hash
mkdir -p "$out"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

fetch() {   # URL FONT
  local zip=${1##*/} sum font
  sum=$(awk -v f="$zip" '$1 == "sha256" && $3 == f { print $2 }' "$hashes")
  [[ -n "$sum" ]] || { echo "ci_fonts.sh: no hash for $zip in thimsy-fonts.hash" >&2; exit 1; }
  curl -fsSL --retry 3 -o "$tmp/$zip" "$1"
  echo "$sum  $tmp/$zip" | sha256sum -c -
  unzip -q -o "$tmp/$zip" -d "$tmp/${zip%.zip}"
  # The first by name, as the package installs it.
  font=$(find "$tmp/${zip%.zip}" -name "$2" -type f | sort | sed -n 1p)
  [[ -n "$font" ]] || { echo "ci_fonts.sh: no $2 in $zip" >&2; exit 1; }
  cp "$font" "$out/$2"
}

fetch https://github.com/googlefonts/roboto/releases/download/v2.138/roboto-unhinted.zip Roboto-Regular.ttf
fetch https://github.com/notofonts/hebrew/releases/download/NotoSansHebrew-v3.001/NotoSansHebrew-v3.001.zip \
  NotoSansHebrew-Regular.ttf
fetch https://github.com/notofonts/arabic/releases/download/NotoNaskhArabic-v2.018/NotoNaskhArabic-v2.018.zip \
  NotoNaskhArabic-Regular.ttf
fetch https://github.com/notofonts/thai/releases/download/NotoSansThai-v2.002/NotoSansThai-v2.002.zip \
  NotoSansThai-Regular.ttf
