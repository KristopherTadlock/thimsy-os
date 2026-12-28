"""Main Screen trial and the bottom screen's touch (mainscr, owner reports of 2026-12-09, Dual Screen).

A: choosing the built-in screen as the main screen "immediately reverts". The trial was never cut short:
Keep This Main Screen? opened with the cursor on Revert, so the next ordinary press of A (or a tap) 1.7 to
2.4 s after the one that chose the row answered Revert. It now opens on Keep; B and the countdown still
revert, a dialog closed without an answer is asked again, and every answer says who gave it.

B: with the monitor as the main screen, the games list the bottom screen shows (ES-DE) ignored touch:
pollInput dropped every touchscreen event while the UI was not on the panel. Nano now takes the panel's
touch while its own pass registered touch zones there, mapped to the panel's size. The decisions run on
the host (NanoDisplayTarget_test.cpp, NanoScreenChoice_test.cpp); this file pins the wiring a host build
cannot run. There is no Dual Screen on Linux, so nothing to match there.
"""
from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_screen_arrangement as arrangement

NANO = dual.NANO
MODE = NANO + "NanoMenuMonitorMode.cpp"
INPUT = NANO + "NanoMenuInput.cpp"
RENDER = NANO + "NanoMenuRender.cpp"
PS3 = NANO + "NanoMenuPS3Menu.cpp"
OVERLAY = NANO + "NanoMenuOverlay.cpp"
HEADER = NANO + "NanoMenu.h"


class MainScreenTrial(dual.Sections):
    def test_the_dialog_opens_on_keep(self):
        ask = dual.function(self.left(MODE), "void NanoMenu::mainScreenAsk(long endMs) {")
        self.assertIn("mPs3DlgSel = nanoscreen::mainTrialDefaultSel(); "
                      "mPs3DlgOrigSel = nanoscreen::mainTrialDefaultSel();", ask)
        self.assertNotIn("mPs3DlgSel = kRevert", ask)

    def test_the_guard_and_the_tick_leave_the_cursor_on_keep(self):
        mode = self.left(MODE)
        guard = dual.function(mode, "bool NanoMenu::mainScreenDlgGuard() {")
        self.assertIn("mPs3DlgSel = nanoscreen::mainTrialDefaultSel();", guard)
        tick = dual.function(mode, "void NanoMenu::mainScreenTick() {")
        self.assertIn("if (now - mMainTrialShownMs < kGuardMs) mPs3DlgSel = nanoscreen::mainTrialDefaultSel();", tick)
        self.assertNotIn("mPs3DlgSel = kRevert", tick)
        # Keep This Resolution? is not changed: a blank monitor is a real risk there.
        self.assertIn("mPs3DlgSel = kRevert;", dual.function(mode, "bool NanoMenu::monitorModeDlgGuard() {"))

    def test_a_dialog_gone_without_an_answer_is_asked_again(self):
        tick = dual.function(self.left(MODE), "void NanoMenu::mainScreenTick() {")
        self.assertIn("nanoscreen::mainTrialAskAgain(mPs3DlgActive, mMainTrialReasks, mMainTrialEndMs - now, kGuardMs)",
                      tick)
        # Not over the Quick Menu: it waits until that menu closes (the Quick Menu is never covered).
        self.assertIn("nanoscreen::mainTrialDeferAsk(mPs3DlgActive, quickMenuOpen() || !mPs3Stack.empty(),", tick)
        self.assertLess(tick.index("mainTrialDeferAsk"), tick.index("mainTrialAskAgain"))
        self.assertLess(tick.index("mainScreenAsk(mMainTrialEndMs);"), tick.index("answer revert via dialog-gone"))
        self.assertIn("mMainTrialReasks = 0;", dual.function(self.left(MODE), "void NanoMenu::mainScreenResult("
                                                           "int call, bool ok, const std::string& out, long doneMs) {"))

    def test_every_answer_is_logged_with_who_gave_it(self):
        mode = self.left(MODE)
        answer = dual.function(mode, "void NanoMenu::mainScreenAnswer(bool keep) {")
        self.assertIn('ALOGI("main screen: answer %s via %s (sel %d, %ld ms after it opened', answer)
        self.assertIn('mMainAnswerWhy = "timeout";', mode)
        self.assertIn("answer revert via no-room", mode)

    def test_back_and_a_scrim_tap_are_as_before(self):
        ps3 = self.left(PS3)
        self.assertIn("if (mPs3DlgThemeKey == 72) mainScreenAnswer(false);", ps3)
        self.assertIn("case 72: mainScreenAnswer(sel == 0); break;", ps3)


