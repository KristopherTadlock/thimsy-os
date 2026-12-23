#!/usr/bin/env bash
# AOSP system sounds as Thimsy OS ships them on Linux (parity-12; FEATURE-GAPS S-24).
# Run by a maintainer, not by the build: it fetches each pinned sound from AOSP's
# gitiles at one pinned tag, checks its sha256, converts it to the dmix's WAV
# format (48 kHz, 16-bit, stereo) and writes it into the output folder, whose
# copy is committed. A later sound is one more line in AOSP_SOUNDS_LIST.
#
# Usage: aosp_sounds.sh fetch CACHE_DIR OUT_DIR
# Sourced, it only defines the pins below and aosp_sounds_fetch CACHE_DIR OUT_DIR.
# Needs curl, base64, sha256sum and ffmpeg.
# Exit status: 0 done, 1 the download, a checksum or the conversion failed, 2 usage.
set -euo pipefail

AOSP_SOUNDS_TAG="android-15.0.0_r1"
# One line per sound: <path in platform/frameworks/base>|<source sha256>|<output name>
AOSP_SOUNDS_LIST="data/sounds/effects/ogg/ChargingStarted.ogg|99675f07a622264b1943a2faa87e8aba8a38ebf94b9e9987a25708e3a6b18eb2|charging.wav"

aosp_sounds_fetch() {
  local cache="$1" out="$2" line path sha name url cached
  mkdir -p "$cache" "$out"
  while IFS='|' read -r path sha name; do
    [[ -n "$path" ]] || continue
    cached="$cache/$sha.ogg"
    if [[ ! -f "$cached" ]]; then
      # gitiles serves a raw file base64-encoded with ?format=TEXT.
      url="https://android.googlesource.com/platform/frameworks/base/+/refs/tags/$AOSP_SOUNDS_TAG/$path?format=TEXT"
      if ! curl -fsSL --retry 3 -o "$cached.b64.partial" "$url"; then
        rm -f "$cached.b64.partial"; echo "the sound $path could not be downloaded" >&2; return 1
      fi
      if ! base64 -d "$cached.b64.partial" > "$cached.partial"; then
        rm -f "$cached.b64.partial" "$cached.partial"; echo "the sound $path could not be decoded" >&2; return 1
      fi
      rm -f "$cached.b64.partial"
      if ! echo "$sha  $cached.partial" | sha256sum -c --quiet >/dev/null 2>&1; then
        rm -f "$cached.partial"; echo "the downloaded sound $path does not match its checksum" >&2; return 1
      fi
      mv "$cached.partial" "$cached"
    fi
    echo "$sha  $cached" | sha256sum -c --quiet >/dev/null 2>&1 ||
      { rm -f "$cached"; echo "checksum mismatch: $cached (deleted from the cache)" >&2; return 1; }
    # -bitexact and no metadata, so the committed WAV carries no encoder tag.
    # -nostdin: the loop's standard input is the list, which ffmpeg would read as its keys.
    ffmpeg -nostdin -y -v error -i "$cached" -map_metadata -1 -ac 2 -ar 48000 -sample_fmt s16 -bitexact "$out/$name" ||
      { echo "ffmpeg could not convert $path" >&2; return 1; }
    sha256sum "$out/$name"
  done <<< "$AOSP_SOUNDS_LIST"
}

if [[ "${BASH_SOURCE[0]}" == "$0" ]]; then
  case "${1:-}" in
    fetch)
      [[ $# -eq 3 ]] || { echo "usage: $0 fetch CACHE_DIR OUT_DIR" >&2; exit 2; }
      aosp_sounds_fetch "$2" "$3" || exit 1 ;;
    *) echo "usage: $0 fetch CACHE_DIR OUT_DIR" >&2; exit 2 ;;
  esac
fi
