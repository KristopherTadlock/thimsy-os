#!/bin/sh
# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
#
# Makes the fonts' index and pack from an image's own fonts: thimsy-nano.mk runs it for Linux, mods/50-nano.sh
# for Android, so the fonts and their order are in one place. The order is the one Nano asks them in
# (openFontFaces, NanoMenuRender.cpp); tests/unit/test_fontpack.py compares the two.
#
#   make_pack.sh TOOL FONTS NANO_XMB OUT
#
# TOOL: nano-fontpack. FONTS: the image's /system/fonts. NANO_XMB: its /system/etc/nano_xmb. OUT gets
# nano-fonts.idx, nano-fonts.pack and OFL.txt. A font the image does not have is left out, as Nano does without
# it; without the one for Chinese characters there is no pack to make, and that is an error.
set -eu
[ $# -eq 4 ] || { echo "usage: make_pack.sh TOOL FONTS NANO_XMB OUT" >&2; exit 2; }
tool=$1 fonts=$2 xmb=$3 out=$4
here=$(cd "$(dirname "$0")" && pwd)
[ -r "$fonts/NotoSansCJK-Regular.ttc" ] || { echo "make_pack.sh: no $fonts/NotoSansCJK-Regular.ttc" >&2; exit 1; }

set --
for f in "$xmb/fonts/ps3-rodin-regular.ttf" "$fonts/Roboto-Regular.ttf"; do
  if [ -r "$f" ]; then set -- "$@" --early "$f"; fi
done
for f in "$fonts/NotoSansCJK-Regular.ttc" "$fonts/NotoNaskhArabic-Regular.ttf" "$fonts/NotoSansThai-Regular.ttf" \
  "$fonts/NotoSansHebrew-Regular.ttf" "$fonts/NotoColorEmoji.ttf" "$xmb/fonts/fontawesome-webfont.ttf" \
  "$xmb/nds/dsvecnum.ttf" "$xmb/fonts/akrobat-semibold.ttf"; do
  # The one of Android's two emoji fonts that Nano draws with (nanofont::emojiFile).
  case $f in */NotoColorEmoji.ttf) if [ -r "${f%.ttf}Legacy.ttf" ]; then f=${f%.ttf}Legacy.ttf; fi ;; esac
  if [ -r "$f" ]; then set -- "$@" --font "$f"; else echo "make_pack.sh: no $f in this image" >&2; fi
done
mkdir -p "$out"
rm -f "$out/nano-fonts.idx" "$out/nano-fonts.pack"
"$tool" "$@" --lists "$here/lists" --i18n "$here/../ps3xmb/i18n" --out "$out" || {
  rm -f "$out/nano-fonts.idx" "$out/nano-fonts.pack"
  exit 1
}
cp "$here/OFL.txt" "$out/OFL.txt"
