#!/usr/bin/env bash
# Installs Thimsy's sharp-bilinear shaders for the DS/3DS screen profiles (ds-layouts/) in
# /system/etc/nano_ds_layouts, where Nano reads them (NanoDsLayout.h kDataDir). Nano copies them into
# the apps before a launch only while their options are on: WatermelonDS's RetroArch shader
# (persist.gammaos.ds.melon_sharp) and Azahar's OpenGL post-processing shader
# (persist.gammaos.ds.azahar_sharp). SeedlessDS has sharp bilinear built in.
#
# Usage: 59-ds-layouts.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
MODS="$(cd "$(dirname "$0")" && pwd)"
source "$MODS/../scripts/modlib.sh"
SRC="$MODS/ds-layouts"
DEST="$SYSTEM/etc/nano_ds_layouts"

if ! is_nano_base "$SYSTEM"; then
  echo "no GammaOS Nano in this base; skipping"
  exit 0
fi

for d in "$DEST" "$DEST/watermelonds" "$DEST/watermelonds/thimsy" "$DEST/azahar"; do
  sudo install -d -m 755 -o root -g root "$d"
  sudo setfattr -n security.selinux -v u:object_r:system_file:s0 "$d"
done
install_system_file "$SRC/watermelonds/thimsy/sharp-bilinear.slangp" "$DEST/watermelonds/thimsy/sharp-bilinear.slangp"
install_system_file "$SRC/watermelonds/thimsy/sharp-bilinear.slang" "$DEST/watermelonds/thimsy/sharp-bilinear.slang"
install_system_file "$SRC/azahar/thimsy-sharp-bilinear.glsl" "$DEST/azahar/thimsy-sharp-bilinear.glsl"
echo "installed the DS/3DS sharp-bilinear shaders in /system/etc/nano_ds_layouts"
