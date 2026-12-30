"""padmerge56 review round 6, provisioning (R2C-1, R2C-2).

- R2C-1  the microSD settings sync putting back an emulator's settings file from before the player slots: its
         player bindings are written again, once (CardCopy in tests/fixtures/nano_hotkeys/r6_provision_test.cpp,
         with the shipped rules and the sync's own write step, taken from NanoSdMove.cpp).
- R2C-2  the arcade remap and Dolphin's launch step get the config lock between two passes of the multitap table
         (LaunchStep), and a pass ends on a slow card too (NanoRaMultitap_test.cpp APassEndsWhenItsTimeIsUp,
         run by test_nano_units.py test_ra_multitap).
- R2C-3  going back to an older build is a release note: nothing to test.
"""
import os
import shutil
import tempfile

from tests import util
from tests.unit import test_nano_units as units
from tests.unit.test_padmerge56_fix_r5_prov import FIXTURE, FLAGS, event_hub_descriptor

SLOTS = [event_hub_descriptor(0x045e, 0x0b13, "thimsy-player-%d" % n, "Thimsy Player %d" % n) for n in range(1, 17)]
CASES = ("CardCopy.FromBeforeTheSlotsGetsItsPlayersAgain", "CardCopy.AUsersOwnChoiceInItIsKept",
         "CardCopy.ThatNamesASlotKeepsTheUsersNone", "CardCopy.SettingsSetOnceAreNotForcedAgain",
         "CardCopy.TheRecordGoesWithTheFile", "LaunchStep.GetsTheLockBetweenMultitapPasses",
         "LaunchStep.DoesNotWaitWithoutEnd")


def to_app_step(sync):
    """The statement of emuSettingsSync that writes the card's text into the app (its only use of appFileWrite
    with a file's text `t`)."""
    at = sync.index("appFileWrite(f.a, t, run)")
    start = sync.rindex("ok = ok && ", 0, at)
    return sync[start:sync.index("if (ok) {", at)]


class Provisioning(util.TestCase):
    def test_card_copies_and_launch_steps(self):
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
        patch = util.thimsy_patch(text=True)
        rels = ("NanoHotkeys.h", "NanoHotkeys.cpp", "NanoHotkeyCombo.h", "NanoJson.h", "NanoJson.cpp",
                "NanoProvisionFile.h", "NanoProvisionFile.cpp", "NanoHotkeysRun.cpp")
        texts = units.sources_or_skip(self, rels, patch)
        step = to_app_step(units.section_new_side(patch, f"{units.NANO}/NanoSdMove.cpp"))
        with tempfile.TemporaryDirectory(prefix="thimsy-r6prov-") as work:
            for rel, text in list(zip(rels, texts)) + [("r6_to_app.inc", step)]:
                with open(os.path.join(work, rel), "w", encoding="utf-8") as f:
                    f.write(text)
            exe = os.path.join(work, "r6prov")
            self.assertOk(util.run(["g++"] + FLAGS + ["-pthread", "-I", os.path.join(FIXTURE, "stubs"), "-I",
                                                      units.GTEST, "-I", work,
                                                      os.path.join(FIXTURE, "r6_provision_test.cpp")]
                                  + [os.path.join(work, r) for r in rels if r.endswith(".cpp")]
                                  + util.nano_rust(work) + ["-o", exe],
                                  timeout=300))
            proc = util.run([exe], timeout=120,
                            env=dict(os.environ, THIMSY_HOTKEYS=os.path.join(util.MODS, "hotkeys"),
                                     THIMSY_WORK=work, THIMSY_SLOTS=" ".join(SLOTS)))
        self.assertOk(proc)
        for name in CASES:
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
