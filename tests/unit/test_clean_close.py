"""Flycast ends itself before Nano stops it (com.android.server.gammaos.ThimsyCleanClose).

Flycast flushes the end of a Dreamcast save only when its activity is destroyed; a force-stop lost it, and
the game then found no memory card (owner's Cube, test 57). CleanCloseCheck (tests/fixtures/clean_close) runs
the wait and the bookkeeping on the host; the rest checks how the patch wires them in.
"""
import os
import re
import tempfile

from tests import util
from tests.unit import test_nano_app_control as control
from tests.unit import test_screen_arrangement as arrangement

SERVER = "frameworks/base/services/core/java/com/android/server"
CLOSE = SERVER + "/gammaos/ThimsyCleanClose.java"
AMS = SERVER + "/am/ActivityManagerService.java"
ATMS = SERVER + "/wm/ActivityTaskManagerService.java"
PWM = SERVER + "/policy/PhoneWindowManager.java"
RWC = SERVER + "/wm/RootWindowContainer.java"
CLIENT_CONTROLLER = SERVER + "/wm/ActivityClientController.java"
CLIENT_H = control.NANO + "/NanoAppSuspendClient.h"
OVERLAY_LAUNCH = control.NANO + "/platform/firmware/OverlayLaunch.cpp"
GAME_PAUSE = control.NANO + "/platform/firmware/GamePause.cpp"
POWER = control.NANO + "/platform/firmware/Power.cpp"
CHECKS = ("flycast_closes_itself_first", "every_other_app_is_stopped_as_before",
          "waits_until_the_app_ended_its_activity", "an_app_with_nothing_on_is_not_waited_for",
          "a_hung_app_is_given_up_on_in_time", "a_frozen_app_is_thawed_before_it_is_asked",
          "an_app_that_still_writes_gets_more_time", "an_app_that_stops_working_is_given_up_on",
          "a_busy_app_that_never_ends_is_given_up_on_too", "an_activity_counts_until_the_app_reports_it",
          "an_activity_of_a_dead_process_counts_no_more", "an_activity_started_meanwhile_ends_too", "a_lock_holder_leaves_a_closing_app_alone",
          "a_lock_holder_never_waits", "a_second_close_waits_for_the_first", "a_second_close_never_waits_for_good")


def body(text, start, end="\n    }\n"):
    """From START to the end of its method (a closing brace at the method's own indentation)."""
    i = text.index(start)
    return text[i:text.index(end, i)]


class Behaviour(util.TestCase):
    def test_checks_pass(self):
        tools = control.javac_ok()
        if not tools:
            self.skipTest("no javac for Java 11 or later")
        javac, java = tools
        text = arrangement.new_file(util.thimsy_patch(text=True), CLOSE)
        self.assertIsNotNone(text, "the patch doesn't create ThimsyCleanClose.java")
        self.assertNotRegex(text, r"(?m)^import (android|com\.android)\.")
        with tempfile.TemporaryDirectory(prefix="thimsy-cleanclose-") as work:
            src = os.path.join(work, "ThimsyCleanClose.java")
            with open(src, "w", encoding="utf-8") as f:
                f.write(text)
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", work, src,
                                    os.path.join(util.TESTS, "fixtures", "clean_close", "CleanCloseCheck.java")],
                                   timeout=300))
            out = self.assertOk(util.run([java, "-cp", work, "com.android.server.gammaos.CleanCloseCheck"],
                                         timeout=120)).stdout
        for name in CHECKS:
            self.assertIn(f"PASS {name}\n", out)
        self.assertTrue(out.endswith("ALL PASSED\n"), out)


