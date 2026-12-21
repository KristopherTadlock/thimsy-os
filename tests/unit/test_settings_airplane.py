"""Settings > Network & Internet > Airplane Mode turns the radios, as the Quick Menu's Airplane Mode
does (owner's answer of 2026-12-11; Thimsy Linux's PARITY PA-89). The Settings tree's toggle used to
store global airplane_mode_on only, which turns no radio: Android's connectivity service turns the
radios on its broadcast, which `cmd connectivity airplane-mode` sends. The toggle now runs that
command after its write, off the render thread.

On the fork (CU-SYNC54) both rows, the Settings tree's toggle and the XMB menu's, share one helper,
NanoMenu::airplaneModeApply, which turns the radios through the Radios seam (platform/seams/Radios.h:
the firmware runs the command, Linux turns the radios through SystemActions), latest toggle wins
(settingrows::LatestToggle). The source is what the release ships of NanoMenuSettingsTree.cpp.
"""
import unittest

from tests import util
from tests.unit import test_screen_arrangement as arrangement

REL_TREE = "frameworks/base/cmds/gammaos-nano/NanoMenuSettingsTree.cpp"
REL_XMB = "frameworks/base/cmds/gammaos-nano/NanoMenuPS3Menu.cpp"


class SettingsTreeAirplaneMode(util.TestCase):
    @classmethod
    def setUpClass(cls):
        patch = util.thimsy_patch(text=True)
        cls.post = arrangement.shipped_text(patch, REL_TREE)
        cls.xmb = arrangement.shipped_text(patch, REL_XMB)
        if cls.post is None or cls.xmb is None:
            raise unittest.SkipTest("no shipped NanoMenuSettingsTree.cpp / NanoMenuPS3Menu.cpp")

    def toggle(self):
        # settingsToggleValue from the write's cache update to the ROM rescan that follows it.
        return arrangement.block(self.post, "void NanoMenu::settingsToggleValue(int nodeIdx) {", "// ROM scan-behaviour")

    def apply(self):
        return arrangement.block(self.post, "void NanoMenu::airplaneModeApply(bool on) {", "\n}\n")

    def test_the_toggle_runs_the_quick_menus_command_after_its_write(self):
        body = self.toggle()
        # The write (writeSettingValue) comes first; then the shared helper turns the radios.
        self.assertLess(body.index("writeSettingValue(n.source, n.key, newVal);"),
                        body.index("if (effect == settingrows::ToggleEffect::AirplaneMode) airplaneModeApply(!isOn);"))
        self.assertIn("nanoseam::radios::setAirplaneMode(on);", self.apply())

    def test_both_rows_share_the_helper(self):
        # The XMB menu's row runs the same helper, so both rows act alike (OA-4).
        self.assertIn("airplaneModeApply(on);", self.xmb)

    def test_the_stored_value_decides_one_toggle_at_a_time(self):
        # Review 52: each thread applies airplane_mode_on as it is when it runs, one at a time, so two quick
        # toggles can't leave the radios the opposite of the row. On (1) enables airplane mode.
        body = self.apply()
        self.assertIn("static std::mutex order;", body)
        self.assertIn("std::lock_guard<std::mutex> lk(order);", body)
        # Latest toggle wins: a superseded toggle applies nothing (review 52).
        self.assertIn("const unsigned gen = latest.next();", body)
        self.assertIn("if (latest.current(gen)) nanoseam::radios::setAirplaneMode(on);", body)

    def test_the_command_runs_off_the_render_thread(self):
        self.assertIn("std::thread([on, gen] {", self.apply())
        self.assertIn("}).detach();", self.apply())
