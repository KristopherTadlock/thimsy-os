#!/usr/bin/env bash
# Builds what rust/ has for the images: libraries that C++ links, and programs.
#
#   rust/build.sh TARGET OUT_DIR FILE...      writes OUT_DIR/FILE for each
#
# TARGET: aarch64-linux-android (scripts/aosp/system.sh, before Android's own build), aarch64-unknown-linux-gnu or
# x86_64-unknown-linux-gnu (the tests; the image's are Buildroot's, linux/package/thimsy-rust). FILE:
#   libnano_ffi.a      all of Nano's Rust. For Linux libthimsy's code is in it too: a program has one Rust library
#   libnano_ffi_host.a the same without libthimsy's, for the tools and tests that a PC runs of Android's build
#   libthimsy_ffi.a    libthimsy's code, for the other programs in C++
#   thimsy-prop, thimsy-readfile, thimsy-readahead     the image's small tools (crates/thimsy-tools)
#   thimsy-charge, thimsy-stage, thimsy-swap, thimsy-update     programs with a crate of their own
#   thimsy-session     another, with a profile of its own too (Cargo.toml says why)
#   thimsy-program     the session's crate has it as well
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

# of FILE: its package, the name Cargo gives it, and its profile when that is not release.
of() {
  case "$1:$target" in
    thimsy-session:*-linux-gnu | thimsy-program:*-linux-gnu) echo "thimsy-session $1 session" ;;
    libnano_ffi.a:*-android | libnano_ffi_host.a:x86_64-unknown-linux-gnu) echo nano-ffi libnano_ffi.a ;;
    libnano_ffi.a:*) echo nano-ffi-linux libnano_ffi_linux.a ;;
    libthimsy_ffi.a:*-linux-gnu) echo thimsy-ffi libthimsy_ffi.a ;;
    thimsy-prop:*-linux-gnu | thimsy-readfile:*-linux-gnu | thimsy-readahead:*-linux-gnu) echo "thimsy-tools $1" ;;
    thimsy-btagent:*-linux-gnu | thimsy-charge:*-linux-gnu | thimsy-sharefs:*-linux-gnu | thimsy-stage:*-linux-gnu | \
      thimsy-start:*-linux-gnu | thimsy-swap:*-linux-gnu | thimsy-update:*-linux-gnu) echo "$1 $1" ;;
    *) echo "rust/build.sh: no $1 for $target" >&2; return 1 ;;
  esac
}
release=() session=() static=()
for file; do
  about="$(of "$file")"
  read -r package _ profile <<<"$about"
  case "$file:$profile" in
    thimsy-start:*) static+=("$file") ;;
    *:session) session+=(--package "$package") ;;
    *) release+=(--package "$package") ;;
  esac
done
# --remap-path-prefix: a file is the same wherever the checkout is.
export RUSTFLAGS="--remap-path-prefix=$here=/rust"
cd "$here"
flags=(--quiet --offline --locked --target "$target")
[[ ${#release[@]} -eq 0 ]] || cargo build "${flags[@]}" --release "${release[@]}"
[[ ${#session[@]} -eq 0 ]] || cargo build "${flags[@]}" --profile session "${session[@]}"
# As linux/package/thimsy-rust does it.
[[ ${#static[@]} -eq 0 ]] || cargo rustc "${flags[@]}" --release --package thimsy-start -- -C target-feature=+crt-static -C relocation-model=static
for file; do
  read -r _ name profile <<<"$(of "$file")"
  built="$CARGO_TARGET_DIR/$target/${profile:-release}/$name"
  # In one step: another make may be linking the one that is there.
  cmp -s "$built" "$out/$file" || { cp "$built" "$out/$file.$$" && mv -f "$out/$file.$$" "$out/$file"; }
done
