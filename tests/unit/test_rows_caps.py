"""Rows show only where their backend is in the image (parity plan item 6, #127): Quick Resume,
Keep Running in Background, per-app Screen Orientation, Internet Browser / Internet Search and
Slide Behaviour are gated on Cap::QuickResume / KeepRunning / AppOrientation / WebBrowser /
SlideSwitch, which the firmware answers true for (Android's rows are unchanged) and Linux answers
from the backend package's marker. A data category the platform leaves no row (Network without a
browser) is neither pushed nor listed in Home Categories.

The menu builders themselves need the whole Nano (EGL, the platform), so, as test_sysinfo.py does,
these checks read the wiring in the shared sources; the markers' answers are capabilities_test's
(nano/platform/linux/tests) and the Cap registry's are test_registries.py's.
"""
import os

from tests import util
from tests.unit import test_dual_screen as dual

NANO = os.path.join(util.ROOT, "nano")
MENU = os.path.join(NANO, "NanoMenuPS3Menu.cpp")
INPUT = os.path.join(NANO, "NanoMenuInput.cpp")


def read(path):
    return util.slurp(path, text=True)


class RowGates(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.menu = read(MENU)

    def test_quick_resume_rows_and_r1(self):
        """Game Settings' row through ps3FeatureRowAvailable, Quick Menu > Device's row, and the
        R1 toggle all ask Cap::QuickResume."""
        body = dual.function(self.menu, "static bool ps3FeatureRowAvailable(const char* name) {")
        self.assertIn('if (!strcmp(name, "Quick Resume")) return platform.has(nanoplat::Cap::QuickResume);',
                      body)
        device = dual.function(self.menu, "void NanoMenu::buildQuickDeviceSubmenu(Ps3Level& out) {")
        self.assertIn("if (nanoplat::get().has(nanoplat::Cap::QuickResume)) {", device)
        self.assertLess(device.index("Cap::QuickResume"), device.index('"Quick Resume"'))
        inp = read(INPUT)
        self.assertIn("if (nanoplat::get().has(nanoplat::Cap::QuickResume)) {", inp)
        self.assertLess(inp.index("Cap::QuickResume"),
                        inp.index('property_set("persist.gammaos.nano.quick_resume"'))

    def test_keep_running_row_and_readers(self):
        """addKeepAlive offers nothing without Cap::KeepRunning, and backgroundHas answers false
        then, so a stale background_pkgs cannot keep a game running where nothing can keep one."""
        self.assertIn("if (!nanoplat::get().has(nanoplat::Cap::KeepRunning)) return;", self.menu)
        body = dual.function(self.menu, "bool NanoMenu::backgroundHas(const std::string& pkg) {")
        self.assertIn("return nanoplat::get().has(nanoplat::Cap::KeepRunning) && "
                      "nanoPkgListHas(kBackgroundProp, pkg);", body)

    def test_app_orientation_rows(self):
        """Quick Menu > Display over a game and an app's options ask Cap::AppOrientation."""
        display = dual.function(self.menu, "void NanoMenu::buildQuickDisplaySubmenu(Ps3Level& out) {")
        self.assertIn("quickAppBehind() && nanoplat::get().has(nanoplat::Cap::AppOrientation)", display)
        self.assertIn('if (!p.empty() && nanoplat::get().has(nanoplat::Cap::AppOrientation)) {', self.menu)

    def test_browser_rows_and_launch_url(self):
        """Internet Browser, Internet Search and Default Browser ask Cap::WebBrowser, and
        launchUrl (and the search-engine chooser) do nothing without it."""
        body = dual.function(self.menu, "static bool ps3FeatureRowAvailable(const char* name) {")
        for row in ("Internet Browser", "Internet Search", "Default Browser"):
            self.assertIn('!strcmp(name, "%s")' % row, body)
        self.assertIn("return platform.has(nanoplat::Cap::WebBrowser);", body)
        launch = dual.function(self.menu, "void NanoMenu::launchUrl(const std::string& url) {")
        self.assertIn("if (!nanoplat::get().has(nanoplat::Cap::WebBrowser)) return;", launch)
        chooser = dual.function(self.menu, "bool NanoMenu::tryOpenSearchEngineChooser() {")
        self.assertIn("if (!nanoplat::get().has(nanoplat::Cap::WebBrowser)) return false;", chooser)

    def test_slide_behaviour(self):
        """Slide Behaviour needs no_slide unset and Cap::SlideSwitch (Android: the Cap is true, so
        no_slide decides as before; Linux: device.json's slide block and padd's marker)."""
        body = dual.function(self.menu, "bool NanoMenu::themeSettingRowVisible(const char* name) const {")
        self.assertIn('if (is("Slide Behaviour"))', body)
        self.assertIn('!property_get_bool("ro.gammaos.nano.no_slide", false) &&', body)
        self.assertIn("nanoplat::get().has(nanoplat::Cap::SlideSwitch)", body)


class EmptyCategory(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.menu = read(MENU)

    def test_platform_empty_rule(self):
        """Only the platform checks empty a category: the user's hides and the theme do not, and
        the runtime-row categories (Game, the media libraries) are never platform-empty."""
        body = dual.function(self.menu, "static bool ps3DataCatPlatformEmpty(const Ps3DataCat& dc) {")
        self.assertIn("if (!dc.items || dc.itemCount <= 0) return false;", body)
        for cat in ("game", "music", "photo", "video"):
            self.assertIn('!strcmp(dc.id, "%s")' % cat, body)
        self.assertIn("if (!ps3DataRowAvailable(d.name)) continue;", body)
        self.assertIn("if (!ps3BindingSupported(ps3BindingForItem(d.name, id))) continue;", body)
        self.assertIn("if (ps3DataSubmenuEmpty(&d, id)) continue;", body)
        self.assertNotIn("isItemHidden", body)
        self.assertNotIn("themeSettingRowVisible", body)

    def test_not_pushed_and_not_listed(self):
        """buildPs3Cats does not push a platform-empty category and buildCatOrderList does not
        list it; mCatOrder keeps its entry, so the column returns in its old place."""
        cats = dual.function(self.menu, "void NanoMenu::buildPs3Cats() {")
        self.assertIn("if (ps3DataCatPlatformEmpty(dc)) continue;", cats)
        order = dual.function(self.menu, "void NanoMenu::buildCatOrderList(Ps3Level& out) {")
        self.assertIn("if (ps3DataCatPlatformEmpty(*dc)) continue;", order)
        # The anti-lockout and the editor's last-visible rule do not count it as a column, and
        # reordering steps over it instead of swapping with an unlisted neighbour.
        self.assertIn("!(dc && ps3DataCatPlatformEmpty(*dc))", cats)
        toggle = dual.function(self.menu, "void NanoMenu::catOrderToggle(int idx) {")
        self.assertIn("!(dc && ps3DataCatPlatformEmpty(*dc))", toggle)
        reorder = dual.function(self.menu, "void NanoMenu::catOrderReorder(int idx, int dir) {")
        self.assertIn("ps3DataCatPlatformEmpty(*dc)", reorder)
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
