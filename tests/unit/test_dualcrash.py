"""Making the built-in screen the main screen while a game runs (dualcrash52, owner report on build 51).

PPSSPP crashed and the monitor, now the second screen, showed a square empty backdrop. Two causes found in the
code (not run on a Cube): the swap gave display 0 another screen under a running game, which was drawing when its
size and density changed; and Nano made the second screen's surface once, at the size WindowManager still gave the
display's id from the other screen (the built-in screen's 720x720), and never again. The decisions run on the host
(NanoScreenChoice_test.cpp, NanoDisplayTarget_test.cpp, through test_nano_units.py); this file pins the wiring a host
build cannot run. There is no Dual Screen on Linux, so nothing to match there.
"""
from tests.unit import test_dual_screen as dual

NANO = dual.NANO
OVERLAY = NANO + "NanoMenuOverlay.cpp"
MONITOR_MODE = NANO + "NanoMenuMonitorMode.cpp"
HEADER = NANO + "NanoMenu.h"


class SecondSurface(dual.Sections):
    def test_the_second_screens_surface_is_made_again_at_its_displays_size(self):
        tick = dual.function(self.left(OVERLAY), "void NanoMenu::dualPanelTick() {")
        self.assertIn("nanodisplay::secondSurfaceStale(mSecondaryCreatedSize[0].first, mSecondaryCreatedSize[0].second, shownW,",
                      tick)
        self.assertIn("rebuildSecondarySurfaces(shownW, shownH);", tick)
        # In the look the layer stack already had (twice a second), with the display state it read: no new call.
        self.assertEqual(tick.count("SurfaceComposerClient::getDisplayState("), 1)
        self.assertIn("now - mPanelStackCheckMs >= 500", tick)
        look = tick[tick.index("now - mPanelStackCheckMs >= 500"):]
        self.assertLess(look.index("getDisplayState"), look.index("secondSurfaceStale"))
        # The new surface comes at the next frame, from the top of the same function.
        self.assertIn("if (mSecondaryEglSurfaces.empty()) setupSecondaryEglSurfaces();", tick)

    def test_the_rebuild_gives_the_ui_back_and_releases_the_surfaces(self):
        ov = self.left(OVERLAY)
        rebuild = dual.function(ov, "void NanoMenu::rebuildSecondarySurfaces(int w, int h) {")
        self.assertLess(rebuild.index("uiToPanel(false);"), rebuild.index("releaseSecondarySurfaces();"))
        # Made again and the UI put back in the same call: overlayTouchOnlyReconcile (top of the next loop)
        # never sees the second screen without its surface or the UI, so a touch-only menu stays touch-only.
        self.assertLess(rebuild.index("releaseSecondarySurfaces();"), rebuild.index("setupSecondaryEglSurfaces();"))
        self.assertLess(rebuild.index("setupSecondaryEglSurfaces();"), rebuild.index("uiToPanel(panelUiWanted());"))
        # The overlay's own layer comes back only for a UI that did not go back to the second screen.
        self.assertIn("if (mOverlayMode && mOverlayShown && !mUiOnPanel && !mMonitorLayerShown) mOverlayPendingShow = true;",
                      rebuild)
        self.assertLess(rebuild.index("uiToPanel(panelUiWanted());"), rebuild.index("mOverlayPendingShow = true;"))
        release = dual.function(ov, "void NanoMenu::releaseSecondarySurfaces() {")
        self.assertIn("mSecondarySeenSize = {0, 0};", release)

    def test_the_surface_is_made_at_the_displays_own_size(self):
        # Unchanged: what a new surface takes is WindowManager's size for the display (the stale case is the
        # moment it still is the other screen's).
        render = self.left(NANO + "NanoMenuRender.cpp")
        self.assertIn("res = ui::Size(state.layerStackSpaceRect.getWidth(), state.layerStackSpaceRect.getHeight());", render)


