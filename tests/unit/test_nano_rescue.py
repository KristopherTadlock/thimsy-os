"""The overlay's suspend, Close Game / Close App and the CPU Quick Menu (nano-rescue), PLAN.md sections 1, 2
and 4: Nano's pure modules and their AOSP tests (test/unit/*_test.cpp, test/e2e/NanoRescue_e2e_test.cpp),
built with g++ against tests/fixtures/nano_gtest from the files the Thimsy patch creates, as
test_nano_units.py builds Nano's other helpers. The end-to-end test is the GPU lock itself: a fake overlay
thread blocked inside its "GPU call" on a real heartbeat file, with the real stall detector, menu, drawing
and actions behind fakes for SurfaceFlinger, binder and init.

Text checks on the patch cover the wiring a host build can't: nano-rescue links no EGL or GLES, init starts
it in Nano mode with the shared /dev/nano, the overlay writes the heartbeat and hands raises to it, the
setting is in both settings trees, the overlay's Close row and dialog, PhoneWindowManager's focus rule, and
the translations of every new string.
"""
import json
import os
import re

from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_nano_units as units
from tests.unit import test_screen_arrangement as arrangement

NANO = units.NANO
# Every header of the rescue modules: each program gets them all (they include one another).
# NanoOverlayPause.h holds nano-144's suspend plan and request rules since W34-1 (NanoSuspendPlan.h, folded
# into the shared pause: the firmware GamePause's appctl driver).
HEADERS = ("NanoFocus.h", "NanoCloseLabel.h", "NanoConfirm.h", "NanoOverlayPause.h", "NanoPackageMatch.h",
           "NanoRetroArchCmd.h", "NanoRescueShm.h", "NanoGpuStall.h", "NanoRescueMenu.h", "NanoRescueInput.h",
           "NanoCpuRaster.h", "NanoBitmapFont.h", "NanoRescueCore.h", "NanoRescueAsyncSurface.h",
           "NanoRescueProcs.h", "NanoTextWrap.h")
PROGRAMS = {
    "focus": ((), "test/unit/NanoFocus_test.cpp"),
    "closelabel": ((), "test/unit/NanoCloseLabel_test.cpp"),
    "confirm": ((), "test/unit/NanoConfirm_test.cpp"),
    "overlaypause": ((), "test/unit/NanoOverlayPause_test.cpp"),
    "rescueshm": ((), "test/unit/NanoRescueShm_test.cpp"),
    "gpustall": ((), "test/unit/NanoGpuStall_test.cpp"),
    "rescuemenu": ((), "test/unit/NanoRescueMenu_test.cpp"),
    "rescueinput": ((), "test/unit/NanoRescueInput_test.cpp"),
    "rescueprocs": ((), "test/unit/NanoRescueProcs_test.cpp"),
    "cpuraster": (("NanoCpuRaster.cpp", "NanoTextWrap.cpp"), "test/unit/NanoCpuRaster_test.cpp"),
    "rescue_e2e": (("NanoCpuRaster.cpp", "NanoRescueCore.cpp", "NanoTextWrap.cpp"),
                   "test/e2e/NanoRescue_e2e_test.cpp"),
}
RC = NANO + "/gammaos-nano.rc"
BP = NANO + "/Android.bp"
RESCUE = NANO + "/rescue/nano_rescue.cpp"
OVERLAY = NANO + "/NanoMenuOverlay.cpp"
PWM = "frameworks/base/services/core/java/com/android/server/policy/PhoneWindowManager.java"
# The strings the CPU Quick Menu, the Close row and dialog, and the setting show (English keys).
NEW_STRINGS = (
    "The game isn't responding.", "The app isn't responding.", "Graphics aren't available.", "CPU Quick Menu is on.",
    "The controller view isn't available.", "Restart?", "Power Off?",
    "The system will restart. Anything you haven't saved will be lost.",
    "The system will power off. Anything you haven't saved will be lost.",
    "Close Game", "Close App", "Close Game?", "Close App?",
    "%s will be closed. Anything you haven't saved will be lost.", "CPU Quick Menu",
    "Opens the simple Quick Menu, drawn without the graphics chip, every time. For testing the menu used when a "
    "game locks up the graphics.", "Game", "Quick Menu", "Resume", "Restart", "Power Off", "No", "Yes")
LANGUAGES = ("ar", "da", "de", "el", "es", "fi", "fr", "he", "it", "ja", "ko", "nb", "nl", "pl", "pt", "ru", "sv",
             "th", "tr", "zh-cn", "zh-tw")


