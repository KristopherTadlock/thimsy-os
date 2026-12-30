#!/usr/bin/env bash
# tests/run.sh rust: everything about rust/ (rust/README.md), with the compiler of rust/toolchain.sh.
#   its format and clippy's findings, which are errors, for the PC and for 64-bit Arm; its own tests;
#   nano/NanoFfi.h against the library: a C++ program that calls every function the header declares, and the
#   library exports those and no other of its own; libthimsy/src/ffi.h's names likewise (libthimsy's own suite,
#   tests/run.sh cxx, calls them);
#   the libraries for each image, compiled (nothing here can link or run Android's): Android's unless
#   THIMSY_IMAGE=linux, the Linux image's unless THIMSY_IMAGE=android, which leaves out every crate that only the
#   Linux image has;
#   thimsy-start, which has to be static.
# Builds under ~/.cache/thimsy/rust-<key>, a folder for each checkout as in tests/run.sh cxx. A step that fails
# does not hold the next ones back.
set -euo pipefail
cd "$(dirname "$0")/.."
image="${THIMSY_IMAGE:-both}"
out="$HOME/.cache/thimsy/rust-$(printf '%s' "$PWD" | cksum | cut -d' ' -f1)"
mkdir -p "$out"
bin="$(bash rust/toolchain.sh)"
export PATH="$bin:$PATH" CARGO_TARGET_DIR="$out/target" CARGO_HOME="$out/cargo-home" CARGO_TERM_COLOR=never
export THIMSY_RUST_TARGET_DIR="$out/target"
crates=(--workspace)
formatted=(--all)
if [ "$image" = android ]; then
  crates=(--package nano-ffi)
  formatted=(--package nano-ffi)
fi

failed=""
step() {   # step NAME COMMAND...
  local name="$1"
  shift
  echo "=== $name"
  "$@" || failed="$failed
  $name"
}
cargo_in() { (cd rust && cargo "$@"); }

# Nano's library for the PC: as the Linux image has it, or Nano's own code alone.
pc_library() {
  if [ "$image" = android ]; then
    mkdir -p "$out/host" &&
      cargo_in build --offline --locked --release --quiet --package nano-ffi &&
      cp "$out/target/release/libnano_ffi.a" "$out/host/"
  else
    bash rust/build.sh x86_64-unknown-linux-gnu "$out/host" libnano_ffi.a
  fi
}
# The header's functions called from C++, compiled as Nano's own unit tests are.
abi() {
  pc_library &&
    g++ -std=gnu++17 -Wall -Wextra -Werror -I nano rust/crates/nano-ffi/tests/abi.cpp "$out/host/libnano_ffi.a" -o "$out/abi" &&
    "$out/abi"
}
# exports HEADER PREFIX LIBRARY: the library's own functions with that prefix are the header's.
exports() {
  local declared exported
  declared="$(grep -oE "\\b$2_\\w+\\(" "$1" | tr -d '(' | sort -u)"
  exported="$(nm --defined-only --extern-only "$3" 2>/dev/null | awk -v p="^$2_" '$2 == "T" && $3 ~ p { print $3 }' | sort -u)"
  [ -n "$exported" ] && [ "$declared" = "$exported" ] || {
    echo "$1 declares: $declared" >&2
    echo "$3 exports: $exported" >&2
    return 1
  }
}
# /init of the start system, where there is no C library: static.
start_program() {
  bash rust/build.sh x86_64-unknown-linux-gnu "$out/host" thimsy-start || return 1
  ! readelf --program-headers --dynamic "$out/host/thimsy-start" | grep -E 'INTERP|NEEDED' ||
    { echo "thimsy-start is not static" >&2; return 1; }
}
for_arm() { [ "$(readelf -h "$1" 2>/dev/null | awk '$1 == "Machine:" { print $2 }' | sort -u)" = AArch64 ]; }
android_library() {
  bash rust/nano-ffi.sh aarch64-linux-android "$out/android" &&
    exports nano/NanoFfi.h nano_ffi "$out/android/libnano_ffi.a" && for_arm "$out/android/libnano_ffi.a"
}
# The programs' own link needs a C compiler for Arm, which Buildroot has: here clippy alone reads them for it.
linux_libraries() {
  bash rust/build.sh aarch64-unknown-linux-gnu "$out/linux" libnano_ffi.a libthimsy_ffi.a &&
    exports nano/NanoFfi.h nano_ffi "$out/linux/libnano_ffi.a" && for_arm "$out/linux/libnano_ffi.a" &&
    exports libthimsy/src/ffi.h thimsy "$out/linux/libnano_ffi.a" &&
    exports libthimsy/src/ffi.h thimsy "$out/linux/libthimsy_ffi.a" && for_arm "$out/linux/libthimsy_ffi.a"
}

step "format" cargo_in fmt "${formatted[@]}" --check
step "clippy" cargo_in clippy --offline --locked "${crates[@]}" --all-targets --quiet -- -D warnings
[ "$image" = android ] || step "clippy, for Arm" \
  cargo_in clippy --offline --locked --workspace --all-targets --quiet --target aarch64-unknown-linux-gnu -- -D warnings
step "tests" cargo_in test --offline --locked "${crates[@]}" --quiet
step "NanoFfi.h, called from C++" abi
step "NanoFfi.h, the library's functions" exports nano/NanoFfi.h nano_ffi "$out/host/libnano_ffi.a"
[ "$image" = linux ] || step "Android's library" android_library
[ "$image" = android ] || step "the Linux image's libraries" linux_libraries
[ "$image" = android ] || step "the start system's program" start_program

if [ -n "$failed" ]; then
  echo "tests/run.sh rust: FAILED:$failed" >&2
  exit 1
fi
echo "tests/run.sh rust: every step passed"
