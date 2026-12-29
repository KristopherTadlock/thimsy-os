"""Back held 3 s always ends with Nano's menu in front (owner rule 2026-12-08, OWNER_DECISIONS_45
backhold-1..7).

ThimsyBackHold (PhoneWindowManager's decision, plain Java) runs on the host on states for every
case the rule names; the source pins hold the wiring no host run reaches: the arming and the
thread, the order of the steps (the launch signals before anything is stopped, Nano's request
before the ESC), the Back that is let go not going Back, Nano's go_home / home_ack halves, and the
fallback after an unanswered request.
"""
import os
import re
import tempfile

from tests import util
from tests.unit import test_screen_arrangement as arrangement

POLICY_REL = "frameworks/base/services/core/java/com/android/server/policy/"
HELPER_REL = POLICY_REL + "ThimsyBackHold.java"
PM_REL = POLICY_REL + "PhoneWindowManager.java"
APPCTL_REL = "frameworks/base/services/core/java/com/android/server/gammaos/NanoAppSuspendPolicy.java"
NANO_REL = "frameworks/base/cmds/gammaos-nano/"
CHECK = os.path.join(util.TESTS, "fixtures/back_hold/BackHoldCheck.java")

RA = "com.retroarch.aarch64"
PSP = "org.ppsspp.ppsspp"
BRAVE = "com.brave.browser"
# MediaProvider: the photo picker's package, whose process also serves /storage to every app.
PICKERS = ("com.android.providers.media.module", "com.google.android.providers.media.module")
# ThimsyBackHold.STEP_*
CLEAR, DIALOGS, RAISE, ESC, STOP, WATCH = 2, 3, 4, 5, 6, 7


