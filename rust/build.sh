#!/usr/bin/env bash
# Builds what rust/ has for the images: libraries that C++ links, and programs.
#
#   rust/build.sh TARGET OUT_DIR FILE...      writes OUT_DIR/FILE for each
#
# TARGET: aarch64-linux-android (scripts/aosp/system.sh, before Android's own build), aarch64-unknown-linux-gnu or
# x86_64-unknown-linux-gnu (the tests; the image's are Buildroot's, linux/package/thimsy-rust). FILE:
#   libnano_ffi.a      all of Nano's Rust. For Linux libthimsy's code is in it too: a program has one Rust library
#   libthimsy_ffi.a    libthimsy's code, for the other programs in C++
#   thimsy-prop, thimsy-readfile, thimsy-readahead     the image's small tools (crates/thimsy-tools)
#   thimsy-charge, thimsy-stage, thimsy-swap, thimsy-update     programs with a crate of their own
#   thimsy-btagent, thimsy-sharefs     others, which link libdbus, and libcurl and libfuse3: only for the computer
#                      itself, with their -dev files
#   thimsy-start       another, static: /init of the start system, which has no C library
# Cargo's own files go to OUT_DIR/target, or to THIMSY_RUST_TARGET_DIR where several share them, so nothing is written
# in the checkout. An unchanged file keeps its time, so that what links it is not linked again.
set -euo pipefail

[[ $# -ge 3 ]] || { sed -n '4p' "$0" >&2; exit 2; }
target="$1"
mkdir -p "$2"
out="$(cd "$2" && pwd)"
shift 2
here="$(cd "$(dirname "$0")" && pwd)"
bin="$(bash "$here/toolchain.sh")"
# Nothing of the caller's reaches the compiler: another RUSTFLAGS would be another library. Nor make's job server, whose
# descriptors a recipe without a "+" does not have.
unset MAKEFLAGS MFLAGS RUSTFLAGS CARGO_ENCODED_RUSTFLAGS CARGO_BUILD_RUSTFLAGS CARGO_BUILD_TARGET RUSTC RUSTC_WRAPPER RUSTC_WORKSPACE_WRAPPER
export PATH="$bin:$PATH" CARGO_TARGET_DIR="${THIMSY_RUST_TARGET_DIR:-$out/target}"
export CARGO_HOME="$CARGO_TARGET_DIR/cargo-home"

# of FILE: its package, and the name Cargo gives it.
of() {
  case "$1:$target" in
    libnano_ffi.a:*-android) echo nano-ffi libnano_ffi.a ;;
    libnano_ffi.a:*) echo nano-ffi-linux libnano_ffi_linux.a ;;
    libthimsy_ffi.a:*-linux-gnu) echo thimsy-ffi libthimsy_ffi.a ;;
    thimsy-prop:*-linux-gnu | thimsy-readfile:*-linux-gnu | thimsy-readahead:*-linux-gnu) echo "thimsy-tools $1" ;;
    thimsy-btagent:*-linux-gnu | thimsy-charge:*-linux-gnu | thimsy-sharefs:*-linux-gnu | thimsy-stage:*-linux-gnu | \
      thimsy-start:*-linux-gnu | thimsy-swap:*-linux-gnu | thimsy-update:*-linux-gnu) echo "$1 $1" ;;
    *) echo "rust/build.sh: no $1 for $target" >&2; return 1 ;;
  esac
}
packages=()
static=()
for file; do
  about="$(of "$file")"
  if [[ "$file" == thimsy-start ]]; then static+=("$file"); else packages+=(--package "${about% *}"); fi
done
# --remap-path-prefix: a file is the same wherever the checkout is.
export RUSTFLAGS="--remap-path-prefix=$here=/rust"
cd "$here"
flags=(--quiet --offline --locked --release --target "$target")
[[ ${#packages[@]} -eq 0 ]] || cargo build "${flags[@]}" "${packages[@]}"
# As linux/package/thimsy-rust does it.
[[ ${#static[@]} -eq 0 ]] || cargo rustc "${flags[@]}" --package thimsy-start -- -C target-feature=+crt-static -C relocation-model=static
for file; do
  about="$(of "$file")"
  built="$CARGO_TARGET_DIR/$target/release/${about#* }"
  # In one step: another make may be linking the one that is there.
  cmp -s "$built" "$out/$file" || { cp "$built" "$out/$file.$$" && mv -f "$out/$file.$$" "$out/$file"; }
done