class ChangesAskedOnce(util.TestCase):
    """PR 160, 8006356557: a swap or a resolution whose answer never came, came late, or came while the
    other one's prompt was due left the player with a changed screen and nobody asked to keep it."""

    def mode(self):
        return arrangement.shipped_text(util.thimsy_patch(text=True), MODE)

    def test_a_try_with_no_answer_is_reverted_where_the_answer_was_awaited(self):
        mode = self.mode()
        call = dual.function(mode, "bool NanoMenu::mainScreenCall(int call, const std::string& args) {")
        self.assertIn("if (call == MSC_TRY && !answered) {", call)
        # In the worker, before the game's hold is set and the answer is published: the overlay may be down.
        revert = call.index('displayCommand("gammaos-main", "revert", &back);')
        self.assertLess(revert, call.index("const long doneMs"))
        self.assertLess(revert, call.index("mMainDone = true;"))
        # The game stays held: the screens may be swapping back.
        self.assertIn("mSwapHoldUntilMs.store((int64_t)(doneMs + nanoscreen::kSwapAfterRevertMs));", call)
        result = dual.function(mode, "void NanoMenu::mainScreenResult(int call, bool ok, const std::string& out, long doneMs) {")
        self.assertIn("if (answered) swapRefused();", result)
        call = dual.function(mode, "bool NanoMenu::monitorModeCall(int call, const std::string& args) {")
        self.assertLess(call.index('displayCommand("gammaos-monitor-mode", "revert", &back);'),
                        call.index("mMonModeDone = true;"))

    def test_the_resolution_prompt_counts_from_the_answer(self):
        mode = self.mode()
        result = dual.function(mode, "void NanoMenu::monitorModeResult(int call, bool ok, const std::string& out, long doneMs) {")
        self.assertIn("nanoscreen::swapPromptEndMs(trial.seconds, doneMs, kTrialSecs);", result)
        late = result.index("if (mPs3DlgActive || end - (long)android::uptimeMillis() <= kGuardMs) {")
        self.assertLess(late, result.index("monitorModeAsk(trial, end);"))

    def test_the_two_changes_exclude_each_other(self):
        mode = self.mode()
        # Output Resolution and Forget, both before anything is asked.
        opened = dual.function(mode, "void NanoMenu::monitorModeOpen(int row) {")
        self.assertLess(opened.index("if (mainScreenChanging()) {"), opened.index("monitorModeCall("))
        opened = dual.function(mode, "void NanoMenu::mainScreenOpen() {")
        self.assertLess(opened.index("if (monitorModeChanging()) {"), opened.index("mPs3DlgActive = true;"))

    def test_a_resolution_is_picked_against_what_the_monitor_runs_at_now(self):
        chosen = dual.function(self.mode(), "void NanoMenu::monitorModeChosen(int themeKey, int sel) {")
        self.assertLess(chosen.index("monmode::parseProp(v, &held, &why)"), chosen.index("monmode::sameMode(m, held)"))
        self.assertLess(chosen.index('mainScreenNow() == "panel"'), chosen.index("monitorModeCall("))