class BackHoldPlan(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build_error = None
        cls.javac, cls.java = util.java_tools()
        if not (cls.javac and cls.java):
            cls.build_error = "no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts"
            return
        patch = util.thimsy_patch(text=True)
        cls.helper = arrangement.new_file(patch, HELPER_REL)
        if cls.helper is None:
            raise AssertionError("the patch does not create ThimsyBackHold.java")
        cls.work = tempfile.mkdtemp(prefix="thimsy-backhold-")
        src = os.path.join(cls.work, "src", "com/android/server/policy")
        os.makedirs(src)
        with open(os.path.join(src, "ThimsyBackHold.java"), "w", encoding="utf-8") as f:
            f.write(cls.helper)
        cls.classes = os.path.join(cls.work, "classes")
        os.makedirs(cls.classes)
        proc = util.run([cls.javac, "-nowarn", "-encoding", "UTF-8", "-d", cls.classes,
                         os.path.join(src, "ThimsyBackHold.java"), CHECK], timeout=300)
        if proc.returncode:
            raise AssertionError("javac failed:\n" + proc.stdout + proc.stderr)

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "work", None):
            util.rmtree(cls.work)

    def setUp(self):
        super().setUp()
        if self.build_error:
            self.skipTest(self.build_error)

    def run_check(self, *args):
        proc = self.assertOk(util.run([self.java, "-cp", self.classes,
                                       "com.android.server.policy.BackHoldCheck", *args]))
        return proc.stdout.strip()

    def plan(self, main="-", panel="-", launched=0, launch="-", keep="-", drawn="-", start=0, now=0,
             escsent="-"):
        out = self.run_check("plan", f"main={main}", f"panel={panel}", f"launched={launched}",
                             f"launch={launch}", f"keep={keep}", f"drawn={drawn}",
                             f"start={start}", f"now={now}", f"escsent={escsent}")
        fields = dict(f.split("=", 1) for f in out.split(" "))
        steps = [int(x) for x in fields["steps"].strip("[]").split(",") if x]
        return {"esc": fields["esc"], "stop": [x for x in fields["stop"].split(",") if x],
                "keep": [x for x in fields["keep"].split(",") if x], "steps": steps,
                "saving": [x for x in fields["saving"].split(",") if x]}

    def test_retroarch_saves_and_quits_on_esc_after_nano_is_raised(self):
        p = self.plan(main=RA, launched=1, launch=RA)
        self.assertEqual(p["esc"], RA)
        self.assertEqual(p["stop"], [])
        # Nano's request comes before the ESC: it thaws the game the overlay froze, so the ESC lands.
        self.assertEqual(p["steps"], [CLEAR, DIALOGS, RAISE, ESC, WATCH])

    def test_standalone_app_is_stopped_after_the_launch_signals_clear(self):
        p = self.plan(main=PSP, launched=1, launch=PSP)
        self.assertEqual(p["stop"], [PSP])
        self.assertEqual(p["esc"], "")
        self.assertEqual(p["steps"], [CLEAR, DIALOGS, RAISE, STOP, WATCH])
        self.assertLess(p["steps"].index(CLEAR), p["steps"].index(STOP))

    def test_keep_running_stays_running_behind_nano(self):
        p = self.plan(main=PSP, launched=1, launch=PSP, keep=PSP)
        self.assertEqual((p["keep"], p["stop"], p["esc"]), ([PSP], [], ""))
        self.assertEqual(p["steps"], [CLEAR, DIALOGS, RAISE, WATCH])   # Nano is raised: never behind it

    def test_a_system_window_on_top_never_stops_the_system_but_the_game_goes(self):
        for system in ("com.android.systemui", "android", "com.gammaos.shadercontrol", "com.android.launcher3"):
            p = self.plan(main=system, launched=1, launch=PSP)
            self.assertEqual(p["stop"], [PSP], system)

    def test_another_app_on_top_of_the_game_stops_with_it(self):
        p = self.plan(main="com.android.settings", launched=1, launch=PSP)
        self.assertEqual(p["stop"], [PSP, "com.android.settings"])

    def test_app_started_outside_nano_is_stopped_too(self):
        p = self.plan(main=BRAVE, launched=0)
        self.assertEqual(p["stop"], [BRAVE])
        self.assertIn(RAISE, p["steps"])

    def test_failed_query_still_raises_nano_and_stops_the_launched_app(self):
        p = self.plan(main="-", launched=1, launch=PSP)
        self.assertEqual(p["stop"], [PSP])
        self.assertIn(RAISE, p["steps"])

    def test_nothing_running_still_closes_dialogs_and_raises(self):
        p = self.plan()
        self.assertEqual(p["steps"], [CLEAR, DIALOGS, RAISE, WATCH])

    def test_dual_screen_resolves_both_screens(self):
        p = self.plan(main=RA, panel=BRAVE, launched=1, launch=RA)
        self.assertEqual((p["esc"], p["stop"]), (RA, [BRAVE]))
        self.assertEqual(p["steps"], [CLEAR, DIALOGS, RAISE, ESC, STOP, WATCH])
        kept = self.plan(main=RA, panel=BRAVE, launched=1, launch=RA, keep=BRAVE)
        self.assertEqual((kept["esc"], kept["keep"], kept["stop"]), (RA, [BRAVE], []))

    def test_two_esc_apps_one_is_asked_the_other_stopped(self):
        p = self.plan(main=RA, panel="com.retroarch", launched=1, launch=RA)
        self.assertEqual((p["esc"], p["stop"]), (RA, ["com.retroarch"]))

    def test_the_same_package_is_one_target(self):
        p = self.plan(main=PSP, panel=PSP, launched=1, launch=PSP)
        self.assertEqual(p["stop"], [PSP])

    def test_never_list(self):
        for pkg, never in (("-", True), ("garbled", True), ("android", True), ("com.android.systemui", True),
                           (PICKERS[0], True), (PICKERS[1], True), ("com.android.providers.media.module.x", False),
                           (PSP, False), ("com.android.settings", False)):
            self.assertEqual(self.run_check("never", pkg), str(never).lower(), pkg)

    # ---- the photo picker in front (PR 160): MediaProvider is never stopped, Nano comes up all the same ----

    def test_the_photo_picker_over_a_launched_app_stops_the_app_only(self):
        for picker in PICKERS:
            p = self.plan(main=picker, launched=1, launch=PSP)
            self.assertEqual((p["stop"], p["keep"], p["esc"]), ([PSP], [], ""), picker)
            self.assertEqual(p["steps"], [CLEAR, DIALOGS, RAISE, STOP, WATCH], picker)

    def test_the_photo_picker_over_retroarch_leaves_it_its_save(self):
        for picker in PICKERS:
            p = self.plan(main=picker, launched=1, launch=RA)
            self.assertEqual((p["esc"], p["stop"]), (RA, []), picker)
            self.assertEqual(p["steps"], [CLEAR, DIALOGS, RAISE, ESC, WATCH], picker)

    def test_the_photo_picker_over_a_kept_app_leaves_both_running(self):
        for picker in PICKERS:
            p = self.plan(main=picker, launched=1, launch=PSP, keep=PSP)
            self.assertEqual((p["keep"], p["stop"], p["esc"]), ([PSP], [], ""), picker)
            self.assertEqual(p["steps"], [CLEAR, DIALOGS, RAISE, WATCH], picker)

    def test_the_photo_picker_over_no_launched_app_stops_nothing_and_raises_nano(self):
        for picker in PICKERS:
            p = self.plan(main=picker, launched=0)
            self.assertEqual((p["stop"], p["keep"], p["esc"]), ([], [], ""), picker)
            self.assertEqual(p["steps"], [CLEAR, DIALOGS, RAISE, WATCH], picker)

    def test_the_photo_picker_on_the_second_screen_is_not_stopped(self):
        for picker in PICKERS:
            p = self.plan(main=PSP, panel=picker, launched=1, launch=PSP)
            self.assertEqual((p["stop"], p["keep"]), ([PSP], []), picker)
            self.assertIn(RAISE, p["steps"])

    def test_recovery_never_stops_the_photo_picker(self):
        # Nano did not answer twice: whatever is on top of either screen is stopped, not MediaProvider.
        for picker in PICKERS:
            p = self.plan(main=picker, panel=BRAVE, launched=0)
            self.assertEqual(self.recovered(p, [picker, BRAVE]), [BRAVE], picker)

    def test_esc_apps(self):
        self.assertEqual(self.run_check("escapp", RA), "true")
        self.assertEqual(self.run_check("escapp", PSP), "false")

    def test_nano_is_up_once_its_answer_reaches_the_request(self):
        self.assertEqual(self.run_check("up", "5", "5"), "true")
        self.assertEqual(self.run_check("up", "5", "6"), "true")
        self.assertEqual(self.run_check("up", "5", "4"), "false")
        self.assertEqual(self.run_check("up", "5", "-"), "false")
        self.assertEqual(self.run_check("up", "5", "x"), "false")

    def test_fallback_asks_again_then_recovers(self):
        # ThimsyBackHold.FALLBACK_NONE, REASSERT, RECOVER after 0, 1, 2 unanswered checks
        self.assertEqual([self.run_check("fallback", str(n)) for n in (0, 1, 2, 3)], ["0", "1", "2", "2"])

    def test_timing_is_three_seconds_and_follows_the_function_hold_where_back_is_shared(self):
        self.assertEqual(self.run_check("delay", "0"), "3000")
        # 1.5 s after the function button's own hold to quit, as Linux's kSharedBackDelayMs.
        self.assertEqual(self.run_check("delay", "1"), "4500")
        keys = arrangement.shipped_text(util.thimsy_patch(text=True), POLICY_REL + "ThimsyDeviceKeys.java")
        self.assertIn("static final long FUNCTION_HOLD_MS = 3000;", keys)
        self.assertIn("static final long HOLD_MS = 3000;", self.helper)


    def test_every_key_pressed_with_back_ends_the_hold_but_menus_own_second_code(self):
        """The TrimUI Brick's and the MagicX handhelds' Menu is their Back; its driver has BTN_0 for it too."""
        for scan, ends in ((115, "true"), (0x130, "true"), (0, "true"), (0x100, "false")):   # Volume Up, A
            self.assertEqual(self.run_check("endshold", str(scan)), ends, scan)

    # ---- launchhang (2026-12-09): a game that never drew a window is stopped, not "left saving" ----

    def test_a_game_that_never_drew_a_window_is_stopped_not_given_an_esc(self):
        # Nano started RetroArch 25 s ago and no window was drawn: nothing to save, nobody to answer the ESC.
        p = self.plan(main=RA, launched=1, launch=RA, start=100000, now=125000)
        self.assertEqual((p["esc"], p["stop"]), ("", [RA]))
        self.assertEqual(p["steps"], [CLEAR, DIALOGS, RAISE, STOP, WATCH])   # no ESC step, so the signals clear too
        # Exactly at the limit; a second short of it is still starting and gets the ESC as before.
        self.assertEqual(self.plan(main=RA, launched=1, launch=RA, start=100000, now=120000)["stop"], [RA])
        self.assertEqual(self.plan(main=RA, launched=1, launch=RA, start=100000, now=119000)["esc"], RA)

    def test_a_game_that_drew_or_whose_start_is_unknown_still_gets_its_esc(self):
        # It drew a window: a slow save is never cut (owner rule: no data loss).
        p = self.plan(main=RA, launched=1, launch=RA, drawn=RA, start=100000, now=900000)
        self.assertEqual((p["esc"], p["stop"]), (RA, []))
        # Started another way (no start time): the old behaviour.
        p = self.plan(main=RA, launched=1, launch=RA, start=0, now=900000)
        self.assertEqual((p["esc"], p["stop"]), (RA, []))
        # Another app's window drawing does not stand in for the game's (the property names the game's own).
        p = self.plan(main=RA, launched=1, launch=RA, drawn=PSP, start=100000, now=900000)
        self.assertEqual(p["stop"], [RA])
        # A different package than the one Nano launched is judged by the old rules.
        p = self.plan(main=RA, launched=1, launch=PSP, start=100000, now=900000)
        self.assertEqual(p["esc"], RA)

    def test_a_kept_app_is_not_stopped_even_when_it_never_drew(self):
        p = self.plan(main=PSP, launched=1, launch=PSP, keep=PSP, start=100000, now=900000)
        self.assertEqual((p["keep"], p["stop"], p["esc"]), ([PSP], [], ""))

    def test_the_esc_check_does_not_repeat_the_request_over_a_newer_launch(self):
        self.assertEqual(self.run_check("esccheck", "5000", "5000"), "true")
        self.assertEqual(self.run_check("esccheck", "-", "-"), "true")
        self.assertEqual(self.run_check("esccheck", "5000", "9000"), "false")   # a game was launched since
        self.assertEqual(self.run_check("esccheck", "-", "9000"), "false")

    # ---- androidkeep (2026-12-26): the hard recovery never stops the app that got this hold's ESC ----

    def recovered(self, p, tops, keep="-"):
        """The packages of TOPS the hard recovery stops after the plan P."""
        saving = ",".join(p["saving"]) or "-"
        return [t for t in tops if self.run_check("recover", t, saving, keep) == "true"]

    def test_recovery_leaves_the_game_the_plan_sent_the_esc(self):
        p = self.plan(main=RA, launched=1, launch=RA, drawn=RA, start=100000, now=900000)
        self.assertEqual(p["saving"], [RA])
        self.assertEqual(self.recovered(p, [RA]), [])

    def test_recovery_leaves_the_game_the_half_second_press_sent_the_esc(self):
        # Something else is on top at 3 s and Nano did not launch the game: the plan does not see it.
        p = self.plan(main=BRAVE, launched=0, escsent=RA)
        self.assertEqual((p["esc"], p["saving"]), ("", [RA]))
        self.assertEqual(self.recovered(p, [RA, BRAVE]), [BRAVE])
        # The plan's own game: one entry.
        self.assertEqual(self.plan(main=RA, launched=1, launch=RA, escsent=RA)["saving"], [RA])

    def test_recovery_still_stops_a_game_that_never_drew_a_window(self):
        p = self.plan(main=RA, launched=1, launch=RA, start=100000, now=125000, escsent=RA)
        self.assertEqual((p["stop"], p["saving"]), ([RA], []))
        self.assertEqual(self.recovered(p, [RA]), [RA])

    def test_recovery_still_stops_every_other_app(self):
        p = self.plan(main=PSP, launched=1, launch=PSP)
        self.assertEqual(p["saving"], [])
        self.assertEqual(self.recovered(p, [PSP]), [PSP])

    def test_recovery_on_two_screens_spares_only_the_saving_game(self):
        p = self.plan(main=RA, panel=BRAVE, launched=1, launch=RA)
        self.assertEqual(self.recovered(p, [RA, BRAVE]), [BRAVE])
        self.assertEqual(self.recovered(p, [BRAVE, RA]), [BRAVE])
        self.assertEqual(self.recovered(p, [RA, BRAVE], keep=BRAVE), [])

    def test_recovery_stops_the_second_retroarch_which_got_no_esc(self):
        p = self.plan(main=RA, panel="com.retroarch", launched=1, launch=RA)
        self.assertEqual(p["saving"], [RA])
        self.assertEqual(self.recovered(p, [RA, "com.retroarch"]), ["com.retroarch"])

    def test_recovery_never_stops_the_system_or_a_failed_query(self):
        p = self.plan(main=RA, launched=1, launch=RA)
        self.assertEqual(self.recovered(p, ["-", "android", "com.android.systemui"]), [])

    def test_launch_signals_stay_only_while_the_launched_game_is_saving(self):
        for launched, app, saving, want in (("1", RA, RA, "true"), ("0", RA, RA, "false"), ("1", PSP, RA, "false"),
                                            ("1", "-", RA, "false"), ("1", RA, "-", "false")):
            self.assertEqual(self.run_check("launchsaving", launched, app, saving), want, (launched, app, saving))

    def record(self, newer=0, running=1, answered=0, cold_home=0, sent=10500, now=16500):
        return self.run_check("record", *(str(x) for x in (newer, running, answered, cold_home, sent, now)))

    # ThimsyBackHold.RECORD_*
    DONE, WAIT, SET, STOP = "0", "1", "2", "3"

    def test_a_spared_game_is_recorded_again_once_nano_is_up(self):
        self.assertEqual(self.record(), self.WAIT)                       # the overlay hangs or is still starting
        self.assertEqual(self.record(answered=1), self.SET)              # up, before or after the recovery's writes
        self.assertEqual(self.record(answered=1, now=90000), self.SET)   # a slow save behind Nano is never cut
        self.assertEqual(self.record(running=0), self.DONE)              # it saved and quit
        self.assertEqual(self.record(running=0, answered=1), self.DONE)

    def test_a_spared_game_that_keeps_nano_away_is_stopped_ten_seconds_after_the_esc(self):
        self.assertEqual(self.record(now=20499), self.WAIT)
        self.assertEqual(self.record(now=20500), self.STOP)
        # From the ESC, not from the recovery: sent at 3.3 s of the hold instead of 0.5 s, it has longer.
        self.assertEqual(self.record(sent=13300, now=20500), self.WAIT)
        self.assertEqual(self.record(sent=13300, now=23300), self.STOP)
        self.assertEqual(self.record(running=0, now=20500), self.DONE)   # gone in time (also: the 10 s hold ended it)

    def test_a_launch_since_the_recovery_ends_the_look(self):
        for answered in (0, 1):
            for now in (16500, 20500):
                self.assertEqual(self.record(newer=1, answered=answered, now=now), self.DONE, (answered, now))

    def test_no_save_is_cut_behind_the_cold_boot_home(self):
        self.assertEqual(self.record(cold_home=1), self.WAIT)   # it may be a stray one, about to exit
        self.assertEqual(self.record(cold_home=1, now=20500), self.DONE)

    def test_an_esc_counts_only_for_the_hold_it_was_sent_in(self):
        self.assertEqual(self.run_check("escofhold", "10500", "10000", "13000"), "true")
        self.assertEqual(self.run_check("escofhold", "10000", "10000", "13000"), "true")
        self.assertEqual(self.run_check("escofhold", "9000", "10000", "13000"), "false")    # an earlier press's
        self.assertEqual(self.run_check("escofhold", "10500", "10000", "22499"), "true")
        self.assertEqual(self.run_check("escofhold", "10500", "10000", "22500"), "false")   # 12 s old
        self.assertEqual(self.run_check("escofhold", "-1000000", "0", "5000"), "false")     # none sent yet