class Programs(util.TestCase):
    def run_program(self, name):
        helpers, test = PROGRAMS[name]
        return units.HostTests.build_and_run_sources(self, name, HEADERS, helpers, test, [])

    def expect_passed(self, proc, *names):
        for name in names:
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_focus(self):
        """Who has focus (section 2.0, D13): an app opened outside Nano too, never Nano's own menus."""
        self.expect_passed(self.run_program("focus"), "Focus.AnAppStartedOutsideNanosLauncherHasFocus",
                           "Focus.NanosMenusHaveFocusAtTheHomeEvenWithAStaleForegroundPackage",
                           "Focus.ANativeSessionIsTheNativeGame", "Focus.SystemPackagesNeverHaveFocus")

    def test_no_app_left_is_no_app_in_front(self):
        """Test 47: after the last app exits nothing treats it as the app in front, and the overlay is
        never lowered onto nothing (section 2.0)."""
        self.expect_passed(self.run_program("focus"), "Focus.FrontPkgFallsBackToTheLaunchOnlyBeforeFgPkgIsPublished",
                           "Focus.TheHomeIsNeverLoweredOntoNothing", "Focus.NoTaskLeftMeansNothingToReturnTo",
                           "Focus.AnAppThatLeftWhileTheMenuWasUpIsNotReturnedTo",
                           "Focus.NativeSessionAndThePspClockKeepTheirOwnLowering")
        self.expect_passed(self.run_program("rescue_e2e"), "RescueE2E.AnAppThatIsNotRunningIsNotTheFocus",
                           "RescueE2E.TheOverlayUpAsTheHomeMeansNanosMenusHaveFocus",
                           "RescueE2E.OverAnAppResumeLowersTheSummonAndGivesThePadBack",
                           "RescueE2E.AHomeLeftInTheHeartbeatByAnOverlayThatEndedIsNotTheHome",
                           "RescueE2E.AnOverlayStoppedAsTheHomeLeavesTheAppInFrontItsFocus",
                           "RescueE2E.ALiveNativeSessionIsInFrontOfTheHomeTheHeartbeatShows",
                           "RescueE2E.AnAppThatDiesUnderTheMenuLeavesNanosHomeUp",
                           "RescueE2E.AStaleFgPkgForAnAppThatIsGoneStillRaisesTheHome",
                           "RescueE2E.WithTheOverlayAsTheHomeResumeOverALiveAppStillLowers")
        self.expect_passed(self.run_program("rescueshm"), "RescueShm.AnOverlayThatEndsUpAsTheHomeLeavesNoHomeBehind",
                           "RescueShm.TheUiOnThePanelCountsOnlyWhileTheOverlayIsUp")

    def test_close_label(self):
        """Close Game for a game, Close App for an app, the dialog's name, and the landing row (D11)."""
        self.run_program("closelabel")

    def test_confirm(self):
        """The confirmation dialog opens on No and only an explicit Yes closes anything (D12)."""
        self.run_program("confirm")

    def test_suspend_plan(self):
        """Which raises suspend, and the requests' order (a resume never overtakes its suspend): nano-144's
        suspend plan, folded into the shared pause (NanoOverlayPause.h) at W34-1."""
        self.expect_passed(self.run_program("overlaypause"), "OverlayPauseRaise.OnlySummonedRaisesOverAnAppHold",
                           "OverlayPauseQueue.AResumeCanNeverOvertakeItsPause",
                           "OverlayPauseQueue.ACloseGoesAheadOfWhatWaits",
                           "OverlayPauseWorker.CloseKillsFrozenWithoutAThawFirst",
                           "OverlayPauseWorker.ASuspendWithNoAnswerStillGetsItsResume")

    def test_a_suspend_that_froze_nothing_is_tried_again(self):
        """pause53 (Dolphin ran on under the Quick Menu, build 52): NOT_FROZEN is a Retry for a suspend only; it
        is tried again after 200, 400 and 800 ms and counts as suspended meanwhile (no duplicate); a Resume,
        a Terminate or a close cancels it, so a game is never frozen after its menu closed; then it gives up;
        a later ask in the same raise is sent only when the first suspend did not take. single53 (one overlay
        at a time): one raise is one suspend and its close one resume, also when raises and closes come
        fast."""
        self.expect_passed(self.run_program("overlaypause"), "SuspendRetry.NotFrozenIsARetryForASuspendOnly",
                           "SuspendRetry.TheOverlayAsksAgainOnlyWhenTheFirstSuspendDidNotTake",
                           "SuspendRetry.CloseKeyNamesForTheLogs")

    def test_the_overlay_asks_again_and_the_worker_waits_for_retries(self):
        """The wiring a host build can't run: overlayPauseApp's guard asks the queue, the worker sends a due
        retry and logs a give-up, nano-rescue counts NOT_FROZEN as a failure, the closes are logged with
        their key."""
        from tests.unit import test_nano_app_control as appctl
        patch = util.thimsy_patch(text=True)

        def text(rel):   # what the patch adds to rel (each of these files may be one the patch only changes)
            return appctl.added(patch, rel)
        overlay = arrangement.shipped_text(patch, NANO + "/NanoMenuOverlay.cpp")
        body = overlay
        self.assertIn("overlaypause::needsSuspend(mRaiseSuspended,", body)
        self.assertIn("overlaySwapSuspended(overlaySuspendTarget())", body)
        self.assertNotIn("if (mRaiseSuspended || !mRaiseFocus.any()) return;", body)
        # The retry is scheduled in the shared queue (CU-SYNC54-11, slice 5): the firmware GamePause worker's
        # suspend answers kRetry for NOT_FROZEN, carrying when it was first made, and the queue schedules it
        # again after suspendRetryDelayMs (NanoOverlayPause_test pins the delays and the give-up).
        client = arrangement.shipped_text(patch, NANO + "/platform/firmware/GamePause.cpp")
        self.assertIn("overlaypause::sentOutcome(op, status)", client)
        self.assertIn("return appctlCall(nanoappctl::kSuspend, t.pkg, madeNs);", client)
        self.assertIn("bool waitSent(int timeoutMs) override", client)
        queue = arrangement.shipped_text(patch, NANO + "/NanoOverlayPause.h")
        self.assertIn("if (sent == Sent::kRetry) return retryOutcome(o, r, d);", queue)
        retry = queue[queue.index("Outcome retryOutcome(Outcome o, const Request& r, Driver d) {"):]
        self.assertIn("const int64_t delay = suspendRetryDelayMs(r.attempt);", retry[:retry.index("\n    }\n")])
        # single53 (one overlay at a time, owner 2026-12-16): the Button Map never opens over the Quick Menu,
        # so pause53's "the map asks again" is gone: the chord (bmapChordKey and its body bmapOpenHere,
        # wiibmap53) neither suspends nor raises anything.
        bmap_src = arrangement.shipped_text(patch, NANO + "/NanoMenuButtonMap.cpp")
        for fn in ("bool NanoMenu::bmapChordKey(", "void NanoMenu::bmapChordRun(", "bool NanoMenu::bmapOpenHere("):
            bmap_open = bmap_src[bmap_src.index(fn):]
            bmap_open = bmap_open[:bmap_open.index("\n}\n")]
            self.assertNotIn("overlayPauseApp(", bmap_open, fn)
            self.assertNotIn("overlayMenuRaised(", bmap_open, fn)
        self.assertNotIn("bmapAsksSuspendAgain", arrangement.shipped_text(patch, NANO + "/NanoOverlayPause.h"))
        # The Quick Menu's Button Map row (wiibmap53) closes the Quick Menu and gives the map over the game
        # alone the map's own raise, as a summon of the map on the raised layer does (the suspend stays asked
        # for on a single screen; in Dual Screen the map takes the pad unpaused, R2).
        row = bmap_src[bmap_src.index("void NanoMenu::bmapOpenFromQuickMenu() {"):]
        row = row[:row.index("\n}\n")]
        self.assertIn("overlayMenuRaised(overlaypause::RaiseKind::ButtonMap);", row)
        header = text(NANO + "/NanoAppSuspendClient.h")
        self.assertIn("constexpr int kNotFrozen = 7;", header)
        rescue = text(RESCUE)
        self.assertIn("status == nanoappctl::kOk || status == nanoappctl::kPartial) return CallResult::Ok;", rescue)
        bmap = text(NANO + "/NanoMenuButtonMap.cpp")
        self.assertIn('ALOGI("buttonmap: closed by %s', bmap)
        self.assertIn("overlaypause::closeKeyName(mLastKeyDownCode)", overlay)

    def test_dual_screen_touch_only_decision(self):
        """Dual Screen over a game (dualfocus48, D1, R1, R2): the Quick Menu, Applications and power-hold menus are
        touch-only, so they neither freeze the game nor drop its input nor read the pad; a single screen and a
        Dual Screen with no game are as before; the map, the keyboard and pop-ups keep the pad; only the pad is
        ignored, never the chord, the touch or the system keys."""
        self.expect_passed(self.run_program("overlaypause"), "DualFocus.ASingleScreenIsExactlyWhatItAlwaysWas",
                           "DualFocus.OverAGameTheQuickMenuApplicationsAndPowerHoldAreTouchOnly",
                           "DualFocus.TheControllerViewTheKeyboardAndPopUpsKeepTheirPadOverAGame",
                           "DualFocus.DualScreenWithNoGameIsAsBefore",
                           "DualFocus.OnlyThePadIsIgnoredNotTheChordTheTouchOrTheKeysThatReachTheQuickMenuAndHome")

    def test_second_pad_treatment(self):
        """The monitor as the second screen with no mouse (swaproles49): the menu over a game is on it with
        the controller and the game is not paused; any other raise is as before."""
        self.expect_passed(self.run_program("overlaypause"),
                           "SecondPad.TheMenuIsOnTheMonitorWithTheControllerAndTheGameKeepsRunning",
                           "SecondPad.EverythingElseIsAsBefore")

    def test_heartbeat(self):
        self.run_program("rescueshm")

    def test_gpu_stall(self):
        """When the CPU Quick Menu takes over (section 4.3), and that a healthy overlay never loses it."""
        self.expect_passed(self.run_program("gpustall"), "GpuStall.AHealthySummonIsLeftToTheOverlay",
                           "GpuStall.ASummonWithNoFrameIn800MsIsAStall", "GpuStall.AGpuSectionStuckPast750MsIsAStall",
                           "GpuStall.ASlowFirstRaiseBuildingTheXmbIsNotAStall",
                           "GpuStall.AHoldAHealthySystemAnswersNeverOpensIt")

    def test_rescue_menu(self):
        self.run_program("rescuemenu")

    def test_rescue_input(self):
        """Every way a pad reports the D-pad and face buttons, and the function button's hold."""
        self.expect_passed(self.run_program("rescueinput"),
                           "RescueInput.AHeldBackIsTheFunctionHoldWhereBackDoublesAsThatButton",
                           "RescueInput.APressMadeWhileTheMenuOpenedDoesNotCloseIt",
                           "RescueInput.AHoldReadLateIsTimedFromItsPress")

    def test_rescue_processes(self):
        """Without system_server, nano-rescue acts on the package's own processes only: on a uid other
        packages share, never theirs."""
        self.expect_passed(self.run_program("rescueprocs"), "RescueProcs.PackagesListGivesUidsAndSharing",
                           "RescueProcs.OnASharedUidOnlyTheProcessesNamedForThePackage",
                           "RescueProcs.NeverASystemUidOrAnUnknownPackage")

    def test_cpu_raster(self):
        """The CPU drawing fits 640x480 to 1080p in every rotation, and a full 1080p frame is fast."""
        self.expect_passed(self.run_program("cpuraster"), "CpuRaster.TheMenuFitsEveryPanelInEveryRotation",
                           "CpuRaster.TheDialogFitsEveryPanel", "CpuRaster.RotatedOutputIsTheUnrotatedOutputRotated",
                           "CpuRaster.AFull1080pFrameIsFast", "CpuRaster.ALineWithRaisedMarksIsWholeInItsRow",
                           "CpuRaster.AMarkBeforeTheLinesStartIsWholeAndTheLineStaysInPlace",
                           "CpuRaster.TheFallbackFontCoversLatin1Only")

    def test_gpu_lock_end_to_end(self):
        """The GPU lock: a game holds the GPU, the overlay's frame never comes, the CPU Quick Menu opens,
        freezes the game, and Close (after Yes) kills it, through system_server or directly when that is
        stuck too; blind when SurfaceFlinger is stuck."""
        self.expect_passed(self.run_program("rescue_e2e"), "RescueE2E.AGpuLockedGameIsClosedFromTheCpuQuickMenu",
                           "RescueE2E.SystemServerStuckTooKillsTheGameDirectly",
                           "RescueE2E.AnOverlayThatStaysStuckAfterTheCloseIsRestarted",
                           "RescueE2E.BlindModeStillClosesWithARightA", "RescueE2E.AHealthyOverlayIsNeverReplaced",
                           "RescueE2E.TheSmallestPanelFitsTheMenuAndDialog",
                           "RescueE2E.ANameTheFontCannotDrawIsNotARowOfBoxes",
                           "RescueE2E.RestartAndPowerOffAskAndThenGoThroughInit",
                           "RescueE2E.AnOverlayThatNeverComesBackLeavesTheMenu",
                           "RescueE2E.ACloseWithSystemServerStuckAndTheOverlayDownRaisesTheHome",
                           "RescueE2E.AfterTheSettingsCloseTheOverlayCanRaiseTheHome",
                           "RescueE2E.AHomeRaisedDuringTheSleepIsNoStallAtTheWake",
                           "RescueE2E.ResumeOverAHomeThatCrashedWaitsForTheNewOverlay")

    def test_a_stuck_display_never_stops_the_recovery_controls(self):
        """SurfaceFlinger stuck inside the menu's buffer call (dequeue or post): only the render thread
        waits; input, the blind timer and Close go on (and with no buffer at all)."""
        self.expect_passed(self.run_program("rescue_e2e"), "RescueE2E.ADisplayStuckInABufferCallStillTakesTheClose",
                           "RescueE2E.AHealthyDisplayGetsTheMenuFromTheRenderThread",
                           "RescueE2E.NoBufferAtAllStillGoesBlind",
                           "RescueE2E.ASurfaceFlingerStuckAsTheRescueStartsStillTakesTheClose")

    def test_a_menu_opened_again_shows_its_own_picture(self):
        """The first frame goes before the show, or the layer comes up with the last menu's Close dialog; a
        slow or refused buffer never costs the show."""
        self.expect_passed(self.run_program("rescue_e2e"), "RescueE2E.AMenuOpenedAgainComesUpWithItsOwnPicture",
                           "RescueE2E.TheCorePaintsBeforeItShowsAtEveryOpen",
                           "RescueE2E.AMenuWithNoBufferToPaintIntoIsStillShown",
                           "RescueE2E.AShowAskedForWhileTheBufferIsSlowGoesBeforeTheLook")

    def test_suspend_timeouts_and_refusals(self):
        """A suspend with no answer is still resumed; a refused close kills nothing."""
        self.expect_passed(self.run_program("rescue_e2e"), "RescueE2E.ASuspendWithNoAnswerIsStillResumed",
                           "RescueE2E.ASuspendThatFrozeNothingIsAskedAgainWhileTheMenuIsUp",
                           "RescueE2E.ARefusedCloseKillsNothing")

    def test_a_display_change_is_no_stall(self):
        """Test 47: a monitor connected at the wake, its DisplayPort link held the panel's frames for 1.5 s,
        and the CPU Quick Menu opened for that (section 4.3). A frame or a summon that overlaps a display
        change gets 5 s, so a GPU locked during a monitor connect is still caught."""
        self.expect_passed(self.run_program("gpustall"), "GpuStall.AFrameThatWaitsOnAMonitorConnectingIsNotAStall",
                           "GpuStall.AGpuLockDuringAMonitorConnectIsStillCaught",
                           "GpuStall.AChangeSeenDuringTheSectionCounts", "GpuStall.AnOldDisplayChangeGivesNoGrace",
                           "GpuStall.ASummonDuringADisplayChangeWaitsLongerForItsFrame",
                           "GpuStall.ASummonDuringADisplayChangeWithNoFrameStillStalls")
        self.expect_passed(self.run_program("rescue_e2e"), "RescueE2E.AFrameWaitingOnAMonitorConnectIsNotAStall",
                           "RescueE2E.AGpuLockedDuringAMonitorConnectIsStillCaught",
                           "RescueE2E.TheDisplaysChangingOrTheScreenComingOnIsADisplayChange")
        self.run_program("rescueshm")

    def test_the_cpu_menu_is_on_the_screen_that_shows(self):
        """Test 47: the CPU Quick Menu drew on the panel, which went off half a second later as the monitor
        took the main screen (section 4.4). It follows the screen while it is up, and looks as it shows."""
        self.expect_passed(self.run_program("rescue_e2e"), "RescueE2E.TheOpenMenuFollowsAMonitorTakingTheScreen",
                           "RescueE2E.TheMenuLooksAtTheScreensAsItShows",
                           "RescueE2E.ADialogUpDuringAMoveIsPaintedOnTheNewScreen")


