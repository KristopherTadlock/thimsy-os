"""Making the built-in screen the main screen while a game runs (dualcrash52, owner report on build 51).

PPSSPP crashed and the monitor, now the second screen, showed a square empty backdrop. Two causes found in the
code (not run on a Cube): the swap gave display 0 another screen under a running game, which was drawing when its
size and density changed; and Nano made the second screen's surface once, at the size WindowManager still gave the
display's id from the other screen (the built-in screen's 720x720), and never again. The decisions run on the host
(NanoScreenChoice_test.cpp, NanoDisplayTarget_test.cpp, through test_nano_units.py); this file pins the wiring a host
build cannot run. There is no Dual Screen on Linux, so nothing to match there.
"""
import os
import re

from tests import util
from tests.unit import test_dual_screen as dual

NANO = dual.NANO
OVERLAY = NANO + "NanoMenuOverlay.cpp"
LAYER = NANO + "platform/firmware/SfOverlay.cpp"
SECOND = NANO + "platform/firmware/SfSecondScreens.cpp"
MONITOR_MODE = NANO + "NanoMenuMonitorMode.cpp"
HEADER = NANO + "NanoMenu.h"


class SecondSurface(dual.Sections):
    def test_the_second_screens_surface_is_made_again_at_its_displays_size(self):
        frame = dual.function(self.left(OVERLAY), "void NanoMenu::dualPanelTick() {")
        tick = dual.function(self.left(SECOND), "bool NanoMenu::sfPanelMoved() {")
        self.assertIn("nanodisplay::secondSurfaceStale(mSecondaryCreatedSize[0].first, mSecondaryCreatedSize[0].second, shownW,",
                      tick)
        self.assertIn("rebuildSecondarySurfaces(shownW, shownH);", tick)
        # In the look the layer stack already had (twice a second), with the display state it read: no new call.
        self.assertEqual(tick.count("SurfaceComposerClient::getDisplayState("), 1)
        self.assertIn("now - mPanelStackCheckMs >= 500", tick)
        look = tick[tick.index("now - mPanelStackCheckMs >= 500"):]
        self.assertLess(look.index("getDisplayState"), look.index("secondSurfaceStale"))
        # The new surface comes at the next frame, from the top of the same function.
        self.assertIn("if (mSecondaryEglSurfaces.empty()) setupSecondaryEglSurfaces();", frame)
        self.assertIn("if (sfPanelMoved()) return;", frame)
        self.assertLess(frame.index("setupSecondaryEglSurfaces();"), frame.index("sfPanelMoved()"))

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
        render = self.left(SECOND)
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
        self.assertIn("nanoscreen::swapHeld(mSwapFroze, (long)uptimeMillis(),", pause)
        # As swapResumeLater: armed under the mutex, its worker started after it (review52b round 2).
        self.assertIn("gen = swapResumeArmLocked(t);", pause)
        self.assertIn("if (later) swapResumeWait(t, gen);", pause)
        # Not a drastic-nano session (its crash marker goes with the suspend; the DS player is refused a swap).
        self.assertIn("!t.native() && nanoscreen::swapHeld(", pause)
        # A new suspend cancels a resume that is waiting.
        self.assertLess(pause.index("swapResumeCancelLocked(&t)"), pause.index("overlayGameHold(overlaypause::kReasonMenu, true);"))
        # The same game suspended again (a pausing Quick Menu raised over it): the hold is that suspend's
        # again, so its next resume waits and the answers move the hold.
        self.assertIn("if (swapResumeCancelLocked(&t)) mSwapFroze = true;", pause)
        # A resume cancels a waiting one too, and wakes it when it was for another game (review52b).
        resume = pause[pause.index("if (!mRaiseSuspended) return;"):]
        self.assertLess(resume.index("swapResumeCancelLocked(&t);"), resume.index("overlayGameHold(overlaypause::kReasonMenu, false);"))
        self.assertNotIn("swapResumeCancel(nullptr)", pause)
        # The hold decided, the flag cleared and the resume queued under the mutex swapRefreeze decides under
        # (review52b round 2: a refreeze between the look and the resume left the game running).
        locked = resume[resume.index("std::lock_guard<std::mutex> lk(mSwapResumeMutex);"):]
        self.assertLess(locked.index("later = !t.native() && nanoscreen::swapHeld("), locked.index("mSwapFroze = false;"))
        self.assertLess(locked.index("mSwapFroze = false;"), locked.index("else swapResumeCancelLocked(&t);"))
        self.assertLess(locked.index("else swapResumeCancelLocked(&t);"), locked.index("overlayForgetSuspend();"))
        later = dual.function(self.left(OVERLAY), "void NanoMenu::swapResumeWait(const overlaypause::Target& t, uint32_t gen) {")
        self.assertIn("if (mSwapResumeGen.load() != gen) return;", later)
        # Resumes name their game (CU-SYNC54-11, GamePause::resumeTarget): a resume lets only that game go.
        self.assertIn("nanoplat::get().pause->resumeTarget(t.pkg, t.pid);", later)
        # The hold is read again under the mutex the refreeze moves it under, and the resume is queued in the
        # same critical section as the pending flag goes (round 1): a refreeze lands before (the wait goes
        # on) or after (it sees the game running and suspends it again), never between.
        worker = later[later.index("std::lock_guard<std::mutex> lk(mSwapResumeMutex);", later.index("std::thread")):]
        self.assertLess(worker.index("if (mSwapHoldUntilMs.load() > (int64_t)uptimeMillis()) continue;"),
                        worker.index("mSwapResumePending = false;"))
        self.assertLess(worker.index("mSwapResumePending = false;"),
                        worker.index("nanoplat::get().pause->resumeTarget(t.pkg, t.pid);"))
        self.assertLess(worker.index("nanoplat::get().pause->resumeTarget(t.pkg, t.pid);"), worker.index("break;"))

    def test_the_hold_follows_the_answers(self):
        mm = self.left(MONITOR_MODE)
        ask = dual.function(mm, "void NanoMenu::mainScreenAsk(long endMs) {")
        # The prompt no longer holds the game (hold52): the hold set where the swap was answered ends at the
        # swap's settling, and the game is held again before the prompt ends (swapRefreeze).
        self.assertNotIn("mSwapHoldUntilMs", ask)
        self.assertNotIn("kSwapAfterRevertMs", ask)
        answer = dual.function(mm, "void NanoMenu::mainScreenAnswer(bool keep) {")
        self.assertIn("nanoscreen::swapHoldAfterAnswer(nowMs, true, mSwapTryDoneMs, mSwapSettleMs.load())", answer)
        # Keep shortens the hold also when the resume already waits out the hold (the menu came down, or a
        # touch-only re-raise suspended nothing): mSwapFroze is false there, the waiting resume is not.
        self.assertLess(answer.index("if (swapHoldInForce())"),
                        answer.index("nanoscreen::swapHoldAfterAnswer(nowMs, true, mSwapTryDoneMs, mSwapSettleMs.load())"))
        inforce = dual.function(self.left(OVERLAY), "bool NanoMenu::swapHoldInForce() {")
        self.assertIn("std::lock_guard<std::mutex> lk(mSwapResumeMutex);", inforce)
        self.assertIn("return mSwapFroze || mSwapResumePending;", inforce)
        revert = dual.function(mm, "void NanoMenu::mainScreenRevert() {")
        self.assertIn("nanoscreen::swapHoldAfterAnswer((long)android::uptimeMillis(), false, mSwapTryDoneMs, mSwapSettleMs.load())", revert)
        # Revert and B hold the game again (6 s from the answer, not from the countdown's end): a game that
        # is running is frozen, one held already (or its resume waiting) only has its hold moved.
        self.assertIn("swapRefreeze(nanoscreen::swapHoldAfterAnswer(", revert)
        tick = dual.function(mm, "void NanoMenu::mainScreenTick() {")
        elsewhere = tick[tick.index("if (mMainTrialOpen && main != \"panel\") {"):]
        self.assertIn("swapRefreeze(nanoscreen::swapHoldAfterAnswer(now, false, mSwapTryDoneMs, mSwapSettleMs.load()), \"the trial ended elsewhere\");",
                      elsewhere)
        # A trial left open while the overlay was down is closed, not taken for one that ended elsewhere.
        self.assertIn("if (mMainTrialOpen && nanoscreen::mainTrialOver(now, mMainTrialEndMs)) {", tick)
        self.assertLess(tick.index("nanoscreen::mainTrialOver("), tick.index("if (mMainTrialOpen && main != \"panel\") {"))
        result = dual.function(mm, "void NanoMenu::mainScreenResult(int call, bool ok, const std::string& out, long doneMs) {")
        self.assertIn("if (ok) mSwapTryDoneMs = doneMs;", result)
        # A failed Keep holds the game again before system_server's swap back (the timer was taken back at
        # the press, so now), until that swap back has settled.
        keep_fail = result[result.index("case MSC_KEEP:"):]
        self.assertIn("if (mSwapRefreezeAtMs.load() == 0) {", keep_fail)
        self.assertLess(keep_fail.index("if (mSwapRefreezeAtMs.load() == 0) {"), keep_fail.index("swapRefreeze("))
        self.assertIn("(long)mSwapRevertHoldMs.load()", keep_fail)
        self.assertIn("nanoscreen::swapHoldAfterAnswer(now, false, mSwapTryDoneMs, mSwapSettleMs.load())", keep_fail)
        # A refusal gives the game back at once.
        self.assertIn("swapRefused();   // refused: nothing changed, the game runs again", result)

    def test_a_waiting_resume_is_not_lost_and_the_hold_is_set_where_the_swap_is_answered(self):
        ov = self.left(OVERLAY)
        cancel = dual.function(ov, "bool NanoMenu::swapResumeCancelLocked(const overlaypause::Target* keep) {")
        self.assertIn("return swapResumeCancelLocked(keep);",
                      dual.function(ov, "bool NanoMenu::swapResumeCancel(const overlaypause::Target* keep) {"))
        # Another game suspended meanwhile: the waiting game runs again at once, it is not left frozen.
        self.assertIn("if (keep && !(*keep == mSwapResumeTarget))", cancel)
        self.assertIn("nanoplat::get().pause->resumeTarget(mSwapResumeTarget.pkg, mSwapResumeTarget.pid);", cancel)
        # The same game: reported, so the caller takes the hold back.
        self.assertIn("same = true;", cancel)
        self.assertIn("return same;", cancel)
        # An action the game must run for takes a waiting resume over and makes it now (it is not left
        # frozen under Close Game's ESC, a launch or a screen move).
        ensure = dual.function(ov, "bool NanoMenu::overlayEnsureAppRunning(int timeoutMs) {")
        self.assertLess(ensure.index("if (!mSwapResumePending) return true;"), ensure.index("mSwapResumePending = false;"))
        self.assertLess(ensure.index("mSwapResumeGen.fetch_add(1);"), ensure.index("nanoplat::get().pause->letRun(timeoutMs)"))
        call = dual.function(self.left(MONITOR_MODE), "bool NanoMenu::mainScreenCall(int call, const std::string& args) {")
        # The worker that gets the answer sets the hold, so a Quick Menu closed at once is not held to the cap.
        self.assertIn("if (call == MSC_TRY && mSwapHoldUntilMs.load() > 0)", call)
        self.assertIn("nanoscreen::swapHoldAtTryResult(", call)

    def test_a_menu_that_leaves_the_game_running_does_not_keep_it_suspended(self):
        tick = dual.function(self.left(MONITOR_MODE), "void NanoMenu::mainScreenTick() {")
        self.assertIn("if (mOverlayShown && nanoscreen::resumeWhenHoldEnds(true, mDualTouchOnly)) {", tick)
        self.assertIn("overlayPauseApp(false);", tick[tick.index("resumeWhenHoldEnds(true, mDualTouchOnly)"):])
        refused = dual.function(self.left(OVERLAY), "void NanoMenu::swapRefused() {")
        self.assertIn("if (nanoscreen::resumeWhenHoldEnds(mOverlayShown, mDualTouchOnly)) overlayPauseApp(false);", refused)
        # The hold is never for good: it starts at the cap and every answer sets it.
        freeze = dual.function(self.left(OVERLAY), "void NanoMenu::swapFreezeGame() {")
        self.assertIn("(int64_t)uptimeMillis() + nanoscreen::kSwapHoldMaxMs", freeze)
        self.assertIn("overlayPauseApp(true);", freeze)

    def test_the_state_is_declared(self):
        header = self.left(HEADER)
        for text in ("void swapFreezeGame();", "void swapRefused();", "void swapResumeLater(const overlaypause::Target& t);", "bool swapResumeCancel(const overlaypause::Target* keep);",
                     "std::atomic<int64_t> mSwapHoldUntilMs{0};", "std::atomic<uint32_t> mSwapResumeGen{0};",
                     "void rebuildSecondarySurfaces(int w, int h);",
                     # hold52: the refreeze is run by a timer thread as well as the render thread.
                     "bool swapRefreeze(long holdUntilMs, const char* why);", "void swapArmRefreeze(long atMs);",
                     "void swapDisarmRefreeze() { mSwapRefreezeAtMs.store(0); }",
                     "std::atomic<bool> mSwapFroze{false};", "std::atomic<long> mSwapTryDoneMs{0};",
                     "std::atomic<int64_t> mSwapRefreezeAtMs{0};", "std::atomic<int64_t> mSwapRevertHoldMs{0};",
                     "overlaypause::Target mSwapTarget;"):
            self.assertIn(text, header)


