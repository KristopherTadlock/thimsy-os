#!/usr/bin/env bash
# Takes Syncthing (its service, Nano's and Settings' Syncthing pages) from its maker's release
# instead of GammaOS's tree, which has the same file (2.1.5). The Linux image builds the same
# version (linux/package/syncthing/syncthing.mk): raise both together.
#
# Usage: 17-syncthing.sh SYSTEM_DIR CACHE_DIR
set -euo pipefail

SYSTEM="$1"
CACHE="$(realpath -m "$2")/syncthing"
VERSION=2.1.5
URL="https://github.com/syncthing/syncthing/releases/download/v$VERSION/syncthing-linux-arm64-v$VERSION.tar.gz"
# As in the maker's checksum file, and the program inside.
SHA256=3666f3069feeee3651e185f867759206059755101797bdd69ea5317610130855
PROGRAM_SHA256=b13cd05fe3171d062116a430ec1b1d333c23b477fe719d27879d501ad9350f97
source "$(dirname "$0")/../scripts/modlib.sh"

if ! is_nano_base "$SYSTEM"; then
  echo "Syncthing is only part of the 1.4.4 base; skipping"
  exit 0
fi
[[ -f "$SYSTEM/bin/syncthing" ]] || { echo "no Syncthing in $SYSTEM/bin" >&2; exit 1; }
mkdir -p "$CACHE"
fetch_checked "$URL" "$SHA256" "$CACHE/syncthing-$VERSION.tar.gz"
tar -xzOf "$CACHE/syncthing-$VERSION.tar.gz" "syncthing-linux-arm64-v$VERSION/syncthing" >"$CACHE/syncthing"
has_sha256 "$PROGRAM_SHA256" "$CACHE/syncthing" ||
  { echo "the archive's syncthing is not version $VERSION's" >&2; exit 1; }
# Writing through keeps the owner, mode and SELinux label.
write_through "$CACHE/syncthing" "$SYSTEM/bin/syncthing"
rm -f "$CACHE/syncthing"
echo "Syncthing $VERSION comes from its maker"
