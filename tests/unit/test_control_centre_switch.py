"""The Control Centre's switch on two-screen devices (the owner, 2026-12-23): off by default, beside its
Double Tap and Timeout, taken up without a restart, and off gives back all that it took.

The menu and the overlay's loop need the whole Nano, so the wiring is read from the source, as
test_no_wifi_rows.py does. That Linux's settings table holds the key is test_nano_ratchets.py's check.
"""
import os
import re
import unittest

from tests import util
from tests.unit import test_dual_screen as dual

NANO = os.path.join(util.ROOT, "nano")
KEY = "persist.gammaos.nano.ps3xmb.controlcenter"


def read(name):
    return util.slurp(os.path.join(NANO, name), text=True)


class ControlCentreSwitch(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.menu = read("NanoMenuPS3Menu.cpp")
        cls.core = read("NanoMenu.cpp")
        cls.panel = read("NanoControlCenter.cpp")
        cls.active = dual.function(cls.panel, "bool NanoMenu::controlCenterActive() {")

    def test_the_row(self):
        data = read("NanoMenuPS3Data.h")
        rows = re.findall(r'(?m)^  \{"(Control Centre[^"]*)",22,"[^"]*","([^"]*)"', data)
        self.assertEqual(rows, [("Control Centre", "Off"), ("Control Centre Double Tap", "Off"),
                                ("Control Centre Timeout", "30 seconds")])
        self.assertIn('{"Control Centre", SettingSource::kProp, "%s", "0", "0:Off,1:On"},' % KEY, self.menu)

    def test_only_on_two_screens(self):
        """By the device, as controlCenterActive asks: mNdsHadSecondary is only set while the DSi theme
        draws, so with the XMB, Minima or ES-DE the row was never there."""
        body = dual.function(self.menu, "bool NanoMenu::themeSettingRowVisible(const char* name) const {")
        self.assertRegex(body, r'if \(is\("Control Centre"\) \|\| is\("Control Centre Double Tap"\) \|\| '
                               r'is\("Control Centre Timeout"\)\)\s+return hasSecondaryDisplay\(\) && '
                               + re.escape("nanoplat::get().has(nanoplat::Cap::ControlCenter);"))

    def test_read_live(self):
        """The home's Settings and the overlay are two processes: the overlay sees the change by the
        property itself, not by a copy from its start."""
        switch = dual.function(self.panel, "static bool ccSwitchOn() {")
        self.assertIn('__system_property_find("%s")' % KEY, switch)
        self.assertRegex(switch, r"if \(!sOnRead \|\| serial != sOnSerial\) \{[^}]*"
                         + re.escape('sOn = property_get_bool("%s", false);' % KEY))
        self.assertNotIn(KEY, self.core)

    def test_nothing_is_asked_while_it_is_off(self):
        """The parked overlay asks at each wake over a game, on every device."""
        off = self.active.index("if (!ccSwitchOn()) return false;")
        for asked in ("Cap::ControlCenter", "show_overlay", "hasSecondaryDisplay()"):
            self.assertGreater(self.active.index(asked), off, asked)

    def test_off_gives_everything_back(self):
        start = self.core.index("// Not showing the control center: hide its secondary layer")
        end = self.core.index("hideControlCenterLayer();", start)
        gone = self.core[start:end]
        for call in ("ccSetFocusDisplay(-1);", 'property_set("sys.gammaos.nano.cc.active", "0");',
                     "ccRestoreBacklightIfSlept();", "mCcForceVisible = false;"):
            self.assertIn(call, gone)
        # The app opened on the bottom screen goes, and the game that runs on has its buttons and touches:
        # ccEndBottomApp leaves drop_input at 1. The Quick Menu being raised is no end of the app.
        self.assertRegex(gone, r'if \(!mCcBottomApp\.empty\(\) && !property_get_bool\("sys\.gammaos\.nano\.'
                               r'show_overlay", false\)\) \{\s+ccCloseBottomApp\(\);\s+if \(property_get_bool\('
                               r'"sys\.gammaos\.nano\.app_launched", false\)\)\s+property_set\('
                               r'"sys\.gammaos\.nano\.drop_input", "0"\);')

    def test_off_at_the_home_or_in_the_quick_menu(self):
        """The part above does not run while the overlay is up, and the overlay stays up as the home: the
        app opened from the panel was stopped only once the next game was in front, that game itself when
        it ran in the same app."""
        self.assertRegex(self.core, r"if \(mOverlayShown\) \{[^}]*ccSwitchedOffTick\(\); \}")
        tick = dual.function(self.panel, "void NanoMenu::ccSwitchedOffTick() {")
        self.assertIn("if (mCcBottomApp.empty() || ccSwitchOn()) return;", tick)
        self.assertIn("ccCloseBottomApp();", tick)
        # The rule itself: NanoControlCenterRules_test.cpp.
        self.assertIn("ccEndBottomApp(nanocc::stopsBottomApp(mCcBottomApp, mainApp,",
                      dual.function(self.panel, "void NanoMenu::ccCloseBottomApp() {"))


if __name__ == "__main__":
    unittest.main()
