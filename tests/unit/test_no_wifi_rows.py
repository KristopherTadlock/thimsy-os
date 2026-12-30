"""The Wi-Fi settings hide on a device without Wi-Fi (Cap::Wifi; the owner, 2026-12-23), and Bluetooth's
device screens on one without Bluetooth (Cap::Bluetooth), as the
Bluetooth switch and Wireless Debugging do: every place in the menus asks the one capability.

The rules themselves run in nano/test/unit (menu_rows_caps_test.cpp, NanoSetupRules_test.cpp),
nano/platform/linux/tests (capabilities_test.cpp, settings_test.cpp) and thimsy-session's
modules/tests/wlan.rs. The menu builders need the Android tree, so what each asks is read from the source.
"""
import os
import re
import unittest

from tests import util
from tests.unit import test_dual_screen as dual

NANO = os.path.join(util.ROOT, "nano")
HAS = "nanoplat::get().has(nanoplat::Cap::Wifi)"


def read(name):
    return util.slurp(os.path.join(NANO, name), text=True)


class NoWifiRows(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.menu = read("NanoMenuPS3Menu.cpp")

    def test_the_quick_menu_switch(self):
        items = dual.function(self.menu, "void NanoMenu::buildQuickMenuItems(std::vector<Ps3Item>& out) {")
        self.assertRegex(items, re.escape("mQuickWifiShown = %s;" % HAS) +
                         r'\s+if \(mQuickWifiShown\) quickLeafItem\(out, "Wi-Fi",')

    def test_a_stick_plugged_in_rebuilds_the_quick_menu(self):
        """At the home's root the columns are built again; a Quick Menu opened from elsewhere is too."""
        changed = "if (mQuickWifiShown != %s) " % HAS
        # Columns that were never built have nothing out of date (CU-ARCD-23 builds them ahead).
        self.assertIn("if (mPs3MenuBuilt && mQuickWifiShown != %s) mPs3CatsStale = true;" % HAS, read("NanoMenu.cpp"))
        toggle = dual.function(self.menu, "void NanoMenu::toggleQuickMenu() {")
        self.assertIn(changed + "quickMenuRefresh();", toggle)
        self.assertLess(toggle.index(changed), toggle.index("quickMenuLand("))   # which reads the row to land on

    def test_the_network_settings_rows(self):
        """Read with fresh answers: the construction's mRowCaps would miss a stick plugged in later."""
        body = dual.function(self.menu, "static bool ps3FeatureRowAvailable(const char* name) {")
        self.assertIn("return menurows::featureRowShown(name, NanoMenu::platformRowCaps());", body)
        self.assertNotIn("mRowCaps.wifi", self.menu)
        data = read("NanoMenuPS3Data.h")
        for row in ("Internet Connection", "Internet Connection Settings"):
            self.assertIn('{"%s",' % row, data)

    def test_the_settings_trees_wifi_screen(self):
        tree = read("NanoMenuSettingsTree.cpp")
        self.assertIn('b.screen("wifi", "Wi-Fi", 0);', tree)
        body = dual.function(tree, "static bool settingsHintAvailable(const std::string& id) {")
        self.assertIn('if (id == "wifi") return %s;' % HAS, body)

    def test_bluetooths_device_screens(self):
        """They hide on a device without Bluetooth, as the switch does. Accessory Settings has no other row
        in a build without the PS3's dead ones, so it hides too instead of opening empty."""
        has = "platform.has(nanoplat::Cap::Bluetooth);"
        body = dual.function(self.menu, "static bool ps3FeatureRowAvailable(const char* name) {")
        self.assertRegex(body, r'"Accessory Settings"\) \|\| !strcmp\(name, "Manage Bluetooth® Devices"\)\)\s+return ' +
                         re.escape(has))
        data = read("NanoMenuPS3Data.h")
        self.assertRegex(data, r"#ifndef NANO_XMB_HIDE_LEGACY\n#define NANO_XMB_HIDE_LEGACY 1\n")
        table = re.search(r"kAccessoryCh\[\] = \{\n(.*?)\n\};", data, re.S).group(1)
        shown = re.sub(r"(?s)#if !NANO_XMB_HIDE_LEGACY.*?#endif", "", table)
        self.assertEqual(re.findall(r'(?m)^  \{"([^"]+)"', shown), ["Manage Bluetooth® Devices"])
        tree = read("NanoMenuSettingsTree.cpp")
        self.assertIn('b.screen("bt", "Bluetooth", 1);', tree)
        self.assertIn('if (id == "bt") return nanoplat::get().has(nanoplat::Cap::Bluetooth);',
                      dual.function(tree, "static bool settingsHintAvailable(const std::string& id) {"))

    def test_the_control_centers_tile(self):
        """Neither drawn nor tapped, and the baked layer is made again when the answer changes."""
        cc = read("NanoControlCenter.cpp")
        self.assertIn("if (act == A_WIFI)  return %s;" % HAS, dual.function(cc, "bool ccTileShown(int act) {"))
        sig = dual.function(cc, "NanoMenu::CcStaticSig NanoMenu::ccStaticSignature() const {")
        self.assertIn("if (!ccTileShown(A_WIFI)) s.tile[7] = 3;", sig)
        tiles = re.search(r"const CcTileDef CC_TILE\[8\] = \{(.*?)\n\};", cc, re.S).group(1)
        self.assertEqual(re.findall(r"\bA_\w+", tiles).index("A_WIFI"), 7)

    def test_the_setup_page(self):
        setup = read("NanoMenuSetupWizard.cpp")
        on = dual.function(setup, "void NanoMenu::advanceSetupStep() {")
        self.assertIn("next = setuprules::skipWifiPage(next, %s, SETUP_WIFI, SETUP_TIMEZONE);" % HAS, on)
        self.assertLess(on.index("skipWifiPage"), on.index("setupGoTo("))
        back = dual.function(setup, "void NanoMenu::goBackSetupStep() {")
        self.assertIn("prev = setuprules::skipWifiPage(prev, %s, SETUP_WIFI, SETUP_LANGUAGE);" % HAS, back)
        self.assertLess(back.index("skipWifiPage"), back.index("setupGoTo("))


if __name__ == "__main__":
    unittest.main()
