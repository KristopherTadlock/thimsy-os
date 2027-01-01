"""The screen timeout on Nano's menu (owner decision 2026-12-01, test 43: the Cube's menu never
slept). Settings > Display > Screen timeout now runs on the menu, with its dim:

- InputDispatcher reports the input it drops for Nano (sys.gammaos.nano.drop_input) as user
  activity, at most once a second per kind (GammaosDroppedActivity.h, its host gtest built here
  with g++ against the GoogleTest stand-in);
- PowerManagerService pins the panel only for a game, a DS game, a video, the setup wizard, Nano
  busy (screen_hold) and a home that runs its own timer, looks again every 10 s while pinned, and
  restarts the timeout when a pin ends (GammaosNanoScreenPin, its Java check run on the host);
- Nano tells it when it is busy and times every home itself, with the same dim, saying so in
  sys.gammaos.nano.own_timeout (NanoIdlePolicy.h, its gtest built here): the framework never sees
  a home's d-pad, stick or touch motion (review44 round 1: the RG Cube's cold-boot home dimmed in use).

Every source is what the Thimsy patch creates; the wiring is read from its
sections.
"""
import os
import re
import shutil
import tempfile

from tests import util
from tests.unit import test_monitor_audio as monaudio
from tests.unit import test_screen_arrangement as arrangement
from tests.unit import test_nano_units as units

GTEST = os.path.join(util.TESTS, "fixtures", "nano_gtest")
NANO = "frameworks/base/cmds/gammaos-nano"
POWER = "frameworks/base/services/core/java/com/android/server/power"
IF = "frameworks/native/services/inputflinger"
REL_PIN = f"{POWER}/GammaosNanoScreenPin.java"
REL_PIN_CHECK = f"{NANO}/test/java/GammaosNanoScreenPinCheck.java"
REL_PMS = f"{POWER}/PowerManagerService.java"
REL_PWM = "frameworks/base/services/core/java/com/android/server/policy/PhoneWindowManager.java"
REL_DROPPED = f"{IF}/dispatcher/GammaosDroppedActivity.h"
REL_DROPPED_TEST = f"{IF}/tests/GammaosDroppedActivity_test.cpp"
REL_DISPATCHER = f"{IF}/dispatcher/InputDispatcher.cpp"
REL_DISPATCHER_H = f"{IF}/dispatcher/InputDispatcher.h"
REL_IF_TESTS_BP = f"{IF}/tests/Android.bp"
REL_POLICY = f"{NANO}/NanoIdlePolicy.h"
REL_POLICY_TEST = f"{NANO}/test/unit/NanoIdlePolicy_test.cpp"
REL_INPUT = f"{NANO}/NanoMenuInput.cpp"
REL_MENU = f"{NANO}/NanoMenu.cpp"
REL_MENU_H = f"{NANO}/NanoMenu.h"
REL_OVERLAY = f"{NANO}/NanoMenuOverlay.cpp"
REL_MTP = f"{NANO}/NanoMenuMtp.cpp"
# The property writes and the MTP read behind nanoplat::Power (W37-screen), moved verbatim.
REL_FW_POWER = f"{NANO}/platform/firmware/Power.cpp"
REL_RC = f"{NANO}/gammaos-nano.rc"
REL_README = f"{NANO}/test/README.md"


