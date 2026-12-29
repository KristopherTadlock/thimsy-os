#!/usr/bin/env bash
# Builds libnano_ffi.a, the static library with all of Nano's Rust (crates/nano-ffi), which Nano's C++ links.
#
#   rust/nano-ffi.sh TARGET OUT_DIR      writes OUT_DIR/libnano_ffi.a
#
# TARGET: aarch64-linux-android (scripts/aosp/system.sh, before Android's own build), aarch64-unknown-linux-gnu or
# x86_64-unknown-linux-gnu (the tests; the image's is Buildroot's, linux/package/thimsy-nano-ffi). OUT_DIR also gets
# Cargo's own files (target/), so nothing is written in the checkout. An unchanged library keeps its time, so that
# what links it is not linked again.
set -euo pipefail

[[ $# == 2 ]] || { sed -n '4p' "$0" >&2; exit 2; }
target="$1"
mkdir -p "$2"
out="$(cd "$2" && pwd)"
here="$(cd "$(dirname "$0")" && pwd)"
bin="$(bash "$here/toolchain.sh")"
# Nothing of the caller's reaches the compiler: another RUSTFLAGS would be another library.
unset RUSTFLAGS CARGO_ENCODED_RUSTFLAGS CARGO_BUILD_RUSTFLAGS CARGO_BUILD_TARGET RUSTC RUSTC_WRAPPER RUSTC_WORKSPACE_WRAPPER
export PATH="$bin:$PATH" CARGO_TARGET_DIR="$out/target" CARGO_HOME="$out/cargo-home"
# --remap-path-prefix: the library is the same wherever the checkout is.
(cd "$here" && RUSTFLAGS="--remap-path-prefix=$here=/rust" \
  cargo build --quiet --offline --locked --release --package nano-ffi --target "$target")
built="$out/target/$target/release/libnano_ffi.a"
cmp -s "$built" "$out/libnano_ffi.a" || cp "$built" "$out/libnano_ffi.a"