class NoAppLeft(dual.Sections):
    """Test 47: RetroArch exited in Nano mode, and an hour later InputDispatcher still had it as display
    0's focused app and fg_pkg still named it (section 2.0)."""

    def test_wm_clearing_its_focused_app_clears_the_dispatchers(self):
        jni = self.added("frameworks/base/services/core/jni/com_android_server_input_InputManagerService.cpp")
        self.assertIn("mInputManager->getDispatcher().setFocusedApplication(displayId, nullptr);", jni)

    def test_no_task_left_clears_fg_pkg(self):
        bridge = self.added("frameworks/base/services/core/java/com/android/server/gamepad/GammapadVibrationBridge.java")
        self.assertIn('String pkg = "";', bridge)
        self.assertIn("if (!pkg.equals(mLastFgPkg)) {", bridge)
        # Every update on the main thread, in order: the listener posts instead of writing.
        self.assertRegex(bridge, r"mMainHandler\.post\(\(\) -> \{\s*clearLeftPackage\(\);\s*publishForegroundPackage\(pkg\);\s*\}\);")
        # No other one-argument call (one made straight on the listener's binder thread).
        self.assertEqual(bridge.count("publishForegroundPackage(pkg);"), 1)
        self.assertIn("mMainHandler.post(() -> updateForegroundPackage());", bridge)

    def test_close_app_follows_the_live_task_and_process(self):
        """closeapp52: fg_pkg also names a stopped task, a dead process, or an app Nano left behind its home;
        fg_live and left_pkg let Nano and nano-rescue drop it (NanoFocus.h fgGone, leftBehind)."""
        bridge = self.added("frameworks/base/services/core/java/com/android/server/gamepad/GammapadVibrationBridge.java")
        self.assertIn('SystemProperties.set("sys.gammaos.gamepad.fg_live", live);', bridge)
        self.assertIn("} else if (!top.isVisible && !top.isVisibleRequested && !asleepLately()) {", bridge)
        # Review 52: a top task made not visible by the sleeping display is not gone.
        self.assertIn("if (pm != null && !pm.isInteractive()) mAsleepSeenMs = now;", bridge)
        # fg_live goes out before fg_pkg.
        self.assertLess(bridge.index("publishLive(pkg, top);"), bridge.index('SystemProperties.set("sys.gammaos.gamepad.fg_pkg", pkg);'))
        self.assertIn('SystemProperties.set("sys.gammaos.nano.left_pkg", "");', bridge)
        overlay = self.left(OVERLAY)
        self.assertIn("in.fgGone = overlayFgGone();", overlay)
        self.assertIn("void NanoMenu::overlayFocusTick() {", overlay)
        self.assertIn("    overlayFocusTick();\n", overlay)
        tick = overlay[overlay.index("void NanoMenu::overlayFocusTick() {"):]
        tick = tick[:tick.index("\n}\n")]
        # A removed task (exit, force-stop) leaves fg_pkg published and empty: the focus ends too.
        # Where nothing publishes fg_pkg (Linux) the platform's own facts decide (CU-ARCD-4); on Android the
        # first half answers and the second is not asked.
        self.assertIn("} else if (fg.empty()) {\n", tick)
        self.assertIn("gone = overlayFgPublished() ||\n"
                      "               (!mOverlayLaunchPending && nanoclose::focusGone(mRaiseFocus, closeLiveFacts()));", tick)
        # While fg_pkg names the app, fg_live decides and its pid is noted; once another package is in
        # front (an app kept behind whose task is the top one now), the noted process decides.
        # The pid is taken only when two reads in a row give it (fg_live and fg_pkg are two writes: one read
        # can pair this app with the next app's pid); the raise's own read is only the first of the two.
        self.assertIn("const int pid = overlayFgLivePid();\n"
                      "        if (pid != 0 && pid == mRaiseFocusPidSeen) mRaiseFocusPid = pid;\n"
                      "        mRaiseFocusPidSeen = pid;\n"
                      "        gone = overlayFgGone();", tick)
        show_read = overlay[overlay.index("mRaiseFocus = overlayResolveFocus(launcherRaise);"):]
        show_read = show_read[:show_read.index("mRaiseSuspended = false;")]
        self.assertIn("mRaiseFocusPid = 0;", show_read)
        self.assertIn("mRaiseFocusPidSeen = (!mRaiseFocus.pkg.empty() &&", show_read)
        self.assertNotIn("mRaiseFocusPid = (", show_read)
        # An app that finished (its process may stay cached) while an app kept behind it is in front:
        # system_server names it in fg_prev_gone once it has no task left; else its noted process decides.
        self.assertIn('gone = android::base::GetProperty("sys.gammaos.gamepad.fg_prev_gone", "") == mRaiseFocus.pkg ||\n'
                      "               (mRaiseFocusPid > 1 && kill(mRaiseFocusPid, 0) != 0);", tick)
        self.assertIn('SystemProperties.set("sys.gammaos.gamepad.fg_prev_gone", gone);', bridge)
        publish = bridge[bridge.index("private void publishForegroundPackage(String pkg, ActivityManager.RunningTaskInfo top) {"):]
        # Written before fg_pkg, so a reader of fg_pkg then fg_prev_gone sees the value for the change it read.
        self.assertLess(publish.index("publishPrevGone(mLastFgPkg, pkg);"),
                        publish.index('SystemProperties.set("sys.gammaos.gamepad.fg_pkg", pkg);'))
        prev = bridge[bridge.index("private void publishPrevGone(String old, String now) {"):]
        prev = prev[:prev.index("\n    }\n")]
        # Still a task: "" (a value from an earlier exit never ends a later focus), and watched until it goes.
        self.assertIn("if (hasTask(old)) {\n                mPrevPkg = old;\n                gone = \"\";", prev)
        self.assertIn('if (now.equals(gone)) gone = "";', prev)
        # Looked at again on each update (the poll every second) while it still has a task.
        self.assertIn("if (!mPrevPkg.isEmpty() && !hasTask(mPrevPkg)) {\n                setPrevGone(mPrevPkg);", bridge)
        has = bridge[bridge.index("private static boolean hasTask(String pkg) {"):]
        has = has[:has.index("\n    }\n")]
        self.assertIn("Display.INVALID_DISPLAY", has)
        self.assertIn("return true;\n        }", has)   # not known: not gone
        # The noted pid never outlives the focus it was for (and the raise starts it again).
        self.assertEqual(overlay.count("mRaiseFocus = nanofocus::Focus();"), overlay.count("mRaiseFocusPidSeen = 0;"))
        self.assertEqual(overlay.count("mRaiseFocus = nanofocus::Focus();") + 1, overlay.count("mRaiseFocusPid = 0;"))
        # What the raise suspended is resumed while the focus still names it, then the focus ends.
        self.assertLess(tick.index("overlayPauseApp(false);"), tick.index("mRaiseFocus = nanofocus::Focus();"))
        self.assertEqual(overlay.count('property_set("sys.gammaos.nano.left_pkg", '), 3)
        rescue = arrangement.new_file(util.thimsy_patch(text=True), RESCUE)
        self.assertIn("in.focus.fgGone = nanofocus::fgGone(", rescue)

    def test_the_overlay_marks_the_home_for_the_rescue(self):
        overlay = self.left(OVERLAY)
        self.assertIn("if (mHb) nanorescue::setFlag(mHb, nanorescue::kFlagLauncher, mOverlayWallpaper);", overlay)
        rescue = arrangement.new_file(util.thimsy_patch(text=True), RESCUE)
        self.assertIn("nanofocus::frontPkg(", rescue)
        self.assertIn('if (overlayToo) setProp("sys.gammaos.nano.show_overlay", "0");', rescue)

    def test_an_overlay_that_ends_leaves_no_home_behind(self):
        overlay = self.left(OVERLAY)
        # The SIGTERM handler clears the heartbeat before _exit.
        self.assertIn("if (nanorescue::OverlayHeartbeat* hb = sOverlayHb.load(std::memory_order_relaxed)) "
                      "nanorescue::writerGone(hb);", overlay)
        rescue = arrangement.new_file(util.thimsy_patch(text=True), RESCUE)
        # A dead overlay's heartbeat is not the home: the pid and init's service are checked.
        self.assertIn("bool overlayRunning(const nanorescue::Snapshot& hb) override {", rescue)
        self.assertIn("return kill((pid_t)hb.pid, 0) == 0;", rescue)

    def test_resume_with_no_app_raises_the_home(self):
        rescue = arrangement.new_file(util.thimsy_patch(text=True), RESCUE)
        self.assertIn('setProp("sys.gammaos.nano.overlay_wallpaper", "1");\n        '
                      'setProp("sys.gammaos.nano.show_overlay", "1");', rescue)
        self.assertIn('propBool("sys.gammaos.nano.overlay_ran");', rescue)


