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


def unguarded(text, late):
    """The lines of the lists of programs with a late one in, whose loop binds each without a look at
    whether it is made: glUseProgram(0) and a uniform for no program, a GL error for each of them."""
    out = []
    for m in re.finditer(r"progs\[\] = \{([^}]*)\}", text):
        if not any("m" + name in m.group(1) for name in late):
            continue
        bind = text.find("glUseProgram(progs[i])", m.end())
        if not re.search(r"if \(!?progs\[i\]\)", text[m.end():bind]):
            out.append(text.count("\n", 0, m.start()) + 1)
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
        # Not only NanoMenu*.cpp: NanoMenu's functions are in a dozen other files too.
        for f in sorted(NANO.glob("*.cpp")):
            with self.subTest(f.name):
                self.assertEqual(missing(f.read_text(encoding="utf-8"), self.late), [])

    def test_a_loop_over_the_programs_leaves_out_those_not_made(self):
        found = 0
        for f in sorted(NANO.glob("*.cpp")):
            text = f.read_text(encoding="utf-8")
            with self.subTest(f.name):
                self.assertEqual(unguarded(text, self.late), [])
            found += text.count("mFxProgram, mXmbProgram}")
        self.assertGreater(found, 0)

    def test_a_loop_that_does_not_is_found(self):
        loop = "    const GLuint progs[] = {mShaderProgram, %s};\n    for (;;) {\n%s        glUseProgram(progs[i]);\n    }\n"
        self.assertEqual(unguarded(loop % ("mFxProgram", ""), self.late), [1])
        self.assertEqual(unguarded(loop % ("mFxProgram", "        if (!progs[i]) continue;\n"), self.late), [])
        self.assertEqual(unguarded(loop % ("mTextProgram", ""), self.late), [])

    def test_a_draw_that_does_not_ask_is_found(self):
        draw = "void NanoMenu::a() {\n%s    glUseProgram(mFxProgram);\n%s}\n"
        ask = "    needProgram(kFxProgram);\n"
        self.assertEqual(missing(draw % (ask, ""), self.late), [])
        self.assertEqual(missing(draw % ("", ask), self.late), [("void NanoMenu::a() {", "FxProgram")])


if __name__ == "__main__":
    unittest.main()
