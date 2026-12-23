"""Rows show only where their backend is in the image (parity plan item 6, #127): Quick Resume,
Keep Running in Background, per-app Screen Orientation, Internet Browser / Internet Search and
Slide Behaviour are gated on Cap::QuickResume / KeepRunning / AppOrientation / WebBrowser /
SlideSwitch, which the firmware answers true for (Android's rows are unchanged) and Linux answers
from the backend package's marker. A data category the platform leaves no row (Network without a
browser) is neither pushed nor listed in Home Categories.

The decisions themselves are nano/NanoMenuRowRules.h's, held case by case by the gtest
nano/test/unit/menu_rows_caps_test.cpp (CI's Nano CMake build and ctest). The menu builders need
the whole Nano (EGL, the platform), so, as test_sysinfo.py does, these checks hold the wiring: every
call site asks the rules with the platform's answers, none asks a capability on its own. The markers'
answers are capabilities_test's (nano/platform/linux/tests) and the Cap registry's test_registries.py's.
"""
import os
import re

from tests import util
from tests.unit import test_dual_screen as dual

NANO = os.path.join(util.ROOT, "nano")
MENU = os.path.join(NANO, "NanoMenuPS3Menu.cpp")
INPUT = os.path.join(NANO, "NanoMenuInput.cpp")
CORE = os.path.join(NANO, "NanoMenu.cpp")
RENDER = os.path.join(NANO, "NanoMenuRender.cpp")
SYSTEM = os.path.join(NANO, "NanoMenuSystem.cpp")
HEADER = os.path.join(NANO, "NanoMenu.h")
RULES = os.path.join(NANO, "NanoMenuRowRules.h")
UNIT = os.path.join(NANO, "test", "unit", "menu_rows_caps_test.cpp")

GATED = ("QuickResume", "KeepRunning", "WebBrowser", "AppOrientation", "SlideSwitch")


def read(path):
    return util.slurp(path, text=True)


class Rules(util.TestCase):
    def test_header_is_plain_cxx(self):
        """NanoMenuRowRules.h is header only and needs no Android or platform header, so the unit
        test builds on both builds."""
        rules = read(RULES)
        includes = re.findall(r'^#include\s+[<"]([^>"]+)[>"]', rules, re.M)
        self.assertEqual(includes, ["string.h"])
        self.assertIn("namespace menurows {", rules)

    def test_unit_test_registered(self):
        """The gtest is in a sources.d [test-unit] fragment and the generated unit closure."""
        self.assertTrue(os.path.isfile(UNIT))
        frag = read(os.path.join(NANO, "build", "sources.d", "rows-caps.txt"))
        self.assertIn("[test-unit]\ntest/unit/menu_rows_caps_test.cpp\n", frag)
        closure = read(os.path.join(NANO, "build", "unit-closure.txt"))
        self.assertIn("menu_rows_caps_test\t-\t-\n", closure)

    def test_platform_row_caps(self):
        """platformRowCaps fills every RowCaps field from its Cap (rowCapsFrom, which the headless
        fake_settings_test runs with each Cap false), and the menu caches the answers at
        construction (a drawn frame makes no capability call)."""
        menu = read(MENU)
        body = dual.function(menu, "menurows::RowCaps NanoMenu::platformRowCaps() {")
        self.assertIn("return menurows::rowCapsFrom<nanoplat::Cap>(nanoplat::get());", body)
        rules = dual.function(read(RULES), "inline RowCaps rowCapsFrom(const Caps& caps) {")
        for field, cap in (("quickResume", "QuickResume"), ("keepRunning", "KeepRunning"),
                           ("webBrowser", "WebBrowser"), ("appOrientation", "AppOrientation"),
                           ("slideSwitch", "SlideSwitch")):
            self.assertIn("r.%s = caps.has(Cap::%s);" % (field, cap), rules)
        headless = read(os.path.join(NANO, "test", "host", "headless", "tests", "fake_settings_test.cpp"))
        self.assertIn("TEST(RowCapsFrom, EachCapClearsOnlyItsRow) {", headless)
        self.assertIn("TEST(RowCapsFrom, FirmwareShowsEveryRow) {", headless)
        self.assertIn("menurows::RowCaps mRowCaps;", read(HEADER))
        core = read(CORE)
        self.assertLess(core.index("mRowCaps = platformRowCaps();"),
                        core.index("mQuickResumeEnabled = menurows::quickResumeOn("))

    def test_no_call_site_asks_the_caps_itself(self):
        """No menu source asks the five capabilities directly (platformRowCaps reads them through
        rowCapsFrom): each goes through NanoMenuRowRules.h, so the unit test covers what the menus
        decide."""
        for path in (MENU, INPUT, CORE, RENDER, SYSTEM):
            text = read(path)
            for cap in GATED:
                self.assertNotIn("has(nanoplat::Cap::%s)" % cap, text, "%s asks Cap::%s" % (path, cap))


