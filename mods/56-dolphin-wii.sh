#!/usr/bin/env bash
# Installs Thimsy's Wii Remote layouts for Dolphin (dolphin-wii/: games.json, the per-game table, and
# the profiles it lists) in /system/etc/nano_dolphin_wii, where Nano reads them (NanoDolphinWii.h):
# Nano writes the profiles into Dolphin's Config/Profiles/Wiimote as "Thimsy <name>.ini", points each
# game of the table at its profile, and gives Wii Remote 1 the Thimsy Nunchuk layout when it binds
# nothing. tools/dolphin-wii/wii_layouts.py writes the profiles; --check fails a stale copy.
#
# Usage: 56-dolphin-wii.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
MODS="$(cd "$(dirname "$0")" && pwd)"
source "$MODS/../scripts/modlib.sh"
SRC="$MODS/dolphin-wii"
DEST="$SYSTEM/etc/nano_dolphin_wii"

if ! is_nano_base "$SYSTEM"; then
  echo "no GammaOS Nano in this base; skipping"
  exit 0
fi

python3 -I "$MODS/../tools/dolphin-wii/wii_layouts.py" --check

sudo install -d -m 755 -o root -g root "$DEST" "$DEST/profiles"
sudo setfattr -n security.selinux -v u:object_r:system_file:s0 "$DEST"
sudo setfattr -n security.selinux -v u:object_r:system_file:s0 "$DEST/profiles"
install_system_file "$SRC/games.json" "$DEST/games.json"
n=0
for f in "$SRC"/profiles/*.ini; do
  install_system_file "$f" "$DEST/profiles/$(basename "$f")"
  n=$((n + 1))
done
echo "installed games.json and $n Wii Remote profiles in /system/etc/nano_dolphin_wii"
