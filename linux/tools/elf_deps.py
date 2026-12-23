#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Checks a prebuilt program tree against the image it goes into (CU-JOEY64-LINUX-8).

Usage:
  elf_deps.py --tree DIR --target DIR [--libc PATH] [-q]

A tree Buildroot did not build (package joey64: the fork's release tarball, with its JRE, Skia/Skiko and
its mupen64plus core) can need what the image lacks, and nothing at build time would say so: the program
then fails at its first start on the device. For every ELF file under --tree this reads its dynamic
section and fails when
- a DT_NEEDED library is neither a file in the tree nor in the target's library folders (lib, usr/lib,
  lib64, usr/lib64), the rule of the fork's own check-linux-deps.py;
- a GLIBC_x.y symbol version it needs (DT_VERNEED) is newer than the newest the target's C library
  defines (DT_VERDEF of --libc, default <target>/lib/libc.so.6): a tarball built against a newer glibc
  than the image's;
- a GLIBCXX_x.y or CXXABI_x.y version it needs is newer than the newest any libstdc++.so.6 in the tree
  or the target defines: a tarball built with a newer GCC than the image's.
The instruction set (the armv8-a baseline every Thimsy tier runs, RK3566 included) cannot be read off an
ELF's headers; the recipe states it as a requirement of the tarball.

Exit status: 0 every file passes, 1 a missing library or a too-new version (each named), 2 usage or an
unreadable C library.
Standard library only; Python 3.8 and later.
"""
from __future__ import annotations

import argparse
import os
import struct
import sys
from typing import Dict, List, Optional, Tuple

DT_NULL, DT_NEEDED, DT_STRTAB = 0, 1, 5
DT_VERDEF, DT_VERDEFNUM = 0x6FFFFFFC, 0x6FFFFFFD
DT_VERNEED, DT_VERNEEDNUM = 0x6FFFFFFE, 0x6FFFFFFF
LIB_DIRS = ("lib", "usr/lib", "lib64", "usr/lib64")
CXX_LIB = "libstdc++.so.6"
CXX_PREFIXES = ("GLIBCXX_", "CXXABI_")


class Elf:
    """One ELF file's dynamic facts: needed libraries, version needs and version definitions."""

    def __init__(self) -> None:
        self.needed: List[str] = []
        self.version_needs: List[Tuple[str, str]] = []   # (library, version name)
        self.version_defs: List[str] = []


def _read(path: str) -> Optional[bytes]:
    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError:
        return None


