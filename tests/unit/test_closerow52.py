"""Close App left its row in the Quick Menu (closerow52, owner build 51 finding, device test 2026-12-15).

The device log and a screenshot of the Cube: Quick Menu > Close App > Yes force-stopped the app (Brave), Android
dropped it from the front a second later (fg_pkg empty, app_launched 0, no process left), and the overlay, which is
Nano's home (persist.gammaos.nano.overlay_home=1), went to wallpaper mode and stayed up with the Quick Menu open.
Nothing raised the overlay again, and the Quick Menu still had Close App as its first row: its rows are built when
the overlay is raised (overlayShow) and when the focus tick sees the app go, and that tick stops once the overlay
is the launcher. quickCloseRowShown() is false at the home (PLAN.md section 2.1), so the rows only had to be built
again. Every path that turns the raised overlay into the launcher while it stays up now does that.

NanoMenu is not built on the host, so this file pins the wiring. Linux: the Linux tree has its own copy of the
overlay (catch-up, paused); TODO.md has the matching Linux item.
"""
import re

from tests import util
from tests.unit import test_dual_screen as dual

NANO = dual.NANO
REL_OVERLAY = NANO + "NanoMenuOverlay.cpp"
REL_HEADER = NANO + "NanoMenu.h"
REL_PS3 = NANO + "NanoMenuPS3Menu.cpp"


class CloseRow(dual.Sections):
    def test_the_helper_rebuilds_an_open_quick_menu(self):
        ps3 = self.left(REL_PS3)
        helper = dual.function(ps3, "void NanoMenu::overlayLauncherRowsRefresh() {")
        self.assertIn("if (quickMenuOpen()) {", helper)
        self.assertIn("quickMenuRefresh();", helper)
        self.assertIn("mDisplayDirty = true;", helper)
        # The cursor keeps its row: below the Close row it moves up one with the rows, on it to row 0.
        self.assertIn("if (!closeFirst || quickCloseRowShown()) return sel;", helper)
        self.assertIn("return sel > 0 ? sel - 1 : 0;", helper)
        self.assertLess(helper.index("mPs3CatItemSel[mPs3QuickCatIdx] = keep("), helper.index("quickMenuRefresh();"))
        self.assertLess(helper.index('if (lvl.title == "Quick Menu") lvl.sel = keep(lvl.items, lvl.sel);'),
                        helper.index("quickMenuRefresh();"))
        self.assertIn("void overlayLauncherRowsRefresh();", self.left(REL_HEADER))

    def test_the_close_row_is_never_shown_at_the_home(self):
        # What the rebuild relies on: the row needs the overlay over an app, not in wallpaper mode.
        ps3 = self.left(REL_PS3)
        shown = dual.function(ps3, "bool NanoMenu::quickCloseRowShown() const {")
        self.assertIn("return mOverlayMode && !mOverlayWallpaper && mRaiseFocus.any();", shown)
        build = ps3[ps3.index("if (quickCloseRowShown())"):]
        self.assertTrue(build.startswith("if (quickCloseRowShown()) out.push_back(quickActionItem("
                                         "nanoclose::label(mRaiseFocus), QA_CLOSE_APP, 83));"))

    def test_close_app_rebuilds_the_rows_after_it_becomes_the_launcher(self):
        ov = self.left(REL_OVERLAY)
        close = dual.function(ov, "void NanoMenu::overlayCloseFocusedApp() {")
        home = close[close.index("    if (overlayHome) {\n        mOverlayWallpaper = true;"):]
        home = home[:home.index("\n    }\n")]
        # After the focus is cleared (above) and the overlay is in wallpaper mode, before it returns up.
        self.assertLess(close.index("mRaiseFocus = nanofocus::Focus();"), close.index("if (overlayHome) {"))
        self.assertLess(home.index("mOverlayWallpaper = true;"), home.index("overlayLauncherRowsRefresh();"))
        self.assertLess(home.index("esdeReturnHome();"), home.index("overlayLauncherRowsRefresh();"))
        self.assertLess(home.index("overlayLauncherRowsRefresh();"), home.index("return;"))

    def test_kill_all_apps_rebuilds_the_rows(self):
        # overlayKillAll is a GammaOS function: only its end is in the patch's hunk.
        self.assertRegex(self.left(REL_OVERLAY),
                         r"    unlink\(kOverlayFrozenMarker\);\n"
                         r"    esdeReturnHome\(\);\n"
                         r"    overlayLauncherRowsRefresh\(\);[^\n]*\n"
                         r"    quickKillApps\(true\);")

    def test_stay_as_launcher_rebuilds_the_rows(self):
        ov = self.left(REL_OVERLAY)
        stay = dual.function(ov, "void NanoMenu::overlayStayAsLauncher(const char* why) {")
        self.assertLess(stay.index("mRaiseFocus = nanofocus::Focus();"), stay.index("overlayLauncherRowsRefresh();"))
        self.assertLess(stay.index("mOverlayWallpaper = true;"), stay.index("overlayLauncherRowsRefresh();"))
        self.assertLess(stay.index("esdeReturnHome();"), stay.index("overlayLauncherRowsRefresh();"))

    def test_quit_to_home_rebuilds_the_rows(self):
        ov = self.left(REL_OVERLAY)
        self.assertRegex(ov, r"        esdeReturnHome\(\);\n"
                             r"        returnPlaceReadProp\(\);[^\n]*Close Game's way home[^\n]*\n"
                             r"        overlayLauncherRowsRefresh\(\);\n"
                             r"        if \(keepAlive\) \{")

    def test_every_flip_to_the_launcher_rebuilds_the_rows(self):
        # Each place that sets wallpaper mode on the raised overlay (the raise itself, overlayShow, builds
        # the rows afterwards) is followed in the same block by the rebuild.
        ov = self.left(REL_OVERLAY)
        flips = [m.start() for m in re.finditer(r"\n\s+mOverlayWallpaper = true;", ov)]
        self.assertGreaterEqual(len(flips), 2)
        for at in flips:
            block = ov[at:ov.index("\n}\n", at)]
            self.assertIn("overlayLauncherRowsRefresh();", block, ov[at:at + 200])


class Docs(util.TestCase):
    def test_the_finding_and_its_checks_are_recorded(self):
        todo = util.slurp(util.ROOT + "/TODO.md", text=True)
        self.assertIn("closerow52", todo)
        od = util.slurp(util.ROOT + "/OWNER_DECISIONS_45.md", text=True)
        self.assertIn("### closerow52-1:", od)
