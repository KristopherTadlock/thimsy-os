#!/usr/bin/env python3
"""The DSi look's status bar pictures (nano/NanoMenuSbIcons.h), drawn here as the menu draws them: read as
NanoMenu::ndsLoadTexMem reads them, sampled with GL_LINEAR, tinted, and blended over the bar."""

from __future__ import annotations

import binascii
import math
import re
import struct
import unittest
import zlib
from pathlib import Path
from typing import Dict, List, Tuple

NANO = Path(__file__).resolve().parents[2] / "nano"
NAMES = ["Bt", "Note", "Speaker", "SpeakerMute", "Wifi"]

Texel = Tuple[float, float]   # colour (the pictures are grey: r = g = b) and alpha, 0 to 1


def embedded() -> Dict[str, Tuple[bytes, int]]:
    """Each picture's bytes and the length the header gives the decoder."""
    text = (NANO / "NanoMenuSbIcons.h").read_text(encoding="utf-8")
    lengths = dict(re.findall(r"\bkNdsSb(\w+)PngLen = (\d+);", text))
    arrays = re.findall(r"\bkNdsSb(\w+)Png\[\] = \{(.*?)\};", text, re.S)
    return {name: (bytes(int(n, 0) for n in re.findall(r"\w+", body)), int(lengths[name])) for name, body in arrays}


def decode(png: bytes) -> List[List[Texel]]:
    """An 8-bit RGBA PNG's rows. Raises for a file that is cut, damaged, or of another kind."""
    if png[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    at, kind, data, width, height = 8, b"", b"", 0, 0
    while kind != b"IEND":
        size, kind = struct.unpack(">I4s", png[at:at + 8])
        body = png[at + 8:at + 8 + size]
        if struct.unpack(">I", png[at + 8 + size:at + 12 + size])[0] != binascii.crc32(kind + body):
            raise ValueError("damaged chunk")
        if kind == b"IHDR":
            width, height, *form = struct.unpack(">IIBBBBB", body)
            if form != [8, 6, 0, 0, 0]:
                raise ValueError("not 8-bit RGBA")
        elif kind == b"IDAT":
            data += body
        at += 12 + size
    raw, stride, above, rows = zlib.decompress(data), width * 4, bytes(width * 4), []
    for y in range(height):
        how, line = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a, b = (line[i - 4], above[i - 4]) if i >= 4 else (0, 0)
            up = above[i]
            near = min((abs(up - b), 0, a), (abs(a - b), 1, up), (abs(a + up - 2 * b), 2, b))[2]
            line[i] = (line[i] + [0, a, up, (a + up) // 2, near][how]) & 255
        above = bytes(line)
        if any(len(set(line[i:i + 3])) != 1 for i in range(0, stride, 4)):
            raise ValueError("a coloured pixel")
        rows.append([(line[i] / 255, line[i + 3] / 255) for i in range(0, stride, 4)])
    return rows


def loaded_white() -> bool:
    """Whether ndsLoadTexMem has decodeRGBA make every pixel white, transparent ones too."""
    text = (NANO / "NanoMenuPS3Icons.cpp").read_text(encoding="utf-8")
    body = text[text.index("GLuint NanoMenu::ndsLoadTexMem("):]
    call = re.search(r"decodeRGBA\(nullptr, data, len, &w, &h, &px, (true|false)\)", body[:body.index("\n}\n")])
    assert call is not None
    return call.group(1) == "true"


def drawn(rows: List[List[Texel]], size: float, tint: float, behind: float) -> List[float]:
    """The pixels of the picture drawn `size` pixels wide: TEXT_FRAGMENT_SHADER's texel times the tint."""
    count, out = len(rows), []
    for py in range(int(size)):
        for px in range(int(size)):
            x, y = (px + 0.5) / size * count - 0.5, (py + 0.5) / size * count - 0.5
            left, top = math.floor(x), math.floor(y)
            colour = alpha = 0.0
            for row, down in ((top, 1 - (y - top)), (top + 1, y - top)):
                for column, across in ((left, 1 - (x - left)), (left + 1, x - left)):
                    c, a = rows[min(max(row, 0), count - 1)][min(max(column, 0), count - 1)]
                    colour += c * down * across
                    alpha += a * down * across
            out.append(colour * tint * alpha + behind * (1 - alpha))
    return out


class StatusIcons(unittest.TestCase):
    def test_the_decoder_gets_each_picture_whole(self) -> None:
        found = embedded()
        self.assertEqual(NAMES, sorted(found))
        for name, (png, length) in found.items():
            with self.subTest(name):
                self.assertEqual(len(png), length)
                rows = decode(png)
                self.assertEqual({96}, {len(rows)} | {len(row) for row in rows})   # drawn as a square

    def test_a_dimmed_icon_has_no_outline_darker_than_itself(self) -> None:
        # The note while no music plays, on the light bar (NdsPal's subInk over topBg), at 12 DS pixels:
        # a 640x480, a 720x720 and a 1920x1080 screen.
        ink, bar, white = 0.741, 0.965, loaded_white()
        for name, (png, _) in embedded().items():
            rows = decode(png)
            if white:
                rows = [[(1.0, a) for _, a in row] for row in rows]
            for scale in (2.5, 2.8125, 5.625):
                with self.subTest(name, scale=scale):
                    self.assertGreaterEqual(min(drawn(rows, 12 * scale, ink, bar)), ink - 1 / 255)


if __name__ == "__main__":
    unittest.main()
