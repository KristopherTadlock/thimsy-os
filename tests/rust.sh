#!/usr/bin/env bash
# tests/run.sh rust: everything about rust/ (rust/README.md), with the compiler of rust/toolchain.sh.
#   its format and clippy's findings, which are errors; its own tests;
#   nano/NanoFfi.h against the library: a C++ program that calls every function the header declares, and the
#   library exports those and no other of its own;
#   the library for each image, compiled (nothing here can link or run Android's): Android's unless
#   THIMSY_IMAGE=linux, the Linux image's unless THIMSY_IMAGE=android.
# Builds under ~/.cache/thimsy/rust-<key>, a folder for each checkout as in tests/run.sh cxx. A step that fails
# does not hold the next ones back.
set -euo pipefail
cd "$(dirname "$0")/.."
image="${THIMSY_IMAGE:-both}"
out="$HOME/.cache/thimsy/rust-$(printf '%s' "$PWD" | cksum | cut -d' ' -f1)"
mkdir -p "$out"
bin="$(bash rust/toolchain.sh)"
export PATH="$bin:$PATH" CARGO_TARGET_DIR="$out/target" CARGO_HOME="$out/cargo-home" CARGO_TERM_COLOR=never

failed=""
step() {   # step NAME COMMAND...
  local name="$1"
  shift
  echo "=== $name"
  "$@" || failed="$failed
  $name"
}
cargo_in() { (cd rust && cargo "$@"); }

# The header's functions called from C++, compiled as Nano's own unit tests are.
abi() {
  bash rust/nano-ffi.sh x86_64-unknown-linux-gnu "$out/host" &&
    g++ -std=gnu++17 -Wall -Wextra -Werror -I nano rust/crates/nano-ffi/tests/abi.cpp "$out/host/libnano_ffi.a" -o "$out/abi" &&
    "$out/abi"
}
# exports LIBRARY: its own functions are the header's.
exports() {
  local declared exported
  declared="$(sed -nE 's/^extern "C" .*\b(nano_ffi_\w+)\(.*/\1/p' nano/NanoFfi.h | sort -u)"
  exported="$(nm --defined-only --extern-only "$1" 2>/dev/null | awk '$2 == "T" && $3 ~ /^nano_/ { print $3 }' | sort -u)"
  [ -n "$exported" ] && [ "$declared" = "$exported" ] || {
    echo "nano/NanoFfi.h declares: $declared" >&2
    echo "$1 exports: $exported" >&2
    return 1
  }
}
# for_image TARGET: the image's library, for 64-bit Arm.
for_image() {
  bash rust/nano-ffi.sh "$1" "$out/$1" && exports "$out/$1/libnano_ffi.a" &&
    [ "$(readelf -h "$out/$1/libnano_ffi.a" 2>/dev/null | awk '$1 == "Machine:" { print $2 }' | sort -u)" = AArch64 ]
}

step "format" cargo_in fmt --all --check
step "clippy" cargo_in clippy --offline --locked --workspace --all-targets --quiet -- -D warnings
step "tests" cargo_in test --offline --locked --workspace --quiet
step "NanoFfi.h, called from C++" abi
step "NanoFfi.h, the library's functions" exports "$out/host/libnano_ffi.a"
[ "$image" = linux ] || step "Android's library" for_image aarch64-linux-android
[ "$image" = android ] || step "the Linux image's library" for_image aarch64-unknown-linux-gnu

if [ -n "$failed" ]; then
  echo "tests/run.sh rust: FAILED:$failed" >&2
  exit 1
fi
echo "tests/run.sh rust: every step passed"