class HoldOnlyWhileTheSwapSettles(dual.Sections):
    """hold52 (owner decision 2026-12-14, "end the hold after the swap settles"): the game is held still while
    the swap settles (about 3 s), runs through the Keep This Main Screen? countdown and is held still again just
    before anything swaps the screens back under it. The times are decided on the host
    (NanoScreenChoice_test.cpp); this pins the wiring."""

    def test_the_hold_set_where_the_swap_is_answered_ends_at_the_settling(self):
        call = dual.function(self.left(MONITOR_MODE), "bool NanoMenu::mainScreenCall(int call, const std::string& args) {")
        guard = call[call.index("if (call == MSC_TRY && mSwapHoldUntilMs.load() > 0) {"):]
        # The three times come from one answer, in the worker that gets it (the overlay may be down).
        self.assertIn("mSwapHoldUntilMs.store((int64_t)nanoscreen::swapHoldAtTryResult(ok, secs, doneMs, kTrialSecs, settleMs));", guard)
        self.assertIn("mSwapRevertHoldMs.store((int64_t)nanoscreen::swapRevertHoldAtTryResult(ok, secs, doneMs, kTrialSecs));", guard)
        self.assertIn("swapArmRefreeze(nanoscreen::swapRefreezeAtTryResult(ok, secs, doneMs, kTrialSecs, settleMs));", guard)
        self.assertIn("mSwapTryDoneMs = doneMs;", guard)

    def test_the_game_runs_while_the_prompt_is_open(self):
        tick = dual.function(self.left(MONITOR_MODE), "void NanoMenu::mainScreenTick() {")
        release = tick[:tick.index("if (mMainCall != MSC_NONE) {")]
        # Released at the hold's end whether or not the prompt is open.
        self.assertIn("if (mSwapFroze && mMainCall == MSC_NONE &&", release)
        self.assertNotIn("mMainTrialOpen", release)
        # A pausing Quick Menu keeps the pause; the log says when a game runs again with the overlay up.
        self.assertIn("nanoscreen::resumeWhenHoldEnds(true, mDualTouchOnly)", release)
        self.assertIn("swapLogSettleTiming(mRaiseFocus.pkg, true);", release)
        self.assertLess(release.index("swapLogSettleTiming(mRaiseFocus.pkg, true);"), release.index("overlayPauseApp(false);"))
        self.assertLess(release.index("mSwapFroze = false;"), release.index("overlayPauseApp(false);"))

    def test_the_game_is_held_again_by_a_timer_that_needs_no_render_loop(self):
        arm = dual.function(self.left(OVERLAY), "void NanoMenu::swapArmRefreeze(long atMs) {")
        self.assertIn("if (atMs <= 0) {", arm)
        self.assertIn("mSwapRefreezeAtMs.store((int64_t)atMs);", arm)
        # A thread, as the waiting resume's: nothing draws while the Quick Menu is closed.
        self.assertIn("std::thread([this, atMs] {", arm)
        # It stops when an answer took the time back, and fires once.
        self.assertIn("if (mSwapRefreezeAtMs.load() != (int64_t)atMs) return;", arm)
        self.assertIn("mSwapRefreezeAtMs.compare_exchange_strong(armed, 0)", arm)
        self.assertIn("swapRefreeze((long)mSwapRevertHoldMs.load(), \"the countdown is about to end\");", arm)
        # Polled (100 ms) like the waiting resume (200 ms), never per frame.
        self.assertIn("usleep(", arm)

    def test_a_refreeze_is_the_first_freeze_again(self):
        fn = dual.function(self.left(OVERLAY), "bool NanoMenu::swapRefreeze(long holdUntilMs, const char* why) {")
        self.assertIn("if (!mSwapTarget.valid()) return false;", fn)
        # The flag counts only while the game really is suspended (an action that resumed it leaves it stale),
        # and the hold moves under the mutex the waiting resume decides under.
        self.assertIn("const bool suspendedNow = overlaySwapSuspended(t);", fn)
        self.assertIn("held = mSwapResumePending || (mSwapFroze && suspendedNow);", fn)
        self.assertLess(fn.index("held = mSwapResumePending"), fn.index("mSwapHoldUntilMs.store((int64_t)holdUntilMs);"))
        self.assertLess(fn.index("mSwapHoldUntilMs.store((int64_t)holdUntilMs);"), fn.index("if (held) {"))
        # Held already: only the hold moves (the tick and the waiting resume both read it).
        # A game that is gone (closed, ended with another app in front) is not suspended again.
        self.assertIn("if (swapTargetGone(t)) {", fn)
        self.assertLess(fn.index("if (swapTargetGone(t)) {"), fn.index("held = mSwapResumePending"))
        # The look, the mark and the suspend are made under one lock (review52b round 2): the overlay's resume
        # and the waiting resume decide under the same mutex.
        locked = fn[fn.index("const bool suspendedNow"):fn.index("if (held) {")]
        for text in ("mSwapFroze = true;", "nanoplat::get().pause->pause(t.pkg, t.pid, overlaypause::kReasonMenu);", "gen = swapResumeArmLocked(t);",
                     "nanoscreen::swapSuspendWanted("):
            self.assertIn(text, locked)
        # A running game is frozen again only while a swap back may still come: a late call (a revert, or a
        # trial found ended elsewhere long after it) leaves it running and forgets it.
        self.assertIn("if (!nanoscreen::swapSuspendWanted((long)uptimeMillis(), (long)mSwapRevertHoldMs.load())) {", fn)
        self.assertIn("is not held again, no swap back is pending", fn)
        guard = fn.index("swapSuspendWanted(")
        self.assertLess(fn.index("} else if (!held) {"), guard)
        self.assertLess(guard, fn.index("forget = true;"))
        self.assertLess(fn.index("forget = true;"), fn.index("nanoplat::get().pause->pause(t.pkg, t.pid, overlaypause::kReasonMenu);"))
        self.assertLess(fn.index("if (forget) {"), fn.index("swapForgetTarget();", fn.index("if (forget) {")))
        # A menu that pauses the game has it suspended: not a second time, only marked held.
        self.assertIn("if (!held && suspendedNow) {", fn)
        self.assertLess(fn.index("if (!held && suspendedNow) {"), fn.index("nanoplat::get().pause->pause(t.pkg, t.pid, overlaypause::kReasonMenu);"))
        self.assertEqual(fn.count("nanoplat::get().pause->pause(t.pkg, t.pid, overlaypause::kReasonMenu);"), 1)
        # A running game: suspended, and a resume waits out the hold (never frozen with none scheduled).
        self.assertLess(fn.index("nanoplat::get().pause->pause(t.pkg, t.pid, overlaypause::kReasonMenu);"), fn.index("gen = swapResumeArmLocked(t);"))
        self.assertIn("if (armed) swapResumeWait(t, gen);", fn)
        self.assertIn("before the screens change back", fn)
        # The game is the one held for this swap, set when it was suspended and dropped when refused.
        freeze = dual.function(self.left(OVERLAY), "void NanoMenu::swapFreezeGame() {")
        self.assertIn("mSwapTarget = overlaySuspendTarget();", freeze)
        self.assertIn("mSwapTarget = overlaypause::Target();", freeze)
        self.assertIn("swapDisarmRefreeze();", freeze)
        refused = dual.function(self.left(OVERLAY), "void NanoMenu::swapRefused() {")
        self.assertIn("mSwapTarget = overlaypause::Target();", refused)
        self.assertIn("swapDisarmRefreeze();", refused)

    def test_nano_holds_the_game_before_its_own_revert_and_the_revert_waits_for_it(self):
        mm = self.left(MONITOR_MODE)
        revert = dual.function(mm, "void NanoMenu::mainScreenRevert() {")
        self.assertLess(revert.index("swapDisarmRefreeze();"), revert.index("swapRefreeze("))
        self.assertLess(revert.index("swapRefreeze("), revert.index("mainScreenCall(MSC_REVERT"))
        call = dual.function(mm, "bool NanoMenu::mainScreenCall(int call, const std::string& args) {")
        # In the call's own thread (the render thread never waits), before the screens are asked to change back.
        self.assertIn("if (call == MSC_REVERT) nanoplat::get().pause->waitSent(nanoscreen::kSwapFreezeWaitMs);", call)
        self.assertLess(call.index("waitSent("), call.index("displayCommand("))
        # The wait is the GamePause seam's (CU-SYNC54): the firmware posts a wait ticket behind the
        # freeze, Linux sends synchronously. nano-144's queue settledBy is the worker's own order.
        pause_h = open(os.path.join(util.ROOT, "nano/NanoPlatform.h")).read()
        self.assertIn("virtual bool waitSent(int timeoutMs) = 0;", pause_h)
        firmware = self.left(NANO + "platform/firmware/GamePause.cpp")
        self.assertIn("bool waitSent(int timeoutMs) override { return postAndWait(request(Kind::kWait), timeoutMs, \"waitSent\"); }", firmware)

    def test_a_keep_needs_no_refreeze(self):
        call = dual.function(self.left(MONITOR_MODE), "bool NanoMenu::mainScreenCall(int call, const std::string& args) {")
        keep = call[call.index("if (call == MSC_KEEP && ok) {"):]
        # Where the answer arrives, so a Quick Menu closed after the Keep does not leave the timer armed.
        self.assertIn("swapDisarmRefreeze();", keep)
        self.assertIn("nanoscreen::swapHoldAfterAnswer((long)android::uptimeMillis(), true,", keep)
        self.assertLess(keep.index("swapDisarmRefreeze();"), keep.index("swapHoldAfterAnswer("))

    def test_a_keep_takes_the_timer_back_at_the_press(self):
        # Not when the call returns (up to 3.5 s later): a timer that fires in between would freeze the running
        # game for a swap that is not going to happen (hold52 round 1).
        answer = dual.function(self.left(MONITOR_MODE), "void NanoMenu::mainScreenAnswer(bool keep) {")
        keep = answer[answer.index("if (keep && nowMs < mMainTrialEndMs) {"):]
        self.assertIn("swapDisarmRefreeze();", keep)
        self.assertLess(keep.index("swapDisarmRefreeze();"), keep.index("mainScreenCall(MSC_KEEP"))

    def test_the_holds_are_stored_before_the_answer_is_published(self):
        # The render thread takes the answer as soon as mMainDone is set, and a no-room revert it makes must
        # not have its hold written over by the worker afterwards (hold52 round 1).
        call = dual.function(self.left(MONITOR_MODE), "bool NanoMenu::mainScreenCall(int call, const std::string& args) {")
        self.assertLess(call.index("swapArmRefreeze(nanoscreen::swapRefreezeAtTryResult("), call.index("mMainDone = true;"))
        self.assertLess(call.index("mSwapHoldUntilMs.store((int64_t)nanoscreen::swapHoldAtTryResult("), call.index("mMainDone = true;"))
        self.assertLess(call.index("mMainDone = true;"), call.index("FrameFlag::wake();"))

    def test_the_prompts_end_is_one_formula(self):
        # The refreeze timer fires kSwapRefreezeLeadMs before the prompt's end: the prompt and the timer use the
        # same helper (nanoscreen::swapPromptEndMs), so editing one cannot move them apart.
        result = dual.function(self.left(MONITOR_MODE),
                               "void NanoMenu::mainScreenResult(int call, bool ok, const std::string& out, long doneMs) {")
        self.assertIn("const long end = nanoscreen::swapPromptEndMs(secs, doneMs, kTrialSecs);", result)
        header = self.left(NANO + "NanoScreenChoice.h")
        self.assertIn("const long at = swapPromptEndMs(trialSecs, doneMs, trialCapSecs) - kSwapRefreezeLeadMs;", header)
        self.assertIn("return swapPromptEndMs(trialSecs, doneMs, trialCapSecs) + kSwapAfterRevertMs;", header)

    def test_the_held_game_is_forgotten_when_it_is_closed_or_gone(self):
        ov = self.left(OVERLAY)
        forget = dual.function(ov, "void NanoMenu::swapForgetTarget() {")
        self.assertIn("swapDisarmRefreeze();", forget)
        self.assertIn("mSwapTarget = overlaypause::Target();", forget)
        self.assertIn("mSwapFroze = false;", forget)
        close = dual.function(ov, "void NanoMenu::overlayCloseFocusedApp() {")
        self.assertIn("swapForgetTarget();", close)
        tick = dual.function(ov, "void NanoMenu::overlayFocusTick() {")
        self.assertIn("swapForgetTarget();", tick)
        # The game another app took the place of is not suspended again, nor a dead package.
        gone = dual.function(ov, "bool NanoMenu::swapTargetGone(const overlaypause::Target& t) {")
        self.assertIn("sys.gammaos.gamepad.fg_prev_gone", gone)
        self.assertIn("if (fg.empty() || fg == t.pkg) return false;", gone)
        # A game a menu action resumed (Quick Resume save, a layout move) is no longer marked suspended.
        ensure = dual.function(ov, "bool NanoMenu::overlayEnsureAppRunning(int timeoutMs) {")
        self.assertLess(ensure.index("mSwapFroze = false;"), ensure.index("nanoplat::get().pause->letRun(timeoutMs)"))

    def test_the_decision_is_recorded_and_the_long_hold_is_gone_from_the_docs(self):
        def doc(name):
            return util.slurp(os.path.join(util.ROOT, name), text=True)
        od = doc("OWNER_DECISIONS_45.md")
        decision = od[od.index("### dualcrash52-1:"):od.index("### dualcrash52-2:")]
        self.assertIn("end the hold after the swap settles", decision)
        self.assertIn("2026-12-14", decision)
        self.assertIn("kSwapRefreezeLeadMs", decision)
        self.assertNotIn("it is an open question for the owner", decision)
        todo = doc("TODO.md")
        section = todo[todo.index("### A game over a main screen swap"):todo.index("### Review fixes for build 51")]
        self.assertIn("Owner decision 2026-12-14, hold52", section)
        self.assertNotIn("Choose: keep the hold over the prompt", section)
        for log in ("is held still while the screens change", "runs again", "held still before the screens change back"):
            self.assertIn(log, section)
        readme = doc("README.md")
        self.assertNotIn("it stays held\n  while Keep This Main Screen? is open", readme)
        self.assertIn("then it runs again through the Keep This Main Screen? countdown", readme.replace("\n  ", " "))


