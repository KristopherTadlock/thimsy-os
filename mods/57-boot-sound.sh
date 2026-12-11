#!/usr/bin/env bash
# Installs the ES-DE home's startup sound where Nano plays it,
# /system/etc/nano_xmb/audio/esde_boot.mp3 (Nano plays its first two seconds as
# the ES-DE system view appears after a cold boot). The file, its pin and the
# download are scripts/boot_sound.sh's, which the Linux build runs too
# (W40-D9a): "Computer Startup Sound Effect" by Dragon Studio, from Pixabay
# under the Pixabay Content License; it is fetched rather than kept in this
# repository.
#
# Usage: 57-boot-sound.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
MODS="$(cd "$(dirname "$0")" && pwd)"
source "$MODS/../scripts/modlib.sh"
# Defines BOOT_SOUND_SHA256, BOOT_SOUND_PATH and boot_sound_fetch.
source "$MODS/../scripts/boot_sound.sh"

dest="$SYSTEM/etc/nano_xmb/audio"
if ! is_nano_base "$SYSTEM" || [[ ! -d "$dest" ]]; then
  echo "no GammaOS Nano audio folder in this base; skipping"
  exit 0
fi

boot_sound_fetch "$2/boot-sound"
install_system_file "$BOOT_SOUND_FILE" "$SYSTEM/etc/$BOOT_SOUND_PATH"
echo "installed the ES-DE startup sound"
