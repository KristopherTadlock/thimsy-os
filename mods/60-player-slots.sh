#!/usr/bin/env bash
# Installs the player-slot table gammapad reads (player_slots_plan.md
# section 15.0): mods/gammapad/players.txt as /system/etc/gammapad/players.txt.
# While an app is in front, slots above its limit send nothing; "menu" apps
# are menu context; Joey64's "standby=4" keeps players 1-4 present while it
# runs. Anything not listed gets 16. The per-emulator player bindings
# themselves are one-time provisioning rules (mods/hotkeys/*.json, applied
# by Nano) and the shipped payloads (mods/10-update-emulators.sh for
# RetroArch, mods/joey64-first-run.hook for Joey64); nothing here is written
# per launch or per connection.
#
# Both bases: gammapad is not Nano's, so this does not skip a base without
# Nano the way 55-hotkeys.sh does. A base whose gammapad does not read the
# file yet simply carries it.
#
# Usage: 60-player-slots.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
MODS="$(cd "$(dirname "$0")" && pwd)"
source "$MODS/../scripts/modlib.sh"

dest="$SYSTEM/etc/gammapad"
sudo install -d -m 755 -o root -g root "$dest"
sudo setfattr -n security.selinux -v u:object_r:system_file:s0 "$dest"
install_system_file "$MODS/gammapad/players.txt" "$dest/players.txt"
# The per-game RetroArch multitap table (section 15.1.3, Q12): Nano writes
# each 3+ player game's remap/options file once, only where none exists.
install_system_file "$MODS/retroarch-multitap/games.json" "$dest/retroarch-multitap.json"
echo "installed players.txt and retroarch-multitap.json in /system/etc/gammapad"
