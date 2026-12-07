"""The input mode, REGULAR or DUAL_SCREEN, and the controller's owner (owner request, 2026-12-06).

In Dual Screen the controller belongs to the main screen's game, held there indefinitely, and no
event handler asks for it: a touch on the second screen focuses the touched window on its own
screen only, an app starting there or a key naming it moves nothing, and the controller's keys and
sticks go to the main screen whatever display is top focused. Regular mode (the panel alone,
Mirror, Docked, the monitor alone) is stock Android.

One source of truth: WindowManager decides the mode in each focus pass
(RootWindowContainer.gammaosUpdateInputModeLocked, GammaosInputMode.java), Java asks
GammaosInputMode.current(), and InputDispatcher gets the same mode pushed through
InputManagerService.setGammaosInputMode (dispatcher/GammaosInputMode.h) before the pass's top
focused display. The decisions run on the host: the Java class with a model of Android's focus
paths (tests/fixtures/input_mode/InputModeCheck.java) and the header's gtest with g++. The rest
reads the sections of patches/thimsy/0001-thimsy.patch.
"""
import os
import re
import shutil
import tempfile

from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_screen_arrangement as arrangement

SERVER = dual.SERVER
IF = dual.IF
REL_MODE_JAVA = SERVER + "wm/GammaosInputMode.java"
REL_MODE_H = IF + "dispatcher/GammaosInputMode.h"
REL_MODE_TEST = IF + "tests/GammaosInputMode_test.cpp"
REL_IF_TESTS_BP = IF + "tests/Android.bp"
REL_DISPATCHER_H = IF + "dispatcher/InputDispatcher.h"
REL_INTERFACE = IF + "dispatcher/include/InputDispatcherInterface.h"
REL_IMS = SERVER + "input/InputManagerService.java"
REL_NIMS = SERVER + "input/NativeInputManagerService.java"
REL_JNI = "frameworks/base/services/core/jni/com_android_server_input_InputManagerService.cpp"
REL_WMI = SERVER + "wm/WindowManagerInternal.java"
REL_PROTOLOG_JSON = "frameworks/base/data/etc/services.core.protolog.json"
FIXTURE = os.path.join(util.TESTS, "fixtures", "input_mode", "InputModeCheck.java")
GTEST = os.path.join(util.TESTS, "fixtures", "nano_gtest")
GTEST_NAMES = (
    "RegularUntilWindowManagerSaysDual", "DualNeedsASecondScreenApartFromTheMain",
    "ControllerFocusNamesOnlyTheSecondScreen", "PackedWordRoundTrips",
    "TheControllerIsDeviceKeysAndNonPointerMotion", "TheMainScreenOwnsTheController",
    "ControllerFocusHoldsItOnlyOverAnAppWithAnAppThere",
    "NoDisplayMeansTheMainScreenInDualWhateverIsTopFocused", "ATapIsComparedOnItsOwnScreenInDual",
    "ATouchOnTheOtherScreenNeverPrunesTheControllersQueue", "AKeyWaitsForItsOwnScreenOnlyInDual",
    "AnInjectedKeyForADisplayKeepsItInDual", "ATopFocusChangeNeverCancelsTheMainScreensKeysInDual",
)
# inputflinger_tests cases for the later AOSP build.
DISPATCHER_TESTS = (
    "InputMode_KeyStaysOnTheMainScreenWhenTheSecondIsTop",
    "InputModeRegular_KeyFollowsTheTopFocusedDisplay", "InputMode_StickAndBackStayOnTheMainScreen",
    "InputMode_TopFocusChangeKeepsTheGamesHeldKey", "InputModeRegular_TopFocusChangeCancelsTheHeldKey",
    "InputMode_PushedModeIsTheGate",
)


