#!/usr/bin/env bash
# The ES-DE home's startup sound as Thimsy OS ships it, on Android
# (mods/57-boot-sound.sh) and on Linux (linux/build.sh, for thimsy-data): one
# script with one pin, so both builds ship the same file (W40-D9a; FEATURE-GAPS
# E-19). Nano plays its first two seconds as the ES-DE system view appears after
# a cold boot, from nano_xmb/audio/esde_boot.mp3 under /system/etc.
# "Computer Startup Sound Effect" by Dragon Studio, from Pixabay under the
# Pixabay Content License (ASSETS.md); it is fetched, not kept in this
# repository. Pixabay's CDN answers only with its own referer and a browser
# User-Agent.
#
# Usage: boot_sound.sh fetch CACHE_DIR
#          downloads the sound into CACHE_DIR (kept between runs: a file
#          already there is only checked, and downloaded again when damaged),
#          checks it against the pinned sha256 and prints its path
# Sourced (mods/57-boot-sound.sh), it only defines the variables below and the
# function boot_sound_fetch, which sets BOOT_SOUND_FILE.
#
# Needs curl and sha256sum.
# Exit status: 0 done, 1 the download or the checksum failed, 2 usage.
set -euo pipefail

BOOT_SOUND_URL="https://cdn.pixabay.com/download/audio/2025/03/13/audio_41e6aeedf3.mp3?filename=dragon-studio-computer-startup-sound-effect-312870.mp3"
BOOT_SOUND_SHA256="52d6b9545aa131150457845dd8ccbf585ba6e7c5c5e13a5ec5bf84812b416f5e"
# Where Nano reads it, under /system/etc (Android) or the export's root (Linux).
BOOT_SOUND_PATH="nano_xmb/audio/esde_boot.mp3"

# boot_sound_fetch CACHE_DIR: sets BOOT_SOUND_FILE to the checked file in CACHE_DIR.
boot_sound_fetch() {
  local cache="$1" cached
  mkdir -p "$cache"
  cached="$cache/$BOOT_SOUND_SHA256.mp3"
  if [[ -f "$cached" ]] && ! echo "$BOOT_SOUND_SHA256  $cached" | sha256sum -c --status; then
    echo "checksum mismatch: $cached (deleted from the cache); downloading it again" >&2
    rm -f "$cached"
  fi
  if [[ ! -f "$cached" ]]; then
    if ! curl -fsSL --retry 3 --connect-timeout 30 --speed-limit 1000 --speed-time 60 -A "Mozilla/5.0" -e "https://pixabay.com/" -o "$cached.partial" "$BOOT_SOUND_URL"; then
      rm -f "$cached.partial"
      echo "the startup sound could not be downloaded" >&2
      return 1
    fi
    if ! echo "$BOOT_SOUND_SHA256  $cached.partial" | sha256sum -c --quiet >/dev/null 2>&1; then
      rm -f "$cached.partial"
      echo "the downloaded startup sound does not match its checksum" >&2
      return 1
    fi
    mv "$cached.partial" "$cached"
  fi
  BOOT_SOUND_FILE="$cached"
}

if [[ "${BASH_SOURCE[0]}" == "$0" ]]; then
  case "${1:-}" in
    fetch)
      [[ $# -eq 2 ]] || { echo "usage: $0 fetch CACHE_DIR" >&2; exit 2; }
      boot_sound_fetch "$2" || exit 1
      printf '%s\n' "$BOOT_SOUND_FILE"
      ;;
    *)
      echo "usage: $0 fetch CACHE_DIR" >&2
      exit 2
      ;;
  esac
fi