class BackHoldWiring(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)

    def post(self, rel):
        text = arrangement.section_post(self.patch, rel)
        self.assertIsNotNone(text, f"the patch has no section for {rel}")
        return text

    def pm(self):
        return self.post(PM_REL)

    def go_home(self):
        return arrangement.block(self.pm(), "    private void nanoBackHoldGoHome() {", "\n    // The check that Nano came up")

    def test_back_down_arms_a_three_second_hold_on_its_own_thread(self):
        pm = self.pm()
        self.assertIn("nanoBackHoldKey(down, nanoKeys.sharedBack, event.getRepeatCount() == 0);", pm)
        arm = arrangement.block(pm, "    private void nanoBackHoldKey(", "\n    private final Runnable mNanoBackHoldRunnable")
        self.assertIn("ThimsyBackHold.guaranteeDelayMs(sharedBack)", arm)
        self.assertIn("nanoBackHoldHandler().removeCallbacks(mNanoBackHoldRunnable)", arm)   # up disarms
        self.assertIn('new android.os.HandlerThread("NanoBackHold"', pm)   # not the policy handler
        # It is armed under drop_input and with the long-press setting off: beside the 10 s hold,
        # not behind hasLongPressOnBackBehavior.
        self.assertNotIn("hasLongPressOnBackBehavior", arm)

    def test_half_second_long_press_and_release_semantics_are_unchanged(self):
        pm = self.pm()
        self.assertIn("mHandler.postDelayed(mNanoBackLongPress,\n                                SingleKeyGestureDetector.sDefaultLongPressTimeout);", pm)
        self.assertIn("ThimsyDeviceKeys.backRelease(false, used,", pm)

    def test_a_chord_or_a_let_go_cancels_it(self):
        run = arrangement.block(self.pm(), "    private final Runnable mNanoBackHoldRunnable", "    private static String nanoProp")
        self.assertIn("nanoKeyPhysicallyHeld(KeyEvent.KEYCODE_BACK)", run)
        self.assertIn("!keys.sharedBack && nanoAnbernicPhysicallyHeld()", run)
        # Any other key pressed, a shared Back's included (test_chord_release runs it).
        self.assertIn("&& ThimsyBackHold.endsHold(event.getScanCode())) {\n            nanoBackHoldCancel();\n", self.pm())

    def test_the_release_of_the_hold_is_not_a_back(self):
        body = self.go_home()
        at = body.index("mNanoBackUsed = true;")
        self.assertLess(at, body.index("ThimsyBackHold.plan("))

    def test_launch_signals_clear_before_anything_is_stopped(self):
        body = self.go_home()
        self.assertLess(body.index("case ThimsyBackHold.STEP_CLEAR_LAUNCH"), body.index("case ThimsyBackHold.STEP_STOP"))
        self.assertLess(body.index('"sys.gammaos.nano.launch_intent", ""'), body.index("nanoStopPackage(pkg)"))
        self.assertLess(body.index('"sys.gammaos.nano.app_launched", "0"'), body.index("nanoStopPackage(pkg)"))

    def test_nano_is_raised_before_the_esc_so_the_game_is_thawed(self):
        body = self.go_home()
        self.assertLess(body.index("case ThimsyBackHold.STEP_RAISE_NANO"), body.index("case ThimsyBackHold.STEP_ESC"))
        esc = arrangement.block(body, "case ThimsyBackHold.STEP_ESC", "case ThimsyBackHold.STEP_STOP")
        # The gate opens for the ESC alone and shuts again while Nano is up.
        self.assertLess(esc.index('"sys.gammaos.nano.drop_input", "0"'), esc.index("triggerVirtualKeypress(KeyEvent.KEYCODE_ESCAPE)"))
        self.assertIn('"sys.gammaos.nano.drop_input", "1"', esc)

    def test_other_apps_dialogs_and_keyboards_close(self):
        body = self.go_home()
        self.assertIn('sendCloseSystemWindows("nanobackhold")', body)
        self.assertIn("InputMethodManagerInternal.get().hideAllInputMethods(", body)
        self.assertIn("gim.secondDisplayId", body)   # the second screen's keyboard too

    def test_dual_screen_resolves_the_panel_app(self):
        body = self.go_home()
        self.assertIn("gim.isDualScreen()) s.panelPkg = nanoTopPackage(gim.secondDisplayId)", body)

    def test_one_keep_rule_for_every_exit(self):
        pm = self.pm()
        keeps = arrangement.block(pm, "    private boolean nanoBackHoldKeeps(", "\n    }\n")
        self.assertIn("nanoKeepAppAlive(pkg)", keeps)
        self.assertIn("isKeepAliveInBackground(pkg)", keeps)
        stop = arrangement.block(pm, "    private void nanoStopAppToHome(String fgApp) {", "\n    private void backLongPress()")
        # The per-app list only (review 49: nanoKeepAppAlive also keeps any app with a foreground service,
        # which the long press and the force-stop hotkey must stop); the hold and Home also keep those.
        self.assertIn("DualStackPropertyUtils.isKeepAliveInBackground(fgApp)", stop)
        self.assertNotIn("nanoKeepAppAlive(fgApp)", stop)
        # A game that saves on ESC under a system package is never force-stopped: the 3 s hold's plan runs.
        self.assertIn("if (ThimsyBackHold.isEscApp(launched)) {", stop)
        self.assertIn("nanoBackHoldCancel();   // done here: the 3 s stage of this Back must not run it again\n"
                      "                nanoBackHoldGoHome();\n                return;", stop)
        # The plan's own ESC counts as sent, so a later stage of the same hold skips its own.
        self.assertIn("triggerVirtualKeypress(KeyEvent.KEYCODE_ESCAPE);\n"
                      "                        // Got through (the gate is open): a later stage of the same hold skips its own.\n"
                      "                        mNanoEscSentMs = android.os.SystemClock.uptimeMillis();", pm)
        self.assertIn("nanoStopPackage(fgApp)", stop)
        self.assertIn("ThimsyBackHold.isNever(fgApp)", stop)   # never the system's package

    def test_never_list_names_the_photo_pickers_package(self):
        # Read from the source, so it runs without a JDK: Nano's own system packages (NanoFocus.h) and the
        # packages system_server's app control keeps for shared storage, no more and no less.
        helper = arrangement.new_file(self.patch, HELPER_REL)
        names = re.findall(r'pkg\.equals\("([^"]+)"\)',
                           arrangement.block(helper, "    static boolean isNever(String pkg) {", "\n    }\n"))
        policy = arrangement.new_file(self.patch, APPCTL_REL)
        serves = re.findall(r'"([^"]+)"', arrangement.block(policy, "Set<String> SERVES_STORAGE = Set.of(", ");"))
        self.assertEqual(sorted(serves), sorted(PICKERS))
        focus = util.slurp(os.path.join(util.ROOT, "nano/NanoFocus.h"), text=True)
        system = re.findall(r'"([^"]+)"', arrangement.block(focus, "kSystem[] = {", "};"))
        self.assertEqual(sorted(names), sorted(system + serves))
        if "inline bool servesStorage(" in focus:   # Nano's half of the rule, where the branch has it
            nano = re.findall(r'"([^"]+)"', arrangement.block(focus, "inline bool servesStorage(", "\n}\n"))
            self.assertEqual(sorted(nano), sorted(serves))

    def test_every_stop_of_the_app_in_front_asks_the_never_list(self):
        pm = self.pm()
        # The 0.5 s press and the force-stop hotkey: the app Nano launched stands in for the picker; with none,
        # nothing is stopped and Nano still comes up.
        stop = arrangement.block(pm, "    private void nanoStopAppToHome(String fgApp) {", "\n    private void backLongPress()")
        stands_in = stop.index("if (!ThimsyBackHold.isNever(launched)) fgApp = launched;")
        keep = stop.index("final boolean keepAlive = ThimsyBackHold.isNever(fgApp)")
        raised = stop.index("if (!nanoRaiseOverlayHome()) {")
        stopped = stop.index("if (!keepAlive) {\n            nanoStopPackage(fgApp);")
        self.assertEqual(sorted((stopped, raised, keep, stands_in)), [stands_in, keep, raised, stopped])
        self.assertEqual(stop.count("nanoStopPackage("), 1)
        host = arrangement.block(pm, "public void forceStopApp(String pkg) {", "}")
        self.assertIn("nanoStopAppToHome(pkg);", host)
        # The 3 s hold stops only what the plan names.
        self.assertIn("for (String pkg : plan.stop) {", self.go_home())
        self.assertEqual(self.go_home().count("nanoStopPackage("), 1)
        # A package's tasks are removed with its stop only: removing MediaProvider's own task would end its
        # process as well.
        self.assertEqual(pm.count("atm.removeTask("), 1)
        self.assertIn("atm.removeTask(", arrangement.block(pm, "    private void nanoRemoveTasksAndStop(", "\n    }\n"))

    def test_an_app_left_behind_nano_does_not_stand_in_for_the_picker(self):
        # Home left an app with a foreground service (a download, an FTP server) running: launch_app still names
        # it, app_launched is 0. The force-stop hotkey over another app's photo picker must not stop it.
        stop = arrangement.block(self.pm(), "    private void nanoStopAppToHome(String fgApp) {",
                                 "\n    private void backLongPress()")
        self.assertIn('final String launched = "1".equals(nanoProp("sys.gammaos.nano.app_launched"))\n'
                      '                    ? nanoProp("sys.gammaos.nano.launch_app") : "";', stop)
        self.assertEqual(stop.count('nanoProp("sys.gammaos.nano.launch_app")'), 1)
        self.assertNotIn('SystemProperties.get("sys.gammaos.nano.launch_app"', stop)
        # Read before app_launched is cleared for the way home.
        self.assertLess(stop.index('nanoProp("sys.gammaos.nano.app_launched")'),
                        stop.index('SystemProperties.set("sys.gammaos.nano.app_launched", "0")'))

    def test_unanswered_request_is_asked_again_then_recovered(self):
        pm = self.pm()
        verify = arrangement.block(pm, "    private void nanoBackHoldVerify(", "\n    // After the ESC")
        self.assertIn("ThimsyBackHold.nanoUp(seq", verify)
        self.assertLess(verify.index("FALLBACK_REASSERT"), verify.index("FALLBACK_RECOVER"))
        recover = verify[verify.index("FALLBACK_RECOVER"):]
        self.assertIn("nanoReleaseInputHolds();", recover)   # drop_input and a touch-only menu's holds (review 49)
        rel = arrangement.block(pm, "    private static void nanoReleaseInputHolds() {", "\n    }\n")
        for prop, val in (("drop_input", "0"), ("touch_hold", "-1"), ("touch_only", "0")):
            self.assertIn('"sys.gammaos.nano.%s", "%s"' % (prop, val), rel)
        self.assertIn("nanoStopPackage(pkg)", recover)
        self.assertIn("nanoBackHoldRaise()", recover)
        # A game slow to save is never force-stopped (it would cut the save).
        esc = arrangement.block(pm, "    private void nanoBackHoldEscCheck(", "\n    /**")
        self.assertNotIn("nanoStopPackage(", esc)
        # The request number starts above every number the properties still hold.
        raise_ = arrangement.block(pm, "    private long nanoBackHoldRaise()", "\n    private void nanoBackHoldGoHome")
        self.assertIn("sys.gammaos.nano.home_ack", raise_)
        # Written before the raise, whose first frame shows what the overlay read as it came up (CU-ARCD-17).
        self.assertLess(raise_.index('SystemProperties.set("sys.gammaos.nano.go_home"'),
                        raise_.index("nanoRaiseOverlayHome()"))

    def test_recovery_spares_the_app_that_was_sent_the_esc(self):
        pm = self.pm()
        # Both places that send the ESC note the app beside the time; the hold reads them before the plan.
        long_press = arrangement.block(pm, "    private void backLongPress()", "nanoStopAppToHome(fgApp);")
        self.assertIn("mNanoEscSentPkg = fgApp;\n                    mNanoEscSentMs =", long_press)
        body = self.go_home()
        self.assertIn("mNanoEscSentPkg = plan.escPkg;\n                        triggerVirtualKeypress(", body)
        self.assertLess(body.index("s.nowMs ="), body.index("s.escSentPkg = mNanoEscSentPkg;"))
        self.assertLess(body.index("s.escSentPkg = mNanoEscSentPkg;"), body.index("ThimsyBackHold.plan("))
        # The list goes along with both checks, and the recovery's one stop asks the rule.
        self.assertIn("nanoBackHoldVerify(watchSeq, 0, plan.saving)", body)
        verify = arrangement.block(pm, "    private void nanoBackHoldVerify(", "\n    // After a recovery")
        self.assertIn("nanoBackHoldVerify(again, next, saving)", verify)
        self.assertEqual(verify.count("nanoStopPackage("), 1)
        self.assertIn("if (ThimsyBackHold.recoverStops(pkg, saving, this::nanoBackHoldKeeps)) nanoStopPackage(pkg);",
                      verify)
        # Nano is raised whatever was spared.
        self.assertLess(verify.index("ThimsyBackHold.recoverStops("), verify.index("final long last = nanoBackHoldRaise();"))

    def test_recovery_clears_the_launch_signals_of_a_saving_game_too(self):
        # An overlay that comes up with app_launched 1 shows its menu over the app, not as the home; init clears
        # it only for a stopped overlay, and a crashed one is "restarting". Before the raise, so that no
        # overlay reads the request and the old record.
        verify = arrangement.block(self.pm(), "    private void nanoBackHoldVerify(", "\n    // After a recovery")
        recover = verify[verify.index("FALLBACK_RECOVER"):]
        for prop, val in (("app_launched", "0"), ("win_drawn_pkg", ""), ("launch_start_ms", ""), ("launch_app", "")):
            # At the branch's own indent: under no condition.
            line = '\n            android.os.SystemProperties.set("sys.gammaos.nano.%s", "%s");' % (prop, val)
            self.assertIn(line, recover)
            self.assertLess(recover.index(line), recover.index("nanoStopPackage(pkg)"), prop)
            self.assertLess(recover.index(line), recover.index("final long last = nanoBackHoldRaise();"), prop)
        # What the 10 s hold ends the game by while the record is cleared.
        self.assertLess(recover.index("mNanoBackHoldLeft = saving;"), recover.index("app_launched"))
        overlay = util.slurp(os.path.join(util.ROOT, "nano/NanoMenuOverlay.cpp"), text=True)
        show = arrangement.block(overlay, "void NanoMenu::overlayShow() {", "\n}\n")
        self.assertIn('bool appBehind = property_get_bool("sys.gammaos.nano.app_launched", false) ||', show)

    def test_recovery_puts_the_record_of_a_spared_game_back(self):
        # Without it the next game picked starts into the old process: Nano's launch closes the old app only
        # while app_launched is 1 and launch_app names it (useLaunchedApp).
        pm = self.pm()
        verify = arrangement.block(pm, "    private void nanoBackHoldVerify(", "\n    // After a recovery")
        sched = verify.index("nanoBackHoldRecord(saving, begun, escMs, last), ThimsyBackHold.RECORD_MS")
        self.assertLess(verify.index("final long last = nanoBackHoldRaise();"), sched)
        record = arrangement.block(pm, "    private void nanoBackHoldRecord(", "\n    // Whether a process of PKG")
        self.assertIn("ThimsyBackHold.recordStep(", record)
        # The app first: its death looks for both (handleAppDiedLocked). One that ended meanwhile is taken out.
        app = record.index('SystemProperties.set("sys.gammaos.nano.launch_app", running);')
        launched = record.index('SystemProperties.set("sys.gammaos.nano.app_launched", "1");')
        self.assertLess(app, launched)
        self.assertLess(launched, record.index("if (!nanoHasProcess(running)) {"))
        # Nano is up once it answered the recovery's request or a later one. A restarted overlay ignores what
        # was asked before its start (firstLook), so each look that waits asks again.
        self.assertIn('ThimsyBackHold.nanoUp(asked, nanoProp("sys.gammaos.nano.home_ack"))', record)
        wait = arrangement.block(record, "RECORD_WAIT) {", "RECORD_SET")
        self.assertIn("nanoOverlayHomeActive()) nanoBackHoldRaise();", wait)
        self.assertIn("nanoBackHoldRecord(saving, begun, escMs, asked)", wait)
        # The answer comes after the menu has become the home, so the record cannot put it over the game.
        overlay = util.slurp(os.path.join(util.ROOT, "nano/NanoMenuOverlay.cpp"), text=True)
        self.assertIn('overlayStayAsLauncher("Back held");',
                      arrangement.block(overlay, "void NanoMenu::overlayGoToLauncher() {", "\n}\n"))
        self.assertIn("mOverlayWallpaper = true;",
                      arrangement.block(overlay, "void NanoMenu::overlayStayAsLauncher(", "\n}\n"))

    def test_the_time_of_a_spared_game_counts_from_its_esc(self):
        pm = self.pm()
        verify = arrangement.block(pm, "    private void nanoBackHoldVerify(", "\n    // After a recovery")
        self.assertIn("final long escMs = mNanoEscSentMs;", verify)
        record = arrangement.block(pm, "    private void nanoBackHoldRecord(", "\n    // Whether a process of PKG")
        # Any launch since: the overlay marks its own first; a named app covers the cold-boot home's.
        self.assertIn('ThimsyBackHold.escCheckStillCurrent(begun, nanoProp("sys.gammaos.nano.launch_begun"))', record)
        self.assertIn('|| !nanoProp("sys.gammaos.nano.launch_app").isEmpty()', record)
        # Stopped (not a kept app), and only then is Nano raised again.
        stop = record[record.index("ThimsyBackHold.RECORD_STOP"):]
        self.assertIn("ThimsyBackHold.recoverStops(pkg, java.util.Collections.emptyList(), this::nanoBackHoldKeeps)", stop)
        self.assertLess(stop.index("nanoStopPackage(pkg);"), stop.index("nanoBackHoldRaise();"))
        # The same time a save gets when another game is launched over it.
        helper = arrangement.new_file(self.patch, HELPER_REL)
        guard = util.slurp(os.path.join(util.ROOT, "nano/NanoLaunchGuard.h"), text=True)
        self.assertIn("static final long SAVE_MS = 10000;", helper)
        self.assertIn("constexpr int kEscWaitMs = 10000;", guard)

    def test_time_asleep_does_not_count_against_a_save(self):
        # Power tapped during the save: elapsedRealtime runs on while the console sleeps, and the first look
        # after waking would stop the game in the middle of it. The handler's own delays are uptime too.
        pm = self.pm()
        up = "android.os.SystemClock.uptimeMillis()"
        for field, count in (("mNanoEscSentMs", 2), ("mNanoBackHoldDownMs", 1)):
            self.assertEqual(re.findall(r"(?<!long )\b%s = ([^;]+);" % field, pm), [up] * count, field)
        # The times they are compared with; launch_start_ms, which Nano writes, stays elapsed realtime.
        ours = re.findall(r"escOfThisHold\(mNanoEscSentMs, mNanoBackHoldDownMs,\s*([\w.]+\(\))\)", pm)
        self.assertEqual(ours, [up] * 2)
        self.assertEqual(pm.count("escOfThisHold("), 2)
        self.assertIn("coldHome, escMs, %s);" % up, pm)

    def test_ten_second_hold_still_ends_a_game_the_recovery_left(self):
        pm = self.pm()
        # After the check that the key is still held, before the usual end of the launched app.
        ten = pm.index("nanoBackHoldStopLeft();   // an app the 3 s hold's recovery left to its save")
        self.assertLess(pm.index("!nanoAnyPhysicallyHeld(nanoKeys().emergency)"), ten)
        self.assertLess(ten, pm.index("// Trigger if app is launched OR if drop_input is stuck"))
        verify = arrangement.block(pm, "    private void nanoBackHoldVerify(", "\n    // After the ESC")
        self.assertIn("mNanoBackHoldLeft = saving;", verify)
        left = arrangement.block(pm, "    private void nanoBackHoldStopLeft() {", "\n    }\n")
        self.assertIn("ThimsyBackHold.launchIsSaving(", left)   # the launched one: nanoKillAppAndRestart's
        self.assertLess(left.index('"sys.gammaos.nano.launch_app", ""'), left.index("nanoStopPackage(pkg);"))
        self.assertLess(left.index("nanoStopPackage(pkg);"), left.index("nanoRaiseOverlayHome();"))
        # A new press forgets it.
        arm = arrangement.block(pm, "    private void nanoBackHoldKey(", "\n    private final Runnable mNanoBackHoldRunnable")
        self.assertIn("mNanoBackHoldLeft = java.util.Collections.emptyList();", arm)

    def test_request_and_answer_names_match_nano(self):
        pm = self.pm()
        overlay = self.post(NANO_REL + "NanoMenuOverlay.cpp")
        for name in ("sys.gammaos.nano.go_home", "sys.gammaos.nano.home_ack"):
            self.assertIn(f'"{name}"', pm + overlay, name)
        self.assertIn('"sys.gammaos.nano.go_home"', pm)
        self.assertIn('"sys.gammaos.nano.home_ack"', pm)
        self.assertIn('"sys.gammaos.nano.go_home"', overlay)
        self.assertIn('"sys.gammaos.nano.home_ack"', overlay)

    def test_nano_reads_the_request_by_serial_and_ignores_one_from_before_it_started(self):
        overlay = self.post(NANO_REL + "NanoMenuOverlay.cpp")
        poll = arrangement.block(overlay, "void NanoMenu::overlayPoll() {",
                                 "    if (mGoHomePending) overlayGoHomeStep();")
        self.assertIn("overlayReadGoHome();", poll)
        read = arrangement.block(overlay, "void NanoMenu::overlayReadGoHome() {", "\n}\n")
        self.assertIn('__system_property_find("sys.gammaos.nano.go_home")', read)
        self.assertIn("__system_property_serial(sGhPi)", read)
        self.assertLess(read.index("if (firstLook || !gh[0]) return;"), read.index("mGoHomePending = true;"))

    def test_nano_closes_everything_then_stays_as_the_launcher(self):
        overlay = self.post(NANO_REL + "NanoMenuOverlay.cpp")
        go = arrangement.block(overlay, "void NanoMenu::overlayGoToLauncher() {", "\n}\n")
        order = ["promptOnOverlayHidden()", "overlayCancelAppOsk()", "mCloseConfirm.cancel", "bmapClose(false, ",
                 "closeOsk()", "closeXmbOpt()", "closePs3Dialog(false)", "gsearchClose()", "closeWifiScreen()",
                 "esdeOverlayCloseAll()", 'overlayStayAsLauncher("Back held")', "toggleQuickMenu()",
                 "closeApplicationsView()", "mBackHeld = false"]
        at = -1
        for step in order:
            nxt = go.index(step)
            self.assertGreater(nxt, at, step)
            at = nxt
        # Answered once, after it is done, and never past 5 s without the layer.
        step = arrangement.block(overlay, "void NanoMenu::overlayGoHomeStep() {", "\n}\n")
        self.assertLess(step.index("overlayGoToLauncher()"), step.index('"sys.gammaos.nano.home_ack"'))
        self.assertIn("> 5000", step)

    def test_hide_and_go_home_share_the_app_keyboard_cancel(self):
        overlay = self.post(NANO_REL + "NanoMenuOverlay.cpp")
        hide = arrangement.block(overlay, "void NanoMenu::overlayHide() {", "    esdeBgVideoStop();")
        self.assertIn("overlayCancelAppOsk();", hide)
        cancel = arrangement.block(overlay, "void NanoMenu::overlayCancelAppOsk() {", "\n}\n")
        self.assertIn('("cancel:" + id)', cancel)

    def test_launchhang_wiring_in_the_policy(self):
        pm = self.pm()
        body = self.go_home()
        # The state the plan judges by: the drawn package, the start time and the clock, read before the plan.
        for text in ('s.drawnPkg = nanoProp("sys.gammaos.nano.win_drawn_pkg");',
                     'nanoProp("sys.gammaos.nano.launch_start_ms")',
                     "s.nowMs = android.os.SystemClock.elapsedRealtime();"):
            self.assertIn(text, body)
            self.assertLess(body.index(text), body.index("ThimsyBackHold.plan("))
        # A hold that ends the launch clears its drawn/start signals with the others (not while an ESC
        # waits: the ESC check compares the start time).
        clear = arrangement.block(body, "case ThimsyBackHold.STEP_CLEAR_LAUNCH", "case ThimsyBackHold.STEP_CLOSE_DIALOGS")
        self.assertIn("if (!plan.hasEsc()) {", clear)
        self.assertLess(clear.index("if (!plan.hasEsc()) {"), clear.index('"sys.gammaos.nano.win_drawn_pkg", ""'))
        self.assertLess(clear.index("if (!plan.hasEsc()) {"), clear.index('"sys.gammaos.nano.launch_start_ms", ""'))
        # The ESC check gets the start time the hold saw, and leaves a newer launch alone before it raises.
        self.assertIn("nanoBackHoldEscCheck(escPkg, startAtHold, begunAtHold)", body)
        esc = arrangement.block(pm, "    private void nanoBackHoldEscCheck(", "\n    /**")
        self.assertIn("ThimsyBackHold.escCheckStillCurrent(startAtHold", esc)
        # review50: a launch Nano began after the hold (before launch_start_ms is written) is left alone too.
        self.assertIn('ThimsyBackHold.escCheckStillCurrent(begunAtHold, nanoProp("sys.gammaos.nano.launch_begun"))', esc)
        self.assertLess(esc.index("escCheckStillCurrent"), esc.index("nanoBackHoldRaise();"))
        self.assertNotIn("nanoStopPackage(", esc)   # a responsive slow save is still never cut