def java_tools():
    """(javac, java): the PATH's, JAVA_HOME's, or the AOSP tree's prebuilt JDK (util.AOSP, or
    /aosp/gammaos in the thimsy-aosp distro), so the check runs where no JDK is installed."""
    dirs = []
    if shutil.which("javac") and shutil.which("java"):
        return shutil.which("javac"), shutil.which("java")
    if os.environ.get("JAVA_HOME"):
        dirs.append(os.path.join(os.environ["JAVA_HOME"], "bin"))
    for top in (util.AOSP, "/aosp/gammaos"):
        for jdk in ("jdk17", "jdk21"):
            dirs.append(os.path.join(top, "prebuilts", "jdk", jdk, "linux-x86", "bin"))
    for d in dirs:
        javac, java = os.path.join(d, "javac"), os.path.join(d, "java")
        if os.path.isfile(javac) and os.path.isfile(java):
            return javac, java
    return None, None


class Sections(dual.Sections):
    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.patch = util.slurp(dual.PATCH, text=True)

    def new(self, rel):
        text = arrangement.new_file(self.patch, rel)
        self.assertIsNotNone(text, f"the patch doesn't create {rel}")
        return text


class Decisions(Sections):
    def test_java_mode_and_focus_model(self):
        """GammaosInputMode's decisions, and a model of Android's focus paths asking them: in dual
        screen mode taps, app starts and keys naming the second screen leave the controller with
        the game; regular mode follows the last touch (stock)."""
        javac, java = java_tools()
        if not (javac and java):
            self.skipTest("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts")
        work = tempfile.mkdtemp(prefix="thimsy-inputmode-")
        try:
            src = os.path.join(work, "GammaosInputMode.java")
            with open(src, "w", encoding="utf-8") as f:
                f.write(self.new(REL_MODE_JAVA))
            classes = os.path.join(work, "classes")
            os.makedirs(classes)
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", classes, src, FIXTURE],
                                   timeout=300))
            proc = self.assertOk(util.run([java, "-cp", classes, "com.android.server.wm.InputModeCheck"]))
            self.assertRegex(proc.stdout, r"(?m)^(\d+) checks, 0 failed$")
            self.assertGreaterEqual(int(re.search(r"(?m)^(\d+) checks", proc.stdout).group(1)), 81)
            self.assertNotIn("FAIL", proc.stdout)
        finally:
            util.rmtree(work)

    def test_dispatcher_decisions_gtest(self):
        """GammaosInputMode.h built with g++ as Soong builds inputflinger (-Wall -Wextra -Werror)."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        work = tempfile.mkdtemp(prefix="thimsy-inputmode-")
        try:
            for rel, text in (("dispatcher/GammaosInputMode.h", self.new(REL_MODE_H)),
                              ("tests/GammaosInputMode_test.cpp", self.new(REL_MODE_TEST))):
                os.makedirs(os.path.join(work, os.path.dirname(rel)), exist_ok=True)
                with open(os.path.join(work, rel), "w", encoding="utf-8") as f:
                    f.write(text)
            exe = os.path.join(work, "t")
            self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wshadow", "-I", GTEST,
                                    "-I", work, os.path.join(work, "tests/GammaosInputMode_test.cpp"), "-o", exe],
                                   timeout=300))
            proc = self.assertOk(util.run([exe]))
            self.assertRegex(proc.stdout, r"\n\d+ tests, 0 failed\n$")
            for name in GTEST_NAMES:
                self.assertIn(f"GammaosInputMode.{name}", proc.stdout)
        finally:
            util.rmtree(work)
        self.assertIn('"GammaosInputMode_test.cpp",', self.added(REL_IF_TESTS_BP))


class OneSourceOfTruth(Sections):
    def test_java_and_native_agree(self):
        java = self.new(REL_MODE_JAVA)
        h = self.new(REL_MODE_H)
        self.assertIn("public static final int REGULAR = 0;", java)
        self.assertIn("public static final int DUAL_SCREEN = 1;", java)
        self.assertIn("enum class InputMode : int32_t { kRegular = 0, kDualScreen = 1 };", h)
        self.assertIn("public static final int NO_DISPLAY = -1;", java)
        self.assertIn("constexpr int32_t kNoDisplay = -1;", h)
        # Controller Focus is read where the arrangement writes it.
        sa = self.added(dual.REL_SA)
        prop = re.search(r'CONTROLLER_PROP = "([^"]+)";', sa).group(1)
        self.assertIn(f'public static final String CONTROLLER_PROP = "{prop}";', java)
        # The dispatcher checks the header's values against Android's.
        d = self.added(dual.REL_DISPATCHER)
        for line in ("static_assert(gammaos::kNoDisplay == ADISPLAY_ID_NONE);",
                     "static_assert(gammaos::kMainDisplay == ADISPLAY_ID_DEFAULT);",
                     "static_assert(gammaos::kKeyHome == AKEYCODE_HOME && gammaos::kKeyAppSwitch == AKEYCODE_APP_SWITCH);"):
            self.assertIn(line, d)

    def test_window_manager_decides_and_pushes_it_before_the_top_focus(self):
        rwc = self.left(dual.REL_RWC)
        # Decided before the pass chooses its top focused display (pushed at the pass's end).
        self.assertLess(rwc.index("final GammaosInputMode inputMode = gammaosUpdateInputModeLocked(gammaosSecond);"),
                        rwc.index("int forcedFocusDisplayId = INVALID_DISPLAY;"))
        self.assertIn("if (GammaosInputMode.publish(mode)) {", rwc)
        self.assertRegex(rwc, r"mWmService\.mInputManager\.setGammaosInputMode\(mode\.mode, mode\.mainDisplayId,\n"
                              r"\s*mode\.secondDisplayId, mode\.controllerFocusDisplayId\);")
        # Between passes too: a display added or removed, its dual screen flags, Controller Focus.
        self.assertEqual(rwc.count("            gammaosUpdateInputModeLocked();\n"), 2)
        self.assertIn("mRootWindowContainer.gammaosUpdateInputModeLocked();", self.added(dual.REL_DC))
        self.assertRegex(self.added(dual.REL_WMS), r"synchronized \(mGlobalLock\) \{\n"
                                                   r"\s*mRoot\.gammaosUpdateInputModeLocked\(\);")

    def test_the_push_reaches_the_dispatcher(self):
        self.assertIn("mNative.setGammaosInputMode(mode, mainDisplayId, secondDisplayId, controllerFocusDisplayId);",
                      self.added(REL_IMS))
        nims = self.added(REL_NIMS)
        self.assertIn("void setGammaosInputMode(int mode, int mainDisplayId, int secondDisplayId,", nims)
        self.assertIn("public native void setGammaosInputMode(int mode, int mainDisplayId, int secondDisplayId,",
                      nims)
        jni = self.added(REL_JNI)
        self.assertIn('{"setGammaosInputMode", "(IIII)V", (void*)nativeSetGammaosInputMode},', jni)
        self.assertIn("im->getInputManager()->getDispatcher().setGammaosInputMode(mode, mainDisplayId,", jni)
        self.assertIn("virtual void setGammaosInputMode(int32_t mode, int32_t mainDisplayId, int32_t secondDisplayId,",
                      self.added(REL_INTERFACE))
        self.assertIn("int32_t controllerFocusDisplayId) override;", self.added(REL_DISPATCHER_H))
        d = self.left(dual.REL_DISPATCHER)
        self.assertIn("sGammaosInputMode.exchange(gammaos::packInputMode(s), std::memory_order_acq_rel);", d)
        # The dispatcher reads no property of its own for the mode or Controller Focus.
        for prop in ('"sys.gammaos.display.second"', '"sys.gammaos.display.controller"'):
            self.assertNotIn(prop, d)
        self.assertEqual(d.count("gammaos::InputModeState gammaosInputMode() {"), 1)


class EveryPathAsks(Sections):
    def test_the_controller_never_follows_the_top_focus_in_dual(self):
        d = self.left(dual.REL_DISPATCHER)
        self.assertIn("return gammaos::eventTargetDisplay(mode, displayId, mFocusedDisplayId);", d)
        self.assertNotIn("return displayId == ADISPLAY_ID_NONE ? mFocusedDisplayId : displayId;", d)
        # A top focus change never cancels the main screen's held keys there.
        self.assertRegex(d, r"if \(oldFocusedWindowToken != nullptr &&\n"
                            r"\s*gammaos::topFocusChangeCancelsKeys\(gammaosInputMode\(\), mFocusedDisplayId\)\) \{")
        # A tap is compared with the focused window of its own screen.
        self.assertRegex(d, r"const int32_t focusDisplay = gammaos::tapFocusDisplay\(mode, mFocusedDisplayId, "
                            r"touchedDisplay\);\n\s*sp<IBinder> focusedToken = "
                            r"mFocusResolver\.getFocusedWindowToken\(focusDisplay\);")

    def test_window_manager_handlers_never_request_the_controller(self):
        wms = self.left(dual.REL_WMS)
        move = wms[wms.index("if (!GammaosInputMode.current().mayTakeTopFocus(displayId)) {"):]
        self.assertLess(move.index("return;"), move.index("if (!displayContent.canStealTopFocus()) {"))
        tap = wms[wms.index("final boolean focusedApp = w.mActivityRecord == null"):]
        tap = tap[:tap.index("                default:\n                    break;\n            }")]
        self.assertIn("? GammaosInputMode.current().tapAction(dc.getDisplayId(), focusedApp)", tap)
        self.assertRegex(tap, r"case GammaosInputMode\.TAP_FOCUS_TASK:\n"
                              r"(?:\s*//[^\n]*\n)?\s*mAtmService\.mTaskSupervisor\.mUserLeaving = true;\n"
                              r"\s*handleTaskFocusChange\(task, w\.mActivityRecord\);\n"
                              r"\s*mAtmService\.mTaskSupervisor\.mUserLeaving = false;\n\s*return;")
        # The second screen's handlers return before the stock path's display move and its
        # tap-outside on the main screen's focused window; anything else falls through to it.
        self.assertEqual(tap.count("return;"), 2)
        self.assertIn(": GammaosInputMode.TAP_STOCK;", tap)
        # Display 0 keeps its own focus beside the second screen.
        self.assertIn("|| (isDefaultDisplay && GammaosInputMode.current().isDualScreen());",
                      self.added(dual.REL_DC))
        self.assertNotIn("gammaosHasDualScreenSecondary", self.left(dual.REL_RWC))

    def test_the_policy_acts_on_the_main_screen(self):
        pwm = self.added(dual.REL_PWM)
        self.assertRegex(pwm, r"return GammaosInputMode\.current\(\)\.keyDisplay\(event\.getDisplayId\(\),\n"
                              r"\s*mWindowManagerInternal\.getTopFocusedDisplayId\(\), event\.getKeyCode\(\)\);")
        self.assertIn("if (GammaosInputMode.current().isDualScreen()) return getKeyEventDisplayId(event);", pwm)
        self.assertIn("return GammaosInputMode.current().isDualScreen();", pwm)
        self.assertIn("import com.android.server.wm.GammaosInputMode;", pwm)

    def test_a_key_naming_the_second_screen_never_asks_for_the_top(self):
        """PhoneWindowManager's 'a key targets a non-focused display' handler asks the mode before
        moveDisplayToTopIfAllowed, whose input sync would block the reader thread per key."""
        pwm = self.left(dual.REL_PWM)
        self.assertRegex(pwm, r"&& displayId != mTopFocusedDisplayId\n"
                              r"\s*&& GammaosInputMode\.current\(\)\.mayTakeTopFocus\(displayId\)\) \{\n"
                              r"\s*// An event is targeting a non-focused display\. Move the display to top")
        self.assertEqual(util.slurp(dual.PATCH, text=True).count(
            "+                && GammaosInputMode.current().mayTakeTopFocus(displayId)) {"), 1)

    def test_a_tap_elsewhere_never_takes_the_owners_focus(self):
        wms = self.left(dual.REL_WMS)
        self.assertRegex(wms, r"if \(mFocusedInputTarget != t && mFocusedInputTarget != null\n"
                              r"\s*&& GammaosInputMode\.current\(\)\.tapTakesFocusFrom\(t\.getDisplayId\(\),\n"
                              r"\s*mFocusedInputTarget\.getDisplayId\(\)\)\) \{\n"
                              r"\s*mFocusedInputTarget\.handleTapOutsideFocusOutsideSelf\(\);")

    def test_dispatcher_tests_for_the_aosp_build(self):
        t = self.added(dual.REL_DISPATCHER_TEST)
        for name in DISPATCHER_TESTS:
            self.assertIn(f"TEST_F(InputDispatcherThimsyDualScreenTest, {name}) {{", t)
        # The pushed mode outlives each dispatcher, so every case ends in regular mode.
        self.assertIn("mDispatcher->setGammaosInputMode(/*mode=*/0, ADISPLAY_ID_DEFAULT, ADISPLAY_ID_NONE,", t)


class SecondScreen(Sections):
    """WindowManager's second screen is the one DisplayManager names (review: on a two-panel
    device z-order picked another panel than the monitor Controller Focus and Nano name)."""

    def test_window_manager_takes_display_managers_pick(self):
        java = self.new(REL_MODE_JAVA)
        ldm = self.added(dual.REL_LDM)
        prop = re.search(r'static final String GAMMAOS_SECOND_PROP = "([^"]+)";', ldm).group(1)
        self.assertIn(f'public static final String SECOND_PROP = "{prop}";', java)
        rwc = self.left(dual.REL_RWC)
        self.assertRegex(rwc, r"final DisplayContent named = getDisplayContent\(GammaosInputMode\.secondScreen\(\n"
                              r"\s*SystemProperties\.get\(GammaosInputMode\.SECOND_PROP, \"\"\)\)\);\n"
                              r"\s*return named != null && named\.isGammaosDualScreenSecondary\(\) \? named : flagged;")
        # Both the focus pass and the update between passes go through it.
        self.assertIn("final DisplayContent gammaosSecond = gammaosSecondScreenLocked(gammaosFlagged);", rwc)
        self.assertIn("return gammaosUpdateInputModeLocked(gammaosSecondScreenLocked(dc));", rwc)

    def test_display_manager_tells_window_manager_at_once(self):
        """Controller Focus and the second screen reach the dispatcher when LogicalDisplayMapper
        publishes them, off the display lock; the WindowManager poll is only a fallback."""
        ldm = self.added(dual.REL_LDM)
        self.assertIn("mHandler.post(LogicalDisplayMapper::gammaosTellWindowManager);", ldm)
        self.assertIn("if (wm != null) wm.gammaosUpdateInputMode();", ldm)
        self.assertEqual(ldm.count("tellWindowManager = true;"), 2)
        self.assertIn("public abstract void gammaosUpdateInputMode();", self.added(REL_WMI))
        self.assertRegex(self.added(dual.REL_WMS), r"public void gammaosUpdateInputMode\(\) \{\n"
                                                   r"\s*synchronized \(mGlobalLock\) \{\n"
                                                   r"\s*mRoot\.gammaosUpdateInputModeLocked\(\);")


class ProtoLogConfig(util.TestCase):
    def test_new_protolog_messages_come_with_the_viewer_config(self):
        """services/core's checked-protolog.json genrule fails the build on a ProtoLog message the
        checked-in services.core.protolog.json lacks: a patch adding one must update it."""
        patch = util.slurp(dual.PATCH, text=True)
        added = [l for l in patch.splitlines()
                 if l.startswith("+") and not l.startswith("+++") and re.search(r"\bProtoLog\.[vdiwe]\(", l)]
        if added:
            self.assertIn(f"diff --git a/{REL_PROTOLOG_JSON} b/{REL_PROTOLOG_JSON}", patch,
                          "the patch adds ProtoLog calls but not their services.core.protolog.json entries:\n"
                          + "\n".join(added))


class Docs(util.TestCase):
    def test_docs_name_the_input_mode(self):
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        hotkeys = util.slurp(os.path.join(util.ROOT, "HOTKEYS.md"), text=True)
        decisions = util.slurp(os.path.join(util.ROOT, "OWNER_DECISIONS_45.md"), text=True)
        self.assertIn("holds the controller", readme)
        self.assertIn("GammaosInputMode", hotkeys)
        self.assertIn("inputmode", decisions)
