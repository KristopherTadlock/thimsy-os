# SPDX-License-Identifier: MIT
"""Nano on the display makes most of its GL programs when they are first drawn (nano/NanoMenu.h's
LateProgram, BOOT-1S). A new place that draws with one and does not ask for it first would show nothing,
and only on a start where nothing else had asked: so each place is looked up in the source here."""

from __future__ import annotations

import re
import unittest
from pathlib import Path

NANO = Path(__file__).resolve().parents[2] / "nano"
# The batch's end draws only what its beginning let in, and that asks.
ASKED_ELSEWHERE = {"void NanoMenu::flushSolidBatch() {"}


def functions(text):
    """(first line, body) of each function: from a line that opens one at column 0 to its closing one."""
    first, body = "", []
    for line in text.split("\n"):
        if not first and re.match(r"[A-Za-z].*[({,]$", line) and not line.startswith("namespace"):
            first, body = line, []
        body.append(line)
        if line.startswith("}"):
            yield first, "\n".join(body)
            first, body = "", []


def missing(text, late):
    out = []
    for first, body in functions(text):
        if first in ASKED_ELSEWHERE or "makeLateProgram(size_t" in first:
            continue
        for name in late:
            use = re.search(r"glUseProgram\(m%s\)|m%s [!=]= 0" % (name, name), body)
            ask = body.find("needProgram(k%s)" % name)
            if use and not 0 <= ask < use.start():
                out.append((first, name))
    return out


class LatePrograms(unittest.TestCase):
    def setUp(self):
        head = (NANO / "NanoMenu.h").read_text(encoding="utf-8")
        listed = re.search(r"enum LateProgram : size_t \{(.*?)\}", head, re.S).group(1)
        self.late = [n[1:] for n in re.findall(r"\w+", listed) if n != "kLatePrograms"]

    def test_the_list_is_what_is_made(self):
        text = (NANO / "NanoMenuShaders.cpp").read_text(encoding="utf-8")
        self.assertEqual(re.findall(r"    case k(\w+):\n        m(\w+) = buildProgram", text),
                         [(n, n) for n in self.late])

    def test_every_draw_asks_first(self):
        for f in sorted(NANO.glob("NanoMenu*.cpp")):
            with self.subTest(f.name):
                self.assertEqual(missing(f.read_text(encoding="utf-8"), self.late), [])

    def test_a_draw_that_does_not_ask_is_found(self):
        draw = "void NanoMenu::a() {\n%s    glUseProgram(mFxProgram);\n%s}\n"
        ask = "    needProgram(kFxProgram);\n"
        self.assertEqual(missing(draw % (ask, ""), self.late), [])
        self.assertEqual(missing(draw % ("", ask), self.late), [("void NanoMenu::a() {", "FxProgram")])


if __name__ == "__main__":
    unittest.main()
