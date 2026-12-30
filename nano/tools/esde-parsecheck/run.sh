#!/bin/bash
# Host-side ES-DE theme parse-matrix validator.
#
# Compiles the device's GL-free parser (NanoEsdeTheme.cpp and Nano's Rust) into a
# tiny host binary and loads every theme in a directory across its FULL declared
# matrix (variant x colorScheme x aspectRatio, plus every fontSize), reporting any
# load that comes back invalid. Catches parse regressions across the whole
# permutation space with no device and no Soong build.
#
# Usage:  ./run.sh [themes_dir]        (default: /work/esde_ref_themes)
set -e
here="$(cd "$(dirname "$0")" && pwd)"
nano="$(cd "$here/../.." && pwd)"                 # frameworks/base/cmds/gammaos-nano
tmp="$(mktemp -d)"
out="$tmp/parsecheck"
# In Thimsy's own tree the library is built here; Android's has it from before its build.
rust="$nano/prebuilt/libnano_ffi_host.a"
if [ -f "$nano/../rust/build.sh" ]; then
    bash "$nano/../rust/build.sh" x86_64-unknown-linux-gnu "$tmp" libnano_ffi_host.a
    rust="$tmp/libnano_ffi_host.a"
fi
g++ -std=c++17 -O2 -I"$here" -I"$nano" \
    "$here/main.cpp" "$nano/NanoEsdeTheme.cpp" "$rust" -Wl,--gc-sections -o "$out"
"$out" "${1:-/work/esde_ref_themes}"
