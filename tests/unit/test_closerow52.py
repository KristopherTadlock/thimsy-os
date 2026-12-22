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
    def test_the_rows_are_rebuilt_with_each_cursor_on_its_row(self):
        ps3 = self.left(REL_PS3)
        rebuild = dual.function(ps3, "void NanoMenu::quickMenuRebuildKeepCursor() {")
        # Rebuilt whether the Quick Menu is open or not (ES-DE: esdeReturnHome emptied the stack).
        self.assertNotIn("quickMenuOpen()", rebuild)
        # The cursor's row is noted before the rebuild and found again after it, by what the row is;
        # a row that went (the Close row) gives row 0.
        self.assertLess(rebuild.index("const Pick catPick = pickOf("), rebuild.index("quickMenuRefresh();"))
        self.assertLess(rebuild.index("levelPicks.push_back("), rebuild.index("quickMenuRefresh();"))
        self.assertLess(rebuild.index("quickMenuRefresh();"), rebuild.index("const int sel = rowOf("))
        self.assertIn("items[i].kind == p.kind && items[i].a == p.a && items[i].label == p.label", rebuild)
        self.assertIn("return 0;", rebuild)
        self.assertIn("mPs3Stack[i].sel = rowOf(mPs3Stack[i].items, levelPicks[i]);", rebuild)
        self.assertIn("mNdsCamera = (float)ndsFocusSel();", rebuild)
        self.assertIn("void quickMenuRebuildKeepCursor();", self.left(REL_HEADER))

    def test_becoming_the_home_ends_the_focus_and_the_close_dialog(self):
        ov = self.left(REL_OVERLAY)
        home = dual.function(ov, "void NanoMenu::overlayBecameHome() {")
        for line in ("mRaiseFocus = nanofocus::Focus();", "mRaiseFocusPid = 0;", "mRaiseFocusPidSeen = 0;",
                     "mCloseConfirm.cancel(nanoconfirm::Cancel::TargetGone);",
                     "if (mPs3DlgActive && mPs3DlgThemeKey == kDlgCloseApp) mPs3DlgActive = false;"):
            self.assertLess(home.index(line), home.index("quickMenuRebuildKeepCursor();"), line)
        self.assertIn("void overlayBecameHome();", self.left(REL_HEADER))

    def test_the_focus_tick_keeps_the_cursor_too(self):
        tick = dual.function(self.left(REL_OVERLAY), "void NanoMenu::overlayFocusTick() {")
        self.assertIn("quickMenuRebuildKeepCursor();", tick)
        self.assertNotIn("if (quickMenuOpen()) quickMenuRefresh();", tick)

    def test_the_close_row_is_never_shown_at_the_home(self):
        # What the rebuild relies on: the row needs the overlay over an app, not in wallpaper mode.
        ps3 = self.left(REL_PS3)
        shown = dual.function(ps3, "bool NanoMenu::quickCloseRowShown() const {")
        self.assertIn("if (!mOverlayMode || mOverlayWallpaper || !mRaiseFocus.any()) return false;", shown)
        # Past that, the shared liveness rule over the seam's facts (CU-SYNC54-11: nanoclose::rowShown,
        # host-tested in NanoCloseLabel_test; unknown facts never hide the row).
        self.assertIn("return nanoclose::rowShown(mOverlayMode, mOverlayWallpaper, mRaiseFocus, closeLiveFacts());", shown)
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
        self.assertLess(home.index("mOverlayWallpaper = true;"), home.index("overlayBecameHome();"))
        self.assertLess(home.index("esdeReturnHome();"), home.index("overlayBecameHome();"))
        self.assertLess(home.index("overlayBecameHome();"), home.index("return;"))

    def test_kill_all_apps_rebuilds_the_rows(self):
        # overlayKillAll is a GammaOS function: only its end is in the patch's hunk.
        self.assertRegex(self.left(REL_OVERLAY),
                         r"    unlink\(kOverlayFrozenMarker\);\n"
                         r"    esdeReturnHome\(\);\n"
                         r"    appSessionForgetLeft\(\"\"\);[^\n]*\n"   # padmerge56: nothing stays left running
                         r"    overlayBecameHome\(\);[^\n]*\n"
                         r"(?:    //[^\n]*\n)*"
                         r"    quickKillApps\(true[,)]")
        # The game's pause is let go after the sweep (CU-SYNC54-11: the worker's hold, read back).
        self.assertIn("    quickKillApps(true, overlaypause::releaseCall(held, false, false, false));\n}\n",
                      self.left(REL_OVERLAY))

    def test_stay_as_launcher_rebuilds_the_rows(self):
        ov = self.left(REL_OVERLAY)
        stay = dual.function(ov, "void NanoMenu::overlayStayAsLauncher(const char* why) {")
        self.assertLess(stay.index("mRaiseFocus = nanofocus::Focus();"), stay.index("overlayBecameHome();"))
        self.assertLess(stay.index("mOverlayWallpaper = true;"), stay.index("overlayBecameHome();"))
        self.assertLess(stay.index("esdeReturnHome();"), stay.index("overlayBecameHome();"))

    def test_quit_to_home_rebuilds_the_rows(self):
        ov = self.left(REL_OVERLAY)
        self.assertRegex(ov, r"        esdeReturnHome\(\);\n"
                             r"        returnPlaceReadProp\(\);[^\n]*Close Game's way home[^\n]*\n"
                             r"(?:        (?://|if \(keepAlive\) property_set|else if)[^\n]*\n)*"   # padmerge56: left_pkg set first
                             r"        overlayBecameHome\(\);\n"
                             r"        if \(keepAlive\) \{")

    def test_every_flip_to_the_launcher_rebuilds_the_rows(self):
        # Each place that sets wallpaper mode on the raised overlay (the raise itself, overlayShow, builds
        # the rows afterwards) is followed in the same block by the rebuild.
        ov = self.left(REL_OVERLAY)
        flips = [m.start() for m in re.finditer(r"\n\s+mOverlayWallpaper = true;", ov)]
        self.assertGreaterEqual(len(flips), 2)
        for at in flips:
            block = ov[at:ov.index("\n}\n", at)]
            self.assertIn("overlayBecameHome();", block, ov[at:at + 200])


class Docs(util.TestCase):
    def test_the_finding_and_its_checks_are_recorded(self):
        todo = util.slurp(util.ROOT + "/TODO.md", text=True)
        self.assertIn("closerow52", todo)
        od = util.slurp(util.ROOT + "/OWNER_DECISIONS_45.md", text=True)
        self.assertIn("### closerow52-1:", od)
