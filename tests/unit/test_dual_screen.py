"""Dual screen mode keeps the controller on the main screen, display 0 (dual_screen_43_plan.md phase
1). LogicalDisplayMapper names the second screen in sys.gammaos.display.second for Nano; the
framework asks one input mode (GammaosInputMode, tests/unit/test_input_mode.py), which WindowManager
decides from the second screen's display flags and pushes to InputDispatcher. In dual screen mode
WindowManager keeps display 0 the top focused display, InputDispatcher sends the controller's keys
and sticks there, a key waits only for its own display, a touch on the second screen neither prunes
the main screen's queue nor runs the focus path, and the gamepad bridge and PhoneWindowManager take
the main screen's app as the foreground app. Nano has no Controller Screen and no focus pin; its
Quick Menu has a Second Screen App submenu. The built-in pad's keys carry no display (an idc).
And item dualscreen2 (build 43, owner request of 2026-11-29): External Display's Main Screen, which
makes the built-in screen display 0 as a trial system_server holds, and Controller Focus, which
holds the controller on the top (the monitor) or the bottom (the built-in) screen; both only in
Dual Screen with a monitor in (dual_screen_43_plan.md section 5).
And Move to Other Screen (dual_screen_43_plan.md section 6, phase 2): system_server moves a running
app's task between the screens (`cmd window gammaos-move-task`, GammaosTaskMove.java), with its rules
run on the host (tests/fixtures/task_move/TaskMoveCheck.java), and Nano's Quick Menu rows ask for it.
Reads the sections of patches/thimsy/0001-thimsy.patch: these files are all in the GammaOS base.
"""
import json
import os
import re
import tempfile

from tests import util
from tests.unit import test_monitor_audio as monaudio
from tests.unit import test_screen_arrangement as arrangement

PATCH = arrangement.PATCH
PROP = "sys.gammaos.display.second"
SERVER = "frameworks/base/services/core/java/com/android/server/"
REL_LDM = SERVER + "display/LogicalDisplayMapper.java"
REL_RWC = SERVER + "wm/RootWindowContainer.java"
REL_WMS = SERVER + "wm/WindowManagerService.java"
REL_PWM = SERVER + "policy/PhoneWindowManager.java"
REL_BRIDGE = SERVER + "gamepad/GammapadVibrationBridge.java"
REL_DMS = SERVER + "display/DisplayManagerService.java"
REL_SHELL = SERVER + "display/DisplayManagerShellCommand.java"
REL_EDP = SERVER + "display/ExternalDisplayPolicy.java"
REL_SA = SERVER + "display/GammaosScreenArrangement.java"
REL_DC = SERVER + "wm/DisplayContent.java"
REL_DWS = SERVER + "wm/DisplayWindowSettings.java"
REL_MOVE = SERVER + "wm/GammaosTaskMove.java"
REL_MOVER = SERVER + "wm/GammaosTaskMover.java"
REL_WMSC = SERVER + "wm/WindowManagerShellCommand.java"
REL_INPUT_MODE = SERVER + "wm/GammaosInputMode.java"
MOVE_FIXTURE = os.path.join(util.TESTS, "fixtures", "task_move", "TaskMoveCheck.java")
REL_ROT = SERVER + "wm/DisplayRotation.java"
REL_SF = "frameworks/native/services/surfaceflinger/SurfaceFlinger.cpp"
IF = "frameworks/native/services/inputflinger/"
REL_DISPATCHER = IF + "dispatcher/InputDispatcher.cpp"
REL_DISPATCHER_TEST = IF + "tests/InputDispatcher_test.cpp"
NANO = "frameworks/base/cmds/gammaos-nano/"
REL_I18N = NANO + "ps3xmb/i18n/"
IDC = os.path.join(util.MODS, "idc", "Vendor_484b_Product_1101.idc")
# The inputflinger_tests cases for the later AOSP build (plan section 7).
DISPATCHER_TESTS = (
    "DeviceKeyForTheSecondScreenGoesToTheMainScreen", "GateOff_DeviceKeyKeepsItsDisplay",
    "DeviceBackGoesToTheMainScreen", "NonPointerMotionGoesToTheMainScreen",
    "TouchOnTheSecondScreenStaysThere", "InjectedBackForTheSecondScreenGoesThere",
    "InjectedBackWithNoDisplayGoesToTheMainScreen", "GateOff_InjectedBackGoesToTheTopFocusedDisplay",
    "InjectedKeyForTheSecondScreenStaysThere", "KeyIsNotHeldByTheSecondScreensUnfinishedEvents",
    "GateOff_KeyWaitsForTheSecondScreensEvents", "KeyWaitsForTheMainScreensUnfinishedEvents",
    "MonitorsCountForTheirOwnDisplay", "TouchOnTheSecondScreenDoesNotPruneTheMainScreen",
    "GateOff_TouchOnTheSecondScreenPrunesTheQueue", "TouchOnTheMainScreenStillPrunesIt",
    "TapOnTheSecondScreensFocusedAppChangesNoFocus", "GateOff_TapOnTheSecondScreenRunsTheFocusPath",
    # Controller Focus (item dualscreen2)
    "ControllerFocus_DeviceKeyGoesToTheHeldScreen", "ControllerFocus_NonPointerMotionGoesToTheHeldScreen",
    "ControllerFocus_BackGoesThereAndHomeStaysOnTheMain", "ControllerFocus_TouchStaysWhereItIs",
    "ControllerFocus_InjectedKeyKeepsItsDisplay", "ControllerFocus_NoAppThereGoesToTheMainScreen",
    "ControllerFocusMain_KeyGoesToTheMainScreen", "GateOff_ControllerFocusDoesNothing",
    # review-ds round 1
    "ControllerFocus_NanosHomeKeepsTheController", "ControllerFocus_PresentationAloneIsNoApp",
    "ControllerFocus_KeyUpGoesWhereItsDownWent", "ControllerFocus_StickIsCentredWhereItWas",
    "ControllerFocus_AppSwitchStaysOnTheMain", "ControllerFocus_FallbackBackGoesToTheHeldApp",
    # review-ds round 2
    "ControllerFocus_HeldKeyIsLetGoWhenDualScreenEnds", "ControllerFocus_StickIsCentredWhenDualScreenEnds",
    "ControllerFocus_BackUpFollowsItsDownThroughASwap",
    # review-ds round 3
    "ControllerFocus_DeviceResetDropsItsLatches",
)
# External Display's Main Screen and Controller Focus (item dualscreen2): their rows, their
# descriptions, Keep This Main Screen?, and what Nano says about a swap.
DUAL2_STRINGS = (
    "Main Screen", "Controller Focus", "Keep This Main Screen?",
    "The screen for games, the home and the controller in Dual Screen. The built-in screen shows for 15 s; "
    "choose Keep to keep it.",
    "Where the controller goes in Dual Screen. Top Screen is the monitor, Bottom Screen the built-in screen. "
    "Touch goes to the screen you touch.",
    "The built-in screen is now the main screen. The monitor is main again in %d s.",
    "Close the game's second screen first", "Close the game to change the main screen",
    "Wait a moment, then try again", "The main screen could not be changed",
    "The built-in screen is the main screen", "Make the monitor the main screen first",
)
# Quick Menu > Second Screen App's rows, and the strings the old controller hand-over had.
NEW_STRINGS = ("Second Screen App", "Move to Main Screen")
OLD_STRINGS = ("Controller Screen", "Last Touched", "Use Built-in Screen App",
               "Close Built-in Screen App", "Move Built-in Screen App to Monitor",
               "Move Current App to Built-in Screen")
