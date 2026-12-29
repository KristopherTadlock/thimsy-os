#!/usr/bin/env python3
# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""Writes lists/*.txt: the characters of each part of the fonts' pack (nano_fontpack_tool.cpp).

    py -3.12 nano/fontpack/make_lists.py            writes them
    py -3.12 nano/fontpack/make_lists.py --check    says which are not what it would write

The common characters of a language are the ones its own character set lists first, by use: JIS X 0208's
level 1, GB 2312's level 1, Big5's level 1, and the 2350 Hangul syllables of KS X 1001. They come from Python's
codecs, which the build's own Python lacks: so the lists are in the repository, and the build only reads them.
Nano's translations are not in them; the pack's maker adds those from nano/ps3xmb/i18n, so that a new word
needs no new list.

symbols.txt: the marks and shapes that names and Nano's own texts use in any language (JIS X 0208's rows 1, 2
and 8), those in the string literals of Nano's sources, and the names of the languages for the pickers. A
symbol the first fonts have (Roboto) does the list no harm: the maker leaves it out.
"""
import argparse
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
NANO = HERE.parent
LISTS = HERE / "lists"

# Kana, East Asian punctuation, and the full-width and half-width forms: in all three Chinese-character parts.
BLOCKS = [(0x3000, 0x303F), (0x3040, 0x30FF), (0xFF00, 0xFFEF)]
LANGUAGE_NAMES = "\u65e5\u672c\u8a9e\u7b80\u4f53\u7e41\u9ad4\u4e2d\u6587\ud55c\uad6d\uc5b4"
# Nano's dictionaries: characters it can type, not texts it draws at every start.
DICTIONARIES = {"NanoOskKanji.h", "NanoOskPinyin.h"}
STRING = re.compile(r'"(?:[^"\\\n]|\\.)*"')
# What a letter key or a hinted text may be: marks, arrows, shapes, no letters of a script.
SYMBOLS = [(0x2010, 0x27BF), (0x2900, 0x2BFF)]


def cells(codec, rows, cols=range(0x21, 0x7F)):
    """The characters of a 94 by 94 character set's rows, numbered from 1, through its EUC form."""
    out = set()
    for row in rows:
        for col in cols:
            try:
                out.add(bytes([0xA0 + row, col | 0x80]).decode(codec))
            except UnicodeDecodeError:
                pass
    return out


def big5(first, last):
    out = set()
    for code in range(first, last + 1):
        low = code & 0xFF
        if 0x40 <= low <= 0x7E or 0xA1 <= low <= 0xFE:
            try:
                out.add(bytes([code >> 8, low]).decode("big5"))
            except UnicodeDecodeError:
                pass
    return out


def blocks(ranges):
    return {chr(c) for a, b in ranges for c in range(a, b + 1)}


def literals(text):
    """The characters of a source's string literals, its escapes read."""
    text = re.sub(r"//[^\n]*", "", text)
    out = set()
    for m in STRING.finditer(text):
        s = re.sub(r"\\u([0-9A-Fa-f]{4})", lambda e: chr(int(e[1], 16)), m[0])
        s = re.sub(r"(?:\\x[0-9A-Fa-f]{2})+",
                   lambda e: bytes(int(x, 16) for x in re.findall(r"\\x(..)", e[0])).decode("utf-8", "ignore"), s)
        out |= set(s)
    return out


def in_sources():
    """The symbols Nano's sources draw. Letters of a script are in that script's own font or part."""
    out = set()
    for path in sorted(NANO.glob("*.cpp")) + sorted(NANO.glob("*.h")) + sorted(NANO.glob("platform/**/*.cpp")):
        if path.name not in DICTIONARIES:
            out |= literals(path.read_text(encoding="utf-8"))
    return {c for c in out if any(a <= ord(c) <= b for a, b in SYMBOLS)}


def lists():
    """Each list's name, what it is, and its characters."""
    shared = blocks(BLOCKS)
    return {
        "ja": ("Japanese: JIS X 0208 without its Greek and Cyrillic rows, up to level 1 (rows 16 to 47)",
               shared | cells("euc_jp", [1, 2, 3, 4, 5, 8]) | cells("euc_jp", range(16, 48))),
        "ko": ("Korean: the Hangul of KS X 1001 (rows 4 and 16 to 40)",
               cells("euc_kr", [4]) | cells("euc_kr", range(16, 41))),
        "zh-cn": ("Simplified Chinese: GB 2312's marks and level 1 (rows 16 to 55)",
                  shared | cells("gb2312", [1, 2, 3]) | cells("gb2312", range(16, 56))),
        "zh-tw": ("Traditional Chinese: Big5's marks and level 1 (A440 to C67E)",
                  shared | big5(0xA140, 0xA3BF) | big5(0xA440, 0xC67E)),
        "symbols": ("Symbols of any language, those in Nano's own texts, and the languages' names",
                    cells("euc_jp", [1, 2, 8]) | in_sources() | set(LANGUAGE_NAMES)),
    }


def text_of(what, chars):
    chars = sorted(c for c in chars if ord(c) >= 0x80 and c.isprintable() and not c.isspace())
    lines = ["# %s. %d characters, made by make_lists.py." % (what, len(chars))]
    lines += ["".join(chars[i:i + 64]) for i in range(0, len(chars), 64)]
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    stale = []
    for name, (what, chars) in lists().items():
        path = LISTS / (name + ".txt")
        want = text_of(what, chars).encode("utf-8")
        if args.check:
            if not path.is_file() or path.read_bytes() != want:
                stale.append(path.name)
        else:
            LISTS.mkdir(exist_ok=True)
            path.write_bytes(want)
            print("%-12s %5d bytes" % (path.name, len(want)))
    if stale:
        print("make_lists.py: not up to date: " + ", ".join(stale), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