class ScreenTimeout(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.sections = monaudio.sections(cls.patch)

    def new(self, rel):
        text = arrangement.new_file(self.patch, rel)
        self.assertIsNotNone(text, f"the patch doesn't create {rel}")
        return text

    def added(self, rel):
        return monaudio.added(self.sections[rel])

    def removed(self, rel):
        return "\n".join(l[1:] for l in self.sections[rel] if l.startswith("-") and not l.startswith("---"))

    def post(self, rel):
        text = arrangement.section_post(self.patch, rel)
        self.assertIsNotNone(text, f"the patch has no section for {rel}")
        return text

    def build_and_run(self, files, test_rel):
        """FILES ({path in the work dir: text}) built with g++ as Soong builds the modules
        (-Wall -Werror, -Wextra on top), the test being TEST_REL, and run."""
        proc = units.ran_in_cxx(test_rel)   # Nano's own, where tests/run.sh cxx has just run it
        if proc:
            self.assertRegex(proc.stdout, r"\n\d+ tests, 0 failed\n$")
            return proc
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        work = tempfile.mkdtemp(prefix="thimsy-sto-")
        try:
            for rel, text in files.items():
                dest = os.path.join(work, rel)
                os.makedirs(os.path.dirname(dest), exist_ok=True)
                with open(dest, "w", encoding="utf-8") as f:
                    f.write(text)
            exe = os.path.join(work, "t")
            self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", GTEST, "-I", work,
                                    os.path.join(work, test_rel), "-o", exe], timeout=300))
            proc = self.assertOk(util.run([exe]))
            self.assertRegex(proc.stdout, r"\n\d+ tests, 0 failed\n$")
            self.assertNotIn("FAILED", proc.stdout)
            return proc
        finally:
            util.rmtree(work)

    # --- the host tests

    def test_pin_check_passes(self):
        tools = monaudio.java_tools()
        if not tools:
            self.skipTest("javac isn't on PATH or in the AOSP tree's prebuilts")
        javac, java = tools
        work = tempfile.mkdtemp(prefix="thimsy-screenpin-")
        try:
            sources = []
            for rel in (REL_PIN, REL_PIN_CHECK):
                sources.append(os.path.join(work, os.path.basename(rel)))
                with open(sources[-1], "w", encoding="utf-8") as f:
                    f.write(self.new(rel))
            classes = os.path.join(work, "classes")
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", classes] + sources, timeout=300))
            proc = self.assertOk(util.run([java, "-cp", classes, "com.android.server.power.GammaosNanoScreenPinCheck"]))
            self.assertIn("all passed", proc.stdout)
        finally:
            util.rmtree(work)

    def test_dropped_activity_gtest(self):
        """Which dropped input counts (a press, a pushed stick or trigger, a touch, a mouse; not a
        release, drift, SLEEP/WAKEUP or the keys that pass the gate) and the once-a-second throttle."""
        proc = self.build_and_run({"dispatcher/GammaosDroppedActivity.h": self.new(REL_DROPPED),
                                   "tests/GammaosDroppedActivity_test.cpp": self.new(REL_DROPPED_TEST)},
                                  "tests/GammaosDroppedActivity_test.cpp")
        for name in ("APressIsButtonActivity", "AReleaseACancelAndUnknownAreNot", "SleepAndWakeupAreNotPresses",
                     "KeysThatPassTheGateAreNotReportedTwice", "AHatCountsAStickOnlyWhenPushed",
                     "ATriggerCountsWhenPulled", "ATouchIsTouchActivity", "AMouseOrTouchpadIsOtherActivity",
                     "TheThrottleReportsOnceASecond", "APressAfterAPauseReportsAtOnce", "KindsAreThrottledApart",
                     "TheThrottleIgnoresOtherKindsAndTimeGoingBack",
                     # review44 round 1: a trigger on Z/RZ resting at -1.0 is no push; RX/RY count.
                     "ATriggerOnZRestingAtMinusOneIsNoPush", "ARightStickOnRxRyCounts",
                     "TheBaselineIsPerPad"):
            self.assertIn("[       OK ] GammaosDroppedActivity." + name + "\n", proc.stdout)

    def test_idle_policy_gtest(self):
        """What holds the screen (a held direction too), what pauses Nano's timer, who runs it, and its
        dim and sleep at 15 s, 4 min and 30 min, Never, and a press while dimmed."""
        proc = self.build_and_run({"NanoIdlePolicy.h": self.new(REL_POLICY),
                                   "test/unit/NanoIdlePolicy_test.cpp": self.new(REL_POLICY_TEST)},
                                  "test/unit/NanoIdlePolicy_test.cpp")
        for name in ("AnIdleMenuHoldsNothing", "BusyStatesHoldTheScreen", "AHeldDirectionHoldsTheScreen",
                     "OtherStatesOnlyPauseNanosTimer",
                     "WhoRunsTheTimer", "AHomeThatRunsTheTimerPinsThePanel", "TheSettingsNever", "TheDimMatchesPowerManager", "FifteenSeconds",
                     "FourMinutes", "ThirtyMinutes", "NeverStaysAwake", "InputWhileDimmedBrightensIt",
                     "TheDimLevelIsLowerButNeverOff"):
            self.assertIn("[       OK ] IdlePolicy." + name + "\n", proc.stdout)

    def test_pure_sources(self):
        # Nothing from Android, so the host builds them as they ship.
        self.assertNotRegex(self.new(REL_PIN), r"(?m)^import ")
        self.assertNotRegex(self.new(REL_DROPPED), r'#include <(android|input|powermanager)/')
        self.assertNotRegex(self.new(REL_POLICY), r'#include ["<](android|cutils|utils|Nano)')

    # --- PowerManagerService

    def test_the_menu_is_no_longer_pinned(self):
        pin = self.new(REL_PIN)
        pins = re.search(r"static final String\[\] PINS = \{(.*?)\};", pin, re.S).group(1)
        self.assertEqual([p.strip() for p in pins.split(",") if p.strip()],
                         ["OWN_TIMEOUT", "DRM_ACTIVE", "APP_LAUNCHED", "MEDIA_PLAYING",
                          "SETUP_ACTIVE", "SCREEN_HOLD", "OVERLAY_SCREEN_HOLD"])
        for prop in ("sys.gammaos.nano.menu_active", "sys.gammaos.nano.show_overlay",
                     "persist.gammaos.nano.grab_input"):
            self.assertNotIn(f'"{prop}"', pin)
        # review44 round 1: the home that times itself pins (not grab_input, which pinned the
        # overlay too).
        self.assertIn('static final String OWN_TIMEOUT = "sys.gammaos.nano.own_timeout";', pin)
        removed = self.removed(REL_PMS)
        self.assertIn('if ("1".equals(SystemProperties.get("sys.gammaos.nano.menu_active", "0"))) return true;', removed)
        self.assertIn('if ("1".equals(SystemProperties.get("sys.gammaos.nano.show_overlay", "0"))', removed)
        post = self.post(REL_PMS)
        forced = arrangement.block(post, "    private static boolean isNanoDisplayForcedOn() {", "\n    }\n")
        self.assertIn("return GammaosNanoScreenPin.pinned(NANO_PROPS);", forced)
        self.assertNotIn("menu_active", forced)
        self.assertNotIn("show_overlay", forced)

    def test_power_manager_rechecks_and_restarts_the_timeout(self):
        added = self.added(REL_PMS)
        removed = self.removed(REL_PMS)
        # A pin looks again in 10 s instead of never, so its end is seen.
        self.assertIn("groupNextTimeout = Long.MAX_VALUE;", removed)
        self.assertIn("groupNextTimeout = now + GammaosNanoScreenPin.RECHECK_MS;", added)
        self.assertNotIn("groupNextTimeout = Long.MAX_VALUE;", added)
        # The pin is read once per summary, and its end restarts every awake group's timeout.
        self.assertIn("final boolean nanoPinned = isNanoDisplayForcedOn();", added)
        self.assertRegex(added, r"if \(mNanoScreenPin\.fell\(nanoPinned\)\) \{\n.*\n.*\n"
                                r"\s*if \(powerGroup\.getWakefulnessLocked\(\) == WAKEFULNESS_AWAKE\n"
                                r"\s*&& now > powerGroup\.getLastUserActivityTimeLocked\(\)\) \{\n"
                                r"\s*powerGroup\.setLastUserActivityTimeLocked\(now,\n"
                                r"\s*PowerManager\.USER_ACTIVITY_EVENT_OTHER\);")
        self.assertIn("attentiveTimeout, nanoPinned);", added)
        self.assertRegex(self.post(REL_PMS), r"if \(nanoPinned\n\s*&& wakefulness == WAKEFULNESS_AWAKE\) \{")
        # dumpsys says what pins it.
        self.assertIn('pw.println("  Nano screen pin: " + GammaosNanoScreenPin.describe(NANO_PROPS));', added)
        # The plug wake hunks are untouched.
        self.assertIn("mGammaosPlugWake.onChange(mClock.elapsedRealtime(),", added)

    # --- InputDispatcher

    def test_dispatcher_reports_dropped_input(self):
        post = self.post(REL_DISPATCHER)
        key_gate = arrangement.block(post, '    if (android::base::GetBoolProperty("sys.gammaos.nano.drop_input", false)\n'
                                           "            && !gammaSlideKey", "    ALOGD_IF(")
        self.assertRegex(key_gate, r"gammaosReportDroppedKey\(args, gammaSlideKey\);\n\s*return;\n\s*\}\n$")
        self.assertRegex(post, r'if \(!nanoTouchDisplay && android::base::GetBoolProperty\("sys\.gammaos\.nano\.drop_input", '
                               r'false\)\) \{\n\s*gammaosReportDroppedMotion\(args\);[^\n]*\n\s*return;')
        added = self.added(REL_DISPATCHER)
        # Every power group, the throttle, no lock, never for an injected event.
        self.assertEqual(2, added.count("mPolicy.pokeUserActivity(args.eventTime, kind, ADISPLAY_ID_NONE, "))
        self.assertEqual(2, added.count("!mGammaosDroppedThrottle.due(kind, args.eventTime)"))
        self.assertEqual(2, added.count("if (args.policyFlags & POLICY_FLAG_INJECTED) return;"))
        # The header's copies of the constants are held to Android's.
        for name in ("kActivityButton == USER_ACTIVITY_EVENT_BUTTON", "kActivityTouch == USER_ACTIVITY_EVENT_TOUCH",
                     "kKeyFlagCanceled == AKEY_EVENT_FLAG_CANCELED"):
            self.assertIn(f"static_assert(gammaos::{name});", added)
        h = self.added(REL_DISPATCHER_H)
        self.assertIn('#include "GammaosDroppedActivity.h"', h)
        self.assertIn("gammaos::DroppedActivityThrottle mGammaosDroppedThrottle;", h)
        # The header's gtest is part of inputflinger_tests.
        self.assertIn('"GammaosDroppedActivity_test.cpp",', self.added(REL_IF_TESTS_BP))
        # The keys exempt from the drop are the header's keyPassesDropGate list.
        dropped = self.new(REL_DROPPED)
        # No repeat of a dropped key reaches it (the dispatcher repeats only a queued key); Nano
        # holds the screen through a held direction instead.
        self.assertNotIn("the first down or a repeat", dropped)
        self.assertIn("Only a key's first down comes here", dropped)
        for code in ("4", "110", "140", "3", "26", "24", "25", "164"):
            self.assertIn(f"args.keyCode != {code} /* AKEYCODE_", key_gate)
            self.assertRegex(dropped, rf"keyCode == {code} /\*")

    def test_phone_window_manager_poke_still_covers_the_rest(self):
        # Its poke stays (drop_input 0); Power and the lid never depended on the pin.
        post = self.post(REL_PWM)
        self.assertIn("mPowerManager.userActivity(SystemClock.uptimeMillis(), false);", post)
        self.assertIn("(GammaosDroppedActivity.h), so the menu's timeout and dim work both ways.", self.added(REL_PWM))

    # --- Nano

    def test_idle_sleep_tick(self):
        tick = arrangement.block(self.post(REL_INPUT), "void NanoMenu::idleSleepTick() {", "\nvoid NanoMenu::idleDim() {")
        # The hold goes out before any early return; the overlay no longer returns first.
        self.assertLess(tick.index("publishScreenHold(nanoidle::holdScreen(st));"), tick.index("return;"))
        # A direction held to scroll holds the screen: the dispatcher reports only its first press
        # (no repeats for a dropped key, nothing more from a held hat or stick).
        # Only once the repeat has started (review44 round 1: a tap set screen_hold on and off).
        held = ("st.navHeld = mNavHeldDir != NavDir::None && mNavRepeatCount > 0 && !mWaitForRelease "
                "&& !mNavRepeatHold;")
        self.assertLess(tick.index(held), tick.index("publishScreenHold(nanoidle::holdScreen(st));"))
        hold = arrangement.block(self.new(REL_POLICY), "inline bool holdScreen", "\n}\n")
        self.assertIn("s.navHeld", hold)
        self.assertNotIn("if (mOverlayMode) return;", tick)
        # Every home times itself and says so; the resident overlay leaves it to PowerManagerService.
        self.assertIn("const bool owns = nanoidle::ownsTimeout(mOverlayMode);\n"
                      "    publishOwnTimeout(nanoidle::pinsForOwnTimer(owns, st));\n"
                      "    if (!owns) {", tick)
        self.assertLess(tick.index("st.panelApp = "), tick.index("publishOwnTimeout("))
        self.assertLess(tick.index("ownsTimeout"), tick.index("if (mInDrmSleep.load("))
        self.assertNotIn("grab_input", tick)
        # Every state of the old 'unfocused' list still pauses Nano's timer.
        for state in ("st.scrapeRunning = mScrapeRunning;", "st.otaInProgress = otaInProgress();",
                      "st.otaCopying = otaCopying();",
                      "st.mtpActive = nanoplat::get().power->fileTransferActive();",
                      "st.videoPlaying = mVidActive && ((mVidPlaying && !mVidStopped) || mVidOpenReading);",
                      "st.launchInFlight = mLaunchFadeStart != 0 || mOverlayLaunchPending || mShowLaunchBusy "
                      "|| mWaitForRelease;",
                      "st.powerPress = mPowerPressTime != 0;", "st.setupWizard = mSetupWizardActive;",
                      'st.appLaunched = property_get_bool("sys.gammaos.nano.app_launched", false);',
                      "st.panelApp = !mPanelApp.empty();",
                      'st.mediaPlaying = property_get_bool("sys.gammaos.nano.media_playing", false);',
                      # Stay Awake While Charging, only with outside power in (parity-13).
                      "st.stayAwakeOnPower = mStayAwakeSetting.load() && mExternalPowerCached;"):
            self.assertIn(state, tick)
        policy = self.new(REL_POLICY)
        fields = re.findall(r"^\s+bool (\w+) = false;", policy, re.M)
        self.assertEqual(14, len(fields))
        for field in fields:
            self.assertIn(f"st.{field} = ", tick)
            self.assertIn(f"s.{field}", arrangement.block(policy, "inline bool pauseTimer", "\n}\n")
                          + arrangement.block(policy, "inline bool holdScreen", "\n}\n"))
        # The MTP read behind nanoplat::Power is the firmware's, verbatim (W37-screen).
        fw = self.new(REL_FW_POWER)
        self.assertIn('return property_get_bool("sys.gammaos.nano.mtp_active", false);',
                      arrangement.block(fw, "bool fileTransferActive() override {", "\n    }\n"))
        # The dim, the brightening, the sleep.
        self.assertIn("case nanoidle::Phase::Dim:\n            idleDim();", tick)
        self.assertIn("case nanoidle::Phase::Awake:\n            idleUndim();", tick)
        self.assertIn("enterDrmSleep();", tick)
        # A home drawn through SurfaceFlinger asks the framework for the sleep (KEYCODE_SLEEP).
        self.assertEqual(1, tick.count('property_set("sys.gammaos.nano.dosleep", "1");'))
        self.assertIn("A home drawn through SurfaceFlinger, grabbing input or not", tick)

    def test_screen_hold_is_never_left_behind(self):
        post = self.post(REL_INPUT)
        publish = arrangement.block(post, "void NanoMenu::publishScreenHold(bool hold) {", "\n}\n")
        self.assertIn("nanoplat::get().power->setScreenHold(mOverlayMode, hold);", publish)
        self.assertIn("if (mScreenHoldPublished == want) return;", publish)
        # The firmware sets the properties as before (W37-screen moved the writes, verbatim).
        fw = self.new(REL_FW_POWER)
        hold = arrangement.block(fw, "void setScreenHold(bool mOverlayMode, bool hold) override {", "\n    }\n")
        self.assertIn('mOverlayMode ? "sys.gammaos.nano.overlay.screen_hold" : "sys.gammaos.nano.screen_hold"', hold)
        self.assertIn('hold ? "1" : "0"', hold)
        menu = self.added(REL_MENU)
        self.assertEqual(2, menu.count("publishScreenHold(false);"))   # readyToRun, and parked behind an app
        self.assertIn("publishScreenHold(false);", self.added(REL_OVERLAY))   # overlayHide
        rc = self.added(REL_RC)
        self.assertIn("on property:init.svc.gammaos-nano=stopped\n    setprop sys.gammaos.nano.screen_hold 0\n"
                      "    setprop sys.gammaos.nano.own_timeout 0\n", rc)
        # The home's own_timeout: set on a change, never by the overlay, cleared at start and parked.
        own = arrangement.block(post, "void NanoMenu::publishOwnTimeout(bool own) {", "\n}\n")
        self.assertIn("if (mOverlayMode) return;", own)
        self.assertIn("if (mOwnTimeoutPublished == want) return;", own)
        self.assertIn("nanoplat::get().power->setOwnTimeout(own);", own)
        self.assertIn('property_set("sys.gammaos.nano.own_timeout", own ? "1" : "0");',
                      arrangement.block(fw, "void setOwnTimeout(bool own) override {", "\n    }\n"))
        self.assertEqual(2, menu.count("publishOwnTimeout(false);"))   # readyToRun, and parked behind an app
        self.assertIn("on property:init.svc.gammaos-nano-overlay=stopped\n"
                      "    setprop sys.gammaos.nano.overlay.screen_hold 0", rc)
        # The props Nano writes are the ones PowerManagerService reads.
        pin = self.new(REL_PIN)
        for prop in ("sys.gammaos.nano.screen_hold", "sys.gammaos.nano.overlay.screen_hold",
                     "sys.gammaos.nano.own_timeout"):
            self.assertIn(f'"{prop}"', pin)
        h = self.added(REL_MENU_H)
        for decl in ("bool                 mIdleDimmed = false;", "void idleDim();", "void idleUndim();",
                     "void publishScreenHold(bool hold);", "void publishOwnTimeout(bool own);",
                     "int8_t               mOwnTimeoutPublished = -1;"):
            self.assertIn(decl, h)

    def test_a_dock_notice_ends_a_held_direction(self):
        # The dock notice (docknotice2) takes a stick's return to centre: a direction held as it comes
        # up is ended there, as a pop-up does, or navHeld would keep the screen on (fix-sto-8).
        tick = arrangement.block(self.post(REL_MTP), "void NanoMenu::dockNoticeTick() {", "\n}\n")
        shown = tick.index('ALOGI("docknotice: shown at the home (%d)", notice);')
        self.assertLess(shown, tick.index("navRelease(NavDir::None);"))
        self.assertLess(tick.index("navRelease(NavDir::None);"), tick.index("mDockNoticeUp = notice;"))
        self.assertIn("navRelease(NavDir::None);", self.post(f"{NANO}/NanoMenuPrompt.cpp"))

    def test_readme_has_the_commands(self):
        readme = self.added(REL_README)
        self.assertIn("com.android.server.power.GammaosNanoScreenPinCheck", readme)
        self.assertIn("tests/unit/test_screen_timeout.py", readme)
        self.assertTrue(re.search(r"GammaosNanoScreenPin\.java \\\n", readme))