# Move to Other Screen (phase 2): the Quick Menu row and what Nano says when a move is refused.
MOVE_STRINGS = ("Move to Other Screen", "Games stay on the main screen", "Nothing to move",
                "This app can't change screens", "Close the other screen's app first")
# The dual screen gate, as the dispatcher tests it: the input mode WindowManager pushed.
GATE = r"gammaosMode\.dual\(\)"


def new_side(section_lines):
    """The lines the section leaves (context and added), hunk after hunk."""
    return "\n".join(l[1:] for l in section_lines if l[:1] in (" ", "+") and not l.startswith("+++"))


def function(text, signature):
    """The body of the C++ function whose definition starts with SIGNATURE."""
    start = text.index(signature)
    return text[start:text.index("\n}\n", start)]


class Sections(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sections = monaudio.sections(util.slurp(PATCH, text=True))

    def section(self, rel):
        self.assertIn(rel, self.sections, f"the patch doesn't change {rel}")
        return self.sections[rel]

    def added(self, rel):
        return monaudio.added(self.section(rel))

    def left(self, rel):
        return new_side(self.section(rel))


class Framework(Sections):
    def test_everyone_asks_the_input_mode(self):
        ldm = self.added(REL_LDM)
        self.assertIn(f'static final String GAMMAOS_SECOND_PROP = "{PROP}";', ldm)
        self.assertIn("SystemProperties.set(GAMMAOS_SECOND_PROP, Integer.toString(second));", ldm)
        # Only an enabled panel that dual screen mode arranged beside the monitor is the second screen.
        self.assertIn("display.isEnabledLocked() && display.isGammaosSecondaryPanelLocked()", ldm)
        # Each pass over the logical displays publishes it, so a plug, an unplug or a mode switch does.
        self.assertRegex(self.left(REL_LDM), r"updateLogicalDisplaysLocked\(diff, /\* isSecondLoop= \*/ "
                                             r"false\);\n\s*gammaosPublishSecondLocked\(\);")
        # The framework no longer reads the property for input: it asks GammaosInputMode, which
        # WindowManager decides and pushes to InputDispatcher (test_input_mode.py).
        for rel in (REL_DISPATCHER, REL_PWM, REL_BRIDGE):
            self.assertNotIn(f'"{PROP}"', self.left(rel), rel)
        self.assertIn("GammaosInputMode.current().isDualScreen()", self.added(REL_PWM))
        self.assertIn("return GammaosInputMode.current().isDualScreen();", self.added(REL_BRIDGE))

    def test_display_0_keeps_the_top_focus(self):
        rwc = self.added(REL_RWC)
        self.assertIn("} else if (inputMode.isDualScreen()) {\n"
                      "            forcedFocusDisplayId = inputMode.forcedTopFocusDisplay();", rwc)
        self.assertIn("final boolean mayTakeTop = inputMode.mayTakeTopFocus(dc.getDisplayId());", rwc)
        # Nano's pin is read only outside dual screen mode (the Control Center's two panels).
        left = self.left(REL_RWC)
        self.assertLess(left.index("} else if (inputMode.isDualScreen()) {"),
                        left.index('final int nanoPin = SystemProperties.getInt("sys.gammaos.nano.focus.display", -1);'))

    def test_the_controller_never_names_a_display(self):
        # Every device key and non-pointer motion is given the controller's display: none (the
        # main screen) unless Controller Focus holds it on the second screen, an app Nano started
        # is in front and an app is focused there (a presentation alone is none).
        d = self.added(REL_DISPATCHER)
        held = (r"\s*if \(target != ADISPLAY_ID_NONE && !gammaosNanoAppInFront\(\)\) target = ADISPLAY_ID_NONE;\n"
                r"\s*if \(target != ADISPLAY_ID_NONE\) \{(?:   // [^\n]*)?\n\s*std::scoped_lock _l\(mLock\);\n"
                r"\s*if \(mFocusedApplicationHandlesByDisplay\.find\(target\) ==\n"
                r"\s*mFocusedApplicationHandlesByDisplay\.end\(\)\) \{\n"
                r"\s*target = ADISPLAY_ID_NONE;\n\s*\}\n\s*\}\n")
        self.assertIn("if (!mGammaosRouted && controllerKey && gammaosMode.dual()) {\n"
                      "        int32_t target = gammaosControllerTarget(gammaosMode, args.keyCode);", d)
        self.assertIn("const bool controllerKey = gammaos::isControllerKey(args.policyFlags & POLICY_FLAG_INJECTED);",
                      d)
        # The owner's rule (GammaosInputMode.h controllerDisplay), with Controller Focus's two facts:
        # an app Nano started is in front, and an app is focused on its screen.
        self.assertRegex(d, r"if \(mode\.held == ADISPLAY_ID_NONE\) return ADISPLAY_ID_NONE;\n"
                            r"\s*bool heldHasApp;\n\s*\{\n\s*std::scoped_lock _l\(mLock\);\n"
                            r"\s*heldHasApp = mFocusedApplicationHandlesByDisplay\.find\(mode\.held\) !=\n"
                            r"\s*mFocusedApplicationHandlesByDisplay\.end\(\);\n\s*\}\n"
                            r"\s*return gammaos::controllerDisplay\(mode, keyCode, gammaosNanoAppInFront\(\), "
                            r"heldHasApp\);")
        self.assertRegex(d, r"if \(args\.displayId != target\) \{\n\s*NotifyKeyArgs mainArgs\(args\);\n"
                            r"\s*mainArgs\.displayId = target;\n\s*mGammaosRouted = true;\n"
                            r"\s*notifyKey\(mainArgs\);\n\s*mGammaosRouted = false;")
        self.assertIn("if (!mGammaosRouted && controllerMotion && gammaosMode.dual()) {\n"
                      "        const int32_t target = gammaosControllerTarget(gammaosMode, -1 /* no key */);", d)
        self.assertIn("gammaos::isControllerMotion(args.source, args.policyFlags & POLICY_FLAG_INJECTED);", d)
        del held
        self.assertRegex(d, r"NotifyMotionArgs mainArgs\(args\);\n\s*mainArgs\.displayId = target;\n"
                            r"\s*notifyMotion\(mainArgs\);\n\s*mGammaosRouted = false;")
        # Only over an app Nano started: Nano's home and menus read the pads themselves.
        self.assertIn('return base::GetBoolProperty("sys.gammaos.nano.app_launched", false) &&\n'
                      '            !base::GetBoolProperty("sys.gammaos.nano.show_overlay", false);', d)
        # A key's up goes where its down went; a stick moving away is centred where it was.
        self.assertIn("target = mGammaosKeyTargets.try_emplace(key, target).first->second;", d)
        self.assertRegex(d, r"target = it->second;\n\s*mGammaosKeyTargets\.erase\(it\);")
        self.assertIn("if (it != mGammaosStickTargets.end() && it->second != target) left = it->second;", d)
        self.assertIn("for (PointerCoords& coords : centre.pointerCoords) coords.clear();", d)
        # No latch outlives dual screen mode: out of it, a held key is let go where it went down
        # and a stick is centred there once; a device's reset drops its latches.
        self.assertRegex(d, r"!mGammaosKeyTargets\.empty\(\) && !gammaosMode\.dual\(\)\) \{\n"
                            r"\s*if \(const auto it = mGammaosKeyTargets\.find\(gammaosKeyLatch\(args\.deviceId, "
                            r"args\.keyCode\)\);\n\s*it != mGammaosKeyTargets\.end\(\)\) \{\n"
                            r"\s*const int32_t held = it->second;\n\s*mGammaosKeyTargets\.erase\(it\);\n"
                            r"\s*if \(args\.action == AKEY_EVENT_ACTION_UP && held != ADISPLAY_ID_NONE &&")
        self.assertRegex(d, r"isFromSource\(args\.source, AINPUT_SOURCE_JOYSTICK\) && "
                            r"!mGammaosStickTargets\.empty\(\) &&\n"
                            r"\s*!gammaosMode\.dual\(\)\) \{")
        self.assertIn("if (int32_t(uint64_t(it->first) >> 32) == args.deviceId) {", d)
        self.assertIn("mGammaosStickTargets.erase(args.deviceId);", d)
        # Back keeps the display notifyKey gave it, whatever Controller Focus says by its dispatch.
        self.assertRegex(d, r"!\(keyEntry\.policyFlags & POLICY_FLAG_INJECTED\) &&\n"
                            r"\s*mode\.isSecond\(keyEntry\.displayId\)\) \{\n"
                            r"\s*displayId = keyEntry\.displayId;")
        self.assertNotIn("gammaosControllerDisplay()", self.left(REL_DISPATCHER))
        h = self.added(IF + "dispatcher/InputDispatcher.h")
        for member in ("std::unordered_map<int64_t, int32_t> mGammaosKeyTargets;",
                       "std::unordered_map<int32_t, int32_t> mGammaosStickTargets;", "bool mGammaosRouted = false;"):
            self.assertIn(member, h)
        # Nano's drop_input is cleared by a focus gain on display 0 only, as before Controller Focus.
        self.assertNotIn("heldDisplay", self.left(REL_DISPATCHER))
        # A touch on the second screen no longer moves the controller there (Last Touched).
        self.assertNotIn("panel_touch", self.left(REL_DISPATCHER))

    def test_injected_back_keeps_its_display(self):
        d = self.added(REL_DISPATCHER)
        self.assertIn("if (isNavigationKey(keyEntry.keyCode) && !injectedForDisplay) {", d)
        self.assertRegex(d, r"const bool injectedForDisplay =\n"
                            r"\s*gammaos::injectedKeyKeepsDisplay\(mode,\n"
                            r"\s*keyEntry\.policyFlags & POLICY_FLAG_INJECTED,\n"
                            r"\s*keyEntry\.displayId\);")

    def test_waits_and_prunes_are_per_display(self):
        d = self.added(REL_DISPATCHER)
        self.assertIn("connectionDisplay == ADISPLAY_ID_NONE || connectionDisplay == displayId", d)
        self.assertRegex(d, r"if \(otherDisplaysOnly\) \{\n\s*mKeyIsWaitingForEventsTimeout = std::nullopt;\n"
                            r"\s*\} else if \(shouldWaitToSendKeyLocked\(")
        self.assertRegex(d, r"if \(!gammaos::touchMayPruneQueue\(gammaosInputMode\(\), displayId,\n"
                            r"\s*mAwaitedApplicationDisplayId\)\) \{\n\s*return false;")
        self.assertIn("if (gammaos::keyWaitsForItsDisplayOnly(gammaosInputMode())) {", d)
        self.assertIn("const int32_t focusDisplay = gammaos::tapFocusDisplay(mode, mFocusedDisplayId, "
                      "touchedDisplay);", d)
        self.assertIn("mFocusResolver.getFocusedWindowToken(focusDisplay);", d)

    def test_dispatcher_tests_for_the_aosp_build(self):
        t = self.added(REL_DISPATCHER_TEST)
        self.assertIn("void gammaosSetSecondDisplayForTest(std::optional<int32_t> displayId);", t)
        self.assertIn("void gammaosSetSecondDisplayForTest(std::optional<int32_t> displayId) {",
                      self.added(REL_DISPATCHER))
        for name in DISPATCHER_TESTS:
            self.assertIn(f"TEST_F(InputDispatcherThimsyDualScreenTest, {name}) {{", t)
        # The fake policy matches the policy interface (pokeUserActivity is told the key here), so
        # the test module builds.
        self.assertIn("int32_t /*keyCode*/) override {", t)

    def test_the_foreground_app_is_the_main_screens(self):
        bridge = self.added(REL_BRIDGE)
        self.assertIn("info.displayId == Display.DEFAULT_DISPLAY", bridge)
        self.assertIn("dualScreen() ? Display.DEFAULT_DISPLAY : Display.INVALID_DISPLAY", bridge)
        self.assertIn("return GammaosInputMode.current().isDualScreen();", bridge)
        # gammapad's virtual touchscreen (ScreenMapMode) is tied to display 0's device: the port is
        # its phys (VirtualTouchscreen.cpp's kPhysId).
        self.assertIn('TOUCH_PORT = "gammapad-touch";', bridge)
        self.assertIn("im.addUniqueIdAssociation(TOUCH_PORT, want);", bridge)
        self.assertIn("im.removeUniqueIdAssociation(TOUCH_PORT);", bridge)
        pwm = self.added(REL_PWM)
        self.assertIn("final int fgDisplay = GammaosInputMode.current().foregroundDisplay();", pwm)
        self.assertRegex(pwm, r"getTasks\(1,\s*false /\* filterOnlyVisibleRecents \*/, "
                              r"false /\* keepIntentExtra \*/,\s*fgDisplay\);")

    def test_a_tap_on_the_second_screens_focused_activity_moves_nothing(self):
        # Only its focused activity: a tap on another activity there (a split) still focuses it.
        wms = self.added(REL_WMS)
        self.assertIn("final boolean focusedApp = w.mActivityRecord == null\n"
                      "                    || (dc != null && w.mActivityRecord == dc.mFocusedApp);", wms)
        self.assertIn("? GammaosInputMode.current().tapAction(dc.getDisplayId(), focusedApp)", wms)
        self.assertRegex(wms, r"case GammaosInputMode\.TAP_FOCUS_WINDOW:\n"
                              r"\s*updateFocusedWindowLocked\(")
        self.assertNotIn("task.getRootTask() == dc.getFocusedRootTask()", wms)

    def test_the_switch_screen_chord_is_only_over_an_app(self):
        # Nano no longer pins the controller in dual screen mode, so no pin arms the chord.
        pwm = self.left(REL_PWM)
        start = pwm.index("Anbernic + the Switch Screen Button (the top button)")
        chord = pwm[start:pwm.index("told to Nano", start)]
        self.assertNotIn("sys.gammaos.nano.focus.display", chord)
        self.assertNotIn("screenChordOverApp", chord)
        self.assertIn("&& nanoFunctionOverApp(policyFlags, mNanoChordArmed && mNanoChordHome)\n", chord)


class MainScreen(Sections):
    """Main Screen: with the panel as main the monitor takes the second screen's id, and the swap is
    held, guarded and paced in the framework. Every rule is gated on dual screen mode."""

    def test_the_mapper_arranges_the_main_screen_asked_for(self):
        ldm = self.added(REL_LDM)
        self.assertIn("currentAddress, panels, monitors, mGammaosPanelAddress, mode, mGammaosMainArranged);", ldm)
        self.assertIn("mGammaosMainArranged = mode == GammaosScreenArrangement.Mode.DUAL\n"
                      "                && gammaosWantMainPanelLocked();", ldm)
        # The monitor as the second screen takes the kept panel's id: a swap is an exchange of two
        # logical displays, each keeping its apps.
        self.assertIn("address.equals(roleMonitor) ? gammaosRoleIdLocked(plan.panel) : null);", ldm)
        # The trial ends when dual screen mode or the monitor does; it is reverted after TRIAL_MS.
        self.assertIn("if (!dual && mGammaosMainTrial != null) {", ldm)
        self.assertIn("}, GammaosScreenArrangement.TRIAL_MS);", ldm)
        # One swap at a time, SWAP_GAP_MS apart; refused for the plan's reasons. The decisions are
        # GammaosScreenArrangement's, which GammaosScreenArrangementCheck runs.
        self.assertIn("final String reply = GammaosScreenArrangement.tryMainReply(mGammaosMainTrial != null,\n"
                      "                mGammaosMainPublished, gammaosMainChangedLocked(), panel, resolutionTrial,\n"
                      "                presentation, gameRestarts, gammaosSinceSwapMs());", ldm)
        sa = self.added(REL_SA)
        self.assertIn("final String refusal = swapRefusal(dual, resolutionTrial, presentation, gameRestarts,", sa)
        # A change still to be applied (a revert within SWAP_GAP_MS) is busy, not "nothing to do".
        self.assertIn('if (dual && pending) return "error: busy";', sa)
        # The trial's seconds left after the swap, rounded down.
        self.assertIn('"trial panel " + GammaosScreenArrangement.trialSecondsLeft(\n'
                      "                mGammaosMainTrialEnds, SystemClock.uptimeMillis())", ldm)
        self.assertIn("return Math.max(0, endsMs - nowMs) / 1000;", sa)
        self.assertIn("if (GammaosScreenArrangement.trialTimeoutApplies(generation,", ldm)
        self.assertIn("final String refusal = GammaosScreenArrangement.keepRefusal(mGammaosMainTrial,", ldm)
        self.assertIn("if (GammaosScreenArrangement.swapBackNow(gammaosMainChangedLocked(),", ldm)
        # Every re-arrangement with a monitor in (a plug-in, entering dual screen mode) starts the
        # gap too, not only a swap.
        self.assertRegex(ldm, r'\+ ", mirroring: " \+ plan\.mirrored\);\n\s*if \(!monitors\.isEmpty\(\)\) \{\n'
                              r"(?:\s*//[^\n]*\n)+\s*mGammaosLastSwapMs = SystemClock\.uptimeMillis\(\);\n\s*\}\n"
                              r"\s*return true;")
        # The main screen is display 0's device; with the panel there only the monitor is second.
        self.assertIn("final boolean panelIs0 = device0 != null\n"
                      "                && !gammaosIsMonitor(device0.getDisplayDeviceInfoLocked());", ldm)
        self.assertIn("final boolean monitorSecond = panelIs0 && second != Display.INVALID_DISPLAY;", ldm)
        self.assertIn("if (GammaosScreenArrangement.swapSettled(gammaosSinceSwapMs())) {", ldm)
        # It publishes the main screen and the controller's display with the second screen.
        self.assertIn("SystemProperties.set(GammaosScreenArrangement.MAIN_NOW_PROP, main);", ldm)
        self.assertIn("SystemProperties.set(GammaosScreenArrangement.CONTROLLER_PROP,", ldm)
        for prop in ('MAIN_PROP = "persist.gammaos.display.main";', 'MAIN_NOW_PROP = "sys.gammaos.display.main_now";',
                     'CONTROLLER_FOCUS_PROP = "persist.gammaos.display.ctrl_focus";',
                     'CONTROLLER_PROP = "sys.gammaos.display.controller";'):
            self.assertIn(prop, sa)

    def test_the_display_service_follows_a_swap(self):
        dms = self.added(REL_DMS)
        # Each power controller follows its display's new device, only for a swap of the main
        # screen or a switch into or out of dual screen mode with the panel kept as main (docked and
        # mirror plug-ins as before).
        self.assertRegex(dms, r"final boolean gammaosMainSwap = mLogicalDisplayMapper\.gammaosSwappingLocked\(\);\n"
                              r"\s*if \(gammaosMainSwap\) \{\n\s*gammaosTellPowerControllerLocked\(display\);")
        ldm = self.added(REL_LDM)
        self.assertIn("final boolean panelMain = dual && mGammaosMainArranged;\n"
                      "        mGammaosMainLayout = panelMain || mGammaosPanelMain;\n", ldm)
        self.assertIn("return mGammaosSwapping || mGammaosMainLayout;", ldm)
        # Presentations are asked of WindowManager when a swap is tried, never counted (a count
        # missed a failed add and refused every swap).
        self.assertNotIn("mGammaosPresentations", self.left(REL_LDM))
        self.assertIn('final boolean presentation = "try".equals(verb) && gammaosPresentationShown();', dms)
        self.assertIn("return wm != null && wm.gammaosHasPresentationWindow();", dms)
        self.assertNotIn("gammaosPresentationLocked", self.left(REL_DMS))
        self.assertIn("public abstract boolean gammaosHasPresentationWindow();",
                      self.added(SERVER + "wm/WindowManagerInternal.java"))
        self.assertRegex(self.added(REL_WMS), r"public boolean gammaosHasPresentationWindow\(\) \{\n"
                                              r"\s*synchronized \(mGlobalLock\) \{\n"
                                              r"\s*return mRoot\.getWindow\(w -> w\.mAttrs\.type == TYPE_PRESENTATION\n"
                                              r"\s*\|\| w\.mAttrs\.type == TYPE_PRIVATE_PRESENTATION\) != null;")
        # The old external display modes are not cleared for the panel made main, the monitor in.
        self.assertIn("if (display.getDisplayInfoLocked().type == Display.TYPE_INTERNAL && !gammaosMainSwap) {", dms)
        # A game whose manifest doesn't say so would restart on the new screen: refused.
        self.assertIn("ai.category == android.content.pm.ApplicationInfo.CATEGORY_GAME", dms)
        self.assertIn('case "gammaos-main":\n                return gammaosMain();', self.added(REL_SHELL))
        # The monitor as the second screen is never held back for a connect dialog nor heat.
        self.assertIn("&& !logicalDisplay.isGammaosSecondaryPanelLocked();", self.added(REL_EDP))

    def test_window_manager_takes_either_screen_as_the_second(self):
        dc = self.added(REL_DC)
        self.assertIn("boolean isGammaosDualScreenSecondary() {", dc)
        self.assertIn("(mDisplayInfo.type == Display.TYPE_INTERNAL\n"
                      "                        || mDisplayInfo.type == Display.TYPE_EXTERNAL)", dc)
        for rel in (REL_RWC, REL_WMS, REL_DC):
            self.assertNotIn("isGammaosDualScreenPanel", self.left(rel), rel)
        # The monitor anywhere shows its own landscape mode at its own size; not a second panel the
        # composer calls external, on a device with two panels.
        self.assertIn("static boolean gammaosRotationLocked(@NonNull DisplayContent dc) {", self.added(REL_DWS))
        self.assertIn("&& gammaosExternalIsMonitor(info.deviceProductInfo != null));", self.added(REL_DWS))
        self.assertIn("return hasProductInfo || !twoPanels;", self.added(REL_DWS))
        self.assertIn("final boolean hasSizeOverride = !locked", self.added(REL_DWS))
        self.assertNotIn("hasSizeOverride = !monitor", self.left(REL_DWS))
        self.assertIn("final boolean ignoreOrientationRequest = gammaosRotationLocked(dc)", self.added(REL_DWS))
        self.assertIn("if (DisplayWindowSettings.gammaosRotationLocked(mDisplayContent)) {", self.added(REL_ROT))

    def test_the_devices_back_follows_controller_focus(self):
        # PhoneWindowManager holds a device's Back over an app and injects it on release: with the
        # display notifyKey gave the press, if that is the second screen.
        pwm = self.added(REL_PWM)
        self.assertIn("mNanoBackDisplayId = event.getDisplayId();", pwm)
        self.assertIn("private void nanoInjectBack(int displayId) {", pwm)
        self.assertIn("if (GammaosInputMode.current().isSecondScreen(displayId)) {\n"
                      "            down.setDisplayId(displayId);", pwm)
        self.assertIn("mHandler.post(() -> nanoInjectBack(backDisplay));", pwm)
        self.assertNotIn("this::nanoInjectBack", self.left(REL_PWM))

    def test_the_trial_prompt_counts_from_the_answer(self):
        # Keep This Main Screen? ends a second before system_server's trial, counted from when
        # system_server answered, not from when Nano took the answer.
        mm = self.added(NANO + "NanoMenuMonitorMode.cpp")
        self.assertIn("mMainDoneMs = (long)android::uptimeMillis();", mm)
        self.assertIn("const long end = doneMs + 1000L * std::min(std::max(secs - 1, 1), kTrialSecs);", mm)
        self.assertIn("if (mPs3DlgActive || end - (long)android::uptimeMillis() <= kGuardMs) {", mm)
        self.assertIn("mMainTrialEndMs = endMs;", mm)

    def test_surfaceflinger_paces_from_the_main_screen(self):
        sf = self.added(REL_SF)
        self.assertIn('base::GetProperty("sys.gammaos.display.main_now"s, ""s) == "panel";', sf)
        self.assertIn('if (base::GetProperty("persist.gammaos.display.mode"s, ""s) == "dual") '
                      'return !gammaPanelIsMain();', sf)
        self.assertRegex(sf, r"\} else if \(!activeIsInternal && gammaPanelIsMain\(\)\) \{\n"
                             r"(?:.*\n){2}\s*return id && d\.isPoweredOn\(\) && "
                             r"d\.getLayerStack\(\) == ui::DEFAULT_LAYER_STACK &&")

    def test_controller_focus_in_the_dispatcher(self):
        d = self.added(REL_DISPATCHER)
        # Controller Focus comes with the input mode WindowManager pushes (it reads
        # sys.gammaos.display.controller, RootWindowContainer.gammaosUpdateInputModeLocked); only the
        # second screen counts, and only in dual screen mode; HOME and APP_SWITCH stay on the main
        # screen (GammaosInputMode.h, its gtest in test_input_mode.py).
        self.assertNotIn('"sys.gammaos.display.controller"', self.left(REL_DISPATCHER))
        self.assertIn("SystemProperties.get(GammaosInputMode.CONTROLLER_PROP, \"\")", self.added(REL_RWC))
        self.assertIn("void gammaosSetControllerDisplayForTest(std::optional<int32_t> displayId) {", d)
        self.assertIn("void gammaosSetControllerDisplayForTest(std::optional<int32_t> displayId);",
                      self.added(REL_DISPATCHER_TEST))

    def test_nano_shows_the_rows_only_in_dual_screen_with_a_monitor(self):
        menu = self.added(NANO + "NanoMenuPS3Menu.cpp")
        self.assertIn("if (mainScreenRowsShown()) mainScreenRows(out, QA_MAIN_SCREEN);", menu)
        self.assertIn('{"Controller Focus", SettingSource::kProp, "persist.gammaos.display.ctrl_focus", "main",\n'
                      '     "main:Main Screen,top:Top Screen,bottom:Bottom Screen"},', menu)
        self.assertIn('externalDisplayMode() + "|" + monitorModeSig() + "|" + mainScreenSig() == mExtDisplaySig', menu)
        mon = self.added(NANO + "NanoMenuMonitorMode.cpp")
        self.assertIn("return nanoscreen::dualScreenRowsShown(externalDisplayMode(),\n"
                      '                                           property_get_int32("sys.gammaos.display.second", -1));',
                      mon)
        self.assertIn('runDisplayCmd("gammaos-main", args, &out);', mon)
        self.assertIn("mainScreenCall(MSC_TRY, nanoscreen::mainTryArgs(panel, game));", mon)
        # The game named: an emulator's, or an Android game (an app Android Games lists); a game
        # Nano can't name is refused in Nano, never sent unnamed.
        self.assertIn('if (property_get_bool("sys.gammaos.drastic_nano.session", false) || (romGame && !named)) {',
                      mon)
        self.assertIn("!androidGameFile(mOverlayPausedPkg, nullptr).empty();", mon)
        self.assertIn("const std::string game = romGame || appGame ? mOverlayPausedPkg : std::string();", mon)
        self.assertIn('mainScreenCall(MSC_KEEP, "keep")', mon)
        self.assertIn('mPs3DlgTitle = "Keep This Main Screen?";', mon)
        self.assertIn("if (mainScreenDlgGuard()) return true;", mon)
        # The Switch Screen chord works with either screen main.
        overlay = self.added(NANO + "NanoMenuOverlay.cpp")
        self.assertIn("    if (!mDualPanel && !mMonitorSecond) return;", overlay)
        self.assertIn("    if (mDualPanel || mMonitorSecond) screenSwapPoll();", overlay)

    def test_every_language_has_the_main_screen_strings(self):
        langs = [rel for rel in self.sections if rel.startswith(REL_I18N) and rel.endswith(".json")]
        self.assertEqual(len(langs), 21)
        for rel in langs:
            for key in DUAL2_STRINGS:
                k = re.escape(json_key(key))
                self.assertRegex(self.added(rel), r'(^|\n) %s: "[^"]+",?(\n|$)' % k, (rel, key))


def json_key(text):
    return json.dumps(text, ensure_ascii=False)


class Nano(Sections):
    def test_no_focus_pin_and_no_controller_screen(self):
        # Only the Control Center (the two-panel devices, NanoControlCenter.cpp) pins the controller.
        for name in ("NanoMenuOverlay.cpp", "NanoMenuInput.cpp"):
            self.assertNotIn("sys.gammaos.nano.focus.display", self.left(NANO + name), name)
        for name in ("NanoMenuOverlay.cpp", "NanoMenu.h", "NanoMenuInput.cpp", "NanoScreenChoice.h"):
            text = self.left(NANO + name)
            for gone in ("panelAppFocus", "panelAppInputGate", "panelPinAllowed", "mPanelAppFocused",
                         "panel_touch", "focusOnTouch", "ctrlMode("):
                self.assertNotIn(gone, text, (name, gone))
            # Only NanoScreenChoice.h names the old setting, for the clear at boot.
            if name != "NanoScreenChoice.h":
                self.assertNotIn("persist.gammaos.nano.ctrl_screen", text, name)
        menu = self.left(NANO + "NanoMenuPS3Menu.cpp")
        self.assertNotIn('"Controller Screen"', menu)
        self.assertNotIn("persist.gammaos.nano.ctrl_screen", menu)
        # The old setting is cleared when the home starts (once it is empty, a read only).
        self.assertIn('property_set(nanoscreen::kOldCtrlScreenProp, "");', self.added(NANO + "NanoMenu.cpp"))
        self.assertIn('kOldCtrlScreenProp = "persist.gammaos.nano.ctrl_screen";',
                      self.added(NANO + "NanoScreenChoice.h"))

    def test_the_switch_screen_chord_only_shows_a_notice(self):
        swap = function(self.left(NANO + "NanoMenuOverlay.cpp"), "void NanoMenu::screenSwap() {")
        self.assertIn('photoShowBanner(trDyn("Swap Screens comes later"));', swap)
        self.assertIn('"sys.gammaos.nano.focus.notice"', swap)
        # The screen that has the controller glows: display 0, or Controller Focus's over an app.
        self.assertIn("noticeValue(++mFocusNoticeCount, held)", swap)
        self.assertIn('held = std::max(0, (int)property_get_int32("sys.gammaos.display.controller", -1));', swap)

    def test_the_second_screens_app_stays_through_a_swap(self):
        # With the panel as the main screen the app is on the monitor, still Nano's: only leaving
        # Dual Screen or an unplug ends it, not the moments of a swap with neither screen second.
        tick = function(self.left(NANO + "NanoMenuOverlay.cpp"), "void NanoMenu::panelAppTick() {")
        self.assertIn("if (!sAdopted && (mDualPanel || mMonitorSecond)) {", tick)
        self.assertIn("if (!mDualPanel && !mMonitorSecond) {", tick)
        self.assertIn('leaving = strcmp(mode, "dual") != 0 || !nanodisplay::monitorConnected();', tick)
        self.assertIn("if (leaving || gone) {", tick)
        self.assertNotIn("if (!mDualPanel || gone) {", tick)
        # Back reaches it on the monitor too (the second screen's id, with no panel surface).
        back = function(self.left(NANO + "NanoMenuOverlay.cpp"), "void NanoMenu::panelAppBack() {")
        self.assertIn("    if (mPanelApp.empty()) return;\n", back)

    def test_second_screen_app_submenu(self):
        menu = self.added(NANO + "NanoMenuPS3Menu.cpp")
        sub = function(menu, "void NanoMenu::buildSecondScreenSubmenu(Ps3Level& out) {")
        for row in ('q("Move to Main Screen", QA_PANEL_APP_TO_MONITOR', 'q("Back",  QA_PANEL_APP_BACK',
                    'q("Close", QA_PANEL_APP_CLOSE'):
            self.assertIn(row, sub)
        self.assertIn('quickActionItem("Second Screen App", QA_PANEL_APP_MENU, 83)', menu)
        self.assertRegex(menu, r"case QA_PANEL_APP_BACK:\n\s*panelAppBack\(\);")
        # Back names the display InputDispatcher lets an injected Back keep.
        back = function(self.added(NANO + "NanoMenuOverlay.cpp"), "void NanoMenu::panelAppBack() {")
        self.assertIn(f'int disp = property_get_int32("{PROP}", -1);', back)
        self.assertIn("nanoscreen::backCommand(disp)", back)

    def test_every_language_has_the_new_strings_and_none_of_the_old(self):
        langs = [rel for rel in self.sections if rel.startswith(REL_I18N) and rel.endswith(".json")]
        self.assertEqual(len(langs), 21)
        for rel in langs:
            for key in NEW_STRINGS:
                self.assertRegex(self.added(rel), r'(^|\n) "%s": "[^"]+",?(\n|$)' % re.escape(key),
                                 (rel, key))
            for key in OLD_STRINGS:
                self.assertNotIn(f'\n "{key}": ', "\n" + self.left(rel), (rel, key))


class MoveApp(Sections):
    """Move to Other Screen (dual_screen_43_plan.md 6.1-6.5): a task move, not a restart."""

    def test_rules_and_a_model_of_the_two_screens(self):
        """GammaosTaskMove's rules, and a model of two screens' task stacks moved as GammaosTaskMover
        moves them: the app keeps its task, the swap partner comes back (or stays, reported), the home
        never moves nor swaps, a game stays on the main screen with the controller and may come to
        it, and a game kept under Nano's home is not covered."""
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts")
        patch = util.slurp(PATCH, text=True)
        work = tempfile.mkdtemp(prefix="thimsy-taskmove-")
        try:
            srcs = []
            for rel in (REL_INPUT_MODE, REL_MOVE):
                text = arrangement.new_file(patch, rel)
                self.assertIsNotNone(text, f"the patch doesn't create {rel}")
                srcs.append(os.path.join(work, os.path.basename(rel)))
                with open(srcs[-1], "w", encoding="utf-8") as f:
                    f.write(text)
            classes = os.path.join(work, "classes")
            os.makedirs(classes)
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", classes] + srcs + [MOVE_FIXTURE],
                                   timeout=300))
            proc = self.assertOk(util.run([java, "-cp", classes, "com.android.server.wm.TaskMoveCheck"]))
            self.assertRegex(proc.stdout, r"(?m)^(\d+) checks, 0 failed$")
            self.assertGreaterEqual(int(re.search(r"(?m)^(\d+) checks", proc.stdout).group(1)), 116)
            self.assertNotIn("FAIL", proc.stdout)
        finally:
            util.rmtree(work)

    def test_the_rules_have_no_android_dependency(self):
        # Pure, so the host runs them; the mover has the framework's types.
        move = arrangement.new_file(util.slurp(PATCH, text=True), REL_MOVE)
        self.assertEqual(re.findall(r"(?m)^import (?!java\.)", move), [])
        self.assertIn('public static final String COMMAND = "gammaos-move-task";', move)

    def test_the_shell_command_takes_the_lock_and_only_trusted_callers(self):
        sc = self.added(REL_WMSC)
        self.assertIn("case GammaosTaskMove.COMMAND:\n                    return runGammaosMoveTask(pw);", sc)
        self.assertIn("if (uid != Process.ROOT_UID && uid != Process.SYSTEM_UID && uid != Process.SHELL_UID) {", sc)
        self.assertRegex(sc, r"synchronized \(mInternal\.mGlobalLock\) \{\n\s*reply = GammaosTaskMover\.moveLocked\(mInternal, req\);")
        self.assertIn("return GammaosTaskMove.exitCode(reply);", sc)

    def test_the_mover_checks_first_and_never_throws(self):
        mover = arrangement.new_file(util.slurp(PATCH, text=True), REL_MOVER)
        body = mover[mover.index("static String moveLocked("):]
        # Everything is checked before the first reparent: Task.reparent only logs a refusal.
        first_move = body.index("moveRootTaskToTaskDisplayArea(task.mTaskId, toTda, true /* onTop */);")
        for check in ("GammaosTaskMove.displayRefusal(mode, req.from, req.to)", "GammaosTaskMove.refusal(",
                      "hasPresentation(toDc)", "if (why != null) return refuse(req, why);"):
            self.assertLess(body.index(check), first_move, check)
        for fact in ("task.isActivityTypeStandardOrUndefined()", "task.inPinnedWindowingMode()",
                     "task.canBeLaunchedOnDisplay(toDisplayId)", "r.thimsyIsGame()"):
            self.assertIn(fact, mover)
        self.assertIn("if (task.getDisplayArea() != toTda) {", body)
        self.assertIn("} catch (RuntimeException e) {", body)
        # What really happened is reported: a task that moved before something threw counts as moved
        # (its check follows the reparent's own catch), and a partner that stayed is "unswapped".
        self.assertLess(body.index("Slog.w(TAG, \"moving \" + task + \" threw\", e);"),
                        body.index("if (task.getDisplayArea() != toTda) {"))
        self.assertIn("swapped = partner.getDisplayArea() == fromTda;", body)
        self.assertIn("return GammaosTaskMove.reply(null, partner != null ? req.swapPkg : null, swapped);", body)
        # Direction: a game may come to the main screen; one kept under Nano's home is not covered.
        self.assertIn("final boolean gameCovered = toMain && !req.overHome && top != null && top != partner", body)
        # The focus pass keeps the main screen the top focused display (GammaosInputMode).
        self.assertIn("wms.updateFocusedWindowLocked(UPDATE_FOCUS_NORMAL, true /* updateInputWindows */);", body)
        for rel in (REL_MOVE, REL_MOVER, REL_WMSC):
            self.assertNotIn("ProtoLog.", self.added(rel), rel)

    def test_nano_moves_the_task_and_follows_it(self):
        overlay = self.left(NANO + "NanoMenuOverlay.cpp")
        req = function(overlay, "bool NanoMenu::moveAppRequest(bool toMain, bool swap) {")
        self.assertIn("if (!mOverlayMode || !(mDualPanel || mMonitorSecond)) return false;", req)
        self.assertIn('property_get_int32("sys.gammaos.display.second", -1)', req)
        self.assertIn('showXmbMessage(trDyn("Games stay on the main screen"));', req)
        self.assertIn("nanomove::command(toMain ? second : 0, toMain ? 0 : second, pkg, partner,\n"
                      "                                              toMain && !appBehind);", req)
        # The game Nano holds runs for the move: nano-144 thaws its suspend; the fork's linux-next lets
        # GamePause's hold run (W34-1), and takes it again on a refusal (overlayGameHoldAgain).
        self.assertTrue("overlayEnsureAppRunning(1500);" in req or "overlayLetGameRun(1500);" in req, req)
        # Refused during a Keep This Main Screen? or Keep This Resolution? trial (plan 6.5).
        self.assertIn("if (mMoveActive || mMainTrialOpen || mMonTrialOpen || (second <= 0 && !partner.empty())) {", req)
        self.assertIn('showXmbMessage(trDyn(nanomove::refusalMessage("busy")));', req)
        # Nano's records at the request, to tell at the answer whether they changed.
        self.assertIn("mMoveMainApp = mainApp;", req)
        self.assertIn("mMoveSecondApp = mPanelApp;", req)
        tick = function(overlay, "void NanoMenu::moveAppTick() {")
        self.assertIn("const bool stale = mainNow != mMoveMainApp || mPanelApp != mMoveSecondApp;", tick)
        # The restart only when it closes nothing a swap was to keep; else Nano says why.
        self.assertIn("if (!stale && nanomove::restartInstead(r.reason, mMoveToMain, partnerAsked) &&\n"
                      "            (mMoveToMain ? panelAppToMonitorRestart() : monitorAppToPanelRestart()))", tick)
        self.assertIn("showXmbMessage(trDyn(nanomove::refusalMessage(r.reason, partnerAsked)));", tick)
        self.assertIn("nanomove::handOver(mMoveToMain, pkg, r, mPanelApp, stale);", tick)
        self.assertIn("overlayQuitToHome(true);", tick)
        # The app handed over on the main screen is not the last game: its launch record is cleared
        # before the hand-over, as overlayLaunchPackage does for an app.
        hand = tick.index("overlayLaunchCommand(h.mainApp, nanomove::kNoStart);")
        # The fork's linux branch writes them through its launch seam (commitLaunch, G7-launch): the
        # same two writes in the same order.
        seam = 'commitLaunch(LaunchTuple().romPath("").core(""));'
        if seam in tick:
            self.assertLess(tick.index(seam), hand)
        else:
            self.assertLess(tick.index('setLaunchRomPath("");'), hand)
            self.assertLess(tick.index('property_set("sys.gammaos.nano.launch_core", "");'), hand)
        # A hand-over that would wait (a BIOS install, emulator files) is not asked for: the usual
        # way says why, or, for a swap, the busy toast.
        self.assertIn("if (!toFront.empty() && (biosWorkerBusy() || overlayLaunchWaits(toFront, false))) {", req)
        # The answer is looked at only while a move runs: no added per-frame work otherwise.
        ptick = function(overlay, "void NanoMenu::panelAppTick() {")
        self.assertTrue(ptick.startswith("void NanoMenu::panelAppTick() {\n    if (mMoveActive) moveAppTick();\n"))
        # The other routes (Applications, Open on ...) try the task move first, then the restart path.
        self.assertIn("void NanoMenu::panelAppToMonitor() {\n    if (moveAppRequest(true, false)) return;", overlay)
        self.assertIn("bool NanoMenu::monitorAppToPanel() {\n    if (moveAppRequest(false, false)) return true;", overlay)

    def test_quick_menu_rows(self):
        menu = self.left(NANO + "NanoMenuPS3Menu.cpp")
        items = function(menu, "void NanoMenu::buildQuickMenuItems(std::vector<Ps3Item>& out) {")
        self.assertIn('out.push_back(quickActionItem("Move to Other Screen", QA_APP_TO_PANEL, 83));', items)
        self.assertIn("if ((mDualPanel || mMonitorSecond) &&" + chr(10) + "        nanomove::otherScreenRowShown(true, quickAppBehind(),", items)
        self.assertNotIn("Move Current App to Built-in Screen", menu)
        sub = function(menu, "void NanoMenu::buildSecondScreenSubmenu(Ps3Level& out) {")
        self.assertIn("nanomove::toMainRowShown(quickAppBehind()", sub)
        self.assertIn("nanomove::toMainRowShown(quickAppBehind(), nanolaunch::isValidPackageName(mOverlayPausedPkg)))", sub)
        # Over a game the rows are offered and refused with a notice (plan 4.3): no game check here.
        self.assertNotIn("mainScreenGame()", items)
        self.assertNotIn("mainScreenGame()", sub)
        # Neither path possible: Nano says so instead of doing nothing.
        self.assertIn("if (!moveAppRequest(true, true) && !panelAppToMonitorRestart())   // the two swap (D4)\n"
                      "                        showXmbMessage(trDyn(\"This app can't change screens\"));", menu)
        self.assertIn("if (!moveAppRequest(false, true) && !monitorAppToPanelRestart())\n"
                      "                        showXmbMessage(trDyn(\"This app can't change screens\"));", menu)

    def test_no_chord_for_it(self):
        # Anbernic + left is the Disc Swap Button (owner, 2026-12-06): Move App has no chord.
        self.assertNotIn("persist.gammaos.hotkeys.moveapp", self.left(REL_PWM))
        self.assertNotIn("Move App Button", util.slurp(os.path.join(util.ROOT, "HOTKEYS.md"), text=True))

    def test_every_language_has_the_move_strings(self):
        langs = [rel for rel in self.sections if rel.startswith(REL_I18N) and rel.endswith(".json")]
        self.assertEqual(len(langs), 21)
        for rel in langs:
            added = self.added(rel)
            for key in MOVE_STRINGS:
                m = re.search(r'(?:^|\n) "%s": ("[^"]+"),?(?:\n|$)' % re.escape(key), added)
                self.assertIsNotNone(m, (rel, key))
                self.assertNotEqual(json.loads(m.group(1)), key, (rel, key))


class Idc(util.TestCase):
    def test_the_built_in_pads_keys_carry_no_display(self):
        lines = [l.strip() for l in util.slurp(IDC, text=True).split("\n")]
        self.assertEqual([l for l in lines if l and not l.startswith("#")], ["keyboard.orientationAware = 0"])