class PanelTouch(dual.Sections):
    def test_the_gate_asks_the_route(self):
        text = self.left(INPUT)
        self.assertIn("if (touchRouteNow() == nanodisplay::TouchRoute::kIgnore) {", text)
        self.assertNotIn("if (mTargetMonitor && !mUiOnPanel) {", text)
        # Once a second at most, and a contact down while it was ignored is read afresh.
        self.assertIn("nowMs - mTouchIgnoreLogMs >= 1000", text)
        self.assertIn("touch: ignored on the panel", text)
        self.assertIn("if (!mTouchRouted) {", text)

    def test_the_route_follows_what_the_panel_draws(self):
        ps3 = self.left(PS3)
        route = dual.function(ps3, "nanodisplay::TouchRoute NanoMenu::touchRouteNow() const {")
        for need in ("mPanelZonesLive", "mDualPanel", "mPanelApp.empty()", "!mSecondaryCreatedSize.empty()",
                     "!mPromptUp", "!dockNoticeShowing()", "!mPs3DlgActive", "!mPs3OptActive", "!quickMenuOpen()",
                     "nanodisplay::touchRoute(mTargetMonitor, mUiOnPanel, zones, secondIsMonitor())"):
            self.assertIn(need, route)
        render = self.left(RENDER)
        # The panel's zones live in their own set (swapped in while drawing): a mouse click on the monitor
        # still hits the monitor's zones; the touchscreen hits the panel's.
        self.assertIn("std::swap(mTouch, mTouchPanel);", render)
        self.assertIn("if (panelZones) { mTouch.endFrame(); std::swap(mTouch, mTouchPanel); }", render)
        self.assertIn("mPanelZonesLive = panelZones;", render)
        self.assertIn("return (!mTouchFromPointer && touchRouteNow() == nanodisplay::TouchRoute::kPanel) "
                      "? mTouchPanel : mTouch;", self.left(HEADER))
        # The flag goes with the panel's surfaces.
        self.assertIn("mPanelZonesLive = false;", dual.function(self.left(OVERLAY),
                                                                 "void NanoMenu::releaseSecondarySurfaces() {"))

    def test_review50_only_the_es_de_home_itself_routes_to_the_panel(self):
        """A full-screen Nano screen on the monitor (a player, the media viewer, the manual, the button map,
        a Nano menu) keeps the panel's list from taking a tap behind it; the panel's set runs its fling."""
        route = dual.function(self.left(PS3), "nanodisplay::TouchRoute NanoMenu::touchRouteNow() const {")
        for need in ("mPs3Stack.empty()", "!ndsInModal()", "!bmapActive()", "!mPdfActive", "!mEsdeViewerActive",
                     "!mEsdeInfoActive", "mMenuState != MENU_WIFI"):
            self.assertIn(need, route)
        render = self.left(RENDER)
        swap = render.index("std::swap(mTouch, mTouchPanel);   // draw into the panel's own zone set")
        tick = render.index("if (mTouch.tick(mFrameDt * 1000.0f, (int64_t)uptimeMillis())) mDisplayDirty = true;", swap)
        self.assertLess(tick, render.index("mTouch.beginFrame();", swap))

    def test_touch_maps_to_the_panels_size_and_skips_the_monitors_rotation(self):
        ps3 = self.left(PS3)
        size = dual.function(ps3, "bool NanoMenu::touchSpaceSize(float& w, float& h) const {")
        self.assertIn("mSecondaryCreatedSize[0].first", size)
        mapper = dual.function(ps3, "bool NanoMenu::touchMapRaw(const nanotouch::TouchRange& range, int rawX, int rawY, float& px, float& py) {")
        self.assertIn("const bool panelSpace = touchSpaceSize(spaceW, spaceH);", mapper)
        self.assertIn("if (!panelSpace && (mOverlayMode || (sDrmGlRotation && !sDrmActive))) {", mapper)
        self.assertIn("px = nx * spaceW;", mapper)
        # The digitizer's own mounting is still turned back (it is the built-in panel's).
        self.assertIn("nanotouch::turnBack(mTouchDevRot, nx, ny);", mapper)   # nano/NanoTouchMount.h (W40-C10)
        zones = dual.function(self.left(INPUT), "void NanoMenu::touchZonesFrame() {")
        self.assertIn("touchSpaceSize(spaceW, spaceH);", zones)
        self.assertIn("TouchZones& tz = touchZonesForInput();", zones)
        self.assertIn("if (!mTouchFromPointer && touchRouteNow()", size)