class SettleWaitIsMeasurable(dual.Sections):
    """hold52: the settle wait is a guess at a safe limit; persist.gammaos.nano.swap_settle_ms lets the Cube measure it."""

    def test_the_property_is_read_once_when_the_swap_is_asked_for(self):
        mm = self.left(MONITOR_MODE)
        chosen = dual.function(mm, "void NanoMenu::mainScreenChosen(int sel) {")
        self.assertIn("property_get(nanoscreen::kSwapSettleProp, v, \"\");", chosen)
        self.assertIn("mSwapSettleMs.store(nanoscreen::swapSettleMs(v));", chosen)
        self.assertLess(chosen.index("swapSettleMs(v)"), chosen.index("swapFreezeGame();"))
        self.assertLess(chosen.index("swapFreezeGame();"), chosen.index("mainScreenCall(MSC_TRY"))
        # Not anywhere else (never per frame).
        self.assertEqual(mm.count("property_get(nanoscreen::kSwapSettleProp"), 1)
        for rel in ("NanoMenuOverlay.cpp", "NanoMenuRender.cpp", "NanoMenu.cpp"):
            self.assertNotIn("kSwapSettleProp", self.left(NANO + rel), rel)
        header = self.left(NANO + "NanoScreenChoice.h")
        self.assertIn('"persist.gammaos.nano.swap_settle_ms"', header)
        self.assertIn("inline constexpr long kSwapSettleMinMs = 500;", header)
        self.assertIn("v > kSwapAfterTryMs ? kSwapAfterTryMs : v", header)

    def test_every_settle_hold_takes_the_value_read_for_this_swap(self):
        # The constant is the default and the upper end of the clamp only: nothing else uses it.
        for rel in ("NanoMenuMonitorMode.cpp", "NanoMenuOverlay.cpp", "NanoMenu.cpp"):
            self.assertNotIn("kSwapAfterTryMs", self.left(NANO + rel).replace("kSwapAfterTryMs));", ""), rel)
        header = self.left(NANO + "NanoScreenChoice.h")
        body = header[header.index("inline constexpr long swapHoldAfterAnswer("):]
        for fn in ("swapHoldAfterAnswer(long nowMs, bool keep, long tryAnsweredMs, long settleMs)",
                   "swapRefreezeAtTryResult(bool ok, int trialSecs, long doneMs, int trialCapSecs, long settleMs)",
                   "swapHoldAtTryResult(bool ok, int trialSecs, long doneMs, int trialCapSecs, long settleMs)"):
            self.assertIn(fn, header)
        self.assertNotIn("+ kSwapAfterTryMs", body)
        mm = self.left(MONITOR_MODE)
        self.assertNotIn("kSwapAfterTryMs", mm)
        # The Keep path, the try-result path and the no-trial path all use the member.
        call = dual.function(mm, "bool NanoMenu::mainScreenCall(int call, const std::string& args) {")
        self.assertIn("const long settleMs = mSwapSettleMs.load();", call)
        result = dual.function(mm, "void NanoMenu::mainScreenResult(int call, bool ok, const std::string& out, long doneMs) {")
        self.assertIn("mSwapHoldUntilMs.store((int64_t)(doneMs + mSwapSettleMs.load()));", result)
        calls = re.findall(r"swapHoldAfterAnswer\(([^;]*);", mm)
        self.assertEqual(len(calls), 5)
        for c in calls:
            self.assertIn("mSwapSettleMs.load()", c)

    def test_the_timing_is_logged_once_per_swap(self):
        mm = self.left(MONITOR_MODE)
        call = dual.function(mm, "bool NanoMenu::mainScreenCall(int call, const std::string& args) {")
        self.assertIn("system_server answered the swap %ld ms after it was asked (ok %d), settle wait %ld ms", call)
        self.assertIn("main screen: settle wait %ld ms for this swap", mm)
        ov = self.left(OVERLAY)
        later = dual.function(ov, "void NanoMenu::swapResumeWait(const overlaypause::Target& t, uint32_t gen) {")
        self.assertIn("swapLogSettleTiming(t.pkg, true);", later)
        timing = dual.function(ov, "void NanoMenu::swapLogSettleTiming(const std::string& pkg, bool runs) {")
        self.assertIn("runs again, %ld ms after the answer (settle wait %ld ms)", timing)
        self.assertIn("display 0 settled %ld ms after the answer (negative: before it)", timing)
        # Stale state of an earlier swap (or a refused swap) must not reach the line (hold52 round 1).
        self.assertIn("mSwapTryDoneMs.store(0);", mm)
        self.assertIn("mDisplaySizeChangedMs.store(0);", mm)
        self.assertLess(mm.index("mSwapAskedMs.store("), mm.index("mSwapTryDoneMs.store(0);"))
        self.assertIn("if (answerMs <= 0 || answerMs < askedMs) {", timing)
        layer = self.left(LAYER)
        self.assertIn("mDisplaySizeChangedMs.store((long)uptimeMillis());", layer)
        # In the resume thread and the one-time size change: no per-frame logging added.
        resize = dual.function(layer, "bool NanoMenu::resizeFlingerSurface(int lw, int lh) {")
        self.assertEqual(resize.count("mDisplaySizeChangedMs.store("), 1)

    def test_the_test_and_the_evidence_are_recorded(self):
        def doc(name):
            return util.slurp(os.path.join(util.ROOT, name), text=True)
        todo = doc("TODO.md")
        section = todo[todo.index("### A game over a main screen swap"):todo.index("### Review fixes for build 51")]
        self.assertIn("Find the safe settle limit", section)
        for value in ("3000", "2000", "1500", "1000"):
            self.assertIn(value, section)
        self.assertIn("persist.gammaos.nano.swap_settle_ms", section)
        self.assertIn("PPSSPP 1.20.4 draws a too-large cropped picture", section)
        self.assertIn("runVulkanRenderLoop: Already running", section)
        od = doc("OWNER_DECISIONS_45.md")
        self.assertIn("### dualcrash52-6:", od)
        self.assertIn("### dualcrash52-7:", od)
        self.assertIn("Source Crop `0 0 720 720`", od)


