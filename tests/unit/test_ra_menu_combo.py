"""RetroArch's own menu combo following the hotkey combo (hotkey_combo_plan.md D6): Nano's
raComboSync (NanoHotkeys.cpp, as the patch ships it), built with g++ beside
tests/fixtures/nano_hotkeys and run over real config files. The rules for one pass are also held to
the devkeys cases (NanoHotkeyCombo.h raComboPass, test_nano_units.py test_hotkey_combo).
"""
import os
import re
import shutil

from tests import util
from tests.unit import test_nano_units as units

FIXTURE = os.path.join(util.TESTS, "fixtures", "nano_hotkeys")
TESTS = ("RaMenuCombo.MovesToHoldStartAndBack", "RaMenuCombo.UniversalHotkeysOffPutsItBack",
         "RaMenuCombo.ACopyOfAMovedConfigIsPutBack", "RaMenuCombo.TheUsersValuesStay",
         "RaMenuCombo.NotWhileRetroArchRuns", "RaMenuCombo.NotWhileRetroArchIsBeingLaunched",
         "RaMenuCombo.NoStickClicksKeepsItWhereRetroArchShipsIt",
         "CoreOptions.AMissingFileIsMadeWithTheValue", "CoreOptions.TheUsersValueStays",
         "CoreOptions.NotWhileRetroArchRunsButWithHotkeysOff")


class Sync(util.TestCase):
    def test_ra_menu_combo_sync(self):
        """2 becomes 7 while the combo is L3 + R3 and Universal Hotkeys is on, and comes back when
        either changes, in RetroArch's default config and the one its launches pass. A copy of a
        moved config (RetroArch's folder moved to the card, or back) is put back too: the marker is
        one for all the files. The user's own values stay, and nothing is done while RetroArch runs. On a
        device without stick clicks a stored L3 + R3 is Start + Select, so nothing moves."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        patch = util.thimsy_patch(text=True)
        rels = ("NanoHotkeys.h", "NanoHotkeys.cpp", "NanoHotkeyCombo.h", "NanoJson.h", "NanoJson.cpp",
                "NanoProvisionFile.h", "NanoProvisionFile.cpp")
        work = self.path("src")
        os.makedirs(work)
        for rel, text in zip(rels, units.nano_sources(rels, patch)):
            if text is None:
                self.skipTest(f"neither the AOSP tree nor the patch has {rel}")
            with open(os.path.join(work, rel), "w", encoding="utf-8") as f:
                f.write(text)
        exe = self.path("ra_combo")
        stubs = os.path.join(FIXTURE, "stubs")
        self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Werror", "-I", stubs, "-I", units.GTEST, "-I", work,
                                os.path.join(FIXTURE, "ra_combo_test.cpp"), os.path.join(work, "NanoHotkeys.cpp"),
                                os.path.join(work, "NanoJson.cpp"),
                                os.path.join(work, "NanoProvisionFile.cpp"), "-o", exe], timeout=300))
        cfgs = self.path("cfgs")
        os.makedirs(cfgs)
        proc = self.assertOk(util.run([exe], env=dict(os.environ, THIMSY_WORK=os.path.realpath(cfgs))))
        self.assertRegex(proc.stdout, r"\n\d+ tests, 0 failed\n$")
        for name in TESTS:
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertFalse(re.search(r"FAILED", proc.stdout))
