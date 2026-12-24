# SPDX-License-Identifier: MIT
"""The two copies that bring the Quick Menu onto the screen over a game stay sharp.

Nano's canvas goes into a menu buffer (nano/platform/linux/display/OverlayPlaneEgl.cpp), and on path
(c) the hook draws that buffer over the game's frame (linux/src/libthimsy-plane/src/shell/menu_quad.c).
Both are one texel to one pixel through LINEAR textures, so a position that is off by a part of a texel
mixes that much of the neighbouring pixel into each one. GLSL ES promises only 16-bit floats for
mediump, and a GPU may take it at its word where another, or a software renderer, does not: the test
works the positions out in the precision each shader asks for.

Nothing here runs a GPU or a compiler.
"""
from __future__ import annotations

import re
import struct
import unittest
from pathlib import Path
from typing import Dict

REPO = Path(__file__).resolve().parents[2]

# The shader's name in each file, and the positions it samples at.
COPIES = {
    "nano/platform/linux/display/OverlayPlaneEgl.cpp": ("kFragmentShader", {"vCanvas", "vTarget"}),
    "linux/src/libthimsy-plane/src/shell/menu_quad.c": ("kFrag", {"vUv"}),
}
# Lengths of a side: the handhelds' panels, and monitors up to 4K.
SIDES = (480, 640, 720, 1080, 1280, 1366, 1440, 1920, 2160, 2560, 3840)
FORMAT = {"mediump": "e", "highp": "f"}   # struct's 16-bit and 32-bit floats
WEIGHT = 1 / 256   # a GPU's LINEAR weights have 8 bits: less than this mixes nothing in


def shader(path: str, name: str) -> str:
    """The text of the C string constant NAME."""
    text = (REPO / path).read_text(encoding="utf-8")
    m = re.search(r"\b%s\s*(?:\[\])?\s*=\s*((?:\s*\"(?:[^\"\\]|\\.)*\")+)\s*;" % name, text)
    assert m, "%s in %s" % (name, path)
    return "".join(re.findall(r"\"((?:[^\"\\]|\\.)*)\"", m.group(1))).replace("\\n", "\n")


def varyings(src: str) -> Dict[str, str]:
    """Each vec2 varying's precision on a GPU with highp in fragment shaders (every supported one)."""
    default, taken, out = "", True, {}
    for line in src.split("\n"):
        if line == "#ifdef GL_FRAGMENT_PRECISION_HIGH":
            taken = True
        elif line == "#else":
            taken = False
        elif line == "#endif":
            taken = True
        elif line.startswith("#"):
            raise AssertionError("a directive this test does not read: " + line)
        elif taken:
            m = re.fullmatch(r"precision (\w+) float;", line)
            if m:
                default = m.group(1)
            m = re.fullmatch(r"varying (?:(\w+) )?vec2 (\w+);", line)
            if m:
                out[m.group(2)] = m.group(1) or default
    return out


def mixed_in(side: int, precision: str) -> float:
    """The largest part of a neighbouring texel in any pixel of a one-to-one copy SIDE pixels long."""
    f = FORMAT[precision]
    return max(abs(struct.unpack(f, struct.pack(f, (i + 0.5) / side))[0] * side - (i + 0.5)) for i in range(side))


class MenuCopies(unittest.TestCase):
    def test_a_menu_pixel_is_one_canvas_pixel(self) -> None:
        for path, (name, want) in COPIES.items():
            got = varyings(shader(path, name))
            self.assertEqual(set(got), want, path)
            for varying, precision in got.items():
                for side in SIDES:
                    with self.subTest(path=path, varying=varying, side=side):
                        self.assertLess(mixed_in(side, precision), WEIGHT)

    def test_sixteen_bits_are_too_few_on_the_smallest_panel(self) -> None:
        """What the test above is there for; without this it could pass by counting wrongly."""
        self.assertAlmostEqual(mixed_in(640, "mediump"), 0.125)
        self.assertGreater(mixed_in(1920, "mediump"), 0.4)


if __name__ == "__main__":
    unittest.main()
