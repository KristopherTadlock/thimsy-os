#!/usr/bin/env bash
# Puts the RetroArch cores a Thimsy image shipped into the build cache, for a
# build machine without the locked nightlies: the libretro buildbot keeps only
# its latest build of each core, so the zips in mods/retroarch-cores.lock can't
# be downloaded again (mods/10-update-emulators.sh uses these copies instead).
#
# Usage: shipped_cores.sh [--write] RETROARCH_TAR_ZST [CACHE_DIR]
#
# RETROARCH_TAR_ZST is /system/etc/retroarch.tar.zst of an image built from the
# same lock (from a release's system image: debugfs -R "dump ..."). CACHE_DIR is
# the build's cache (default work/cache). Each file is checked against
# mods/retroarch-cores-shipped.lock; one that differs is left out, and the
# script fails. --write writes that file from the archive first: only for an
# archive known to be a build of the present lock.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LOCK="$ROOT/mods/retroarch-cores.lock"
SHIPPED="$ROOT/mods/retroarch-cores-shipped.lock"
RA=data/data/com.retroarch.aarch64

write=0
[[ "${1:-}" == --write ]] && { write=1; shift; }
[[ $# -ge 1 && -f "$1" ]] || { sed -n '7p' "$0" >&2; exit 2; }
cache="$(realpath -m "${2:-$ROOT/work/cache}")/emulators/shipped"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$cache" "$tmp/tree"
zstd -q -dc "$1" | tar -xf - --no-same-owner -C "$tmp/tree" --wildcards "$RA/cores/*" "$RA/info/*" "./$RA/cores/*" "./$RA/info/*" 2>"$tmp/err" ||
  [[ -d "$tmp/tree/$RA/cores" ]] || { cat "$tmp/err" >&2; exit 1; }

# The file a line of the lock unpacks to. info.zip's files become one tar, the
# same bytes every time.
unpacked() {
  case "$1" in
    info.zip)
      tar -C "$tmp/tree/$RA/info" --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner \
        --mode=u=rwX,go=rX --format=ustar -cf "$tmp/info.tar" .
      echo "$tmp/info.tar" ;;
    *) echo "$tmp/tree/$RA/cores/${1%.zip}" ;;
  esac
}

mapfile -t rows < <(awk '!/^#/ && $3 != "" && $1 != "PPSSPP.zip" { print $1, $2 }' "$LOCK")
if ((write)); then
  {
    echo "# The RetroArch cores of retroarch-cores.lock as a Thimsy image shipped them:"
    echo "# file, the locked zip's sha256, the unpacked file's sha256 (info.zip: a tar of"
    echo "# its files). Written by scripts/shipped_cores.sh --write; don't edit."
    for row in "${rows[@]}"; do
      read -r name zip <<<"$row"
      f="$(unpacked "$name")"
      echo "$name  $zip  $(sha256sum "$f" | cut -d' ' -f1)"
    done
  } >"$SHIPPED.partial"
  mv "$SHIPPED.partial" "$SHIPPED"
fi

bad=0
for row in "${rows[@]}"; do
  read -r name zip <<<"$row"
  sha="$(awk -v f="$name" -v z="$zip" '$1 == f && $2 == z { print $3 }' "$SHIPPED")"
  f="$(unpacked "$name")"
  if [[ -n "$sha" && -f "$f" ]] && echo "$sha  $f" | sha256sum -c --quiet 2>/dev/null; then
    cp "$f" "$cache/$sha"
  else
    echo "$name: the archive's copy isn't the one in $(basename "$SHIPPED")" >&2
    bad=1
  fi
done
((bad == 0)) && echo "${#rows[@]} files put in $cache"
exit "$bad"
