#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""Makes a card's list of the files a start reads before Nano's menu (BOOT-1500, step 4; BOOT-1S, step 1.7).

Usage: readahead_list.py ROOT [SOURCE [RECORDING]]

10-erofs.sh runs it on each card's assembled root, just before mkfs.erofs, so the list and the files are of one
image. It writes ROOT/usr/share/thimsy/readahead.list for thimsy-readahead (libthimsy/tools/thimsy-readahead.cpp,
which has the list's format) from readahead.src beside this file, which has the order and says what each of its
words means.

RECORDING is a family's list of the pages a start really used, in the order of use, made on a device in one
start (rootfs-overlay-dev/usr/bin/thimsy-record-start). Where there is one, the list has those pages instead,
WINDOW bytes at a time: each window in the files' order, near pages put together. A recording fits an image
file by file: one that differs from the recorded file is listed as without a recording, at the same place in
the order. When the files that fit hold less than half of the recorded pages, the recording is another
image's and is refused as a whole. A list that does not fit would cost time, never more.

Without a recording the parts are found in the files themselves, not measured. So a program Nano runs is
listed whole, and a library it only links is listed by what the dynamic linker reads: from the file's start to
the end of its symbol and relocation tables, and the data it writes to. (libicudata has 32 MB that no start
needs.)

The listed files also get hard links in ROOT/.start, named in the order of use. mkfs.erofs writes folders in the
order of their names and a file where it first meets it, so the start's files lie next to each other on the
card. The files are the same ones, with two names; nothing on the device uses the folder.

A line that finds nothing, a file that cannot be understood and a list over LIMIT are said on standard error and
left out. A card without the list, or with half of one, starts as well as before, only slower, so none of this
ends the build.

Exit status: 0 the list is written, 2 usage or a source file or root that cannot be read. Standard library only.
"""
from __future__ import annotations

import fnmatch
import glob
import os
import re
import shutil
import struct
import sys
import zlib
from pathlib import Path
from typing import Dict, Iterator, List, Optional, Tuple

LIST = "usr/share/thimsy/readahead.list"
LIMIT = 64 << 20          # bytes in all, unpacked: what the page cache is asked to hold on a 1 GB device
LINKS = ".start"          # the folder of hard links; in the image, for root alone
PAGE = 4096
RECORDING_HEAD = "# thimsy start pages 1"
WINDOW = 1 << 20          # of recorded pages, sorted together; thimsy-readahead's largest request
GAP = 32 << 10            # read what lies between two pages this near: cheaper than a second request
SMALL = 256 << 10         # a recorded file that differs and is not in readahead.src: listed whole up to this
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


def pages(parts: Parts, size: int, gap: int = 0) -> Parts:
    """The parts in whole pages, in order, none past the file's end; those that touch, or lie no further apart
    than gap, are put together."""
    out: Parts = []
    for offset, length in sorted(parts):
        start, end = offset // PAGE * PAGE, min(-(-(offset + length) // PAGE) * PAGE, size)
        if out and start <= sum(out[-1]) + gap:
            out[-1] = (out[-1][0], max(end, sum(out[-1])) - out[-1][0])
        elif end > start:
            out.append((start, end - start))
    return out


def mark(path: Path) -> str:
    """Whether a file is the recorded one: a sum of all of it, or of an ELF file's headers, which have the place
    and size of each of its parts. So a program built again with only another version text in it is the same.
    thimsy-record-start has the same function."""
    with open(str(path), "rb") as f:
        head = f.read(64)
        if head[:6] == b"\x7fELF\x02\x01" and len(head) == 64:
            phoff, shoff = struct.unpack_from("<QQ", head, 0x20)
            phentsize, phnum, shentsize, shnum = struct.unpack_from("<HHHH", head, 0x36)
            crc = zlib.crc32(head)
            for at, size in ((phoff, phentsize * phnum), (shoff, shentsize * shnum)):
                f.seek(at)
                crc = zlib.crc32(f.read(size), crc)
            return "elf-%08x" % crc
        crc = zlib.crc32(head)
        for block in iter(lambda: f.read(1 << 20), b""):
            crc = zlib.crc32(block, crc)
        return "all-%08x" % crc


class Recording:
    """thimsy-record-start's list: the files with their sizes and marks, then (file, first page, pages) in the
    order of their first use, no page twice. ValueError when it is anything else."""

    def __init__(self, text: str) -> None:
        lines = text.splitlines()
        if not lines or lines[0] != RECORDING_HEAD:
            raise ValueError("not a recording this knows")
        self.files: List[Tuple[str, int, str]] = []
        self.runs: List[Tuple[int, int, int]] = []
        for number, line in enumerate(lines[1:], 2):
            if line.startswith("#") or not line:
                continue
            words = line.split(" ", 3)
            try:
                if words[0] == "file":
                    rel = words[3][1:]
                    if words[3][:1] != "/" or not rel or {"", ".", ".."} & set(rel.split("/")):
                        raise ValueError
                    self.files.append((rel, int(words[1]), words[2]))
                else:
                    index, first, count = (int(w) for w in words)
                    size = self.files[index][1]
                    if index < 0 or first < 0 or count < 1 or (first + count - 1) * PAGE >= size:
                        raise ValueError
                    self.runs.append((index, first, count))
            except (IndexError, ValueError):
                raise ValueError("line %d is damaged" % number) from None
        if not self.runs:
            raise ValueError("no page is in it")


class ListMaker:
    def __init__(self, root: Path) -> None:
        self.root = root
        self.first: List[str] = []           # the files a recording cannot see
        self.unwanted: List[str] = []        # patterns of files that are not the menu's
        self.ends: List[str] = []            # the lines for the program itself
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
        self.ends.append(line)

    def early(self, pattern: str) -> None:
        self.first += self.files(pattern)
        self.full(pattern)

    def leave(self, pattern: str) -> None:
        self.unwanted.append(pattern)

    def read(self, source: str) -> None:
        words = {"full": self.full, "font": self.font, "libs": self.libs, "module": self.module, "as-is": self.as_is,
                 "early": self.early, "not": self.leave}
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

    def recorded(self, recording: Recording) -> "ListMaker":
        """The same image's list by the pages a start used; self is the list without them. ValueError when the
        recording is another image's."""
        out = ListMaker(self.root)
        out.said = self.said
        fits: Dict[int, bool] = {}           # a file's number -> it is the recorded one; not there: unwanted
        for index, (rel, size, was) in enumerate(recording.files):
            if any(fnmatch.fnmatchcase(rel, p) for p in self.unwanted):
                continue
            path = self.root / rel
            fits[index] = (path.is_file() and not path.is_symlink() and path.stat().st_size == size
                           and mark(path) == was)
        used = [(count, fits[index]) for index, _, count in recording.runs if index in fits]
        fit, everything = sum(n for n, ok in used if ok), sum(n for n, _ in used)
        if not fit or fit * 2 < everything:
            raise ValueError("only %d of its %d KiB are of files this image has"
                             % (fit * PAGE // 1024, everything * PAGE // 1024))
        for rel in self.first:
            out.add(rel)
        done: Dict[int, set] = {}
        window: Dict[int, List[int]] = {}
        held = 0                             # pages in the window

        def close_window() -> None:
            for index, wanted in window.items():
                rel, size, _ = recording.files[index]
                parts = pages([(p * PAGE, PAGE) for p in wanted], size, GAP)
                out.add(rel, parts)
                done[index].update(p for o, n in parts for p in range(o // PAGE, -(-(o + n) // PAGE)))
            window.clear()

        for index, first, count in recording.runs:
            if index not in fits:
                continue
            if not fits[index]:
                if index not in done:
                    done[index] = set()
                    close_window()
                    held = 0
                    out.changed(recording.files[index][0], self.listed)
                continue
            have = done.setdefault(index, set())
            for page in range(first, first + count):
                if page in have:         # read already, between two others
                    continue
                window.setdefault(index, []).append(page)
                held += 1
                if held * PAGE >= WINDOW:
                    close_window()
                    held = 0
        close_window()
        for line in self.ends:
            out.as_is(line)
        return out

    def changed(self, rel: str, without: Dict[str, Parts]) -> None:
        """A recorded file that this image has otherwise, or not at all."""
        path = self.root / rel
        if not path.is_file() or path.is_symlink():
            self.say("%s is recorded, but not in this image" % rel)
        elif rel in without:
            self.say("%s is not the recorded one: listed as without a recording" % rel)
            self.add(rel, without[rel])
        elif path.stat().st_size <= SMALL:
            self.say("%s is not the recorded one: listed whole" % rel)
            self.add(rel)
        else:
            self.say("%s is not the recorded one, and is left out" % rel)

    def link(self) -> None:
        """The listed files' second names in LINKS, in the list's order; those of which a start reads less than
        half come after the others, or they would keep the others apart."""
        folder = self.root / LINKS
        shutil.rmtree(str(folder), ignore_errors=True)
        whole = {rel: sum(n for _, n in parts) * 2 >= (self.root / rel).stat().st_size
                 for rel, parts in self.listed.items()}
        folder.mkdir(mode=0o700)
        for number, rel in enumerate(sorted(whole, key=lambda r: not whole[r])):   # sorted() keeps the order
            os.link(str(self.root / rel), str(folder / ("%04d" % number)))

    def text(self) -> str:
        return ("# What a start reads before the menu, made with this image (readahead_list.py): %d KiB unpacked.\n"
                % (self.bytes // 1024) + "".join(line + "\n" for line in self.lines))


def main(argv: List[str]) -> int:
    if len(argv) not in (1, 2, 3) or not Path(argv[0]).is_dir():
        print("usage: readahead_list.py ROOT [SOURCE [RECORDING]]", file=sys.stderr)
        return 2
    root = Path(argv[0])
    source = Path(argv[1]) if len(argv) > 1 else Path(__file__).resolve().with_name("readahead.src")
    maker = ListMaker(root)
    how = "no recording"
    try:
        maker.read(source.read_text(encoding="utf-8"))
        if len(argv) == 3 and Path(argv[2]).is_file():
            try:
                maker = maker.recorded(Recording(Path(argv[2]).read_text(encoding="utf-8")))
                how = "by the recording"
            except ValueError as e:
                how = "the recording was refused"
                maker.say("%s is refused: %s" % (argv[2], e))
        out = root / LIST
        out.parent.mkdir(parents=True, exist_ok=True)
        with open(str(out), "w", encoding="utf-8", newline="\n") as f:
            f.write(maker.text())
        os.chmod(str(out), 0o644)
    except (OSError, SyntaxError) as e:
        print("readahead_list: %s: %s" % (source, e), file=sys.stderr)
        return 2
    try:
        maker.link()
    except OSError as e:                 # such as a file system without hard links
        shutil.rmtree(str(root / LINKS), ignore_errors=True)
        maker.say("the start's files are not put next to each other: %s" % e)
    for what in maker.said:
        print("readahead_list: %s" % what, file=sys.stderr)
    print("readahead_list: %d parts of %d files, %d KiB; %s"
          % (len(maker.lines), len(maker.listed), maker.bytes // 1024, how))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
