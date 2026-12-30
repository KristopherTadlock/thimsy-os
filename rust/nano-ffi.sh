#!/usr/bin/env bash
# Builds libnano_ffi.a, the static library with all of Nano's Rust (crates/nano-ffi), which Nano's C++ links.
#
#   rust/nano-ffi.sh TARGET OUT_DIR      writes OUT_DIR/libnano_ffi.a
#
# TARGET and OUT_DIR as for rust/build.sh, which does it.
set -euo pipefail

[[ $# == 2 ]] || { sed -n '4p' "$0" >&2; exit 2; }
exec bash "$(dirname "$0")/build.sh" "$1" "$2" libnano_ffi.a
