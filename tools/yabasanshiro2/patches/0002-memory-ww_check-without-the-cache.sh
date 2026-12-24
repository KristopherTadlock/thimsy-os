#!/usr/bin/env bash
# Edit of the source tree (argument 1). yabause/src/memory.c calls ww_check() (a
# debug watch for one Bio Hazard flag, off unless YABA_DMAC_DEBUG is set) in the
# build without SH-2 cache emulation (the Android build: YAB_WANT_SH2_CACHE is
# off), but defines it only inside "#if CACHE_ENABLE": clang 16 and newer (the
# NDK's) refuse the undeclared function. In that build it gets an empty
# definition: no debug watch, no cost on the memory write path.
set -euo pipefail
exec python3 -I - "$1/yabause/src/memory.c" <<'PY'
import sys
path = sys.argv[1]
data = open(path, "rb").read()
marker = b"#if CACHE_ENABLE\r\nvoid FASTCALL MappedMemoryWriteByte(u32 addr, u8 val, u32 * cycle){\r\n\tcache_memory_write_b("
assert data.count(marker) == 1, "memory.c is not the expected source"
stub = (b"#if !CACHE_ENABLE\r\n"
        b"/* Thimsy: the debug watch below exists only with the SH-2 cache. */\r\n"
        b"static void ww_check(u32 addr, u32 val, int size) { (void)addr; (void)val; (void)size; }\r\n"
        b"#endif\r\n")
open(path, "wb").write(data.replace(marker, stub + marker))
PY
