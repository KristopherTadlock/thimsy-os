#!/usr/bin/env bash
# Installs Thimsy's shaders for the emulators (shaders/README.md: the border shader and RetroArch's
# sharp-bilinear-simple, glsl and slang) in /system/etc/nano_shaders. Nano copies them into GammaShader on
# internal storage, files that are not there only (NanoHotkeys.cpp shadersInPlace), and its provisioning rules
# select the border shader once in the apps that take RetroArch shaders (owner54-6,
# docs/linux/DECISIONS.md CU-BORDER-DEFAULT).
#
# Usage: 54-shaders.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
MODS="$(cd "$(dirname "$0")" && pwd)"
source "$MODS/../scripts/modlib.sh"
SRC="$MODS/shaders/thimsy"
DEST="$SYSTEM/etc/nano_shaders"

if ! is_nano_base "$SYSTEM"; then
  echo "no GammaOS Nano in this base; skipping"
  exit 0
fi

for d in "$DEST" "$DEST/thimsy" "$DEST/thimsy/shaders"; do
  sudo install -d -m 755 -o root -g root "$d"
  sudo setfattr -n security.selinux -v u:object_r:system_file:s0 "$d"
done
for f in sharp-bilinear-simple.glslp sharp-bilinear-simple.slangp shaders/sharp-bilinear-simple.glsl \
         shaders/sharp-bilinear-simple.slang thimsy-border.glslp thimsy-border.slangp \
         shaders/thimsy-border.glsl shaders/thimsy-border.slang; do
  install_system_file "$SRC/$f" "$DEST/thimsy/$f"
done
echo "installed the emulators' shaders in /system/etc/nano_shaders"
