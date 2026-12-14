"""Linux's two notices in NanoMenuOta.cpp: the update's result and the wrong-device card (review
fixes for #64 and #71).

The update's result (otaResultNoticeTick) opens System Update's dialog once the home has nothing else
up. Its guard named the boot screen, a dialog, the Quick Menu and a pop-up, but not the setup wizard
or the other states that own the buttons (an option chooser, the keyboard, a player, a wizard), so the
dialog could open over one of them.

The wrong-device card (boardStopTick) counts down and powers off. The platform's power-off returns at
once (Linux asks thimsy-session), and the tick cleared its own trigger before asking, so a request
that was not carried out left a dialog with no buttons up for good. It now asks again.

Read from Nano's sources: nothing is built or drawn here (NanoMenuOta.cpp needs the GL headers).
"""
import re

from tests import util
from tests.unit import test_nano_units as units
from tests.unit import test_screen_arrangement as arrangement


def function_body(text, signature):
    start = text.index(signature)
    return text[start:text.index("\n}\n", start)]


def code(text):
    """TEXT without // comments, its whitespace squeezed."""
    return re.sub(r"\s+", " ", "\n".join(line.split("//", 1)[0] for line in text.split("\n")))


class OtaNotices(util.TestCase):
    def sources(self, *names):
        patch = util.slurp(arrangement.PATCH, text=True)
        return units.sources_or_skip(self, list(names), patch)

    def test_the_result_waits_for_the_home(self):
        ota, render = self.sources("NanoMenuOta.cpp", "NanoMenuRender.cpp")
        tick = code(function_body(ota, "void NanoMenu::otaResultNoticeTick() {"))
        guard = re.search(r"if \(([^{;]*)\) return; char body\[512\];", tick)
        self.assertIsNotNone(guard, tick)
        terms = {t.strip() for t in guard.group(1).split("||")}
        self.assertEqual(terms, {"mBootScreenActive", "mSetupWizardActive", "mOverlayMode", "mPromptStandalone",
                                 "mPs3DlgActive", "quickMenuOpen()", "ndsInModal()"})
        # A result that waits is not a poll used up: the count is only for "no result yet".
        self.assertLess(tick.index("if (++mOtaResultPolls >= kOtaResultPolls) mOtaResultDone = true;"),
                        tick.index(guard.group(0)))
        # ndsInModal is a state check on every theme (the name is the DSi home's).
        modal = code(function_body(render, "bool NanoMenu::ndsInModal() const {"))
        for state in ("mPs3OptActive", "mOskActive", "mVidActive", "mMpActive", "mPvActive", "mPs3WizActive"):
            self.assertIn(state, modal)
        self.assertNotIn("mNdsTheme", modal)

    def test_the_wrong_device_power_off_is_asked_again(self):
        (ota,) = self.sources("NanoMenuOta.cpp")
        tick = code(function_body(ota, "void NanoMenu::boardStopTick() {"))
        self.assertIn('} else if (now >= mBoardStopOffAtMs) { mBoardStopOffAtMs = now + kBoardStopRetryMs; '
                      'prepareShutdown("shutdown"); return; }', tick)
        self.assertNotIn("mBoardStopModel.clear()", tick)   # that made the tick stop for good
        self.assertRegex(ota, r"constexpr int64_t kBoardStopRetryMs = \d+;")
