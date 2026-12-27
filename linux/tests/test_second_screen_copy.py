# SPDX-License-Identifier: MIT
"""The copy that turns Nano's canvas onto the second screen names the right pixel.

nano/platform/linux/SecondScreenSeam.cpp draws a pass into a canvas and copies it, one texel to one
pixel with NEAREST, onto a monitor of up to 1920x1080 (Display.h, kMaxOutputWidth). A position that is
off by half a texel shows the neighbouring column instead. GLSL ES 1.00 (4.5.2) promises a relative
precision of 2^-10 for mediump and 2^-16 for highp.

Nothing here runs a GPU or a compiler.
"""
from __future__ import annotations

import re
import unittest
from pathlib import Path

SEAM = Path(__file__).resolve().parents[2] / "nano/platform/linux/SecondScreenSeam.cpp"
RELATIVE = {"mediump": 2.0 ** -10, "highp": 2.0 ** -16}


def off_by(side: int, precision: str) -> float:
    """How far, in texels, the last pixel's position may be off on a side of SIDE pixels."""
    return (side - 0.5) * RELATIVE[precision]


class SecondScreenCopy(unittest.TestCase):
    def test_every_column_of_a_full_hd_monitor_is_its_own(self) -> None:
        text = SEAM.read_text(encoding="utf-8")
        shader = re.search(r"kFs\[\] =(.*?);\n\s*const GLuint", text, re.S)
        self.assertIsNotNone(shader)
        default = re.search(r"precision (\w+) float;", shader.group(1)).group(1)
        varying = re.search(r"varying (?:(\w+) )?vec2 vUv;", shader.group(1))
        self.assertIsNotNone(varying)
        self.assertLess(off_by(1920, varying.group(1) or default), 0.5)

    def test_mediump_is_too_little_there(self) -> None:
        """What the test above is there for."""
        self.assertGreater(off_by(1920, "mediump"), 0.5)


if __name__ == "__main__":
    unittest.main()
