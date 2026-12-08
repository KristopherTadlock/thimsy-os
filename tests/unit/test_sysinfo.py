"""System Information from the Quick Menu (owner request 2026-11-25, OWNER_DECISIONS_45.md sysinfo-1 to sysinfo-4):
Quick Menu > Device ends with System Information, the page Settings > System Settings > System Information
opens, in place of the three rows that named the build there (the Thimsy release, the LineageOS version and
"Commit %s"). The page's System Software names the release, the Thimsy commit (ro.thimsy.commit, which
mods/05-version.sh writes) and the LineageOS version.

The System Software lines are NanoSysInfo.h's, a header with no Android code (shared with the Linux build),
built with g++ with its AOSP test (test/unit/NanoSysInfo_test.cpp) against tests/fixtures/nano_gtest, as
test_nano_units.py builds Nano's other helpers. Text checks on the patch cover the wiring a host build can't.
"""
import json

from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_nano_rescue as rescue
from tests.unit import test_nano_units as units
from tests.unit import test_screen_arrangement as arrangement

NANO = units.NANO
MENU = NANO + "/NanoMenuPS3Menu.cpp"
SETTINGS = NANO + "/NanoMenuSettings.cpp"
VERSION_MOD = util.MODS + "/05-version.sh"


class Lines(util.TestCase):
    def test_system_software_lines(self):
        """The release, the commit (translated, "-dirty" kept) and the LineageOS version, in that order; a
        line with no value is left out; a GammaOS system without ro.thimsy.version still names its version."""
        proc = units.HostTests.build_and_run_sources(self, "sysinfo", ("NanoSysInfo.h",), (),
                                                     "test/unit/NanoSysInfo_test.cpp", [])
        for name in ("ReleaseCommitAndLineageInThatOrder", "TheCommitLineIsTranslatedAndKeepsADirtyMark",
                     "ABuildWithoutACommitOrReleaseLeavesThoseOut", "WithoutThimsyPropertiesTheGammaosVersionShows",
                     "LineageVersionFromAStockVersionOnly"):
            self.assertIn("[       OK ] SysInfo." + name + "\n", proc.stdout)


class Wiring(dual.Sections):
    def test_quick_menu_device_opens_system_information(self):
        """The Device submenu's last row is Settings' own System Information item (kSystemSettingsCh, a
        dialog leaf), so A opens the same page through the same path (openPs3Dialog, buildSysInfoBody), over
        a game and at the home alike, and B closes the page back onto Device."""
        body = dual.function(self.added(MENU), "void NanoMenu::buildQuickDeviceSubmenu(Ps3Level& out) {")
        self.assertTrue(body.rstrip().endswith(
            '    for (const Ps3DataItem& d : kSystemSettingsCh)\n'
            '        if (!strcmp(d.name, "System Information")) '
            'out.items.push_back(makeDataItem(&d, "settings/System Settings/"));'), body)

    def test_a_on_the_row_reaches_the_page(self):
        """A on the row is a data leaf with action 1 and nothing catches it before openPs3Dialog: no settings
        binding and no label branch of the PS3_DATA_LEAF dispatch is named System Information, and
        openPs3Dialog sends that name to buildSysInfoBody. The whole file is only in an AOSP tree."""
        text = arrangement.shipped_text(util.slurp(units.PATCH, text=True), MENU)
        if text is None:
            self.skipTest(f"NanoMenuPS3Menu.cpp is only whole in an AOSP tree, and there is none at {util.AOSP}")
        start = text.index("static const Ps3SettingBinding kPs3Bindings[] = {")
        self.assertNotIn('{"System Information",', text[start:text.index("\n};\n", start)])
        start = text.index("        case PS3_DATA_LEAF: {")
        end = text.index("            if (it.action == 1) openPs3Dialog(it);", start)
        self.assertNotIn('"System Information"', text[start:end])
        body = dual.function(text, "void NanoMenu::openPs3Dialog(const Ps3Item& it) {")
        self.assertIn("    const std::string& n = it.label;\n", body)
        self.assertIn('} else if (n == "System Information") {\n            mPs3DlgBody = buildSysInfoBody();', body)

    def test_the_build_rows_left_quick_menu_device(self):
        """No Thimsy release, LineageOS or commit row in the Quick Menu any more: the page names them."""
        menu = self.added(MENU)
        body = dual.function(menu, "void NanoMenu::buildQuickDeviceSubmenu(Ps3Level& out) {")
        for gone in ('property_get("ro.', "Commit %s", "QA_INFO_ROW", "thimsyReleaseName", "lineageVersionName"):
            self.assertNotIn(gone, body)
        for gone in ("QA_INFO_ROW", "thimsyReleaseName", "lineageVersionName"):
            self.assertNotIn(gone, menu)

    def test_the_page_names_the_commit(self):
        """System Information reads ro.thimsy.commit and shows NanoSysInfo.h's lines under System Software."""
        settings = self.added(SETTINGS)
        self.assertIn('#include "NanoSysInfo.h"', settings)
        body = settings[settings.index("nanosysinfo::VersionProps vp;"):]
        for prop in ("ro.thimsy.version", "ro.thimsy.release", "ro.thimsy.commit", "ro.gammaos.build.version",
                     "ro.gammaos.variant", "ro.lineage.build.version", "ro.lineage.version"):
            self.assertIn('prop("%s", "")' % prop, body)
        self.assertIn('const std::string software = nanosysinfo::systemSoftwareLines(vp, trDyn("Commit %s"));', body)
        self.assertIn('if (!software.empty()) body += head("System Software") + software + "\\n\\n";', body)
        # The build writes the property the page reads.
        self.assertIn('echo "ro.thimsy.commit=$COMMIT" >>"$work/build.prop"', util.slurp(VERSION_MOD, text=True))

    def test_every_language_has_the_page_strings(self):
        """The row, the heading and the commit line are translated (they were before; this keeps them)."""
        patch = util.slurp(units.PATCH, text=True)
        for lang in rescue.LANGUAGES:
            text = arrangement.shipped_text(patch, f"{NANO}/ps3xmb/i18n/{lang}.json")
            if text is None:
                self.skipTest(f"the patch only changes the translations, and there is no AOSP tree at {util.AOSP}")
            strings = json.loads(text)
            for key in ("System Information", "System Software", "Commit %s"):
                self.assertTrue(strings.get(key), f"{lang}: {key!r}")
            self.assertEqual(strings["Commit %s"].count("%s"), 1, lang)