class QuickMenuScreen(dual.Sections):
    """Test 47: the CPU Quick Menu opened for a monitor connecting (no stall) and drew on a panel that went
    off (sections 4.3, 4.4)."""

    def test_the_cpu_menu_is_on_top_of_the_screen_that_shows(self):
        rescue = arrangement.new_file(util.thimsy_patch(text=True), RESCUE)
        self.assertIn("t.setLayer(control, 0x7FFFFFFF);", rescue)
        self.assertNotIn("0x7FFFFFF8", rescue)
        self.assertIn("nanodisplay::rescuePlace(displays, choice, mControl != nullptr, mLayerStack, overlayUiOnPanel())", rescue)
        # A move: the new layer shows and the old one goes in one transaction.
        self.assertIn("if (shown) t.show(mControl);\n        if (old != nullptr) t.reparent(old, nullptr);", rescue)

    def test_the_overlay_marks_display_changes(self):
        overlay = self.left(OVERLAY)
        self.assertIn("displayMoved();   // the first frame on the new surface may wait on the display", overlay)
        self.assertIn("nanorescue::markDisplayChange(mHb,", overlay)
        mtp = self.added(NANO + "/NanoMenuMtp.cpp")
        self.assertIn("if (mDockSettle.look(isDocked, dpLink, dpAltMode)) {", mtp)
        self.assertIn("displaySettle(usbguard::kDockSettleMs);", mtp)
        self.assertIn("displaySettleTick();", self.added(NANO + "/NanoMenu.cpp"))
        # From the dock's thread too, at once and at each look while it lasts: the render thread may
        # already be waiting on the display.
        self.assertIn("    displaySettleMark();\n}", overlay)
        self.assertIn("nanorescue::OverlayHeartbeat* hb = sOverlayHb.load(std::memory_order_relaxed);", overlay)
        self.assertIn("displaySettleMark();   // again at each look while the change lasts", mtp)
        # A monitor mode change retrains the link too.
        self.assertIn("if (call != MMC_LIST && call != MMC_KEEP) displaySettle(15000);",
                      self.added(NANO + "/NanoMenuMonitorMode.cpp"))
        # The Quick Menu on the panel beside a game (dual screen) is at the overlay's Z.
        self.assertIn("t.setLayer(sc, (mDualPanel && mOverlayMode) ? 0x7FFFFFF0 : 0x40000001);",
                      self.added(NANO + "/NanoMenuRender.cpp"))

    def test_both_quick_menus_are_on_one_screen(self):
        # Dual screen: the overlay says where its UI is, and the CPU Quick Menu goes there too.
        self.assertIn("if (mHb) nanorescue::setFlag(mHb, nanorescue::kFlagUiOnPanel, on);", self.left(OVERLAY))
        rescue = arrangement.new_file(util.thimsy_patch(text=True), RESCUE)
        self.assertIn("nanodisplay::rescuePlace(displays, choice, mControl != nullptr, mLayerStack, overlayUiOnPanel())",
                      rescue)
        self.assertIn("return nanorescue::uiOnPanel(s) && s.pid > 1 && kill((pid_t)s.pid, 0) == 0;", rescue)

    def test_the_placement_and_dock_rules_are_tested(self):
        proc = units.HostTests.build_and_run(self, "displaytarget")
        for name in ("DisplayTarget.TheCpuMenuGoesOnTheScreenThatShows",
                     "DisplayTarget.TheCpuMenuGoesWhereNanosQuickMenuIs",
                     "DisplayTarget.TheCpuMenuIsNeverPutOnABlankedScreen",
                     "DisplayTarget.UiOnThePanel", "DisplayTarget.ThePadNeverDrivesTheSecondScreen"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)
        proc = units.HostTests.build_and_run(self, "usbguard")
        self.assertIn("[       OK ] UsbGuard.ADockOrMonitorChangeIsADisplayChange\n", proc.stdout)


