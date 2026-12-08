#!/usr/bin/env python3
# Copyright (C) 2026 The Thimsy OS Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
"""Writes the comic book manual fixtures (CU-PDF): test/fixtures/archive/comic.cbz and comic.cbr.

Both hold the same five entries, in this order: p10.png (4 x 2), p2.png (3 x 2), p1.png (2 x 2),
notes.txt and __MACOSX/._p1.png (AppleDouble junk), so a comic's pages come out as p1, p2, p10.
comic.cbz is a stored zip; comic.cbr is a RAR 5 archive with stored entries, written from the RAR 5.0
format description (www.rarlab.com/technote.htm): no RAR tool is needed or used. Deterministic: the
same bytes every run. Standard library only, Python 3.8 or later:

    py -3.12 nano/test/archive/make_comic_fixtures.py
"""
import os
import struct
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "fixtures", "archive")


def png(w, h, rgb):
    """An 8-bit RGB PNG of one colour."""
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)
    rows = b"".join(b"\x00" + bytes(rgb) * w for _ in range(h))
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(rows, 9))
            + chunk(b"IEND", b""))


ENTRIES = [
    ("p10.png", png(4, 2, (0, 0, 255))),
    ("p2.png", png(3, 2, (0, 255, 0))),
    ("p1.png", png(2, 2, (255, 0, 0))),
    ("notes.txt", b"Not a page.\n"),
    ("__MACOSX/._p1.png", b"\x00\x05\x16\x07AppleDouble junk"),
]


def vint(n):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def rar5_block(body, data=b""):
    """A RAR 5 block: CRC32 of (size vint + body), the size, the body, then the data area."""
    size = vint(len(body))
    return struct.pack("<I", zlib.crc32(size + body) & 0xFFFFFFFF) + size + body + data


def rar5(entries):
    out = bytearray(b"Rar!\x1a\x07\x01\x00")
    # Main archive header: type 1, no header flags, no archive flags.
    out += rar5_block(vint(1) + vint(0) + vint(0))
    for name, data in entries:
        nb = name.encode("utf-8")
        body = (vint(2)                     # file header
                + vint(0x0002)              # header flags: a data area follows
                + vint(len(data))           # data size
                + vint(0x0004)              # file flags: data CRC32 present
                + vint(len(data))           # unpacked size
                + vint(0o100644)            # attributes: a regular file (Unix mode)
                + struct.pack("<I", zlib.crc32(data) & 0xFFFFFFFF)
                + vint(0)                   # compression: version 0, stored, 128 KiB window
                + vint(1)                   # host OS: Unix
                + vint(len(nb)) + nb)
        out += rar5_block(body, data)
    # End of archive header: type 5, no flags.
    out += rar5_block(vint(5) + vint(0) + vint(0))
    return bytes(out)


def main():
    os.makedirs(OUT, exist_ok=True)
    with zipfile.ZipFile(os.path.join(OUT, "comic.cbz"), "w", zipfile.ZIP_STORED) as z:
        for name, data in ENTRIES:
            info = zipfile.ZipInfo(name, date_time=(2026, 12, 8, 0, 0, 0))
            info.external_attr = 0o100644 << 16
            info.create_system = 3
            z.writestr(info, data)
    with open(os.path.join(OUT, "comic.cbr"), "wb") as f:
        f.write(rar5(ENTRIES))


if __name__ == "__main__":
    main()
