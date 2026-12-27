#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The apps' icons in the image (CU-APP-ICONS): what Nano's Applications list shows.

Usage:
  app_icon.py SOURCE.png OUT.png   make OUT from a program's own icon
  app_icon.py --check TARGET_DIR   fail when an app the image lists has no icon

A package that Applications lists (an emulator definition of kind app, a standalone with an "app" launch
entry, or RetroArch, the "frontend": "libretro" definition: Emulators.cpp's applicationsFor) installs its
program's own picture, from its own source, as /usr/share/thimsy/app-icons/<id>.png, the path its definition's "icon" names. The first form makes
that file: SOURCE without its transparent border, fitted into SIZE x SIZE and centred. One size for all
is what lets Nano draw them alike, and a power of two lets it use mipmaps on OpenGL ES 2.

SOURCE is a PNG of 8 bits a channel (or a palette of 1 to 8), not interlaced.

--check reads the definitions installed in TARGET_DIR and looks at each listed one whose program is there
too; thimsy-emulators runs it when the target is finished.

Exit status: 0 done, 1 a picture that cannot be used or an app without one (each named), 2 usage.
Standard library only; Python 3.8 and later.
"""
from __future__ import annotations

import json
import os
import struct
import sys
import zlib
from typing import Any, Dict, List, Tuple

SIZE = 256
MARGIN = 4          # clear pixels on each side, so an edge is not cut hard where it is drawn small
MAX_SOURCE = 4096
SIGNATURE = b"\x89PNG\r\n\x1a\n"
DEFINITIONS = "usr/share/thimsy/emulators"
CHANNELS = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}   # by PNG colour type


class Bad(Exception):
    """A picture this tool cannot use, or an app without one."""


def header(data: bytes, name: str) -> Tuple[int, int, int, int, int]:
    """Width, height, bit depth, colour type and interlace method."""
    if data[:8] != SIGNATURE or data[12:16] != b"IHDR" or len(data) < 33:
        raise Bad(name + ": not a PNG file")
    w, h, depth, colour, _, _, interlace = struct.unpack(">IIBBBBB", data[16:29])
    return w, h, depth, colour, interlace


def unfilter(raw: bytes, height: int, stride: int, bpp: int, name: str) -> List[bytearray]:
    if len(raw) < height * (stride + 1):
        raise Bad(name + ": the picture is cut short")
    rows: List[bytearray] = []
    prev = bytearray(stride)
    pos = 0
    for _ in range(height):
        kind = raw[pos]
        row = bytearray(raw[pos + 1:pos + 1 + stride])
        pos += stride + 1
        if kind == 1:
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 255
        elif kind == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 255
        elif kind == 3:
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((left + prev[i]) >> 1)) & 255
        elif kind == 4:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                row[i] = (row[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        elif kind != 0:
            raise Bad("%s: unknown row filter %d" % (name, kind))
        rows.append(row)
        prev = row
    return rows


def read_png(data: bytes, name: str) -> Tuple[int, int, List[bytearray]]:
    """Width, height and the rows as RGBA, 8 bits a channel."""
    w, h, depth, colour, interlace = header(data, name)
    if not (0 < w <= MAX_SOURCE and 0 < h <= MAX_SOURCE):
        raise Bad("%s: %dx%d is no icon's size" % (name, w, h))
    if colour not in CHANNELS or interlace or not (depth == 8 or (colour == 3 and depth in (1, 2, 4))):
        raise Bad("%s: colour type %d with %d bits%s is not read here" %
                  (name, colour, depth, ", interlaced" if interlace else ""))
    palette, clear, parts = b"", b"", []
    pos = 8
    while pos + 8 <= len(data):
        size, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + size]
        pos += size + 12
        if kind == b"PLTE":
            palette = body
        elif kind == b"tRNS":
            clear = body
        elif kind == b"IDAT":
            parts.append(body)
        elif kind == b"IEND":
            break
    try:
        raw = zlib.decompress(b"".join(parts))
    except zlib.error as e:
        raise Bad("%s: %s" % (name, e))
    n = CHANNELS[colour]
    rows = unfilter(raw, h, (w * n * depth + 7) // 8, max(1, n * depth // 8), name)
    if colour == 6:
        return w, h, rows
    key = struct.unpack(">%dH" % n, clear) if colour in (0, 2) and len(clear) == 2 * n else None
    out = []
    for row in rows:
        px = bytearray()
        for x in range(w):
            if colour == 3:
                i = (row[x * depth // 8] >> (8 - depth - x * depth % 8)) & ((1 << depth) - 1)
                if 3 * i + 3 > len(palette):
                    raise Bad(name + ": a colour outside its palette")
                px += palette[3 * i:3 * i + 3]
                px.append(clear[i] if i < len(clear) else 255)
            elif colour == 4:
                px += bytes((row[2 * x],) * 3 + (row[2 * x + 1],))
            else:
                v = tuple(row[n * x:n * x + n])
                px += bytes(v if n == 3 else v * 3)
                px.append(0 if v == key else 255)
        out.append(px)
    return w, h, out


def content_box(w: int, h: int, rows: List[bytearray], name: str) -> Tuple[int, int, int, int]:
    """The part that is not transparent: left, top, right, bottom (exclusive)."""
    left, top, right, bottom = w, h, 0, 0
    for y, row in enumerate(rows):
        xs = [x for x, a in enumerate(row[3::4]) if a > 8]
        if xs:
            left, right = min(left, xs[0]), max(right, xs[-1] + 1)
            top, bottom = min(top, y), y + 1
    if right <= left:
        raise Bad(name + ": the picture is empty")
    return left, top, right, bottom


def weights(src: int, dst: int) -> List[List[Tuple[int, float]]]:
    """For each of dst places, the src places it is made of: their area when smaller, else bilinear."""
    out = []
    scale = src / dst
    for i in range(dst):
        if scale >= 1:
            a, b = i * scale, min((i + 1) * scale, src)
            w = [(s, min(b, s + 1) - max(a, s)) for s in range(int(a), min(src, int(b) + 1))]
        else:
            c = max(0.0, min(src - 1.0, (i + 0.5) * scale - 0.5))
            s = int(c)
            w = [(s, 1 - (c - s)), (min(src - 1, s + 1), c - s)]
        w = [(s, v) for s, v in w if v > 1e-9]
        total = sum(v for _, v in w)
        out.append([(s, v / total) for s, v in w])
    return out


def fit(w: int, h: int, rows: List[bytearray], name: str) -> List[bytearray]:
    """The content of a picture in a SIZE x SIZE one, its shape kept."""
    left, top, right, bottom = content_box(w, h, rows, name)
    cw, ch = right - left, bottom - top
    room = SIZE - 2 * MARGIN
    dw = max(1, round(room * cw / max(cw, ch)))
    dh = max(1, round(room * ch / max(cw, ch)))
    # Colours are weighed by their alpha, or a clear pixel's colour would show as a fringe.
    across = weights(cw, dw)
    wide = []
    for row in rows[top:bottom]:
        px = [(row[i] * row[i + 3], row[i + 1] * row[i + 3], row[i + 2] * row[i + 3], row[i + 3])
              for i in range(4 * left, 4 * right, 4)]
        wide.append([tuple(sum(px[s][c] * v for s, v in ws) for c in range(4)) for ws in across])
    out = [bytearray(4 * SIZE) for _ in range(SIZE)]
    x0, y0 = (SIZE - dw) // 2, (SIZE - dh) // 2
    for y, ws in enumerate(weights(ch, dh)):
        line = out[y0 + y]
        for x in range(dw):
            r, g, b, a = (sum(wide[s][x][c] * v for s, v in ws) for c in range(4))
            if a >= 0.5:
                line[4 * (x0 + x):4 * (x0 + x) + 4] = bytes(
                    (min(255, round(r / a)), min(255, round(g / a)), min(255, round(b / a)), min(255, round(a))))
    return out


def bleed(rows: List[bytearray]) -> List[bytearray]:
    """Gives each clear pixel the colour of what is nearest it, its alpha still 0.

    Nano's textures are not premultiplied: where one is drawn smaller, the GPU averages the colours of
    clear pixels in with the edge's, and black ones would show as a dark rim.
    """
    level = [[(r[i] * r[i + 3], r[i + 1] * r[i + 3], r[i + 2] * r[i + 3], r[i + 3])
              for i in range(0, 4 * SIZE, 4)] for r in rows]
    levels = [level]
    while len(level) > 1:        # each level half as large, down to the whole picture's one colour
        n = len(level) // 2
        level = [[tuple(sum(v) for v in zip(level[2 * y][2 * x], level[2 * y][2 * x + 1],
                                            level[2 * y + 1][2 * x], level[2 * y + 1][2 * x + 1]))
                  for x in range(n)] for y in range(n)]
        levels.append(level)
    for y, row in enumerate(rows):
        for x in range(SIZE):
            if row[4 * x + 3] == 0:
                r, g, b, a = next(p for p in (lv[y >> k][x >> k] for k, lv in enumerate(levels)) if p[3])
                row[4 * x:4 * x + 3] = bytes((r // a, g // a, b // a))
    return rows


def write_png(rows: List[bytearray]) -> bytes:
    def chunk(kind: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    raw = b"".join(b"\0" + bytes(r) for r in rows)
    return (SIGNATURE + chunk(b"IHDR", struct.pack(">IIBBBBB", len(rows[0]) // 4, len(rows), 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def convert(source: str, out: str) -> None:
    with open(source, "rb") as f:
        w, h, rows = read_png(f.read(), source)
    data = write_png(bleed(fit(w, h, rows, source)))
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    with open(out, "wb") as f:
        f.write(data)
    os.chmod(out, 0o644)


def listed(definition: Dict[str, Any]) -> bool:
    """Emulators.cpp's applicationsFor: Applications shows this definition."""
    entries = definition.get("launch", {}).get("linux", [])
    kind = definition.get("kind")
    return bool(entries) and (
        kind == "app"
        or (kind == "standalone" and any(e.get("id") == "app" for e in entries))
        or (kind == "retroarch" and any(e.get("frontend") == "libretro" for e in entries)))


def check(target: str) -> Tuple[List[str], List[str]]:
    """The apps with an icon, and what is wrong with the others."""
    good, bad = [], []
    folder = os.path.join(target, DEFINITIONS)
    for name in sorted(os.listdir(folder)):
        if not name.endswith(".json"):
            continue
        with open(os.path.join(folder, name), encoding="utf-8") as f:
            d = json.load(f)
        # lexists: a program that is an absolute link leads out of the target folder here.
        if not listed(d) or not os.path.lexists(target + d["launch"]["linux"][0]["argv"][0]):
            continue
        icon = d.get("icon")
        if not icon:
            bad.append("%s: the definition names no icon" % d["id"])
            continue
        try:
            with open(target + icon, "rb") as f:
                w, h = header(f.read(64), icon)[:2]
        except OSError:
            bad.append("%s: %s is not in the image: does its package install it?" % (d["id"], icon))
            continue
        except Bad as e:
            bad.append("%s: %s" % (d["id"], e))
            continue
        if (w, h) != (SIZE, SIZE):
            bad.append("%s: %s is %dx%d, not %dx%d" % (d["id"], icon, w, h, SIZE, SIZE))
            continue
        good.append(d["id"])
    return good, bad


def main(argv: List[str]) -> int:
    if len(argv) != 2 or (argv[0].startswith("-") and argv[0] != "--check"):
        print("usage: app_icon.py SOURCE.png OUT.png | app_icon.py --check TARGET_DIR", file=sys.stderr)
        return 2
    try:
        if argv[0] != "--check":
            convert(argv[0], argv[1])
            return 0
        good, bad = check(argv[1].rstrip("/"))
    except (Bad, OSError, ValueError) as e:
        print("app_icon: %s" % e, file=sys.stderr)
        return 1
    for line in bad:
        print("app_icon: %s" % line, file=sys.stderr)
    if bad:
        return 1
    print("app_icon: %d apps have their icon: %s" % (len(good), ", ".join(good)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
