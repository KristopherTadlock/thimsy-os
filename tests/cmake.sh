#!/usr/bin/env bash
# What of the Linux image CMake builds (Buildroot builds its programs so; the suites of tests/run.sh cxx use
# their Makefiles), for tests/run.sh image-linux and image-both and for host-tests.yml:
#   program   Nano's Linux program, with the image's switches but zip/7z
#   units     Nano's unit tests, optimised and against the system's GoogleTest: tests/run.sh cxx builds the same
#             programs without optimising, against the stand-in. The button map's layout test runs only here
#             (work/test-fonts, scripts/ci_fonts.sh).
#   projects  every CMake project of the image, configured as Buildroot does
#   all       the three
#
# Usage: tests/cmake.sh [program|units|projects|all]
# THIMSY_CXX_JOBS=<n>: n compilers at once (default 1, as in tests/run.sh). Needs the libraries of
# scripts/ci_host_libraries.sh, and work/nano-composed (tools/nano-tree/nano_tree.py). Builds under work/cmake/.
set -euo pipefail
cd "$(dirname "$0")/.."
what="${1:-all}"
jobs="${THIMSY_CXX_JOBS:-1}"

# The Rust libraries that Nano's Linux program and libthimsy's others link: the image has them from Buildroot's package
# thimsy-rust.
rust() { bash rust/build.sh x86_64-unknown-linux-gnu work/cmake/rust libnano_ffi.a libthimsy_ffi.a; }

program() {
  rust
  cmake -S nano -B work/cmake/nano -DCMAKE_BUILD_TYPE=RelWithDebInfo -DNANO_PLATFORM=linux \
    -DCMAKE_LIBRARY_PATH="$PWD/work/cmake/rust" \
    -DNANO_WITH_MEDIA=ON -DNANO_WITH_PDF=ON -DNANO_WITH_AIRPLANE=ON -DNANO_WITH_RESET_RADIOS=ON \
    -DNANO_REQUIRE_IMAGE_LIBS=ON -DNANO_BUILD_TESTS=OFF
  cmake --build work/cmake/nano -j"$jobs" -- -k
}

units() {
  rust
  cmake -S nano -B work/cmake/nano-units -DCMAKE_BUILD_TYPE=RelWithDebInfo -DNANO_PLATFORM=linux \
    -DCMAKE_LIBRARY_PATH="$PWD/work/cmake/rust" \
    -DNANO_WITH_MEDIA=ON -DNANO_WITH_PDF=ON -DNANO_WITH_AIRPLANE=ON -DNANO_WITH_RESET_RADIOS=ON \
    -DNANO_REQUIRE_IMAGE_LIBS=ON -DNANO_BUILD_TESTS=ON -DNANO_DATA="$PWD/work/nano-composed" \
    -DNANO_TEST_FONTS="$PWD/work/test-fonts"
  cmake --build work/cmake/nano-units -j"$jobs" --target nano_unit_tests -- -k
  ctest --test-dir work/cmake/nano-units --output-on-failure -j"$jobs"
}

# CMake only configures them (libthimsy apart, a few files): against an installed libthimsy, never the
# repository's folder, and Nano with exactly the image's options (tools/nano-tree/tests/test_nano_cmake.py
# holds the two lists together). libziparchive and the LZMA SDK are not in Ubuntu: a pkg-config file with
# their name stands in, which is enough to configure. Last, nano-headless and liba52, which the image never
# builds.
projects() {
  local stage="$PWD/work/cmake/stage" lib f d b
  rust
  mkdir -p "$stage/lib"
  cp work/cmake/rust/libnano_ffi.a work/cmake/rust/libthimsy_ffi.a "$stage/lib/"
  cmake -S libthimsy -B work/cmake/image/libthimsy -DCMAKE_PREFIX_PATH="$stage" -DCMAKE_INSTALL_PREFIX="$stage" -DTHIMSY_BUILD_TESTS=OFF
  cmake --build work/cmake/image/libthimsy -j"$jobs"
  cmake --install work/cmake/image/libthimsy
  mkdir -p "$stage/pkgconfig"
  for lib in ziparchive lzma-sdk; do
    printf 'Name: %s\nDescription: stand-in\nVersion: 0\nCflags: -I%s/include\n' "$lib" "$stage" \
      > "$stage/pkgconfig/$lib.pc"
  done
  export CMAKE_PREFIX_PATH="$stage" PKG_CONFIG_PATH="$stage/pkgconfig"
  installed() { grep -F "thimsy_DIR:PATH=$stage/" "$1/CMakeCache.txt"; }
  for f in linux/src/*/CMakeLists.txt; do
    d=$(dirname "$f"); b="work/cmake/image/$(basename "$d")"
    cmake -S "$d" -B "$b" -DTHIMSY_BUILD_TESTS=OFF -DTHIMSY_NANO_DIR="$PWD/nano"
    if grep -q 'find_package(thimsy ' "$f"; then installed "$b"; fi
  done
  cmake -S nano -B work/cmake/image/nano -DNANO_PLATFORM=linux -DNANO_WITH_AC3=OFF -DNANO_WITH_PDF=ON \
    -DNANO_WITH_ARCHIVE=ON -DNANO_WITH_MEDIA=ON -DNANO_WITH_AIRPLANE=ON -DNANO_WITH_RESET_RADIOS=ON \
    -DNANO_REQUIRE_IMAGE_LIBS=ON -DNANO_BUILD_TESTS=OFF -DNANO_BUILD_SCRAPE=ON
  installed work/cmake/image/nano
  cmake -S nano -B work/cmake/image/nano-host -DNANO_PLATFORM=host -DNANO_WITH_AC3=ON
}

case "$what" in
  program | units | projects) "$what" ;;
  all) program; units; projects ;;
  *) echo "usage: tests/cmake.sh [program|units|projects|all]" >&2; exit 2 ;;
esac
