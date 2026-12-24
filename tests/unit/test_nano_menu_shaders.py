#!/usr/bin/env python3
"""The GL shaders Nano's menus draw with, checked without a device: a program that does not build shows only as
a menu without its text, its icons or its wallpaper, on the first start on a device."""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from typing import Dict, List, NamedTuple, Set

NANO = Path(__file__).resolve().parents[2] / "nano"

# sSceneProg = linkProgram(FULL_VS, SCENE_FS), with a name first for buildProgram.
BUILT = re.compile(r'\b(\w+)\s*=\s*(?:buildProgram\("[^"]*", |linkProgram\()(k?[A-Z]\w*), (k?[A-Z]\w*)\)')
# vs = compile(GL_VERTEX_SHADER, VS_PART); fs = compile(GL_FRAGMENT_SHADER, FS_PART); ... sProg = glCreateProgram();
BY_HAND = re.compile(r"\(GL_VERTEX_SHADER, (k?[A-Z]\w*)\);\s*GLuint \w+ = \w+\(GL_FRAGMENT_SHADER, (k?[A-Z]\w*)\);"
                     r".*?\b(\w+) = glCreateProgram\(\);", re.S)
# `uniform vec3 uEye, uFwd;`
DECLARED = re.compile(r"\b(?:attribute|uniform)\s+(?:(?:lowp|mediump|highp)\s+)?\w+\s+(\w+(?:\s*,\s*\w+)*)\s*;")


class Program(NamedTuple):
    where: str
    variable: str
    vertex: str
    fragment: str


def literal(text: str, at: int) -> str:
    """The string constant that starts at `at`: R"(...)", or "..." lines with C++ comments between them."""
    out: List[str] = []
    part = re.compile(r'\s+|//[^\n]*|R"\((.*?)\)"|"((?:[^"\\\n]|\\.)*)"', re.S)
    while text[at] != ";":
        m = part.match(text, at)
        if m is None:
            raise ValueError("not a string constant: %r" % text[at:at + 60])
        out.append(m.group(1) or (m.group(2) or "").replace("\\n", "\n"))
        at = m.end()
    return "".join(out)


def sources() -> Dict[str, str]:
    """Nano's files that build a program from two constants."""
    texts = {p.name: p.read_text(encoding="utf-8") for p in sorted(NANO.glob("*.cpp"))}
    return {name: text for name, text in texts.items() if BUILT.search(text) or BY_HAND.search(text)}


def constant(text: str, name: str, before: int) -> str:
    """The shader `name` as the code at `before` sees it: two functions may each have their own VS."""
    found = list(re.compile(r"^\s*(?:static )?const char\s?\*?\s?%s(?:\[\])?\s*=" % name, re.M).finditer(text, 0, before))
    if not found:
        raise ValueError("no constant %s" % name)
    return literal(text, found[-1].end())


def programs(name: str, text: str) -> List[Program]:
    found = [(m.start(), m.group(1), m.group(2), m.group(3)) for m in BUILT.finditer(text)]
    found += [(m.start(), m.group(3), m.group(1), m.group(2)) for m in BY_HAND.finditer(text)]
    return [Program(name, variable, constant(text, vertex, at), constant(text, fragment, at))
            for at, variable, vertex, fragment in found]


class MenuShaders(unittest.TestCase):

    def test_programs_built_by_hand_are_found(self):
        """The glass icons, the sparkles, the film, the game behind the menu and the turned panel."""
        found = {(p.where, p.variable) for name, text in sources().items() for p in programs(name, text)}
        self.assertLessEqual({("NanoMenuPS3Icons.cpp", "mIconGlassProgram"), ("NanoMenuPS3Particles.cpp", "sProg"),
                              ("NanoVideo.cpp", "mProg"), ("NanoVideo.cpp", "mYuvProg"),
                              ("LibretroRunner.cpp", "mVideoProgram"), ("NanoMenuDrm.cpp", "prog")}, found)

    def test_every_name_asked_for_is_in_the_shaders(self):
        """A uniform or attribute renamed on one side only gives location -1, and GL ignores what is set there."""
        asked = 0
        for name, text in sources().items():
            names: Dict[str, Set[str]] = {}
            for p in programs(name, text):
                names.setdefault(p.variable, set()).update(
                    n.strip() for d in DECLARED.findall(p.vertex + p.fragment) for n in d.split(","))
            for var, wanted in re.findall(r'glGet(?:Attrib|Uniform)Location\((\w+), "(\w+)"\)', text):
                if var in names:
                    self.assertIn(wanted, names[var], "%s: %s's shaders do not declare it" % (name, var))
                    asked += 1
        self.assertTrue(asked)

    def test_smoothstep_has_its_lower_edge_first(self):
        """GLSL ES leaves smoothstep(a, b, x) undefined when a >= b; the shaders' fallstep is the way down."""
        number = r"\s*(-?\d*\.\d*)\s*,"
        for path in sorted(NANO.glob("*.cpp")):
            for m in re.finditer(r"\bsmoothstep\(" + number + number, path.read_text(encoding="utf-8")):
                self.assertLess(float(m.group(1)), float(m.group(2)), "%s: %s" % (path.name, m.group(0)))

    def test_every_program_builds(self):
        """Each pair as GLSL ES 1.00, compiled and linked, and the text program for a GPU without derivatives."""
        validator = shutil.which("glslangValidator")
        if validator is None:
            if os.environ.get("CI"):
                self.fail("glslangValidator is missing: scripts/ci_host_libraries.sh installs glslang-tools")
            self.skipTest("needs glslangValidator (Ubuntu's glslang-tools)")
        built = [p for name, text in sources().items() for p in programs(name, text)]
        text = (NANO / "NanoMenuShaders.cpp").read_text(encoding="utf-8")
        plain = re.search(r'std::string\("(#define \w+)\\n"\) \+ TEXT_FRAGMENT_SHADER;', text)
        self.assertIsNotNone(plain, "initShaders' text program without derivatives")
        built += [p._replace(variable="plain text", fragment=plain.group(1) + "\n" + p.fragment)
                  for p in built if p.variable == "mTextProgram"]
        with tempfile.TemporaryDirectory() as tmp:
            for p in built:
                files = []
                for stage, source in (("vert", p.vertex), ("frag", p.fragment)):
                    files.append(os.path.join(tmp, "shader." + stage))
                    Path(files[-1]).write_text("#version 100\n" + source, encoding="utf-8")
                with self.subTest(file=p.where, program=p.variable):
                    r = subprocess.run([validator, "-l"] + files, capture_output=True, text=True, timeout=60)
                    self.assertEqual(r.returncode, 0, r.stdout + r.stderr)


if __name__ == "__main__":
    unittest.main()
