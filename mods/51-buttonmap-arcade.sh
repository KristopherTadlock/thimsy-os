#!/usr/bin/env bash
# Installs the arcade cores' per-game tables for Nano's Button Map overlay (1.4.4 base only):
# mods/buttonmap-arcade/*.tsv, written by tools/arcade-inputs from the shipped cores' own sources
# and MAME's game list (arcade_controls_plan.md §7.1), into /system/etc/nano_xmb/buttonmap/arcade/.
# Nano looks a game up there by its zip name (NanoButtonMapArcade.cpp); /data/system/nano_xmb/
# buttonmap/arcade/ is read first, for trying a table on a device.
#
# Each table's header names the core zip it was made for (#lockSha256). A table whose hash is not
# the one mods/retroarch-cores.lock ships for its core fails the build: rerun the generators
# (tools/arcade-inputs/README.md). ALLOW_STALE=1 installs it anyway.
#
# Usage: 51-buttonmap-arcade.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
MODS="$(cd "$(dirname "$0")" && pwd)"
source "$MODS/../scripts/modlib.sh"
SRC="$MODS/buttonmap-arcade"
LOCK="$MODS/retroarch-cores.lock"
DEST="$SYSTEM/etc/nano_xmb/buttonmap/arcade"

if ! is_nano_base "$SYSTEM"; then
  echo "no GammaOS Nano in this base; skipping"
  exit 0
fi

shopt -s nullglob
tables=("$SRC"/*.tsv)
((${#tables[@]})) || { echo "no tables in $SRC" >&2; exit 1; }
for t in "${tables[@]}"; do
  core="$(awk -F'\t' '$1 == "#core" { print $2; exit }' "$t")"
  want="$(awk -F'\t' '$1 == "#lockSha256" { print $2; exit }' "$t")"
  [[ -n "$core" && -n "$want" ]] || { echo "$(basename "$t"): no #core or #lockSha256 header" >&2; exit 1; }
  have="$(awk -v z="${core}_libretro_android.so.zip" '$1 == z { print $2 }' "$LOCK")"
  if [[ "$have" != "$want" ]]; then
    if [[ "${ALLOW_STALE:-}" == 1 ]]; then
      echo "$(basename "$t"): made for another $core build (lock ${have:-none}); installed anyway (ALLOW_STALE=1)" >&2
    else
      echo "$(basename "$t") was made for $core $want, but $LOCK ships ${have:-no $core}: rerun tools/arcade-inputs (README.md), or ALLOW_STALE=1" >&2
      exit 1
    fi
  fi
done
# FinalBurn Neo's data ships only with its licence beside it (decision D4: "You must include,
# verbatim, the full text of this license").
licences=("$SRC"/LICENSE.*.txt)
if [[ -f "$SRC/fbneo.tsv" && ! -s "$SRC/LICENSE.fbneo.txt" ]]; then
  echo "fbneo.tsv without LICENSE.fbneo.txt: FinalBurn Neo's data needs its licence beside it" >&2
  exit 1
fi

sudo install -d -m 755 -o root -g root "$DEST"
sudo setfattr -n security.selinux -v u:object_r:system_file:s0 "$DEST"
for t in "${tables[@]}" "${licences[@]}"; do
  install_system_file "$t" "$DEST/$(basename "$t")"
done
echo "installed ${#tables[@]} arcade tables and ${#licences[@]} licence in /system/etc/nano_xmb/buttonmap/arcade"
