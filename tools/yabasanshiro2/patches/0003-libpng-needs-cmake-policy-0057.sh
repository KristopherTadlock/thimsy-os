#!/usr/bin/env bash
# Edit of the source tree (argument 1). yabause/CMake/Packages/external_libpng.cmake
# builds libpng 1.6.37 (hash-pinned), whose CMakeLists asks for CMake 3.0: with the
# NDK's toolchain files (r23 and newer) its configure fails ("hwaddress" IN_LIST
# ANDROID_SANITIZE) unless policy CMP0057 is on. Passes that to the libpng build.
set -euo pipefail
exec python3 -I - "$1/yabause/CMake/Packages/external_libpng.cmake" <<'PY'
import sys
path = sys.argv[1]
data = open(path, "rb").read()
marker = b"        -DPNG_NO_STDIO:BOOL=OFF"
assert data.count(marker) == 1, "external_libpng.cmake is not the expected source"
eol = b"\r\n" if b"\r\n" in data else b"\n"
open(path, "wb").write(data.replace(marker, marker + eol + b"        -DCMAKE_POLICY_DEFAULT_CMP0057:STRING=NEW"))
PY
