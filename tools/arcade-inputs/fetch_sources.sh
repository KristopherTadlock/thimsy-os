#!/usr/bin/env bash
# Fetches the upstream files the arcade table generators read (arcade_controls_plan.md §9), at the
# commits the shipped cores were built from (pins.txt), each checked by SHA-256. On the build host
# only, never during an AOSP build; nothing is run, the files are read as data.
#
# Usage: tools/arcade-inputs/fetch_sources.sh [OUT]   (OUT defaults to work/arcade-inputs, never
# committed). Then, fbneo first (the MAME tables' names=fbneo marks read the fbneo.tsv beside them):
#   tools/arcade-inputs/fbneo/build_fbneo_dump.sh work/arcade-inputs   (compiles FBNeo: never during an AOSP build)
#   python3 tools/arcade-inputs/merge.py fbneo work/arcade-inputs mods/buttonmap-arcade/fbneo.tsv
#   python3 tools/arcade-inputs/merge.py mamearcade work/arcade-inputs mods/buttonmap-arcade/mame.tsv
#   python3 tools/arcade-inputs/merge.py mame2003_plus work/arcade-inputs mods/buttonmap-arcade/mame2003_plus.tsv
# (add --cores DIR, a folder with the locked core zips, to fill #soSha256).
#
# A pin changes with the core lock: put the new commit in pins.txt and the new files' hashes here.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${1:-$HERE/../../work/arcade-inputs}"
mkdir -p "$OUT/mame" "$OUT/mame2003p"

pin() { awk -v c="$1" '!/^#/ && $1 == c { print $3 }' "$HERE/pins.txt"; }
MAME_COMMIT="$(pin mamearcade)"
M2003_COMMIT="$(pin mame2003_plus)"
[[ -n "$MAME_COMMIT" && -n "$M2003_COMMIT" ]] || { echo "pins.txt lacks a core" >&2; exit 1; }

# out-name|url|sha256
FILES=(
  "mame/input_retro.cpp|https://raw.githubusercontent.com/libretro/mame/$MAME_COMMIT/src/osd/modules/input/input_retro.cpp|24215c605f99a3c5ebf3dceff03a13c6d39bba2c1249116effbf25d2c155982a"
  "mame/libretro.cpp|https://raw.githubusercontent.com/libretro/mame/$MAME_COMMIT/src/osd/libretro/libretro-internal/libretro.cpp|0352a4326da1e7dd0b34eebd37856cf145b364ca72b5d25d93bca21a0a273f12"
  "mame/libretro_core_options.h|https://raw.githubusercontent.com/libretro/mame/$MAME_COMMIT/src/osd/libretro/libretro-internal/libretro_core_options.h|5cd4b692b8817f7ec8944a2c0ab5c73c85f8b8224200aed2a9a1c7926572abee"
  "mame/arcade.flt|https://raw.githubusercontent.com/libretro/mame/$MAME_COMMIT/src/mame/arcade.flt|573b0e4c9ed11d948a778b99318a5a1aa0f9b571fe78c4c175584e54bd80fb6e"
  "mame/mame0289lx.zip|https://github.com/mamedev/mame/releases/download/mame0289/mame0289lx.zip|d5d8f40223aef8afddbb846c003402d4e348d07d3a867e6686267895ddbd2817"
  "mame2003p/controls.c|https://raw.githubusercontent.com/libretro/mame2003-plus-libretro/$M2003_COMMIT/src/controls.c|84262460f4351fc8a4217d03f1975af1a529fc28b027d96ee291ec632eb8a5bb"
  "mame2003p/mame2003.c|https://raw.githubusercontent.com/libretro/mame2003-plus-libretro/$M2003_COMMIT/src/mame2003/mame2003.c|43b2577e23333638e4ee4fe0d66da606405e85a154e6bd53286f6d11661d7486"
  "mame2003p/mame2003-plus.xml|https://raw.githubusercontent.com/libretro/mame2003-plus-libretro/$M2003_COMMIT/metadata/mame2003-plus.xml|14c39d8fa479e92dbc28fa247b31e5cb0c17fe3d0459a1e8b5cb990c91b0927c"
)

# MAME's drivers at the shipped MAME's tag, for the button names (mame_portnames.py): a sparse,
# shallow clone of src/mame and src/emu/inpttype.ipp (about 280 MB), checked by the tag's commit.
MAME_TAG="mame0289"
MAME_TAG_COMMIT="f34f02505e32c1993c6a782b6814232cbfc74e36"
if [[ ! -d "$OUT/mamesrc/.git" ]]; then
  git clone -q --filter=blob:none --no-checkout --depth 1 --branch "$MAME_TAG" https://github.com/mamedev/mame "$OUT/mamesrc"
fi
git -C "$OUT/mamesrc" sparse-checkout set --no-cone "/src/mame/**" "/src/emu/inpttype.ipp"
git -C "$OUT/mamesrc" -c advice.detachedHead=false checkout -q "$MAME_TAG_COMMIT"
[[ "$(git -C "$OUT/mamesrc" rev-parse HEAD)" == "$MAME_TAG_COMMIT" ]] || { echo "mamesrc is not $MAME_TAG" >&2; exit 1; }

# MAME 2003-Plus's drivers at its pin, for where it reads each button (mame078_ports.py; no name is
# read from them, D5): a sparse clone of src/drivers (about 35 MB), checked by the commit.
# FinalBurn Neo's source (fbneo/, for fbneo_src.py) is the clone fbneo/build_fbneo_dump.sh makes.
if [[ ! -d "$OUT/m2003src/.git" ]]; then
  git clone -q --filter=blob:none --no-checkout https://github.com/libretro/mame2003-plus-libretro "$OUT/m2003src"
fi
git -C "$OUT/m2003src" sparse-checkout set --no-cone "/src/drivers/**"
git -C "$OUT/m2003src" -c advice.detachedHead=false checkout -q "$M2003_COMMIT"
[[ "$(git -C "$OUT/m2003src" rev-parse HEAD)" == "$M2003_COMMIT" ]] || { echo "m2003src is not $M2003_COMMIT" >&2; exit 1; }

for entry in "${FILES[@]}"; do
  IFS='|' read -r name url sha <<<"$entry"
  out="$OUT/$name"
  if [[ ! -f "$out" ]] || ! echo "$sha  $out" | sha256sum -c --quiet 2>/dev/null; then
    curl -fsSL --retry 3 -o "$out.partial" "$url" || { echo "download failed: $url" >&2; exit 1; }
    mv "$out.partial" "$out"
  fi
  echo "$sha  $out" | sha256sum -c --quiet || { rm -f "$out"; echo "checksum mismatch: $name (deleted)" >&2; exit 1; }
done
echo "arcade inputs in $OUT"
