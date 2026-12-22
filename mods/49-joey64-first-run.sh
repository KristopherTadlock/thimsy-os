#!/usr/bin/env bash
# Answers Joey64's first-run questions before its first launch, so the default N64 emulator opens ready:
# its controller setup by position (as every emulator's, with ABXY Swap honoured), its hotkeys on the keys
# Thimsy's Universal Hotkeys press, the N64 ROMs folder, and with a microSD card in at setup its data folder
# (saves, states, screenshots, settings copy) on the card. The setup code is mods/joey64-first-run.hook, which says
# what it sets, why, and what is not proven yet. It runs only for a Joey64 that has never been used, so a used
# profile is never touched. Runs after 40-added-apps.sh, which puts Joey64 in apps.list.
#
# 1.4.4 (Nano) base only: the folder grants go through Nano's bridge, and Universal Hotkeys, the button map and
# nano-systems.txt are Nano's. The writers and the guard are mods/joey64/seed.sh, which Linux's Joey64 package
# shares (its first start seeds the same files, linux/package/joey64/joey64-run; CU-JOEY64-LINUX-4): this script
# puts seed.sh, then the hook, into setup.sh.
#
# Usage: 49-joey64-first-run.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
ETC="$SYSTEM/etc"
MODS="$(cd "$(dirname "$0")" && pwd)"
PKG="com.joeysretro.joey64"
work="$(realpath -m "$2")/joey64-first-run"
source "$MODS/../scripts/modlib.sh"

if ! is_nano_base "$SYSTEM"; then
  echo "Joey64 gets its first-run answers only on the 1.4.4 base; skipping"
  exit 0
fi
if ! sudo grep -q "^[^#][^|]*|${PKG//./\\.}|" "$ETC/gammaos/apps.list"; then
  echo "Joey64 isn't in apps.list; run 40-added-apps.sh first" >&2
  exit 1
fi
# The hook's ROMs folder is the one nano-systems.txt gives the system Joey64 plays.
folder="$(awk -v pkg="$PKG" '$1 !~ /^#/ { for (i = 2; i <= NF; i++)
  if ($i ~ /^(player|package)=/ && (substr($i, length($i) - length(pkg) + 1) == pkg)) { print $1; exit } }' \
  "$MODS/nano-systems.txt")"
if [[ ! "$folder" =~ ^[A-Za-z0-9_-]+$ ]]; then
  echo "no system in nano-systems.txt plays Joey64; skipping"
  exit 0
fi
grep -qx "JOEY64_ROMS=$folder" "$MODS/joey64-first-run.hook" || { echo "joey64-first-run.hook's JOEY64_ROMS is not $folder" >&2; exit 1; }

rm -rf "$work"
mkdir -p "$work"
steps="$work/joey64-first-run.sh"
# The shared writers first, then Android's hook, which calls them (CU-JOEY64-LINUX-4).
cat "$MODS/joey64/seed.sh" "$MODS/joey64-first-run.hook" >"$steps"
if setup_has "$SYSTEM" "$steps"; then
  rm -rf "$work"
  echo "Joey64 already gets its first-run answers; left as it is"
  exit 0
fi
apps_list "$SYSTEM" hook "$PKG" post_joey64
add_setup_functions "$SYSTEM" "$steps"
rm -rf "$work"
echo "Joey64 will start with its controls, hotkeys and folders answered"
