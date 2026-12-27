"""RetroArch's own menu combo following the hotkey combo (hotkey_combo_plan.md D6): Nano's
raComboSync (NanoHotkeys.cpp, as the patch ships it), built with g++ beside
tests/fixtures/nano_hotkeys and run over real config files; and Thimsy's default for it on Linux, L1 + R1 +
Start + Select, which its config gets once from the shipped profile's rule. The rules for one pass are also held to
the devkeys cases (NanoHotkeyCombo.h raComboPass, test_nano_units.py test_hotkey_combo).
"""
import json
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
         "RaMenuDefault.RetroArchsOwnBecomesL1R1StartSelectOnce",
         "RaMenuDefault.TheSevenNanoMovedBecomesItTooAndTheMarkerGoes",
         "RaMenuDefault.TheUsersOwnValuesStay", "RaMenuDefault.L3R3PickedLaterStillMoves",
         "RaMenuDefault.NotWhileRetroArchRuns", "RaMenuDefault.WithUniversalHotkeysAndControllerEnableOff",
         "RaMenuDefault.LinuxAlsoTakesNoneAndAMissingLineOnce", "RaMenuDefault.TheRightButtonConfirmsOnce",
         "CoreOptions.AMissingFileIsMadeWithTheValue", "CoreOptions.TheUsersValueStays",
         "CoreOptions.NotWhileRetroArchRunsButWithHotkeysOff")


KEY = "input_menu_toggle_gamepad_combo"


def rule_profile(rel):
    """A profile with only the menu combo's rule of the shipped one, its file left for the test to name."""
    with open(os.path.join(util.ROOT, *rel.split("/")), encoding="utf-8") as f:
        profile = json.load(f)
    rule, = [r for r in profile["provision"] if KEY in r.get("values", {})]
    return json.dumps({"id": "retroarch", "packages": ["com.retroarch.aarch64"],
                       "provision": [dict(rule, file="@DEF@")]})


class Sync(util.TestCase):
    def test_linux_has_the_default_and_android_keeps_l3_r3(self):
        """Linux: the profile's rule brings 3 to a config that is there already (its first boot's file has it:
        linux/tests/test_retroarch_config.py). Android: neither the image nor the profile sets the combo, as
        long as Select is RetroArch's hotkey button in the shipped config. RetroArch 1.22.2 stops reading the
        pad's buttons input_hotkey_block_delay (5) frames after that button goes down (input_driver.c
        input_keys_pressed), and its gamepad combo is tested on those buttons (runloop.c), so L1 + R1 + Start +
        Select would not open the menu there, and Select + R1 is its fast forward."""
        rule, = json.loads(rule_profile("mods/hotkeys/linux/retroarch.json"))["provision"]
        self.assertEqual((rule["mode"], rule["always"]), ("onceIfDefault", True))
        self.assertEqual(rule["values"], {KEY: "3", "menu_swap_ok_cancel_buttons": "false"})
        header = util.slurp(os.path.join(util.ROOT, "nano", "NanoHotkeyCombo.h"), text=True)
        self.assertIn('kRaComboDefault = "3";', header)
        shipped = util.slurp(os.path.join(
            util.ROOT, "nano/test/fixtures/buttonmap/retroarch/shipped/data/media/0/Android/data/"
            "com.retroarch.aarch64/files/retroarch.cfg"), text=True)
        self.assertIn('input_enable_hotkey_btn = "109"\n', shipped)
        self.assertIn('%s = "2"\n' % KEY, shipped)
        for rel in ("mods/10-update-emulators.sh", "mods/hotkeys/retroarch.json"):
            self.assertNotIn(KEY, util.slurp(os.path.join(util.ROOT, *rel.split("/")), text=True), rel)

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
        proc = self.assertOk(util.run([exe], env=dict(
            os.environ, THIMSY_WORK=os.path.realpath(cfgs),
            THIMSY_LINUX_RULE=rule_profile("mods/hotkeys/linux/retroarch.json"))))
        self.assertRegex(proc.stdout, r"\n\d+ tests, 0 failed\n$")
        for name in TESTS:
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        self.assertFalse(re.search(r"FAILED", proc.stdout))