class HoldTheGame(dual.Sections):
    def test_a_game_is_suspended_before_the_swap_is_asked_for(self):
        chosen = dual.function(self.left(MONITOR_MODE), "void NanoMenu::mainScreenChosen(int sel) {")
        # Any app with focus on the main screen, also one Nano cannot name (an emulator opened from
        # Applications running a game from its own list); swapFreezeGame itself skips the home and the wallpaper.
        self.assertIn("    swapFreezeGame();", chosen)
        self.assertNotIn("if (!game.empty()) swapFreezeGame();", chosen)
        self.assertLess(chosen.index("swapFreezeGame();"), chosen.index("mainScreenCall(MSC_TRY"))
        self.assertIn("if (!mainScreenCall(MSC_TRY, nanoscreen::mainTryArgs(panel, game))) swapRefused();", chosen)
        # A refused DS player and an unnamed ROM game never reach it.
        self.assertLess(chosen.index("Close the game to change the main screen"), chosen.index("swapFreezeGame();"))
        freeze = dual.function(self.left(OVERLAY), "void NanoMenu::swapFreezeGame() {")
        self.assertIn("if (!mOverlayMode || mOverlayWallpaper || !mRaiseFocus.any()) return;", freeze)

    def test_the_resume_waits_for_the_screens_to_settle(self):
        pause = dual.function(self.left(OVERLAY), "void NanoMenu::overlayPauseApp(bool pause) {")
        self.assertIn("nanoscreen::swapHeld(mSwapFroze, (long)uptimeMillis(), (long)mSwapHoldUntilMs.load())", pause)
        self.assertIn("swapResumeLater(t);", pause)
        # Not a drastic-nano session (its crash marker goes with the suspend; the DS player is refused a swap).
        self.assertIn("!t.native() && nanoscreen::swapHeld(", pause)
        # A new suspend cancels a resume that is waiting.
        self.assertLess(pause.index("swapResumeCancel(&t)"), pause.index("nanoappctl::Client::get().suspend(t);"))
        # The same game suspended again (a pausing Quick Menu raised over it): the hold is that suspend's
        # again, so its next resume waits and the answers move the hold.
        self.assertIn("if (swapResumeCancel(&t)) mSwapFroze = true;", pause)
        self.assertLess(pause.index("swapResumeCancel(nullptr);"), pause.index("nanoappctl::Client::get().resume(t);"))
        later = dual.function(self.left(OVERLAY), "void NanoMenu::swapResumeLater(const nanosuspend::Target& t) {")
        self.assertIn("if (mSwapResumeGen.load() != gen) return;", later)
        self.assertIn("nanoappctl::Client::get().resume(t);", later)

    def test_the_hold_follows_the_answers(self):
        mm = self.left(MONITOR_MODE)
        ask = dual.function(mm, "void NanoMenu::mainScreenAsk(long endMs) {")
        self.assertIn("mSwapHoldUntilMs.store((int64_t)(endMs + nanoscreen::kSwapAfterRevertMs));", ask)
        answer = dual.function(mm, "void NanoMenu::mainScreenAnswer(bool keep) {")
        self.assertIn("nanoscreen::swapHoldAfterAnswer(nowMs, true, mSwapTryDoneMs)", answer)
        # Keep shortens the hold also when the resume already waits out the hold (the menu came down, or a
        # touch-only re-raise suspended nothing): mSwapFroze is false there, the waiting resume is not.
        self.assertLess(answer.index("if (swapHoldInForce())"),
                        answer.index("nanoscreen::swapHoldAfterAnswer(nowMs, true, mSwapTryDoneMs)"))
        inforce = dual.function(self.left(OVERLAY), "bool NanoMenu::swapHoldInForce() {")
        self.assertIn("std::lock_guard<std::mutex> lk(mSwapResumeMutex);", inforce)
        self.assertIn("return mSwapFroze || mSwapResumePending;", inforce)
        revert = dual.function(mm, "void NanoMenu::mainScreenRevert() {")
        self.assertIn("nanoscreen::swapHoldAfterAnswer((long)android::uptimeMillis(), false, mSwapTryDoneMs)", revert)
        # Revert and B shorten a waiting resume's hold too (6 s from the answer, not from the countdown's end).
        self.assertLess(revert.index("if (swapHoldInForce())"), revert.index("swapHoldAfterAnswer("))
        tick = dual.function(mm, "void NanoMenu::mainScreenTick() {")
        elsewhere = tick[tick.index("if (mMainTrialOpen && main != \"panel\") {"):]
        self.assertLess(elsewhere.index("if (swapHoldInForce())"), elsewhere.index("swapHoldAfterAnswer("))
        result = dual.function(mm, "void NanoMenu::mainScreenResult(int call, bool ok, const std::string& out, long doneMs) {")
        self.assertIn("if (ok) mSwapTryDoneMs = doneMs;", result)
        # A failed Keep holds a waiting resume too, until system_server's swap back has settled.
        keep_fail = result[result.index("case MSC_KEEP:"):]
        self.assertLess(keep_fail.index("if (swapHoldInForce())"), keep_fail.index("swapHoldAfterAnswer("))
        # A refusal gives the game back at once.
        self.assertIn("swapRefused();   // refused: nothing changed, the game runs again", result)

    def test_a_waiting_resume_is_not_lost_and_the_hold_is_set_where_the_swap_is_answered(self):
        ov = self.left(OVERLAY)
        cancel = dual.function(ov, "bool NanoMenu::swapResumeCancel(const nanosuspend::Target* keep) {")
        # Another game suspended meanwhile: the waiting game runs again at once, it is not left frozen.
        self.assertIn("if (keep && !(*keep == mSwapResumeTarget))", cancel)
        self.assertIn("nanoappctl::Client::get().resume(other);", cancel)
        # The same game: reported, so the caller takes the hold back.
        self.assertIn("same = true;", cancel)
        self.assertIn("return same;", cancel)
        # An action the game must run for takes a waiting resume over and makes it now (it is not left
        # frozen under Close Game's ESC, a launch or a screen move).
        ensure = dual.function(ov, "bool NanoMenu::overlayEnsureAppRunning(int timeoutMs) {")
        self.assertLess(ensure.index("if (!mSwapResumePending) return true;"), ensure.index("mSwapResumePending = false;"))
        self.assertLess(ensure.index("mSwapResumeGen.fetch_add(1);"), ensure.index("resumeAndWait(held, timeoutMs)"))
        call = dual.function(self.left(MONITOR_MODE), "bool NanoMenu::mainScreenCall(int call, const std::string& args) {")
        # The worker that gets the answer sets the hold, so a Quick Menu closed at once is not held to the cap.
        self.assertIn("if (call == MSC_TRY && mSwapHoldUntilMs.load() > 0)", call)
        self.assertIn("nanoscreen::swapHoldAtTryResult(", call)

    def test_a_menu_that_leaves_the_game_running_does_not_keep_it_suspended(self):
        tick = dual.function(self.left(MONITOR_MODE), "void NanoMenu::mainScreenTick() {")
        self.assertIn("if (mOverlayShown && nanoscreen::resumeWhenHoldEnds(true, mDualTouchOnly)) overlayPauseApp(false);", tick)
        refused = dual.function(self.left(OVERLAY), "void NanoMenu::swapRefused() {")
        self.assertIn("if (nanoscreen::resumeWhenHoldEnds(mOverlayShown, mDualTouchOnly)) overlayPauseApp(false);", refused)
        # The hold is never for good: it starts at the cap and every answer sets it.
        freeze = dual.function(self.left(OVERLAY), "void NanoMenu::swapFreezeGame() {")
        self.assertIn("(int64_t)uptimeMillis() + nanoscreen::kSwapHoldMaxMs", freeze)
        self.assertIn("overlayPauseApp(true);", freeze)

    def test_the_state_is_declared(self):
        header = self.left(HEADER)
        for text in ("void swapFreezeGame();", "void swapRefused();", "void swapResumeLater(const nanosuspend::Target& t);", "bool swapResumeCancel(const nanosuspend::Target* keep);",
                     "std::atomic<int64_t> mSwapHoldUntilMs{0};", "std::atomic<uint32_t> mSwapResumeGen{0};",
                     "void rebuildSecondarySurfaces(int w, int h);"):
            self.assertIn(text, header)
