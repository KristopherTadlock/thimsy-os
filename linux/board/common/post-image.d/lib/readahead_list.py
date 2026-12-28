#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""Makes a card's list of the files a start reads before Nano's menu (BOOT-1500, step 4).

Usage: readahead_list.py ROOT [SOURCE]

10-erofs.sh runs it on each card's assembled root, just before mkfs.erofs, so the list and the files are of one
image. It writes ROOT/usr/share/thimsy/readahead.list for thimsy-readahead (libthimsy/tools/thimsy-readahead.cpp,
which has the list's format) from readahead.src beside this file, which has the order and says what each of its
words means.

The parts are found in the files themselves, not measured: which pages a start really touches is only known
from a device. So a program Nano runs is listed whole, and a library it only links is listed by what the
dynamic linker reads: from the file's start to the end of its symbol and relocation tables, and the data it
writes to. (libicudata has 32 MB that no start needs.)

A line that finds nothing, a file that cannot be understood and a list over LIMIT are said on standard error and
left out. A card without the list, or with half of one, starts as well as before, only slower, so none of this
ends the build.

Exit status: 0 the list is written, 2 usage or a source file or root that cannot be read. Standard library only.
"""
from __future__ import annotations

import glob
import os
import re
import struct
import sys
from pathlib import Path
from typing import Dict, Iterator, List, Optional, Tuple

LIST = "usr/share/thimsy/readahead.list"
LIMIT = 64 << 20          # bytes in all, unpacked: what the page cache is asked to hold on a 1 GB device
PAGE = 4096
LINK_MAX = 2 << 20        # of one library's tables, and of its data
LIB_DIRS = ("usr/lib", "usr/lib64")
# The tables FreeType reads when it opens a font; the glyphs' own (glyf, CFF, CBDT, GSUB ...) are read later.
FONT_TABLES = {b"head", b"hhea", b"maxp", b"cmap", b"name", b"OS/2", b"post", b"hmtx", b"loca", b"vhea", b"CBLC"}
CFF_START = 64 << 10      # of a CFF font's one table: its header, names and dictionaries

DT_NEEDED, DT_PLTRELSZ, DT_HASH, DT_STRTAB, DT_SYMTAB, DT_RELA, DT_RELASZ, DT_STRSZ, DT_JMPREL = 1, 2, 4, 5, 6, 7, 8, 10, 23
DT_RELRSZ, DT_RELR = 35, 36

Parts = List[Tuple[int, int]]     # (offset, length)


class Elf:
    """A 64-bit little-endian ELF file's libraries, and the parts ld.so reads to load it."""

    def __init__(self, data: bytes) -> None:
        if data[:6] != b"\x7fELF\x02\x01":
            raise ValueError("not a 64-bit ELF file")
        phoff, = struct.unpack_from("<Q", data, 0x20)
        phentsize, phnum = struct.unpack_from("<HH", data, 0x36)
        loads: List[Tuple[int, int, int, int]] = []      # flags, offset, address, size in the file
        dynamic = None
        for i in range(phnum):
            kind, flags, offset, vaddr, _, filesz = struct.unpack_from("<IIQQQQ", data, phoff + i * phentsize)
            if kind == 1:
                loads.append((flags, offset, vaddr, filesz))
            elif kind == 2:
                dynamic = (offset, filesz)
        if dynamic is None:
            raise ValueError("no dynamic section")
        tags: Dict[int, List[int]] = {}
        for i in range(dynamic[1] // 16):
            tag, value = struct.unpack_from("<qQ", data, dynamic[0] + i * 16)
            if tag == 0:
                break
            tags.setdefault(tag, []).append(value)

        def place(tag: int) -> Optional[int]:
            for _, offset, vaddr, size in loads:
                if tag in tags and vaddr <= tags[tag][0] < vaddr + size:
                    return tags[tag][0] - vaddr + offset
            return None

        strings = place(DT_STRTAB)
        if strings is None:
            raise ValueError("no string table")
        self.needed = [data[strings + n:data.index(b"\0", strings + n)].decode() for n in tags.get(DT_NEEDED, [])]
        end = 0x40 + phentsize * phnum
        for table, size in ((DT_STRTAB, DT_STRSZ), (DT_RELA, DT_RELASZ), (DT_JMPREL, DT_PLTRELSZ),
                            (DT_RELR, DT_RELRSZ), (DT_SYMTAB, None)):
            at = place(table)
            if at is not None:
                end = max(end, at + (tags.get(size, [0])[0] if size else 0))
        self.link: Parts = [(0, min(end, LINK_MAX))]
        self.link += [(offset, min(size, LINK_MAX)) for flags, offset, _, size in loads if flags & 2 and size]


def font_parts(data: bytes) -> Parts:
    """What FreeType reads of a TrueType or OpenType font, or of a collection of them, when it opens it."""
    heads = [0]
    if data[:4] == b"ttcf":
        count, = struct.unpack_from(">I", data, 8)
        heads = list(struct.unpack_from(">%dI" % count, data, 12))
    parts: Parts = [(0, 12 + 4 * len(heads))]
    for head in heads:
        if data[head:head + 4] not in (b"\0\1\0\0", b"OTTO", b"true"):
            raise ValueError("not a font this knows")
        tables, = struct.unpack_from(">H", data, head + 4)
        parts.append((head, 12 + 16 * tables))
        for i in range(tables):
            tag, _, offset, length = struct.unpack_from(">4sIII", data, head + 12 + 16 * i)
            if tag in FONT_TABLES:
                parts.append((offset, length))
            elif tag == b"CFF ":
                parts.append((offset, min(length, CFF_START)))
    return parts


def pages(parts: Parts, size: int) -> Parts:
    """The parts in whole pages, in order, those that touch put together, none past the file's end."""
    out: Parts = []
    for offset, length in sorted(parts):
        start, end = offset // PAGE * PAGE, min(-(-(offset + length) // PAGE) * PAGE, size)
        if out and start <= sum(out[-1]):
            out[-1] = (out[-1][0], max(end, sum(out[-1])) - out[-1][0])
        elif end > start:
            out.append((start, end - start))
    return out


class ListMaker:
    def __init__(self, root: Path) -> None:
        self.root = root
        self.lines: List[str] = []
        self.listed: Dict[str, Parts] = {}   # path below the root -> what of it is listed
        self.bytes = 0
        self.said: List[str] = []

    def say(self, what: str) -> None:
        self.said.append(what)

    def add(self, rel: str, parts: Optional[Parts] = None) -> None:
        """The file's parts, or all of it, unless they are listed already."""
        size = (self.root / rel).stat().st_size
        new = [(0, size)] if parts is None else pages(parts, size)
        have = self.listed.get(rel, [])
        new = [(o, n) for o, n in new if n and not any(a <= o and o + n <= a + b for a, b in have)]
        total = sum(n for _, n in new)
        if self.bytes + total > LIMIT:
            self.say("%s is left out: the list would be over %d MiB" % (rel, LIMIT >> 20))
            return
        self.bytes += total
        self.listed[rel] = have + new
        for offset, length in new:
            self.lines.append("%d %d /%s" % (offset, 0 if (offset, length) == (0, size) else length, rel))

    def files(self, pattern: str) -> Iterator[str]:
        """The regular files the pattern names, each once; a link is left out (its file has its own name)."""
        if pattern.startswith("/") or ".." in pattern.split("/"):
            raise ValueError("%s: a pattern is below the root" % pattern)
        for path in sorted(glob.glob(os.path.join(glob.escape(str(self.root)), pattern))):
            if os.path.isfile(path) and not os.path.islink(path):
                yield os.path.relpath(path, str(self.root)).replace(os.sep, "/")

    def library(self, name: str) -> Optional[str]:
        """The file of a library's name, its links followed inside the root."""
        for folder in LIB_DIRS:
            path = os.path.join(str(self.root), folder, name)
            for _ in range(8):
                if not os.path.islink(path):
                    break
                target = os.readlink(path)
                path = (os.path.join(str(self.root), target.lstrip("/")) if target.startswith("/")
                        else os.path.normpath(os.path.join(os.path.dirname(path), target)))
            rel = os.path.relpath(path, str(self.root)).replace(os.sep, "/")
            if os.path.isfile(path) and not os.path.islink(path) and not rel.startswith("../"):
                return rel
        return None

    def full(self, pattern: str) -> None:
        found = list(self.files(pattern))
        for rel in found:
            self.add(rel)
        if not found:
            self.say("nothing is named %s" % pattern)

    def font(self, pattern: str) -> None:
        found = list(self.files(pattern))
        for rel in found:
            self.add(rel, font_parts((self.root / rel).read_bytes()))
        if not found:
            self.say("nothing is named %s" % pattern)

    def libs(self, program: str) -> None:
        seen = set()
        todo = [program]
        while todo:                      # breadth first, as ld.so loads them
            rel = todo.pop(0)
            elf = Elf((self.root / rel).read_bytes())
            if rel != program:
                self.add(rel, elf.link)
            for name in elf.needed:
                if name in seen:
                    continue
                seen.add(name)
                found = self.library(name)
                if found:
                    todo.append(found)
                else:
                    self.say("%s needs %s, which is not in the root" % (rel, name))

    def module(self, name: str) -> None:
        """The driver's file and those modules.dep says it needs, in the order they are loaded."""
        wanted = re.compile(r"(?:^|/)%s\.ko(?:\.\w+)?$" % re.escape(name).replace("_", "[-_]").replace(r"\-", "[-_]"))
        for dep in self.files("usr/lib/modules/*/modules.dep"):
            folder = os.path.dirname(dep)
            for line in (self.root / dep).read_text(encoding="utf-8").splitlines():
                path, colon, needs = line.partition(":")
                if colon and wanted.search(path):
                    for ko in reversed([path] + needs.split()):
                        self.add("%s/%s" % (folder, ko))
                    return
        self.say("no driver is named %s" % name)

    def as_is(self, line: str) -> None:
        self.lines.append(line)

    def read(self, source: str) -> None:
        words = {"full": self.full, "font": self.font, "libs": self.libs, "module": self.module, "as-is": self.as_is}
        for number, line in enumerate(source.splitlines(), 1):
            word, _, rest = line.strip().partition(" ")
            if not word or word.startswith("#"):
                continue
            if word not in words or not rest.strip():
                raise SyntaxError("line %d: %s" % (number, line))
            try:
                words[word](rest.strip())
            except (OSError, ValueError, struct.error) as e:
                self.say("%s: %s" % (line.strip(), e))

    def text(self) -> str:
        return ("# What a start reads before the menu, made with this image (readahead_list.py): %d KiB unpacked.\n"
                % (self.bytes // 1024) + "".join(line + "\n" for line in self.lines))


def main(argv: List[str]) -> int:
    if len(argv) not in (1, 2) or not Path(argv[0]).is_dir():
        print("usage: readahead_list.py ROOT [SOURCE]", file=sys.stderr)
        return 2
    root = Path(argv[0])
    source = Path(argv[1]) if len(argv) == 2 else Path(__file__).resolve().with_name("readahead.src")
    maker = ListMaker(root)
    try:
        maker.read(source.read_text(encoding="utf-8"))
        out = root / LIST
        out.parent.mkdir(parents=True, exist_ok=True)
        with open(str(out), "w", encoding="utf-8", newline="\n") as f:
            f.write(maker.text())
        os.chmod(str(out), 0o644)
    except (OSError, SyntaxError) as e:
        print("readahead_list: %s: %s" % (source, e), file=sys.stderr)
        return 2
    for what in maker.said:
        print("readahead_list: %s" % what, file=sys.stderr)
    print("readahead_list: %d parts of %d files, %d KiB" % (len(maker.lines), len(maker.listed), maker.bytes // 1024))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
