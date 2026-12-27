"""What an instance of Nano that init starts again must do before anything else, and what must stay away while
Android's flasher (gammaos-ota) has the screen. The rule itself, nanoota::flasherHasScreen, has its cases in
nano/test/unit/NanoOtaRules_test.cpp; here is where it is asked. Text checks on nano/: nothing is built.
Fork-only. Run with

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

    def test_the_overlay_does_not_come_back_over_the_flasher(self):
        """System Update started after a game: the home is the overlay, which init starts again."""
        main = nano("main.cpp")
        overlay = main[main.index("if (overlayMode) {"):main.index('ALOGI("GammaOS Nano: starting in OVERLAY mode')]
        self.assertRegex(overlay, r'property_get\("init\.svc\.gammaos-ota", flasher, ""\);\s+'
                                  r'if \(nanoota::flasherHasScreen\(flasher, property_get_bool\('
                                  r'"sys\.gammaos\.ota\.staged", false\)\)\) \{[^}]*return 0;\s+\}')
        rc = nano("gammaos-nano.rc")
        service = re.search(r"(?m)^service gammaos-nano-overlay .*\n((?:    .*\n)+)", rc).group(1)
        self.assertNotIn("oneshot", service)   # why the guard is needed

    def test_the_cpu_quick_menu_does_not_open_over_the_flasher(self):
        """With show_overlay still 1 and the overlay staying away, nano-rescue would take it for dead; so it
        would in the seconds between the flasher's end and init's next start of the overlay."""
        self.assertRegex(nano("rescue/nano_rescue.cpp"),
                         r'const bool flasher = nanoota::flasherHasScreen\(GetProperty\("init\.svc\.gammaos-ota", ""\),\s+'
                         r'propBool\("sys\.gammaos\.ota\.staged"\)\);\s+'
                         r'in\.setupActive = mFlasherScreen\.overlayAway\(flasher, monoMs\(\)\) \|\| '
                         r'propBool\("sys\.gammaos\.nano\.setup_active"\);')

    def test_the_flashers_two_keys_are_the_ones_nano_starts_it_with(self):
        self.assertIn("on property:sys.gammaos.ota.prestage=1\n    start gammaos-ota\n", nano("gammaos-nano.rc"))
        self.assertIn('property_get_bool("sys.gammaos.ota.staged", false)', nano("platform/firmware/Updater.cpp"))


if __name__ == "__main__":
    unittest.main()