class Wiring(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.ams = control.added(cls.patch, AMS)
        cls.atms = control.added(cls.patch, ATMS)
        cls.pwm = control.added(cls.patch, PWM)
        cls.rwc = control.added(cls.patch, RWC)
        cls.service = arrangement.new_file(cls.patch, control.SERVICE)

    def test_every_force_stop_goes_through_it(self):
        """The one method all of them end in: am force-stop, the Quick Menu's close, Back, the hotkey."""
        self.assertIn("if (ThimsyCleanClose.applies(packageName) && !thimsyCloseCleanly(packageName, userId)) {",
                      self.ams)
        sec = control.section(self.patch, AMS)
        at = sec.index("+            if (ThimsyCleanClose.applies(packageName)")
        self.assertIn(" final long callingId = Binder.clearCallingIdentity();", sec[at - 400:at])   # after the permission
        self.assertIn(" synchronized (this) {", sec[at:at + 500])   # and before the lock

    def test_it_never_waits_with_a_system_lock_held(self):
        b = body(self.ams, "private boolean thimsyCloseCleanly(")
        self.assertIn("!Thread.holdsLock(this) && !Thread.holdsLock(mProcLock)", b)
        self.assertIn("!mActivityTaskManager.thimsyHoldsGlobalLock()", b)
        self.assertLess(b.index("mThimsyClosing.begin("), b.index("ThimsyCleanClose.close("))
        self.assertIn("mActivityTaskManager.thimsyCloseEnded(pkg);\n            mThimsyClosing.end(pkg);", b)

    def test_a_lock_holder_hands_the_close_over(self):
        """Flycast's own Exit: the home cleans up with the window manager's lock held, before onDestroy."""
        b = body(self.ams, "private boolean thimsyCloseCleanly(")
        case = b[b.index("InProgress.STOP_NOW:"):b.index("default:")]
        self.assertLess(case.index("thimsyDestroyActivities(pkg, userId) == 0"), case.index("return true;"))
        self.assertIn("new Thread(() -> forceStopPackage(pkg, userId)", case)
        self.assertTrue(case.rstrip().endswith("return false;"), case)

    def test_only_the_app_says_an_activity_has_ended(self):
        """Removing its task marks the record destroyed while the app still writes."""
        sec = control.section(self.patch, CLIENT_CONTROLLER)
        at = sec.index("+                mService.thimsyActivityEnded(token);")
        self.assertIn(" final ActivityRecord r = ActivityRecord.forTokenLocked(token);", sec[at:at + 200])
        b = body(self.atms, "public int thimsyDestroyActivities(")
        self.assertLess(b.index("asked.add(r.token, r.app);"), b.index("r.destroyImmediately("))
        self.assertIn("return thimsyLeft(pkg);", b)
        self.assertIn("((WindowProcessController) p).hasThread()", self.atms)

    def test_a_relaunch_waits_for_the_close(self):
        b = body(self.rwc, "private void nanoCloseThenLaunch(")
        self.assertLess(b.index("forceStopPackage(pkg, userId)"), b.index("synchronized (mService.mGlobalLock)"))
        self.assertLess(b.index("synchronized (mService.mGlobalLock)"), b.index("startHomeOnTaskDisplayArea("))
        self.assertIn("&& mService.thimsyHasActivity(nanoAppPkg)) {", self.rwc)

    def test_nano_waits_before_it_starts_a_game_in_a_closing_app(self):
        overlay = control.added(self.patch, control.NANO + "/NanoMenuOverlay.cpp")
        # The seam says which apps are waited for, and how long (CU-SYNC58-2): the firmware's Flycast.
        launch = overlay[overlay.index("overlayCloseRunningApp(old, pkg, oldFromProps, held);"):]
        ask = "const int cleanCloseMs = startsApp ? nanoseam::overlaylaunch::cleanCloseMs(pkg) : 0;"
        wait = "if (cleanCloseMs > 0 && !backgroundHas(pkg)) overlayWaitCleanClose(pkg, cleanCloseMs);"
        self.assertLess(launch.index(ask), launch.index(wait))
        self.assertLess(launch.index(wait), launch.index("const bool cold = "))
        firmware = body(arrangement.shipped_text(self.patch, OVERLAY_LAUNCH), "int cleanCloseMs(", "\n}\n")
        self.assertIn("nanoappctl::closesCleanly(pkg)", firmware)
        self.assertIn("nanoappctl::kCleanCloseMs", firmware)
        stop = body(self.pwm, "private void nanoStopPackage(")
        self.assertLess(stop.index('set("sys.gammaos.nano.closing", pkg)'), stop.index(".post("))
        self.assertLess(stop.index("finally"), stop.index('set("sys.gammaos.nano.closing", "")'))
        self.assertIn("if (killing && mLaunchGen.load() == launchGen)", overlay)

    def test_nanos_own_power_actions_close_it_first(self):
        """The Quick Menu's and nano-rescue's never reach ActivityManagerService.shutdown."""
        firmware = body(arrangement.shipped_text(self.patch, POWER), "void closeBeforePowerAction() override {")
        self.assertIn("nanoappctl::kCleanClosePackages", firmware)
        self.assertLess(firmware.index('property_set("sys.gammaos.nano.killing", "1");'),
                        firmware.index("nanoappctl::call(nanoappctl::kTerminate, pkg, nanoappctl::closeTimeoutMs(pkg, 1500))"))
        system = arrangement.shipped_text(self.patch, control.NANO + "/NanoMenuSystem.cpp")
        self.assertLess(system.index("nanoplat::get().power->closeBeforePowerAction();"),
                        system.index("nanoplat::get().power->powerAction(action);"))
        rescue = arrangement.new_file(self.patch, control.RESCUE)
        power = body(rescue, "void power(bool reboot) override {")
        self.assertLess(power.index("nanoappctl::kTerminate"), power.index('setProp("sys.powerctl"'))

    def test_nano_comes_up_before_the_close(self):
        """HOME, the function button and the 10 s hold run on the policy's thread."""
        sec = control.section(self.patch, PWM)
        b = sec[sec.index("private void nanoKillAppAndRestart(boolean hardKill)"):]
        clean = b[b.index("ThimsyCleanClose.applies(nanoAppPkg)"):]
        clean = clean[:clean.index("return;")]
        self.assertLess(clean.index("nanoRaiseOverlayHome()"), clean.index("nanoStopPackage(nanoAppPkg);"))

    def test_activities_are_destroyed_not_finished(self):
        """With Nano as the home nothing comes to the front, so a finish would never reach onDestroy."""
        b = body(self.atms, "public int thimsyDestroyActivities(")
        self.assertIn('r.destroyImmediately("thimsy-clean-close")', b)
        self.assertNotIn("finishIfPossible(", b)
        self.assertNotIn("destroyIfPossible(", b)
        self.assertIn("if (r.isState(DESTROYING)) continue;", b)   # asked once

    def test_the_app_is_not_frozen_while_it_closes(self):
        freeze = body(self.service, "private int suspendFreeze(")
        self.assertLess(freeze.index("synchronized (mAm)"), freeze.index("mAm.thimsyIsClosing(pkg)"))
        self.assertLess(freeze.index("mAm.thimsyIsClosing(pkg)"), freeze.index("opt.thimsySuspendLSP(app)"))

    def test_a_suspended_app_is_resumed_not_only_made_killable(self):
        """Android's own thaw kills an app that got a call while frozen."""
        term = body(self.service, "private int terminate(")
        self.assertLess(term.index("if (ThimsyCleanClose.applies(pkg)) resumeToClose(pkg);"),
                        term.index("thimsyClearStickyLSP"))
        self.assertIn("ThimsyAppControlService.resumeToClose(pkg);", self.ams)
        resume = body(self.service, "static void resumeToClose(")
        self.assertRegex(resume, r"synchronized \(service\.mAm\) \{\s+suspended = sRegistry\.isSuspended\(pkg\);")

    def test_a_shutdown_closes_it_too(self):
        sec = control.section(self.patch, AMS)
        at = sec.index("+        final String killing = thimsyCloseBeforeShutdown();")
        after = sec[at:at + 400]
        # killing is put back only once the home knows of the shutdown itself
        self.assertLess(after.index("mAtmInternal.shuttingDown(mBooted, timeout);"), after.index("killing != null"))
        self.assertIn("if (mService.mShuttingDown || ", self.rwc)
        b = body(self.ams, "private String thimsyCloseBeforeShutdown(")
        self.assertIn("thimsyHasActivity(pkg)) continue;", b)

    def test_its_task_is_removed_after_the_close(self):
        """Removing a task can kill the app before it is asked anything."""
        b = body(self.pwm, "private void nanoStopPackage(")
        self.assertLess(b.index("nanoCloseHandler().post("), b.index("forceStopPackage(pkg)"))
        self.assertLess(b.index("forceStopPackage(pkg)"), b.index("nanoRemoveTasksAndStop(pkg)"))

    def test_nano_waits_long_enough_and_names_the_same_apps(self):
        java = arrangement.new_file(self.patch, CLOSE)
        header = arrangement.new_file(self.patch, CLIENT_H)
        names = re.search(r"PACKAGES = \{([^}]*)\}", java).group(1)
        self.assertEqual(names, re.search(r"kCleanClosePackages\[\] = \{([^}]*)\}", header).group(1))
        ms = re.search(r"MAX_WAIT_MS = (\d+);", java).group(1)
        self.assertEqual(ms, re.search(r"kCleanCloseMs = (\d+);", header).group(1))
        pause = arrangement.shipped_text(self.patch, GAME_PAUSE)
        rescue = arrangement.new_file(self.patch, control.RESCUE)
        self.assertIn("nanoappctl::call(nanoappctl::kTerminate, pkg, nanoappctl::closeTimeoutMs(pkg, kAppCtlCallMs)", pause)
        # On the caller's thread, not on the pause worker, which every other pause and resume waits for.
        close = body(pause, "void close(")
        self.assertLess(close.index("nanoappctl::closesCleanly(t.pkg)) return;"), close.index("terminate(t.pkg, madeNs);"))
        # The worker does not wait for the end of an app that is told to end only after it.
        gone = body(pause, "void waitGone(")
        self.assertLess(gone.index("nanoappctl::closesCleanly(t.pkg)) return;"), gone.index("pidsOf(t.pkg)"))
        self.assertIn("nanoappctl::call(nanoappctl::kTerminate, f.pkg, nanoappctl::closeTimeoutMs(f.pkg, 1000))", rescue)


if __name__ == "__main__":
    import unittest
    unittest.main()