def parse(path: str) -> Optional[Elf]:
    """The dynamic facts of an ELF file; None for anything that is not one (or has no dynamic section).
    ValueError for one that is cut short."""
    data = _read(path)
    if data is None or len(data) < 52 or data[:4] != b"\x7fELF" or data[4] not in (1, 2) or data[5] not in (1, 2):
        return None
    is64 = data[4] == 2
    e = "<" if data[5] == 1 else ">"
    try:
        if is64:
            phoff, = struct.unpack_from(e + "Q", data, 0x20)
            phentsize, phnum = struct.unpack_from(e + "HH", data, 0x36)
            ph_fmt, dyn_fmt = e + "IIQQQQQQ", e + "qQ"
        else:
            phoff, = struct.unpack_from(e + "I", data, 0x1C)
            phentsize, phnum = struct.unpack_from(e + "HH", data, 0x2A)
            ph_fmt, dyn_fmt = e + "IIIIIIII", e + "iI"
        if phnum == 0 or phnum > 512 or phentsize < struct.calcsize(ph_fmt):
            return None
        loads, dynamic = [], None
        for i in range(phnum):
            v = struct.unpack_from(ph_fmt, data, phoff + i * phentsize)
            if is64:
                p_type, p_offset, p_vaddr, p_filesz = v[0], v[2], v[3], v[5]
            else:
                p_type, p_offset, p_vaddr, p_filesz = v[0], v[1], v[2], v[4]
            if p_type == 1:
                loads.append((p_vaddr, p_offset, p_filesz))
            elif p_type == 2:
                dynamic = (p_offset, p_filesz)
        if dynamic is None:
            return None

        def offset(vaddr: int) -> Optional[int]:
            for start, off, size in loads:
                if start <= vaddr < start + size:
                    return vaddr - start + off
            return None

        entries: Dict[int, List[int]] = {}
        size = struct.calcsize(dyn_fmt)
        for i in range(dynamic[1] // size):
            tag, val = struct.unpack_from(dyn_fmt, data, dynamic[0] + i * size)
            if tag == DT_NULL:
                break
            entries.setdefault(tag, []).append(val)
        strtab = offset(entries.get(DT_STRTAB, [None])[0]) if DT_STRTAB in entries else None
        if strtab is None:
            return None

        def string(n: int) -> str:
            end = data.find(b"\0", strtab + n)
            return data[strtab + n:end if end >= 0 else len(data)].decode("utf-8", "replace")

        out = Elf()
        out.needed = [string(n) for n in entries.get(DT_NEEDED, [])]
        if DT_VERNEED in entries:
            at = offset(entries[DT_VERNEED][0])
            count = entries.get(DT_VERNEEDNUM, [0])[0]
            for _ in range(count if at is not None else 0):
                _ver, cnt, file_, aux, nxt = struct.unpack_from(e + "HHIII", data, at)
                lib = string(file_)
                a = at + aux
                for _ in range(cnt):
                    _hash, _flags, _other, name, anext = struct.unpack_from(e + "IHHII", data, a)
                    out.version_needs.append((lib, string(name)))
                    if anext == 0:
                        break
                    a += anext
                if nxt == 0:
                    break
                at += nxt
        if DT_VERDEF in entries:
            at = offset(entries[DT_VERDEF][0])
            count = entries.get(DT_VERDEFNUM, [0])[0]
            for _ in range(count if at is not None else 0):
                _ver, _flags, _ndx, cnt, _hash, aux, nxt = struct.unpack_from(e + "HHHHIII", data, at)
                if cnt:
                    name, = struct.unpack_from(e + "I", data, at + aux)
                    out.version_defs.append(string(name))
                if nxt == 0:
                    break
                at += nxt
        return out
    except struct.error:
        raise ValueError("%s is cut short" % path)


def glibc_version(name: str, prefix: str = "GLIBC_") -> Optional[Tuple[int, ...]]:
    """(2, 34) for "GLIBC_2.34"; None for any other version name (GLIBC_PRIVATE, GCC_3.0)."""
    if not name.startswith(prefix):
        return None
    parts = name[len(prefix):].split(".")
    if not parts or not all(p.isdigit() for p in parts):
        return None
    return tuple(int(p) for p in parts)


def newest_glibc(libc: str) -> Optional[Tuple[int, ...]]:
    """The newest GLIBC_x.y version the C library at LIBC defines; None when it defines none."""
    elf = parse(libc)
    if elf is None:
        return None
    found = [v for v in (glibc_version(n) for n in elf.version_defs) if v is not None]
    return max(found) if found else None


def newest_cxx(libs: List[str]) -> Dict[str, Tuple[int, ...]]:
    """The newest version of each of CXX_PREFIXES that the libstdc++ files LIBS define."""
    newest: Dict[str, Tuple[int, ...]] = {}
    for path in libs:
        elf = parse(path)
        for name in elf.version_defs if elf else ():
            for prefix in CXX_PREFIXES:
                v = glibc_version(name, prefix)
                if v is not None:
                    newest[prefix] = max(v, newest.get(prefix, v))
    return newest


def _inside(path: str, top: str) -> bool:
    """PATH, links resolved, is TOP or under it (a target's absolute link would name the build host's file)."""
    real, root = os.path.realpath(path), os.path.realpath(top)
    return real == root or real.startswith(root.rstrip(os.sep) + os.sep)


def check(tree: str, target: str, libc: Optional[str] = None) -> Tuple[List[str], int]:
    """(problems, files checked) for every ELF file under TREE. Raises ValueError for an unreadable libc."""
    libc = libc or os.path.join(target, "lib", "libc.so.6")
    if not _inside(libc, target):
        raise ValueError("%s leads out of the target" % libc)
    newest = newest_glibc(libc)
    if newest is None:
        raise ValueError("%s defines no GLIBC_ version (not the target's C library?)" % libc)
    have = set()
    cxx_libs = []
    for top, _dirs, names in os.walk(tree):
        have.update(names)
        if CXX_LIB in names:
            cxx_libs.append(os.path.join(top, CXX_LIB))
    for d in LIB_DIRS:
        p = os.path.join(target, d)
        if os.path.isdir(p) and _inside(p, target):
            have.update(os.listdir(p))
            if os.path.isfile(os.path.join(p, CXX_LIB)) and _inside(os.path.join(p, CXX_LIB), target):
                cxx_libs.append(os.path.join(p, CXX_LIB))
    cxx = newest_cxx(cxx_libs)
    problems: List[str] = []
    checked = 0
    for top, dirs, names in os.walk(tree):
        dirs.sort()
        for n in sorted(names):
            path = os.path.join(top, n)
            if os.path.islink(path) or not os.path.isfile(path):
                continue
            elf = parse(path)
            if elf is None:
                continue
            checked += 1
            rel = os.path.relpath(path, tree).replace(os.sep, "/")
            for lib in elf.needed:
                if lib not in have:
                    problems.append("%s needs %s, which is neither in the tree nor in the target" % (rel, lib))
            for lib, ver in elf.version_needs:
                v = glibc_version(ver)
                if v is not None and v > newest:
                    problems.append("%s needs %s (from %s), newer than the target's C library (GLIBC_%s)"
                                    % (rel, ver, lib, ".".join(str(x) for x in newest)))
                for prefix, top_v in cxx.items():
                    v = glibc_version(ver, prefix)
                    if v is not None and v > top_v:
                        problems.append("%s needs %s (from %s), newer than the image's C++ library (%s%s)"
                                        % (rel, ver, lib, prefix, ".".join(str(x) for x in top_v)))
    return problems, checked


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n", 1)[0])
    ap.add_argument("--tree", required=True, help="the prebuilt tree (its install folder in the target)")
    ap.add_argument("--target", required=True, help="the target root it goes into")
    ap.add_argument("--libc", help="the target's C library (default <target>/lib/libc.so.6)")
    ap.add_argument("-q", action="store_true", help="say nothing when every file passes")
    args = ap.parse_args(argv)
    if not os.path.isdir(args.tree) or not os.path.isdir(args.target):
        print("elf_deps: --tree and --target must be folders", file=sys.stderr)
        return 2
    try:
        problems, checked = check(args.tree, args.target, args.libc)
    except ValueError as err:
        print("elf_deps: %s" % err, file=sys.stderr)
        return 2
    for p in problems:
        print("elf_deps: %s" % p, file=sys.stderr)
    if problems:
        return 1
    if not args.q:
        print("elf_deps: %d ELF files checked" % checked)
    return 0


if __name__ == "__main__":
    sys.exit(main())
