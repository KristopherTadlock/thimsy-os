#!/usr/bin/env bash
# The Rust compiler that Android's system image and the tests build rust/ with. Prints the folder with its programs
# (rustc, cargo, cargo-clippy, cargo-fmt), after downloading it if it is not there yet (about 210 MB, 925 MB on disk).
#
#   rust/toolchain.sh
#
# The Linux image has the same version from Buildroot's rust-bin, which linux/package/thimsy-nano-ffi checks. It is one
# version for both images, taken by hash and without rustup, so that the same source gives the same library anywhere.
# To change it, change Buildroot's first, then VERSION, DATE and the hashes here (xz_hash in
# https://static.rust-lang.org/dist/channel-rust-VERSION.toml), and rust-version in rust/Cargo.toml.
#
# THIMSY_RUST_DIR: where it is kept (default ~/.cache/thimsy/rust). Needs curl, xz and sha256sum, on x86-64 Linux.
set -euo pipefail

VERSION=1.97.1
DATE=2026-07-16
HOST=x86_64-unknown-linux-gnu
PARTS="
9819d0a32d56bd339585319c80260e332779f5541fd66838ab7e016d6c814819  rustc-$VERSION-$HOST
e1be5f5ff7f7f80ca506fb65770b759edbdc6d303781ed71c5de8ec8a8394779  cargo-$VERSION-$HOST
3441df8fb54db985f8c8a3e8356b8874a3f92cc8cca8565cfe36f1dc15935e72  clippy-$VERSION-$HOST
907fe97d6afbde1eca1b34c992c76e1406d422e2e6f137813d382acec7eb4d14  rustfmt-$VERSION-$HOST
1c1e704ae80126b7de34f72ea2825f7fd01736dec20732faed47374b95282fba  rust-std-$VERSION-$HOST
d664a49fb80d125d68f779112aa97d2a3f5def5f807a35540aa77fce0b350c4f  rust-std-$VERSION-aarch64-linux-android
46aed8e63186350004d8ec6afca798811e6530b514352e5a8a26f3dc4939b3be  rust-std-$VERSION-aarch64-unknown-linux-gnu
"

[[ "$(uname -s)-$(uname -m)" == Linux-x86_64 ]] || { echo "rust/toolchain.sh: only for x86-64 Linux" >&2; exit 1; }
dir="${THIMSY_RUST_DIR:-$HOME/.cache/thimsy/rust}"
# The folder is named after the parts too: with another one added, an older download is not taken for it.
dest="$dir/$VERSION-$(printf '%s' "$PARTS" | sha256sum | cut -c1-8)"
if [[ ! -x "$dest/bin/cargo" ]]; then
  mkdir -p "$dir"
  tmp="$(mktemp -d "$dir/.partial.XXXXXX")"
  trap 'rm -rf "$tmp"' EXIT
  echo "rust/toolchain.sh: downloading Rust $VERSION into $dest" >&2
  while read -r sum name; do
    [[ -n "$name" ]] || continue
    curl -fsSL --retry 3 -o "$tmp/$name.tar.xz" "https://static.rust-lang.org/dist/$DATE/$name.tar.xz"
    echo "$sum  $tmp/$name.tar.xz" | sha256sum -c --quiet - >&2
    tar -xJf "$tmp/$name.tar.xz" -C "$tmp"
    "$tmp/$name/install.sh" --prefix="$tmp/rust" --disable-ldconfig --without=rust-docs >/dev/null
    rm -rf "${tmp:?}/$name" "$tmp/$name.tar.xz"
  done <<<"$PARTS"
  # Another run may have put it there meanwhile: the same files, so that one stays.
  mv -T "$tmp/rust" "$dest" 2>/dev/null || [[ -x "$dest/bin/cargo" ]]
fi
printf '%s\n' "$dest/bin"
