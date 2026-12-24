"""What an instance of Nano that init starts again must do before anything else. Text checks on nano/: nothing
is built. Fork-only. Run with

  python3 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_nano_restart.py
"""
from __future__ import annotations

import os
import re
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))


def nano(rel: str) -> str:
    with open(os.path.join(ROOT, "nano", *rel.split("/")), encoding="utf-8") as f:
        return f.read()


class NanoRestart(unittest.TestCase):
    def test_a_menu_that_died_leaves_no_fixed_performance(self):
        """The overlay hung with its menu up, the player left through the CPU Quick Menu and nano-rescue
        restarted it hidden: nothing else would turn fixed performance off during the game."""
        text = nano("NanoMenu.cpp")
        setup = text[text.index("status_t NanoMenu::readyToRunSetup() {"):]
        clear = re.search(r'if \(property_get_bool\("sys\.gammaos\.nano\.fixedperf", false\)\)\s+'
                          r'property_set\("sys\.gammaos\.nano\.fixedperf", "0"\);', setup)
        self.assertIsNotNone(clear)
        # Before anything that waits on SurfaceFlinger or the GPU, which may still be stuck.
        self.assertLess(clear.start(), setup.index("retroarchConfigWatchStart();"))


if __name__ == "__main__":
    unittest.main()