class BackHoldSharedHeader(util.TestCase):
    """nano/NanoBackHold.h, the copy Linux's thimsy-padd compiles (CU-W40-C4-2), held to
    ThimsyBackHold.java: the same timings, step numbers and answer rules, and the same property
    names as Nano's overlay."""

    HEADER = os.path.join(util.ROOT, "nano/NanoBackHold.h")
    PROTOCOL = os.path.join(util.ROOT, "libthimsy/include/thimsy/padd_protocol.h")
    CHORDS = os.path.join(util.ROOT, "linux/src/thimsy-padd/src/core/Chords.cpp")

    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.helper = arrangement.new_file(cls.patch, HELPER_REL)
        cls.header = util.slurp(cls.HEADER, text=True)

    def java_const(self, name):
        import re
        m = re.search(r"static final (?:long|int) %s = (\d+);" % name, self.helper)
        self.assertIsNotNone(m, name)
        return int(m.group(1))

    def cxx_const(self, name):
        import re
        m = re.search(r"constexpr long %s = (\d+);" % name, self.header)
        self.assertIsNotNone(m, name)
        return int(m.group(1))

    def test_timings_are_android_s(self):
        for java, cxx in (("HOLD_MS", "kHoldMs"), ("CHECK_MS", "kCheckMs"),
                          ("SHARED_BACK_DELAY_MS", "kSharedBackDelayMs")):
            self.assertEqual(self.cxx_const(cxx), self.java_const(java), java)

    def test_steps_keep_android_s_numbers(self):
        for java, cxx in (("STEP_RAISE_NANO", "kRaiseNano"), ("STEP_ESC", "kQuit"), ("STEP_WATCH", "kWatch")):
            self.assertRegex(self.header, r"\b%s = %d\b" % (cxx, self.java_const(java)), java)

    def test_answer_and_fallback_rules_match(self):
        # nanoUp: the answer reaches the request's number; fallback: once again, then recover.
        self.assertIn("return seqOf(homeAck) > 0 && seqOf(homeAck) >= requestSeq;", self.header)
        self.assertIn("return failedChecks == 1 ? Fallback::Reassert : Fallback::Recover;", self.header)
        self.assertIn("return sharedBack ? kHoldMs + kSharedBackDelayMs : kHoldMs;", self.header)

    def test_padd_writes_the_names_nano_reads(self):
        protocol = util.slurp(self.PROTOCOL, text=True)
        overlay = arrangement.section_post(self.patch, NANO_REL + "NanoMenuOverlay.cpp")
        for name in ("sys.gammaos.nano.go_home", "sys.gammaos.nano.home_ack"):
            self.assertIn(f'"{name}"', protocol, name)
            self.assertIn(f'"{name}"', overlay, name)

    def test_padd_compiles_nano_s_rules_and_writes_none_again(self):
        chords = util.slurp(self.CHORDS, text=True)
        self.assertIn('#include "NanoBackHold.h"', chords)
        self.assertIn("backhold::guaranteeDelayMs(sharedBack)", chords)
        self.assertNotIn("BackRelease backRelease(", chords)   # devkeys::backRelease, one copy
        rules = util.slurp(os.path.join(util.ROOT, "nano/NanoDeviceKeysRules.h"), text=True)
        self.assertIn("inline BackRelease backRelease(", rules)
        self.assertIn("inline bool functionToSystem(", rules)