class Wiring(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)

    def shipped(self, path):
        text = arrangement.shipped_text(self.patch, path)
        if text is None:
            self.skipTest(f"the patch only changes {path}, and there is no AOSP tree with it at {util.AOSP}")
        return text

    def module(self, bp, name):
        m = re.search(r'(?ms)^(cc_\w+) \{\n    name: "' + re.escape(name) + r'",\n(.*?)^\}', bp)
        self.assertIsNotNone(m, f"no module {name}")
        return m.group(2)

    def test_nano_rescue_links_no_gpu_library(self):
        """The CPU Quick Menu must draw when the GPU is held: no EGL, no GLES, in its build or its source."""
        bp = self.shipped(BP)
        mod = self.module(bp, "nano-rescue")
        self.assertIn('"rescue/nano_rescue.cpp"', mod)
        for lib in ("libEGL", "libGLESv1_CM", "libGLESv2", "libGLESv3", "libvulkan"):
            self.assertNotIn(f'"{lib}"', mod)
        src = arrangement.new_file(self.patch, RESCUE)
        self.assertIsNotNone(src)
        self.assertNotRegex(src, r"#include <(EGL|GLES\d?)/")
        self.assertIn("mlockall(MCL_CURRENT | MCL_FUTURE)", src)
        self.assertIn('"nano-rescue"', self.module(bp, "gammaos-nano"))   # installed with Nano

    def test_surfaceflinger_calls_stay_off_the_recovery_loop(self):
        """Every SurfaceFlinger call of nano-rescue is the render thread's (AsyncSurface over SfBackend);
        the loop that reads the controller and closes the app holds no layer of its own."""
        src = arrangement.new_file(self.patch, RESCUE)
        self.assertIn("class SfBackend : public nanorescuecore::SurfaceBackend", src)
        self.assertIn("nanorescuecore::AsyncSurface surface(backend, nanorescuecore::Geometry(), [&backend] {", src)
        # The connection too, which a stuck SurfaceFlinger holds up: made on the render thread, once.
        main = src[src.index("int main()"):]
        self.assertEqual(main.count("backend."), 1)
        self.assertLess(main.index("AsyncSurface surface("), main.index("backend.connect();"))
        # SurfaceFlinger's death ends the process (its layer is gone for good), and init starts a new one.
        self.assertIn("mClient->linkToComposerDeath(mDeath)", src)
        self.assertNotIn("public nanorescuecore::Surface {", src)
        loop = src[src.index("for (;;) {", src.index("int main()")):]
        self.assertNotIn("backend.", loop)
        self.assertNotIn("refreshIfIdle", src)

    def test_the_direct_kill_and_thaw_are_the_packages_alone(self):
        """No answer to a close: SIGKILL of the package's processes (NanoRescueProcs.h), never every
        process of a shared uid; an explicit refusal kills nothing. The direct thaw undoes the binder
        freeze too and resends the resume until system_server answers."""
        src = arrangement.new_file(self.patch, RESCUE)
        self.assertNotIn("pidsOfUid", src)
        self.assertIn("nanoappctl::closeFallbackAllowed(status)", src)
        thaw = src[src.index("void thawDirect("):]
        thaw = thaw[:thaw.index("\n    }\n")]
        self.assertLess(thaw.index("unfreezeBinder(pid)"), thaw.index("thawProcess(pid)"))
        self.assertIn("resumeWhenAnswering(f.pkg, at)", thaw)
        # The overlay's Close goes through the firmware GamePause since W34-1 (its appctl driver).
        pause = self.shipped(NANO + "/platform/firmware/GamePause.cpp")
        self.assertIn("if (nanoappctl::closeFallbackAllowed(st)) {", pause)

    def test_only_a_pads_stick_moves_the_cpu_menu(self):
        """A USB touch monitor's or a motion sensor's ABS_X and ABS_Y: nanoabxy::isStickFd (NanoAbxy_test holds
        its rule) says no, and the decoder gets an empty range (NanoRescueInput_test) before any range is read."""
        src = util.slurp(os.path.join(util.ROOT, "nano/rescue/nano_rescue.cpp"), text=True)
        open1 = src[src.index("    void open1("):src.index("    void close1(")]
        self.assertRegex(open1, r"const bool stick = nanoabxy::isStickFd\(fd\);\s+for \(int axis : \{ABS_X, ABS_Y\}\)")
        refused = re.search(r"if \(!stick\) \{\s+mDecoder\.setRange\(fd, axis, \{0, 0\}\);\s+continue;", open1)
        self.assertIsNotNone(refused)
        self.assertLess(refused.start(), open1.index("EVIOCGABS(axis)"))

    def test_whether_the_app_still_runs_is_the_rule_the_programs_test(self):
        """Android's Settings run on a system uid, whose processes are never looked for: taken as gone,
        Resume would put Nano's home over them. NanoRescueProcs.h's rule decides, not one written here."""
        src = self.shipped(RESCUE)
        alive = src[src.index("bool targetAlive("):]
        alive = alive[:alive.index("\n    }\n")]
        self.assertEqual(re.findall(r"mAlive = (.*);", alive),
                         ["nanoprocs::countsAsRunning(mPackages.uidOf(f.pkg), !pidsOfPackage(mPackages, f.pkg).empty())"])

    def test_the_cpu_menus_highlight_is_the_other_menus_red(self):
        """The rows and the No/Yes buttons take Theme::selected; the Quick Menu drawn by the GPU, kOriginal."""
        raster, accent = (util.slurp(os.path.join(util.ROOT, "nano", n), text=True)
                          for n in ("NanoCpuRaster.h", "NanoMenuAccent.h"))
        mine = re.search(r"Pixel selected = rgb\(0x(\w\w), 0x(\w\w), 0x(\w\w)\);", raster).groups()
        theirs = re.search(r"kOriginal = \{(\d+)\.0f / 255\.0f, (\d+)\.0f / 255\.0f, (\d+)\.0f / 255\.0f\}", accent).groups()
        self.assertEqual([int(v, 16) for v in mine], [int(v) for v in theirs])

    def test_no_picker_keeps_the_old_blue_highlight(self):
        """The Settings page and its Factory Reset question, the icon picker, the playlist picker, the delete
        question and the media option lists: the menus' accent (NanoMenu::minimaAccent)."""
        for name, times in (("NanoMenuSettingsRender.cpp", 2), ("NanoMenuPS3IconGrid.cpp", 1), ("NanoMenuMusic.cpp", 2),
                            ("NanoMenuVideo.cpp", 1)):
            src = util.slurp(os.path.join(util.ROOT, "nano", name), text=True)
            self.assertEqual(src.count("minimaAccent(ar, ag, ab);"), times, name)
            for blue in ("0.15f, 0.30f, 0.65f", "0.20f, 0.45f, 0.85f", "0.30f, 0.52f, 0.96f", "0.20f, 0.46f, 0.86f"):
                self.assertNotIn(blue, src, name)

    def test_the_unit_tests_build_the_rescue_sources(self):
        bp = self.shipped(BP)
        unit = self.module(bp, "gammaos_nano_unit_tests")
        for src in ("NanoCpuRaster.cpp", "NanoRescueCore.cpp"):
            self.assertIn(f'"{src}"', unit)
        e2e = self.module(bp, "gammaos_nano_rescue_e2e_tests")
        self.assertIn('"test/e2e/NanoRescue_e2e_test.cpp"', e2e)
        # NanoCpuRaster.cpp breaks its lines with NanoTextWrap.cpp: each module that builds one needs both.
        for name in ("nano-rescue", "gammaos_nano_rescue_e2e_tests", "gammaos_nano_unit_tests"):
            body = self.module(bp, name)
            self.assertIn('"NanoCpuRaster.cpp"', body, name)
            self.assertIn('"NanoTextWrap.cpp"', body, name)

    def test_init_starts_it_in_nano_mode(self):
        rc = self.shipped(RC)
        m = re.search(r"(?ms)^service nano-rescue /system/bin/nano-rescue\n(.*?)(?=^\S|\Z)", rc)
        self.assertIsNotNone(m)
        svc = m.group(1)
        self.assertNotIn("oneshot", svc)   # restarted if it dies
        self.assertRegex(svc, r"(?m)^\s+capabilities .*\bKILL\b")
        self.assertRegex(svc, r"(?m)^\s+capabilities .*\bIPC_LOCK\b")
        self.assertRegex(svc, r"(?m)^\s+group .*\binput\b.*\breadproc\b")
        self.assertRegex(rc, r"(?m)^on property:sys\.boot_completed=1 && property:sys\.gammaos\.minimal_boot=1 && "
                             r"property:persist\.gammaos\.nano\.overlay=1\n    start nano-rescue$")
        self.assertRegex(rc, r"(?m)^    mkdir /dev/nano 0755 root graphics$")

    def test_a_rescue_that_dies_with_its_menu_up_gives_the_game_its_input_back(self):
        """Its two keys go at once, before init starts it again: drop_input unless the overlay is up, and
        rescue_active, which keeps the function button and the overlay from raising anything."""
        rc = self.shipped(RC)
        died = "on property:init.svc.nano-rescue=restarting"
        shown = died + " && property:sys.gammaos.nano.rescue_active=1"
        # In this order: show_overlay may be unset, so no trigger can ask for an overlay that is not up.
        at = [rc.index(shown + "\n    setprop sys.gammaos.nano.drop_input 0\n"),
              rc.index(shown + " && property:sys.gammaos.nano.show_overlay=1\n"
                       "    setprop sys.gammaos.nano.drop_input 1\n"),
              rc.index(died + "\n    setprop sys.gammaos.nano.rescue_active 0\n")]
        self.assertEqual(at, sorted(at))

    def test_the_overlay_writes_the_heartbeat_and_hands_raises_over(self):
        overlay = self.shipped(OVERLAY)
        self.assertIn("nanorescue::map(nanorescue::kHeartbeatPath, true)", overlay)
        self.assertIn("persist.gammaos.nano.rescue.always", overlay)
        self.assertIn("sys.gammaos.nano.rescue_active", overlay)
        render = self.shipped(NANO + "/NanoMenuRender.cpp")
        self.assertIn("nanorescue::gpuEnd(", render)
        rescue = arrangement.new_file(self.patch, RESCUE)
        self.assertIn("nanorescue::kHeartbeatPath", rescue)

    def test_the_setting_is_in_both_settings_trees(self):
        data = self.shipped(NANO + "/NanoMenuPS3Data.h")
        self.assertRegex(data, r'\{"CPU Quick Menu",22,"Opens the simple Quick Menu, drawn without the graphics chip')
        menu = self.shipped(NANO + "/NanoMenuPS3Menu.cpp")
        self.assertIn('{"CPU Quick Menu", SettingSource::kProp, "persist.gammaos.nano.rescue.always", "0", "0:Off,1:On"}',
                      menu)
        tree = self.shipped(NANO + "/NanoMenuSettingsTree.cpp")
        self.assertRegex(tree, r'b\.toggle\("rescue_always", "CPU Quick Menu",\s*SettingSource::kProp, '
                               r'"persist\.gammaos\.nano\.rescue\.always", "0"\)')

    def test_the_close_row_comes_first_and_asks(self):
        menu = self.shipped(NANO + "/NanoMenuPS3Menu.cpp")
        self.assertIn("case QA_CLOSE_APP:    overlayCloseChosen(); return;", menu)
        self.assertIn("case kDlgCloseApp:", menu)
        overlay = self.shipped(OVERLAY)
        # The row asks first where the platform says so: both builds do (DECISIONS.md OA-80).
        chosen = overlay[overlay.index("void NanoMenu::overlayCloseChosen()"):]
        chosen = chosen[:chosen.index("\n}\n")]
        self.assertIn("if (nanoplat::get().pause->closeAsksFirst()) overlayOpenCloseConfirm();", chosen)
        pause = self.shipped(NANO + "/platform/firmware/GamePause.cpp")
        self.assertIn("bool closeAsksFirst() const override { return true; }", pause)
        i = overlay.index("void NanoMenu::overlayOpenCloseConfirm()")
        body = overlay[i:overlay.index("\n}\n", i)]
        # No first, Yes second: the dialog opens on No.
        self.assertLess(body.index('mPs3DlgOptions.push_back("No")'), body.index('mPs3DlgOptions.push_back("Yes")'))

    def test_linux_close_asks_first_and_kills_at_once(self):
        """OA-80 ("Close at once"): Linux asks No / Yes as the firmware does, then sends the stage's
        `close now` (cgroup.kill at once, no save), never the ladder's `close`. Skipped where nano/ has
        no Linux platform (nano-144)."""
        h = arrangement.nano_file(NANO + "/platform/linux/GamePause.h")
        cpp = arrangement.nano_file(NANO + "/platform/linux/GamePause.cpp")
        if h is None or cpp is None:
            self.skipTest("no Linux GamePause in nano/")
        self.assertIn("bool closeAsksFirst() const override { return true; }", h)
        i = cpp.index("void LinuxGamePause::closeGame(")
        body = cpp[i:cpp.index("\n}\n", i)]
        self.assertIn('send("close now")', body)
        self.assertNotIn('send("close")', body)

    def test_phone_window_manager_summons_over_any_app(self):
        """An app opened outside Nano gets the Quick Menu too (section 2.0, D13), not only app_launched."""
        from tests.unit import test_nano_app_control as appctl
        text = appctl.added(util.thimsy_patch(text=True), PWM)   # AOSP's own file, which the patch changes
        self.assertIn("NanoAppSuspendPolicy.appHasFocus(", text)
        self.assertIn("sys.gammaos.nano.rescue_active", text)

    def test_every_new_string_is_translated(self):
        for lang in LANGUAGES:
            text = self.shipped(f"{NANO}/ps3xmb/i18n/{lang}.json")
            strings = json.loads(text)
            for key in NEW_STRINGS:
                self.assertTrue(strings.get(key), f"{lang}: {key!r}")
            body = "%s will be closed. Anything you haven't saved will be lost."
            self.assertEqual(strings[body].count("%s"), 1, lang)
