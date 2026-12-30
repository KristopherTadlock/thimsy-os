# SPDX-License-Identifier: MIT
"""The volume and brightness bar over a game is drawn with the UI's blending (CU-VOLUME-BAR-1).

What the blending does to the picture is NanoHudPark_test's; this holds the call in the parked frame,
which no host test draws with real pixels."""

import re
import unittest
from pathlib import Path

NANO = Path(__file__).resolve().parents[2] / "nano"


def body(text, head):
    start = text.index(head)
    return text[start:text.index("\n}\n", start)]


class VolumeBar(unittest.TestCase):
    def test_parked_bars_set_their_blending_before_they_draw(self):
        text = (NANO / "NanoMenuRender.cpp").read_text(encoding="utf-8")
        fn = body(text, "void NanoMenu::drawParkedHudBars() {")
        blend = re.search(r"^\s*setUiBlend\(\);", fn, re.M)
        self.assertIsNotNone(blend)
        self.assertLess(blend.start(), fn.index("renderBrightnessBar();"))
        self.assertLess(blend.start(), fn.index("renderVolumeBar();"))

    def test_the_homes_bar_counts_a_held_keys_repeats(self):
        text = (NANO / "NanoMenuInput.cpp").read_text(encoding="utf-8")
        self.assertRegex(text, r"hudpark::keyStepsBar\(ev\.value, nanoseam::hud::present\(\)\)")


if __name__ == "__main__":
    unittest.main()
