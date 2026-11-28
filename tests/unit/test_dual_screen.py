"""Dual screen mode keeps the controller on the main screen, display 0 (dual_screen_43_plan.md phase
1). LogicalDisplayMapper names the second screen in sys.gammaos.display.second; while it names one,
WindowManager keeps display 0 the top focused display, InputDispatcher sends the controller's keys
and sticks there, a key waits only for its own display, a touch on the second screen neither prunes
the main screen's queue nor runs the focus path, and the gamepad bridge and PhoneWindowManager take
the main screen's app as the foreground app. Nano has no Controller Screen and no focus pin; its
Quick Menu has a Second Screen App submenu. The built-in pad's keys carry no display (an idc).
Reads the sections of patches/thimsy/0001-thimsy.patch: these files are all in the GammaOS base.
"""
import os
import re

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
)
# Quick Menu > Second Screen App's rows, and the strings the old controller hand-over had.
NEW_STRINGS = ("Second Screen App", "Move to Main Screen")
OLD_STRINGS = ("Controller Screen", "Last Touched", "Use Built-in Screen App",
               "Close Built-in Screen App", "Move Built-in Screen App to Monitor")
# The dual screen gate, as the dispatcher tests it.
GATE = r"gammaosSecondDisplay\(\) != ADISPLAY_ID_NONE"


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
    def test_everyone_reads_the_property_the_mapper_writes(self):
        ldm = self.added(REL_LDM)
        self.assertIn(f'static final String GAMMAOS_SECOND_PROP = "{PROP}";', ldm)
        self.assertIn("SystemProperties.set(GAMMAOS_SECOND_PROP, Integer.toString(second));", ldm)
        # Only an enabled panel that dual screen mode arranged beside the monitor is the second screen.
        self.assertIn("display.isEnabledLocked() && display.isGammaosSecondaryPanelLocked()", ldm)
        # Each pass over the logical displays publishes it, so a plug, an unplug or a mode switch does.
        self.assertRegex(self.left(REL_LDM), r"updateLogicalDisplaysLocked\(diff, /\* isSecondLoop= \*/ "
                                             r"false\);\n\s*gammaosPublishSecondLocked\(\);")
        self.assertIn(f'"{PROP}"', self.added(REL_DISPATCHER))
        self.assertIn(f'SystemProperties.getInt("{PROP}", -1) >= 0', self.added(REL_PWM))
        self.assertIn(f'SECOND_PROP = "{PROP}";', self.added(REL_BRIDGE))

    def test_display_0_keeps_the_top_focus(self):
        rwc = self.added(REL_RWC)
        self.assertIn("if (forceDefaultFocus || dualScreen) {", rwc)
        self.assertIn("dualScreen = true;", rwc)
        # Nano's pin is read only outside dual screen mode (the Control Center's two panels).
        self.assertNotIn("if (forceDefaultFocus) {", self.left(REL_RWC))

    def test_the_controller_never_names_a_display(self):
        d = self.added(REL_DISPATCHER)
        cleared = r"\s*mainArgs\.displayId = ADISPLAY_ID_NONE;\n"
        self.assertRegex(d, r"if \(args\.displayId != ADISPLAY_ID_NONE && "
                            r"!\(args\.policyFlags & POLICY_FLAG_INJECTED\) &&\n\s*" + GATE + r"\) \{\n"
                            r"\s*NotifyKeyArgs mainArgs\(args\);\n" + cleared + r"\s*notifyKey\(mainArgs\);")
        self.assertRegex(d, r"!isFromSource\(args\.source, AINPUT_SOURCE_CLASS_POINTER\) &&\n\s*" + GATE
                         + r"\) \{\n\s*NotifyMotionArgs mainArgs\(args\);\n" + cleared
                         + r"\s*notifyMotion\(mainArgs\);")
        # A touch on the second screen no longer moves the controller there (Last Touched).
        self.assertNotIn("panel_touch", self.left(REL_DISPATCHER))

    def test_injected_back_keeps_its_display(self):
        d = self.added(REL_DISPATCHER)
        self.assertIn("if (isNavigationKey(keyEntry.keyCode) && !injectedForDisplay) {", d)
        self.assertRegex(d, r"const bool injectedForDisplay = "
                            r"\(keyEntry\.policyFlags & POLICY_FLAG_INJECTED\) &&\n"
                            r"\s*keyEntry\.displayId != ADISPLAY_ID_NONE &&\n\s*" + GATE + ";")

    def test_waits_and_prunes_are_per_display(self):
        d = self.added(REL_DISPATCHER)
        self.assertIn("connectionDisplay == ADISPLAY_ID_NONE || connectionDisplay == displayId", d)
        self.assertRegex(d, r"if \(otherDisplaysOnly\) \{\n\s*mKeyIsWaitingForEventsTimeout = std::nullopt;\n"
                            r"\s*\} else if \(shouldWaitToSendKeyLocked\(")
        self.assertRegex(d, r"if \(displayId != mAwaitedApplicationDisplayId &&\n\s*" + GATE
                         + r"\) \{\n\s*return false;")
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
        # gammapad's virtual touchscreen (ScreenMapMode) is tied to display 0's device: the port is
        # its phys (VirtualTouchscreen.cpp's kPhysId).
        self.assertIn('TOUCH_PORT = "gammapad-touch";', bridge)
        self.assertIn("im.addUniqueIdAssociation(TOUCH_PORT, want);", bridge)
        self.assertIn("im.removeUniqueIdAssociation(TOUCH_PORT);", bridge)
        self.assertRegex(self.added(REL_PWM), r"getTasks\(1,\s*false /\* filterOnlyVisibleRecents \*/, "
                                              r"false /\* keepIntentExtra \*/,\s*DEFAULT_DISPLAY\);")

    def test_a_tap_on_the_second_screens_focused_activity_moves_nothing(self):
        # Only its focused activity: a tap on another activity there (a split) still focuses it.
        wms = self.added(REL_WMS)
        self.assertRegex(wms, r"dc\.isGammaosDualScreenPanel\(\)\n\s*&& w\.mActivityRecord != null "
                              r"&& w\.mActivityRecord == dc\.mFocusedApp\) \{\n"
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
        self.assertIn("noticeValue(++mFocusNoticeCount, 0)", swap)   # display 0 glows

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


class Idc(util.TestCase):
    def test_the_built_in_pads_keys_carry_no_display(self):
        lines = [l.strip() for l in util.slurp(IDC, text=True).split("\n")]
        self.assertEqual([l for l in lines if l and not l.startswith("#")], ["keyboard.orientationAware = 0"])