class Review52b(dual.Sections):
    """review52b: a touch-only menu waits for the second screen while the screens swap; a held game behind another
    app is not left frozen; the settle-limit timing is logged wherever the hold ends. The times are decided on the
    host (NanoScreenChoice_test.cpp); this pins the wiring."""

    def test_a_touch_only_menu_waits_for_the_second_screen_while_the_screens_swap(self):
        rec = dual.function(self.left(OVERLAY), "void NanoMenu::overlayTouchOnlyReconcile() {")
        self.assertIn("const bool inputGone = (secondIsMonitor() ? !pointerPresent() : mTouchInputOff == 1);", rec)
        wait = rec[rec.index("if (!mOverlayWallpaper && !inputGone) {"):]
        # As long as the screens swap (a swap or revert out, or answered less than its fixed change time and the
        # grace ago: not the tunable settle wait), bounded ...
        self.assertIn("nanoscreen::screensSwapping(mainCallSwaps(), nowMs, mScreensSwapDoneMs, mScreensSwapWasRevert)",
                      wait)
        self.assertNotIn("mSwapSettleMs", rec)
        # ... before anything takes the controller or pauses the game.
        self.assertIn("if (nanoscreen::touchOnlyWaitsForSecond(nowMs, (long)mSecondWaitSinceMs, swapping)) return;", wait)
        self.assertLess(wait.index("touchOnlyWaitsForSecond("), wait.index("mDualTouchOnly = false;"))
        self.assertLess(wait.index("touchOnlyWaitsForSecond("), wait.index('property_set("sys.gammaos.nano.drop_input", "1");'))
        self.assertLess(wait.index("touchOnlyWaitsForSecond("), wait.index("overlayGameHold(overlaypause::kReasonMenu, true);"))
        self.assertLess(wait.index("if (mSecondWaitSinceMs == 0 && swapping) {"), wait.index("mSecondWaitSinceMs = nowMs;"))
        self.assertIn("mSecondWaitSinceMs = 0;", rec[:rec.index("if (!mOverlayWallpaper && !inputGone) {")])
        # The answer of a swap or a revert (not a Keep) is when the screens changed; a revert's can be put off.
        result = dual.function(self.left(MONITOR_MODE),
                               "void NanoMenu::mainScreenResult(int call, bool ok, const std::string& out, long doneMs) {")
        self.assertIn("if (ok && call != MSC_KEEP) {", result)
        self.assertIn("mScreensSwapDoneMs = doneMs;", result)
        self.assertIn("mScreensSwapWasRevert = call == MSC_REVERT;", result)
        self.assertLess(result.index("mScreensSwapDoneMs = doneMs;"), result.index("switch (call) {"))
        header = self.left(HEADER)
        self.assertIn("int64_t mSecondWaitSinceMs = 0;", header)
        self.assertIn("long mScreensSwapDoneMs = 0;", header)
        self.assertIn("bool mainCallSwaps() const { return mMainCall == MSC_TRY || mMainCall == MSC_REVERT; }", header)
        choice = self.left(NANO + "NanoScreenChoice.h")
        self.assertIn("return revert ? kSwapAfterRevertMs : kSwapAfterTryMs;", choice)

    def test_nothing_of_the_menu_shows_or_takes_input_on_the_main_screen_while_it_waits(self):
        ov = self.left(OVERLAY)
        pending = dual.function(ov, "bool NanoMenu::touchOnlySecondPending() const {")
        for text in ("mDualTouchOnly", "mUiOnPanel", "mOverlayWallpaper", "nanoscreen::screensSwapping(", "panelUiRaw(nullptr)"):
            self.assertIn(text, pending)
        # The main layer's show waits.
        render = self.left(NANO + "NanoMenuRender.cpp")
        self.assertIn("if (mOverlayMode && mOverlayPendingShow && !touchOnlySecondPending()) {", render)
        # The holds on touch and the mouse stay (the dispatcher drops the mouse only with a hold display).
        sync = dual.function(ov, "void NanoMenu::panelTouchSync() {")
        self.assertIn("if (hold < 0 && touchOnlySecondPending()) hold = mPanelTouchHold;", sync)
        self.assertLess(sync.index("touchOnlySecondPending()"), sync.index("const int mouseHold = hold >= 0"))
        # Nano reads no mouse for the menu that is away.
        inp = self.left(NANO + "NanoMenuInput.cpp")
        self.assertIn("(!overlaypause::raiseTakesMouse(mRaiseKind) || touchOnlySecondPending())", inp)
        # The game's hold does not end into it; the end is decided under the refreeze's mutex.
        tick = dual.function(self.left(MONITOR_MODE), "void NanoMenu::mainScreenTick() {")
        release = tick[:tick.index("if (mMainCall != MSC_NONE) {")]
        self.assertIn("if (mSwapFroze && mMainCall == MSC_NONE && !touchOnlySecondPending()) {", release)
        locked = release[release.index("std::lock_guard<std::mutex> lk(mSwapResumeMutex);"):]
        self.assertLess(locked.index("mSwapHoldUntilMs.load()"), locked.index("mSwapFroze = false;"))
        self.assertLess(locked.index("holdEnded = true;"), locked.index("if (holdEnded) {"))

    def test_a_held_game_behind_another_app_is_not_left_frozen(self):
        ov = self.left(OVERLAY)
        fn = dual.function(ov, "bool NanoMenu::swapRefreeze(long holdUntilMs, const char* why) {")
        # An app in front may leave the game visible and drawing (a dialog, the PSP clock's pause activity):
        # held as before (review52b round 2); its resume is woken by the other app's resume or suspend.
        self.assertNotIn("swapTargetInFront", fn)
        self.assertNotIn("swapTargetInFront", self.left(NANO + "NanoScreenChoice.h"))
        # A resume waiting for another game is made when this game is resumed, or when this game's own resume
        # starts waiting (one slot): never cancelled with nothing left to wake it.
        arm = dual.function(ov, "uint32_t NanoMenu::swapResumeArmLocked(const overlaypause::Target& t) {")
        self.assertIn("if (mSwapResumePending && !(mSwapResumeTarget == t)) {", arm)
        self.assertLess(arm.index("nanoplat::get().pause->resumeTarget(mSwapResumeTarget.pkg, mSwapResumeTarget.pid);"), arm.index("mSwapResumeTarget = t;"))
        later = dual.function(ov, "void NanoMenu::swapResumeLater(const overlaypause::Target& t) {")
        self.assertLess(later.index("gen = swapResumeArmLocked(t);"), later.index("swapResumeWait(t, gen);"))
        pause = dual.function(ov, "void NanoMenu::overlayPauseApp(bool pause) {")
        self.assertIn("if (swapResumeCancelLocked(&t)) mSwapFroze = true;", pause)
        self.assertIn("swapResumeCancelLocked(&t);", pause)

    def test_the_settle_timing_is_logged_wherever_the_hold_ends(self):
        tick = dual.function(self.left(MONITOR_MODE), "void NanoMenu::mainScreenTick() {")
        release = tick[:tick.index("if (mMainCall != MSC_NONE) {")]
        self.assertIn("swapLogSettleTiming(mRaiseFocus.pkg, true);", release)
        self.assertIn("swapLogSettleTiming(mRaiseFocus.pkg, false);", release)
        timing = dual.function(self.left(OVERLAY), "void NanoMenu::swapLogSettleTiming(const std::string& pkg, bool runs) {")
        self.assertIn("the hold on %s ended %ld ms after the answer (settle wait %ld ms); the menu keeps it paused", timing)
        self.assertIn("void swapLogSettleTiming(const std::string& pkg, bool runs);", self.left(HEADER))

    def test_the_docs_say_what_changed(self):
        def doc(name):
            return util.slurp(os.path.join(util.ROOT, name), text=True)
        todo = doc("TODO.md")
        section = todo[todo.index("### A game over a main screen swap"):todo.index("### Review fixes for build 51")]
        # The settle test's grep catches every timing line.
        pattern = re.search(r'grep -E "(main screen: \(settle wait[^"]*)"', section).group(1)
        for line in ("main screen: org.ppsspp.ppsspp runs again, 3012 ms after the answer (settle wait 3000 ms)",
                     "main screen: the hold on org.ppsspp.ppsspp ended 3012 ms after the answer (settle wait 3000 ms); "
                     "the menu keeps it paused",
                     "main screen: display 0 settled 812 ms after the answer (negative: before it)",
                     "main screen: settle wait 1500 ms for this swap (persist.gammaos.nano.swap_settle_ms=\"1500\")",
                     "main screen: system_server answered the swap 900 ms after it was asked (ok 1), settle wait 3000 ms"):
            self.assertTrue(re.search(pattern, line), line)
        # Check 1 has a mouse case and a no-mouse case.
        check1 = section[section.index("- [ ] 1. (Blocking"):section.index("- [ ] 2.")]
        self.assertIn("With a mouse (review52b)", check1)
        self.assertIn("Without a mouse (dualcrash52-1)", check1)
        self.assertNotIn("which the review52 fix addresses", section)
        od = doc("OWNER_DECISIONS_45.md")
        self.assertNotIn("the review52 fix addresses that", od)
        note = od[od.index("\n## review52b\n"):]
        for text in ("kSwapSecondWaitMaxMs", "swapScreensChangeMs", "touchOnlySecondPending", "swapLogSettleTiming",
                     "drop_input", "mSwapResumeMutex"):
            self.assertIn(text, note)


class QuitDisarmsTheRefreeze(dual.Sections):
    def test_quit_to_home_and_staying_as_the_home_forget_the_swap_target(self):
        """Review 52, round 3: Quit to Home (the Home hold, the Quick Menu's Quit) and the overlay staying as the
        home disarm the swap's refreeze first, as Close Game does: a game saving on its ESC is never frozen
        mid-save before a swap back."""
        quit_ = dual.function(self.left(OVERLAY), "void NanoMenu::overlayQuitToHome(bool keepApp) {")
        self.assertLess(quit_.index("swapForgetTarget();"), quit_.index("overlayLetGameRun(1500);"))
        stay = dual.function(self.left(OVERLAY), "void NanoMenu::overlayStayAsLauncher(const char* why) {")
        self.assertIn("swapForgetTarget();", stay)