class RowGates(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.menu = read(MENU)

    def test_quick_resume_rows_and_r1(self):
        """Game Settings' row through ps3FeatureRowAvailable, Quick Menu > Device's row, the R1
        toggle and the legacy home's indicator ask the rules."""
        body = dual.function(self.menu, "static bool ps3FeatureRowAvailable(const char* name) {")
        self.assertIn("return menurows::featureRowShown(name, NanoMenu::platformRowCaps());", body)
        device = dual.function(self.menu, "void NanoMenu::buildQuickDeviceSubmenu(Ps3Level& out) {")
        self.assertIn("if (menurows::quickResumeSwitchShown(mRowCaps)) {", device)
        self.assertLess(device.index("quickResumeSwitchShown"), device.index('"Quick Resume"'))
        inp = read(INPUT)
        self.assertIn("if (menurows::quickResumeSwitchShown(mRowCaps)) {", inp)
        self.assertLess(inp.index("quickResumeSwitchShown"),
                        inp.index('property_set("persist.gammaos.nano.quick_resume"'))
        render = read(RENDER)
        self.assertIn("if (!inSettingsModal && !mPs3Xmb && menurows::quickResumeSwitchShown(mRowCaps)) {",
                      render)

    def test_quick_resume_stored_switch(self):
        """Every read of the stored switch that arms or runs a resume asks quickResumeOn: the two
        loads, the settings restore and the shutdown's re-affirm. The key is never rewritten there."""
        core = read(CORE)
        self.assertEqual(core.count('mQuickResumeEnabled = menurows::quickResumeOn(android::base::GetBoolProperty(\n'
                                    '            "persist.gammaos.nano.quick_resume", true), mRowCaps);'), 2)
        self.assertNotIn('mQuickResumeEnabled = android::base::GetBoolProperty(', core)
        self.assertIn('mQuickResumeEnabled = menurows::quickResumeOn(v == "1" || v == "true", mRowCaps);',
                      self.menu)
        system = read(SYSTEM)
        # RetroArch's re-affirm (powerhold::shutdownExit's rearm) and drastic-nano's.
        self.assertIn('            menurows::quickResumeOn(property_get_bool("persist.gammaos.nano.quick_resume", true), '
                      'mRowCaps));\n', system)
        self.assertIn('if (closing.rearm) property_set("persist.gammaos.nano.qr_prepared", "1");', system)
        self.assertEqual(system.count('if (resumePower && menurows::quickResumeOn(\n'
                                      '                property_get_bool("persist.gammaos.nano.quick_resume", true), '
                                      'mRowCaps)) {'), 1)
        self.assertNotIn('resumePower &&\n            property_get_bool("persist.gammaos.nano.quick_resume"',
                         system)

    def test_the_linux_launcher_asks_the_same_rule(self):
        """RetroArch's auto save on Linux follows the switch through quickResumeOn too: with no
        Cap::QuickResume a stored "on" gives no launch the auto save state."""
        launcher = read(os.path.join(util.ROOT, "nano", "platform", "linux", "Launcher.cpp"))
        self.assertIn('kQuickResumeKey[] = "persist.gammaos.nano.quick_resume";', launcher)
        self.assertEqual(launcher.count("kQuickResumeKey"), 2)   # its name and the one read
        at = launcher.index("get_bool(kQuickResumeKey")
        self.assertIn("menurows::quickResumeOn(", launcher[at - 120:at])

    def test_keep_running_row_and_readers(self):
        """addKeepAlive offers nothing without Cap::KeepRunning, and backgroundHas answers false
        then, so a stale background_pkgs cannot keep a game running where nothing can keep one."""
        self.assertIn("if (!menurows::keepRunningOffered(mRowCaps)) return;", self.menu)
        body = dual.function(self.menu, "bool NanoMenu::backgroundHas(const std::string& pkg) {")
        self.assertIn("return menurows::backgroundKept(nanoPkgListHas(kBackgroundPkgsKey, pkg), mRowCaps);", body)

    def test_app_orientation_rows(self):
        """Quick Menu > Display over a game and an app's options ask Cap::AppOrientation."""
        display = dual.function(self.menu, "void NanoMenu::buildQuickDisplaySubmenu(Ps3Level& out) {")
        self.assertIn("menurows::appOrientationRowShown(quickAppBehind(), mRowCaps)", display)
        self.assertIn("if (menurows::appOrientationRowShown(!p.empty(), mRowCaps)) {", self.menu)

    def test_browser_rows_and_launch_url(self):
        """launchUrl and the search-engine chooser do nothing without the browser."""
        launch = dual.function(self.menu, "void NanoMenu::launchUrl(const std::string& url) {")
        self.assertIn("if (!menurows::browserActions(mRowCaps)) return;", launch)
        chooser = dual.function(self.menu, "bool NanoMenu::tryOpenSearchEngineChooser() {")
        self.assertIn("if (!menurows::browserActions(mRowCaps)) return false;", chooser)

    def test_slide_behaviour(self):
        """Slide Behaviour needs no_slide unset and Cap::SlideSwitch."""
        body = dual.function(self.menu, "bool NanoMenu::themeSettingRowVisible(const char* name) const {")
        self.assertIn('return menurows::slideBehaviourShown(property_get_bool("ro.gammaos.nano.no_slide", false),',
                      body)


class EmptyCategory(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.menu = read(MENU)

    def test_platform_empty_rule(self):
        """Only the platform checks empty a category: the user's hides and the theme do not."""
        body = dual.function(self.menu, "static bool ps3DataCatPlatformEmpty(const Ps3DataCat& dc) {")
        self.assertIn("return menurows::catPlatformEmpty(dc.id, dc.itemCount, [&](int i) {", body)
        self.assertIn("if (!ps3DataRowAvailable(d.name)) return false;", body)
        self.assertIn("if (!ps3BindingSupported(ps3BindingForItem(d.name, id))) return false;", body)
        self.assertIn("return !ps3DataSubmenuEmpty(&d, id);", body)
        self.assertNotIn("isItemHidden", body)
        self.assertNotIn("themeSettingRowVisible", body)

    def test_not_pushed_and_not_listed(self):
        """buildPs3Cats does not push a platform-empty category and buildCatOrderList does not
        list it; mCatOrder keeps its entry, so the column returns in its old place. The
        anti-lockout, the last-visible rule and the reorder use the rules."""
        cats = dual.function(self.menu, "void NanoMenu::buildPs3Cats() {")
        self.assertIn("if (ps3DataCatPlatformEmpty(dc)) continue;", cats)
        self.assertIn("const bool anyVisibleData = menurows::visibleColumns(", cats)
        order = dual.function(self.menu, "void NanoMenu::buildCatOrderList(Ps3Level& out) {")
        self.assertIn("if (ps3DataCatPlatformEmpty(*dc)) continue;", order)
        toggle = dual.function(self.menu, "void NanoMenu::catOrderToggle(int idx) {")
        self.assertIn("const int visibleCount = menurows::visibleColumns(", toggle)
        reorder = dual.function(self.menu, "void NanoMenu::catOrderReorder(int idx, int dir) {")
        self.assertIn("const int j = menurows::reorderTarget((int)mCatOrder.size(), idx, dir,", reorder)
        self.assertIn("if (lvl.items[s].a == j) { lvl.sel = s; break; }", reorder)


class AppOrientationCap(util.TestCase):
    def test_every_platform_answers(self):
        """Cap::AppOrientation is appended before Count, true on the firmware
        (WindowManagerService), the app-orientation marker on Linux, named on the host."""
        platform_h = read(os.path.join(NANO, "NanoPlatform.h"))
        self.assertLess(platform_h.index("    AppOrientation,"),
                        platform_h.index("    Count                // not a capability"))
        firmware = read(os.path.join(NANO, "platform", "firmware", "Capabilities.cpp"))
        self.assertIn("case Cap::AppOrientation:", firmware)
        linux = read(os.path.join(NANO, "platform", "linux", "Capabilities.cpp"))
        self.assertIn('{Cap::AppOrientation, marker("app-orientation"), kNone, '
                      '"ORIENT: per-app output rotation (plan item 20)"}', linux)
        host = read(os.path.join(NANO, "platform", "host", "FakeCapabilities.cpp"))
        self.assertIn('case Cap::AppOrientation: return "AppOrientation";', host)
