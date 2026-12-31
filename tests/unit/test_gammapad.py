"""gammapad's rumble and its single instance (owner bugs 4 and 5, 2026-11-29).

Builds gammapad's host unit tests (frameworks/native/services/gammapad/test/*_test.cpp, as
the Thimsy patch ships them) with g++ against the GoogleTest stand-in
(tests/fixtures/nano_gtest) and small stand-ins for android-base (tests/fixtures/gammapad):
where a game's rumble goes (RumbleRoute.h), the single-instance guard (InstanceLock.h), the wake
of a docked Cube asleep under an app (DockWake.h), and the face buttons through InputTransformer (every pad by position; ABXY Swap swaps every pad). Checks
the daemon's files compile against the stand-ins, as the patch leaves them (on GitHub made from the
base files `nano_tree.py fetch` gets), and reads the patch's sections for the wiring: the guard runs first in main, Auto's
rumble follows the pad pressed last, a press wakes a docked Cube when Nano arms it, the Vibration
Device never resolves to gammapad's own pad, and the per-event logs are quiet. The README says what ABXY Swap does.

The triggers as a real Xbox pad reports them (owner, 2026-12-16, "the simpler plan";
xbox_triggers_plan.md): the shared threshold (TriggerThreshold.h), the policy keys and the chord
block (TriggerGate.h), which identities lose BTN_TL2/BTN_TR2, which source pads have analog triggers
and the one-time rewrite of L2/R2 rules (AnalogTriggers.h), the transformer's L2/R2 cases, and the
wiring in GamepadManager.
"""
import re
import os
import shutil
import tempfile

from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_screen_arrangement as arrangement

GP = "frameworks/native/services/gammapad"
GTEST = os.path.join(util.TESTS, "fixtures", "nano_gtest")
STUBS = os.path.join(util.TESTS, "fixtures", "gammapad")
# What AOSP compiles every module with (BASE build/soong/cc/config/global.go): no exceptions (a try/catch does not
# compile, std::sto* aborts), gnu++20. The host checks use them too, so a mistake that only the AOSP flags catch
# fails here as it fails in the tree (padmerge56 GP-1: jsonmini's try/catch compiled on the host).
# <cstdint>: the base's KeyLayoutParser.h and VirtualGamepad.h use uint16_t without it; AOSP's libc++ brings it
# with their other headers, GCC's library does not.
AOSP_CXX = ["-std=gnu++20", "-fno-exceptions", "-include", "cstdint"]
# Each program: the sources it needs (headers and helpers) and its test.
PROGRAMS = {
    "rumble": (("RumbleRoute.h",), "test/RumbleRoute_test.cpp"),
    "instance": (("InstanceLock.h",), "test/InstanceLock_test.cpp"),
    "dockwake": (("DockWake.h",), "test/DockWake_test.cpp"),
    "transformer": (("DpadAxis.h", "KeyLayoutParser.h", "PadAxes.h", "AnalogTriggers.h", "PadSlots.h", "InputTransformer.h",
                     "InputTransformer.cpp"), "test/InputTransformer_test.cpp"),
    "padaxes": (("DpadAxis.h", "KeyLayoutParser.h", "KeyLayoutParser.cpp", "PadAxes.h", "AnalogTriggers.h", "PadSlots.h",
                 "InputTransformer.h", "InputTransformer.cpp"), "test/PadAxes_test.cpp"),
    # padmerge56: one source stage per member (the slot's rules through the real transformer).
    "slottransformer": (("DpadAxis.h", "KeyLayoutParser.h", "KeyLayoutParser.cpp", "PadAxes.h", "AnalogTriggers.h", "PadSlots.h",
                         "InputTransformer.h", "InputTransformer.cpp"), "test/SlotTransformer_test.cpp"),
    "triggergate": (("TriggerThreshold.h", "TriggerGate.h"), "test/TriggerGate_test.cpp"),
    "analogtriggers": (("AnalogTriggers.h",), "test/AnalogTriggers_test.cpp"),
}
# gammapad's tests that another file builds and runs.
RUN_ELSEWHERE = {"test/PadSlots_test.cpp": "test_padmerge56.py",
                 "test/PlannerLink_test.cpp": "test_padmerge56_fix_r5_native.py"}
# The daemon's sources, as its Android.bp lists them, compiled against the stand-ins (-fsyntax-only), with
# what they include.
DAEMON = ("main.cpp", "GamepadManager.cpp", "VirtualGamepad.cpp", "VirtualKeyboard.cpp", "VirtualMouse.cpp",
          "VirtualTouchscreen.cpp", "InputTransformer.cpp", "ForceFeedback.cpp", "KeyLayoutParser.cpp",
          "MouseMode.cpp", "BrowserMode.cpp", "ScreenMapMode.cpp")
HEADERS = ("AnalogTriggers.h", "BrowserMode.h", "DockWake.h", "DpadAxis.h", "ForceFeedback.h", "GamepadManager.h",
           "InputTransformer.h", "InstanceLock.h", "KeyLayoutParser.h", "MouseMode.h", "PadAxes.h", "PadSlots.h",
           "RumbleRoute.h", "ScreenMapMode.h", "TriggerGate.h", "TriggerThreshold.h", "VirtualGamepad.h",
           "VirtualKeyboard.h", "VirtualMouse.h", "VirtualTouchscreen.h")
# GamepadManager.h includes the planner from Nano's directory (Android.bp include_dirs).
PLANNER = "frameworks/base/cmds/gammaos-nano/NanoPadMerge.h"
# Nano's own headers that gammapad's include from there too: DpadAxis.h, BrowserMode.h, and TriggerGate.h the hotkey
# combo's rules and the chord's axes.
SHARED = tuple(f"frameworks/base/cmds/gammaos-nano/{name}" for name in
               ("NanoDpadAxis.h", "NanoHotkeyCombo.h", "NanoBrowserPad.h", "NanoChordAxes.h"))


def texts_or_skip(case, rels):
    """The texts of gammapad's files RELS as the release ships them (arrangement.shipped_text). One neither
    the patch creates, nor the base cache or the AOSP tree has, skips the test. With THIMSY_NEED_NANO_BASE=1
    (GitHub's jobs, which fetch the cache) CASE fails instead."""
    patch = util.thimsy_patch(text=True)
    out = []
    for rel in rels:
        text = arrangement.shipped_text(patch, f"{GP}/{rel}")
        if text is None:
            why = (f"no copy of {rel} as the patch leaves it (tools/nano-tree/nano_tree.py fetch gets its base; or "
                   f"an AOSP tree at {util.AOSP} synced to the patch)")
            if os.environ.get("THIMSY_NEED_NANO_BASE") == "1":
                case.fail("THIMSY_NEED_NANO_BASE=1, but " + why)
            case.skipTest(why)
        out.append(text)
    return out


def write_shared(work):
    """Nano's headers that gammapad's own include, as the patch ships them."""
    for rel in SHARED:
        with open(os.path.join(work, os.path.basename(rel)), "w", encoding="utf-8") as f:
            f.write(arrangement.new_file(util.thimsy_patch(text=True), rel))


def write_all(work, rels, texts):
    if any('#include "NanoHotkeyCombo.h"' in text for text in texts):
        write_shared(work)
    for rel, text in zip(rels, texts):
        dest = os.path.join(work, rel)
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        with open(dest, "w", encoding="utf-8") as f:
            f.write(text)


class HostTests(util.TestCase):
    def build_and_run(self, name):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        sources, test = PROGRAMS[name]
        rels = list(sources) + [test]
        texts = texts_or_skip(self, rels)
        work = tempfile.mkdtemp(prefix="thimsy-gammapad-")
        try:
            write_all(work, rels, texts)
            write_shared(work)
            exe = os.path.join(work, name)
            srcs = [os.path.join(work, r) for r in rels if r.endswith(".cpp")]
            # As gammapad's Android.bp builds it (-Wall -Werror -Wno-unused-parameter).
            self.assertOk(util.run([gxx] + AOSP_CXX + ["-Wall", "-Werror", "-Wno-unused-parameter", "-I", GTEST,
                                    "-I", STUBS, "-I", work] + srcs + ["-o", exe], timeout=300))
            proc = self.assertOk(util.run([exe]))
            self.assertRegex(proc.stdout, r"\n\d+ tests, 0 failed\n$")
            self.assertNotIn("FAILED", proc.stdout)
            return proc
        finally:
            util.rmtree(work)

    def test_rumble_route(self):
        """Auto follows the pad pressed last; an external pad without rumble gets none; a Vibration
        Device wins; sc27xx:vibrator is never a pad."""
        self.assertIn("AnExternalPadWithoutRumbleGetsSilence", self.build_and_run("rumble").stdout)

    def test_instance_lock(self):
        self.assertIn("TheFirstHoldsItAndASecondFindsItTaken", self.build_and_run("instance").stdout)

    def test_dock_wake(self):
        """Docked and asleep under an app (Nano's flag), a press asks for one wake per 2 s."""
        self.assertIn("OneRequestPerGap", self.build_and_run("dockwake").stdout)

    def test_face_buttons(self):
        """An EasySMX X05 (Xbox layout, Generic.kl) by position with ABXY Swap off; the built-in pad
        swapped to position; ABXY Swap swapping every pad."""
        self.assertIn("AnXboxLayoutPadPassesByPositionWithSwapOff", self.build_and_run("transformer").stdout)

    def test_dpad_direction(self):
        """D-pad Acts As: the built-in D-pad as the stick of the mode, the four buttons as the right one by position,
        a direction in a hotkey chord kept from the game, nothing held over a change."""
        out = self.build_and_run("transformer").stdout
        for name in ("TheDpadIsTheStickOfTheMode", "TheFourButtonsAreTheRightStick", "OnlyTheBuiltInPadOfPlayerOne",
                     "ADirectionInAChordIsKept", "AFaceButtonInAChordIsAButton", "AChangedModeLetsGoOfWhatIsHeld",
                     "BeforeDpadToAnalog"):
            self.assertIn(f"[       OK ] InputTransformerDpadAxis.{name}", out)
        self.assertIn("[       OK ] TriggerGate.TheDirectionHotkeysChord", self.build_and_run("triggergate").stdout)

    def test_trigger_keys_in_the_transformer(self):
        """The switch inside an analog trigger dropped before btn_axis (no 312:10 flapping); a pad
        with digital L2/R2 only pulls the axis fully; remaps, combos and axis_btn around L2/R2;
        digital_triggers=1 as before."""
        out = self.build_and_run("transformer").stdout
        for name in ("TheSwitchInsideAnAnalogTriggerIsDropped",
                     "ABtnAxisRuleOnL2NoLongerWritesAFullPullOverTheAxis",
                     "APadWithDigitalTriggersOnlyPullsTheAxisFully", "RemapsAroundL2KeepWorking",
                     "CombosWithL2", "AnAxisBtnRuleMakingL2IsIgnored", "TheSwitchOnBringsTheOldBehaviourBack"):
            self.assertIn(f"[       OK ] InputTransformerTriggers.{name}", out)

    def test_axis_to_button_measures_from_rest(self):
        """axis_btn on a stick and the d-pad: nothing at rest, 50 and 80 percent of the travel in the rule's
        direction (a negative percentage: left or up), as thimsy-padd reads it (padtransform/cases.json has the
        same values); a trigger presses and lets go where it always did."""
        out = self.build_and_run("transformer").stdout
        for name in ("AStickAtRestPressesNothing", "AStickPushedRight", "AStickPushedLeft", "TheRightStickOnZ",
                     "TheDpadIsFullTravel", "ATriggerPressesWhereItAlwaysDid", "ARuleWithoutAModeKeepsTheAxis"):
            self.assertIn(f"[       OK ] InputTransformerAxisButtons.{name}", out)

    def test_right_stick_rules_and_axis_remap(self):
        """3 and 4 in the rules (the menu's Right Stick X and Y) are the pad's ABS_Z and ABS_RZ, and yield to a
        rule by those codes; Axis Remap moves an axis to its target, the one further from rest counting."""
        out = self.build_and_run("transformer").stdout
        for name in ("RightStickRules.AxisToButton", "RightStickRules.ARuleByTheAxissOwnCodeGoesFirst",
                     "RightStickRules.ButtonToAxis", "AxisRemap.TheRightStickMovesTheLeftOne",
                     "AxisRemap.TheLeftStickMovesTheRightOne", "AxisRemap.SticksAndTriggers", "AxisRemap.TheDpad",
                     "AxisRemap.ComesAfterDpadToAnalog", "AxisRemap.ATriggerThatIsAKey",
                     "AxisRemap.AxisToButtonReadsTheAxisItGoesOutOn", "AxisRemap.RulesThatNameNoAxisOfThePad",
                     "AxisRemap.WaitsWhileTheSticksAreCalibrated", "AxisRemap.StartsAfreshAfterMouseMode"):
            self.assertIn(f"[       OK ] InputTransformer{name}", out)

    def test_a_button_holds_its_axis(self):
        """btn_axis: the axis keeps the button's value while it is held, whatever the resting stick or trigger
        sends (NanoPadTransform.h step 5), and reads itself again after; axis_btn does not see it."""
        out = self.build_and_run("transformer").stdout
        for name in ("TheStickDoesNotLetGoOfIt", "TheTriggerDoesNotLetGoOfIt", "TwoButtonsOnOneAxis",
                     "TheLeftTriggerAndAChangePlaces", "WithATriggerThatIsAKey", "InMouseModeAndAfterAReset"):
            self.assertIn(f"[       OK ] InputTransformerButtonToAxis.{name}", out)

    def test_slot_rules_through_the_real_transformer(self):
        """padmerge56 §7.3, §7.6: each member has its own transformer; ABXY Swap, View-as-KEY_BACK, combos and
        press actions are slot 1's; calibration is the built-in source's; two members never share a held
        button, a chord or a hat; adopting the manager's config keeps the held state when nothing changed."""
        out = self.build_and_run("slottransformer").stdout
        for name in ("AbxySwapIsPlayerOnesOnly", "AViewSentAsKeyBackIsSelectOutsideSlotOne",
                     "CombosFireFromSlotOneOnly", "PressActionsFireFromSlotOneOnly", "TwoMembersNeverShareAChord",
                     "HatsDoNotMix", "CalibrationIsTheBuiltInSourcesOnly",
                     "AdoptingTheConfigCopiesItAndKeepsTheHeldStateWhenNothingChanged",
                     "AReloadThatChangesNoRuleLeavesAHeldComboAndAxisButtonTheirRelease",
                     "AnAxisButtonKeepsItsRuleAcrossAReload",
                     "RulesChangedMeansWhatAControlGoesOutAs", "AButtonKeepsItsPlaceUnlessTheNewRulesSendItElsewhere",
                     "AxisButtonsThatAreDownAreLetGoWhenTheirRulesChange",
                     "AnAxisRemapThatChangesLetsGoOfTheAxisButton",
                     "AButtonHeldOnAnAxisAcrossChangesOfTheRules",
                     "AButtonOnAnAxisIsLetGoWhenItsCodeChanges", "OffRestIsTheOutputsAndChangesNothing",
                     "AMoveToAnotherSlotStartsClean"):
            self.assertIn(f"[       OK ] SlotTransformer.{name}", out)

    def test_trigger_gate(self):
        """The shared threshold; one policy key press and release per pull; the chord block for the
        Anbernic button and the combo (a trigger held before the chord stays the game's, one pulled during
        it is the chord's); the combo's other-button rule; reset; the 0x02fd layout; the combo setting as
        PhoneWindowManager reads it."""
        out = self.build_and_run("triggergate").stdout
        for name in ("TriggerThreshold.HalfAndThreeEighths", "TriggerGate.OnePressAndOneReleasePerPull",
                     "TriggerGate.APullDuringTheChordIsHeldBackUntilLetGo",
                     "TriggerGate.StartAndSelectBesideTheStickClicks", "TriggerGate.APadGoneLetsGoOfItsPolicyKeys",
                     "TriggerGate.ATriggerHeldBeforeTheChordStaysTheGames",
                     "TriggerGate.AHeldTriggerLetGoDuringTheChordIsTheChordsThen",
                     "TriggerGate.APartPulledTriggerIsNotHeldThroughTheChord",
                     "TriggerGate.HeldIsByTheThresholdWithoutPolicyKeysToo",
                     "TriggerGate.ATriggerHeldBackFromAChordStaysHeldBackAtTheNext",
                     "TriggerGate.TheComboIsAChordWithAnotherButtonOrATriggerHeld",
                     "TriggerGate.AStickMovedInTheChordIsKeptUntilItRests",
                     "TriggerGate.AStickHeldBeforeTheChordStaysTheGames",
                     "TriggerGate.TheSwitchOffSendsNoKeys",
                     "TriggerGate.ResetReleasesHeldKeysAndClearsBlocks", "TriggerGate.HotkeyComboParsing",
                     "TriggerGate.ARemappedFunctionButtonChords", "TriggerGate.TheRgRotateMatch",
                     "TriggerGate.AHeldTriggerAfterAResetStaysTheGamesThroughAChord", "TriggerGate.AResetEndsAChord",
                     "TriggerGate.ATriggerThatIsTheOtherOneAfterAMode",
                     "TriggerGate.AModeStartingInAChordRunsNoTriggerHotkey",
                     "TriggerGate.TheLastOfFourInAnyOrderAndWithAnyCombo",
                     "TriggerGate.TheCombosButtonsOnlyWhileItIsAChord",
                     "TriggerGate.TheChordGatesMatchPhoneWindowManager"):
            self.assertIn(f"[       OK ] {name}", out)

    def test_analog_triggers(self):
        """Only the default identity loses the trigger keys; the key set; source pads with analog
        triggers; the one-time rewrite of btn_axis / axis_btn rules on L2/R2 (remap_btn is never
        rewritten: btn_axis is looked up after it, so an A<->L2 swap or a chain would break)."""
        out = self.build_and_run("analogtriggers").stdout
        for name in ("OnlyIdentitiesWhoseLayoutSeesTheTriggerAxes", "TheKeySetLosesOnlyTheTriggerKeys",
                     "RemapsAreNeverRewritten", "BtnAxisRulesOnL2R2",
                     "NothingToDoIsNoChangeAndRunningTwiceChangesNothing", "RulesWithL2R2AsTheirSourceAreListed"):
            self.assertIn(f"[       OK ] AnalogTriggers.{name}", out)

    def test_pad_axes(self):
        """padaxes53 (Oblivion Recompiled's LT/RT firing at rest): the default identity's axes are a real
        Xbox Wireless Controller's (no RX/RY), the RG Cube pad's unused ABS_GAS/ABS_BRAKE channels are
        dropped (not moved to RX/RY, not passed through), real 0b13, xpad and DualShock 4 pads map onto the
        same set, fuzz 16 / flat 4095 on the sticks, what SDL on Android (2.26 and 2.28+) makes of the pad,
        and the built-in sticks centred with a round dead zone so a stick at rest sends nothing."""
        out = self.build_and_run("padaxes").stdout
        for name in ("PadAxes.TheDefaultIdentityHasTheRealControllersAxesOnly", "PadAxes.FuzzAndFlat",
                     "PadAxes.TheCubePadsUnusedTriggerChannelsAreDropped", "PadAxes.ACubeGasOrBrakeEventSendsNothing",
                     "PadAxes.ARealXboxWirelessControllerMapsAsItIs",
                     "PadAxes.AnXpadPadAndADualShock4MapOntoTheSameSet", "PadAxes.ABipolarOrphanStillFindsTheRightStick",
                     "PadAxes.OtherAxesGoToTheirStandInOrAreDropped", "PadAxes.The02fdIdentityStillHasItsLayout",
                     "PadAxesSdl.EverySdlMapsTheVirtualPadLikeARealOne",
                     "PadAxesSdl.TheOldSetPutAStickInTheTriggerSlots", "PadAxesRest.TheCentreAndTheDeadZone",
                     "PadAxesRest.OnlyTheBuiltInSticksAreCentred", "PadAxesRest.AStickAtRestSendsNothing",
                     "PadAxesRest.TheSticksStillReachFullThrowAndMoveOutOfTheDeadZone",
                     "PadAxesRest.AStickHeldAtOpenKeepsTheMiddle", "PadAxesRest.AnExternalPadIsNotTouched",
                     # Review findings: the centre follows where the stick settles (held or stale at open,
                     # a spring-back elsewhere), never a moving thumb; the other axis is sent again on
                     # entering or leaving the dead zone; an old calibration is moved onto the centred stick.
                     "PadAxesRest.AStickHeldAtOpenIsCentredOnceItSettlesWhereItRests",
                     "PadAxesRest.AStaleReadingAtOpenIsCorrectedTheSameWay",
                     "PadAxesRest.AStickThatSpringsBackElsewhereSettles",
                     "PadAxesRest.AMovingThumbIsNeverTakenForTheCentre",
                     "PadAxesRest.TheOtherAxisIsSentAgainWhenTheStickEntersTheDeadZone",
                     "PadAxesRest.AButtonHoldsItsAxisWhileTheStickRests",
                     "PadAxesRest.BothAxesOfAStickOnOneTargetGiveTheSame",
                     "PadAxesRest.AnOldCalibrationIsMovedOntoTheCentredStick"):
            self.assertIn(f"[       OK ] {name}\n", out)

    def test_the_daemons_files_compile(self):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        rels = list(HEADERS) + list(DAEMON)
        texts = texts_or_skip(self, rels)
        work = tempfile.mkdtemp(prefix="thimsy-gammapad-")
        try:
            write_all(work, rels, texts)
            planner = arrangement.new_file(util.thimsy_patch(text=True), PLANNER)
            self.assertIsNotNone(planner, "the patch creates the planner header")
            write_all(work, ["NanoPadMerge.h"], [planner])
            write_shared(work)
            failed = []   # every file's errors in one run
            for rel in DAEMON:
                # The device's logging.h brings strerror, which MouseMode.cpp uses.
                proc = util.run([gxx] + AOSP_CXX + ["-Wall", "-Werror", "-Wno-unused-parameter", "-include",
                                 "cstring", "-fsyntax-only", "-I", STUBS, "-I", work, os.path.join(work, rel)],
                                timeout=300)
                if proc.returncode != 0:
                    failed.append(f"{rel}:\n{proc.stdout}{proc.stderr}")
            self.assertFalse(failed, "\n".join(failed))
        finally:
            util.rmtree(work)


class BionicPropertyHeaders(util.TestCase):
    """The property-wait thread's two serial functions: the stand-in headers split like bionic's (the public
    header declares only __system_property_find and __system_property_wait; the serial functions are in the
    internal <sys/_system_properties.h>, an #error unless _REALLY_INCLUDE_SYS__SYSTEM_PROPERTIES_H_ is
    defined), so a call without a declaration of its own fails on the host as it does in the AOSP tree
    (GP-2: GamepadManager.cpp called them with only the public header and could not compile)."""

    def compile(self, source):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        work = tempfile.mkdtemp(prefix="thimsy-bionic-")
        try:
            path = os.path.join(work, "t.cpp")
            with open(path, "w", encoding="utf-8") as f:
                f.write(source)
            return util.run([gxx] + AOSP_CXX + ["-fsyntax-only", "-I", STUBS, path], timeout=120)
        finally:
            util.rmtree(work)

    CALLS = "uint32_t f(const prop_info* pi) { return __system_property_serial(pi) + __system_property_area_serial(); }\n"

    def test_the_public_header_does_not_declare_the_serial_functions(self):
        proc = self.compile("#include <sys/system_properties.h>\n" + self.CALLS)
        self.assertNotEqual(0, proc.returncode)
        self.assertRegex(proc.stderr, r"__system_property_(area_)?serial")

    def test_the_internal_header_is_an_error_without_the_define(self):
        proc = self.compile("#include <sys/system_properties.h>\n#include <sys/_system_properties.h>\n" + self.CALLS)
        self.assertNotEqual(0, proc.returncode)
        self.assertIn("you should #include <sys/system_properties.h> instead", proc.stderr)

    def test_a_forward_declaration_or_the_define_makes_it_compile(self):
        declared = ('#include <sys/system_properties.h>\nextern "C" uint32_t __system_property_serial(const prop_info* pi);\n'
                    'extern "C" uint32_t __system_property_area_serial(void);\n' + self.CALLS)
        self.assertOk(self.compile(declared))
        defined = ("#include <sys/system_properties.h>\n#define _REALLY_INCLUDE_SYS__SYSTEM_PROPERTIES_H_\n"
                   "#include <sys/_system_properties.h>\n" + self.CALLS)
        self.assertOk(self.compile(defined))

    def test_a_try_catch_does_not_compile_under_the_aosp_flags(self):
        """The host flags have -fno-exceptions like AOSP's: the mistake of GP-1 fails here."""
        proc = self.compile("int f(int x) { try { return x; } catch (...) { return 0; } }\n")
        self.assertNotEqual(0, proc.returncode)
        self.assertIn("exceptions", proc.stderr)


class Sections(dual.Sections):
    def test_the_guard_runs_before_anything_else(self):
        main = self.left(f"{GP}/main.cpp")
        guard = main.index("holdInstanceLock(gammapad::kInstanceName")
        # Right after the log starts: before the props it resets, the hidden nodes it restores and
        # the pads it grabs.
        self.assertLess(main.index("InitLogging("), guard)
        self.assertLess(guard, main.index('"GammaPad daemon starting"'))
        self.assertLess(guard, main.index("// Ensure mouse mode is off on daemon startup"))
        taken = main.index("InstanceLock::kTaken", guard)
        self.assertIn("return 1;", main[taken:taken + 200])

    def test_auto_follows_the_pad_pressed_last(self):
        manager = self.added(f"{GP}/GamepadManager.cpp")
        # padmerge56: Auto follows slot 1's members only.
        self.assertIn("if (slot == 1 && dev.pad && isPadPress(ev)) mForceFeedback->setLastPad(fd, dev);", manager)
        self.assertIn("mForceFeedback->cancelDevice(fd, it->second);", manager)
        self.assertIn("dev.motor = isVibratorMotor(nameStr);", manager)
        ff = self.left(f"{GP}/ForceFeedback.cpp")
        self.assertIn("chooseRumbleRoute(pads, mLastPadFd, mVibrationDevice, direct)", ff)
        # The first captured pad with rumble no longer takes every effect.
        self.assertNotIn("findPhysicalWithFF", ff)
        self.assertNotIn("findPhysicalWithFF", self.left(f"{GP}/ForceFeedback.h"))

    def test_a_press_wakes_a_docked_cube(self):
        """Review round 3: Android does not wake on a gamepad button, so gammapad asks Nano's wake on a
        press while Nano's flag says docked and asleep outside its own sleep loop."""
        manager = self.added(f"{GP}/GamepadManager.cpp")
        self.assertIn("if (dev.pad && isPadPress(ev)) dockWakeOnPress();", manager)
        wake = dual.function(self.left(f"{GP}/GamepadManager.cpp"), "void GamepadManager::dockWakeOnPress(")
        self.assertIn('strcmp(mDockWakeProp.Get(), "1") == 0', wake)
        self.assertIn("if (!mDockWake.press(armed, nowMs)) return;", wake)
        self.assertIn('android::base::SetProperty("sys.gammaos.nano.dowake", "1");', wake)
        self.assertIn('mDockWakeProp{"sys.gammaos.nano.dockwake"}', self.left(f"{GP}/GamepadManager.h"))

    def test_the_vibration_device_is_never_gammapads_own_pad(self):
        resolve = dual.function(self.left(f"{GP}/ForceFeedback.cpp"), "static std::string resolveFFDevicePath(")
        self.assertIn('strncmp(phys, "gammapad-", 9) == 0', resolve)
        self.assertLess(resolve.index("EVIOCGPHYS"), resolve.index("EVIOCGNAME"))

    def test_per_event_logs_are_quiet(self):
        ff = self.left(f"{GP}/ForceFeedback.cpp")
        manager = self.left(f"{GP}/GamepadManager.cpp")
        for text, line in ((manager, '"FF play/stop: effect="'), (manager, '"FF upload/erase: code="'),
                           (ff, '"FF upload stored: id="'), (ff, '"FF handlePlayStop: effect="'),
                           (ff, '"Sending PWM vibration: strong="'), (ff, '"Bridge send OK: "')):
            at = text.index(line)
            self.assertIn("LOG(VERBOSE)", text[text.rindex("\n", 0, at):at], line)
        # Build 43 already copies and logs ("Device maps set") the device maps only when they
        # change, not per input batch.
        transformer = self.left(f"{GP}/InputTransformer.cpp")
        set_maps = transformer[transformer.index("void InputTransformer::setDeviceMaps("):]
        self.assertLess(set_maps.index("if (absMap == mDeviceAbsMap && keyMap == mDeviceKeyMap) return;"),
                        set_maps.index("mDeviceAbsMap = absMap;"))

    def test_the_unit_tests_are_a_module(self):
        bp = self.left(f"{GP}/Android.bp")
        self.assertIn('name: "gammapad_unit_tests"', bp)
        self.assertIn('"test/*_test.cpp"', bp)

    def test_every_test_and_source_in_the_patch_is_built_here(self):
        """A gammapad test the patch adds is run here or in the file RUN_ELSEWHERE names, and the daemon's
        compile takes every source its Android.bp lists: one left out would first be tried in the AOSP build,
        and gammapad's own tests are never run there."""
        patched = {rel[len(GP) + 1:] for rel in self.sections if rel.startswith(GP + "/test/")}
        self.assertEqual(sorted(patched), sorted([test for _, test in PROGRAMS.values()] + list(RUN_ELSEWHERE)))
        for test, where in RUN_ELSEWHERE.items():
            self.assertIn(test, util.slurp(os.path.join(util.TESTS, "unit", where), text=True))
        (bp,) = texts_or_skip(self, ("Android.bp",))
        srcs = re.search(r'name: "gammapad",\n.*?srcs: \[(.*?)\]', bp, re.S).group(1)
        self.assertEqual(sorted(re.findall(r'"([^"]+)"', srcs)), sorted(DAEMON))


class TriggerWiring(dual.Sections):
    """GamepadManager's side of the analog triggers, read from the patch's sections."""

    MANAGER = f"{GP}/GamepadManager.cpp"

    def test_the_keys_are_stripped_in_the_one_capability_function(self):
        """One function makes every slot's button set, player 1's included (GP-3): the trigger mode's strip is
        its last step, and both builders of slot 1's device (init through computeRequiredCodes, and the
        discovery) take it from there."""
        left = self.left(self.MANAGER)
        self.assertRegex(left, r"for \(int code : mBlacklistVpad\) buttons\.erase\(code\);\n"
                               r"    stripDigitalTriggers\(buttons, mTriggerAxesOnly\);\n    return buttons;")
        self.assertIn("return {slot1ButtonSet(), identityAxes(kIdentityPid)};", left)
        create = dual.function(left, "void GamepadManager::createVirtualGamepadFromDiscovery() {")
        self.assertIn("const std::set<int> buttons = slot1ButtonSet();", create)
        self.assertNotIn("stripDigitalTriggers", create)
        self.assertEqual(1, self.added(self.MANAGER).count("stripDigitalTriggers(buttons, mTriggerAxesOnly);"))

    def test_the_switch_and_the_identity_are_read_when_the_pad_is_made(self):
        added = self.added(self.MANAGER)
        read = dual.function(added + "\n}\n", "void GamepadManager::readTriggerMode() {")
        self.assertIn('GetIntProperty("persist.gammaos.gamepad.digital_triggers", 0) != 0', read)
        self.assertIn("triggerAxesFor(pid, &mTriggerLt, &mTriggerRt);", read)
        self.assertIn("identityTriggersAreAxes(found, layoutAbs, mTriggerLt, mTriggerRt)", read)
        self.assertLess(read.index("if (!mDigitalTriggers) {"), read.index("KeyLayoutParser::parse("))
        left = self.left(self.MANAGER)
        # createVirtualGamepadFromDiscovery reads them first.
        self.assertRegex(left, r"void GamepadManager::createVirtualGamepadFromDiscovery\(\) \{\n    // digital_triggers and the "
                               r"identity, read at every virtual pad create\.\n    readTriggerMode\(\);\n\n    // ")
        # Every create path configures the gate and the Trigger Keys device afterwards:
        # init, createVirtualGamepadFromDiscovery, recreateVirtualGamepad. (A fourth
        # call once sat in the slot-methods hunk, anchored past the end of the BASE
        # file; review thread 13. The slot methods append at the file end instead.)
        self.assertEqual(3, added.count("    applyTriggerMode();"))
        # padaxes53: the one-time move of old stick calibrations sits between, also before loadConfig.
        self.assertRegex(left, r"readTriggerMode\(\);\n\s*migrateUserTriggerRules\(\);\n\s*//[^\n]*\n"
                               r"\s*migrateStickCalibrations\(\);\n\n\s*mTransformer->loadConfig\(\);")

    def test_the_trigger_keys_device(self):
        added = self.added(self.MANAGER)
        apply = dual.function(added + "\n}\n", "void GamepadManager::applyTriggerMode() {")
        self.assertIn("c.keyL = !mDigitalTriggers && !buttons.count(BTN_TL2);", apply)
        self.assertIn("c.keyR = !mDigitalTriggers && !buttons.count(BTN_TR2);", apply)
        self.assertIn("mTriggerPolicyKeys = c.keyL || c.keyR;\n    ensureTriggerKeys();", apply)
        # Made for the triggers' policy keys, or for the D-pad's direction hotkeys (kDirectionKey).
        ensure = dual.function(added + "\n}\n", "void GamepadManager::ensureTriggerKeys() {")
        self.assertIn("if (mTriggerPolicyKeys || android::dpadaxis::offered(mSticks)) {", ensure)
        self.assertIn("mTriggerKeys->create({kTriggerKeyL, kTriggerKeyR, kDirectionKey}, kTriggerKeysName, "
                      "kTriggerKeysProduct,\n                                      kTriggerKeysPhys)", ensure)
        self.assertIn("mTriggerKeys->destroy();", ensure)
        self.assertIn("mTransformer->setAnalogTriggers(mTriggerAxesOnly, mTriggerLt, mTriggerRt);", apply)
        keyboard = self.left(f"{GP}/VirtualKeyboard.cpp")
        self.assertIn("ioctl(mFd, UI_SET_PHYS, phys);", keyboard)
        self.assertNotIn("EV_REP", keyboard)   # no autorepeat
        self.assertIn('const char* phys = "gammapad-keyboard"', self.left(f"{GP}/VirtualKeyboard.h"))

    def test_the_gate_runs_on_every_path_before_routing(self):
        left = self.left(self.MANAGER)
        # padmerge56: each member has its own source stage; the gate is slot 1's (its chords, §7.6).
        self.assertIn("const bool sent = source.transform(ev, deviceAbsInfo);\n"
                      "        if (directions) dpadHotkeys(source);\n"
                      "        if (sent && (slot != 1 || gateEvent(ev))) {", left)
        self.assertIn("if (!source.sendTriggerKey(out) || (slot == 1 && !gateEvent(out))) return;\n"
                      "        routeExtra(out);\n        routeGateSynth();", left)
        self.assertIn("for (const auto& extra : extras) {\n"
                      "            if (!modeChanged || extra.type != EV_KEY) sendOutput(extra);\n        }\n", left)
        self.assertIn("source.setSourceTriggers(dev.triggerL, dev.triggerR);", left)
        # The policy keys go out right after the frame's SYN on the pad, and once more at the end.
        self.assertRegex(left, r"drainMouseFlushEvents\(\);\n(\s*//.*\n)*\s*if \(slot == 1\) flushTriggerKeys\(\);\n\s*continue;")
        self.assertRegex(left, r"source\.clearExtraEvents\(\);\n    \}\n    if \(slot == 1\) flushTriggerKeys\(\);\n\}")
        gate = dual.function(self.added(self.MANAGER) + "\n}\n", "bool GamepadManager::gateEvent(")
        # The chord's gates are read only at a chord key's press.
        self.assertIn("if (ev.value == 1 && mTriggerGate.isChordKey(ev.code)) triggerChordAllowed(", gate)
        # ACT_KEY L2/R2 become a pull too; input lost and reloads reset the gate.
        self.assertIn("if (!mTransformer->triggerKeyToAxis(e)) continue;", left)
        # playerOneInputLost ends with it, after the modes' inputLost.
        self.assertRegex(left, r"mBrowserMode->inputLost\(\);\n\s*drainBrowserPadEvents\(\);\n    \}\n(\s*//.*\n)*"
                               r"\s*if \(mMouseMode\) mMouseMode->inputLost\(\);\n"
                               r"\s*if \(mScreenMapMode\) mScreenMapMode->inputLost\(\);\n(\s*//.*\n)*"
                               r"\s*if \(droveTrigger\) mTriggerGate\.releasePolicyKeys\(&mPendingTriggerKeys\);\n"
                               r"\s*mDpadWait = 0;\n\s*resetTriggerGate\(\);\n\}")
        self.assertRegex(left, r"mTransformer->loadConfig\(\);\n\s*captureGlobalRemaps\(\);\n\s*syncSources\(\);\n"
                               r"\s*resetTriggerGate\(\);")

    def test_the_chord_is_allowed_where_phone_window_manager_chords(self):
        header = self.left(f"{GP}/GamepadManager.h")
        for prop in ("sys.gammaos.minimal_boot", "persist.gammaos.nano.overlay", "sys.gammaos.nano.app_launched",
                     "sys.gammaos.nano.show_overlay",
                     "sys.gammaos.nano.rescue_active", "sys.gammaos.nano.killing", "sys.gammaos.nano.drop_input",
                     "sys.gammaos.nano.touch_only", "persist.gammaos.hotkeys.enable",
                     "persist.gammaos.nano.mode_quick_settings", "persist.gammaos.hotkeys.combo",
                     "persist.gammaos.hotkeys.startselect", "sys.gammaos.gamepad.fg_pkg",
                     "init.svc.gammaos-nano-overlay", "init.svc.gammaos-nano", "sys.gammaos.hotkeys.stick_clicks"):
            self.assertRegex(header, r'android::base::CachedProperty m\w+\{"%s"\};' % re.escape(prop), prop)
        allowed = dual.function(self.added(self.MANAGER) + "\n}\n", "void GamepadManager::triggerChordAllowed(")
        self.assertIn("const bool hotkeys = overApp() && propBool(mHotkeysEnableProp.Get(), true);", allowed)
        over = dual.function(self.added(self.MANAGER) + "\n}\n", "bool GamepadManager::overApp(")
        self.assertIn("&& !is1(mShowOverlayProp)", over)
        self.assertIn("!is1(mRescueProp) && !is1(mKillingProp) && !is1(mDropInputProp) && !is1(mTouchOnlyProp)", over)
        # nanoAppHasFocus: an app Nano launched, or one in front while the overlay runs hidden
        self.assertIn("&& (is1(mAppLaunchedProp)\n"
                      "                || appHasFocus(false, mFgPkgProp.Get(), running(mOverlaySvcProp), running(mNanoSvcProp)));",
                      over)
        # a HOME function key is the system's whatever mode_quick_settings says (functionToSystem)
        self.assertIn("*fnAllowed = hotkeys && functionToSystem(code, propBool(mQuickSettingsProp.Get(), true));",
                      allowed)
        self.assertIn("triggerChordAllowed(ev.code, &fnAllowed, &comboAllowed);", self.left(self.MANAGER))
        self.assertIn('*comboAllowed = hotkeys && strcmp(mBindingsProp.Get(), "0") != 0;', allowed)
        # The combo is parsed again only when it changes, once a second.
        combo = dual.function(self.added(self.MANAGER) + "\n}\n", "void GamepadManager::refreshHotkeyCombo(")
        self.assertIn("if (mComboParsed && !comboChanged && !legacyChanged && !sticksChanged && noSticks == mPadNoSticks) "
                      "return;", combo)
        # A controller of player 1's without L3 or R3: Start + Select is a combo too, and Android hears it.
        self.assertIn('SetProperty("sys.gammaos.gamepad.no_sticks", noSticks ? "1" : "0");', combo)
        self.assertIn("mTriggerGate.setCombo(a, b, android::hkcombo::startSelectToo(c, noSticks));", combo)
        # The stick-click rule (ThimsyDeviceKeys.hotkeyCombo), from what PhoneWindowManager publishes.
        self.assertIn("parseHotkeyCombo(combo, legacy, propBool(sticks, true), &a, &b);", combo)
        patch = util.thimsy_patch(text=True)
        keys = arrangement.shipped_text(patch, "frameworks/base/services/core/java/com/android/server/policy/ThimsyDeviceKeys.java")
        pwm = self.added("frameworks/base/services/core/java/com/android/server/policy/PhoneWindowManager.java")
        self.assertIn('static final String STICK_CLICKS_PROP = "sys.gammaos.hotkeys.stick_clicks";', keys)
        self.assertIn("return comboSticks(pair) && !stickClicks ? startSelect() : pair;", keys)
        self.assertIn('SystemProperties.set(ThimsyDeviceKeys.STICK_CLICKS_PROP, k.stickClicks ? "1" : "0");', pwm)
        # An unset property reads alike on both sides: else a hotkey's trigger pull reaches the game too.
        for prop, member, default in (("sys.gammaos.minimal_boot", "mMinimalBootProp", "false"),
                                      ("persist.gammaos.nano.overlay", "mNanoOverlayProp", "false"),
                                      ("persist.gammaos.hotkeys.enable", "mHotkeysEnableProp", "true"),
                                      ("persist.gammaos.nano.mode_quick_settings", "mQuickSettingsProp", "true")):
            self.assertIn(f"propBool({member}.Get(), {default})", allowed + over)
            self.assertIn(f'SystemProperties.getBoolean("{prop}", {default})', pwm)
        self.assertRegex(self.left(self.MANAGER), r"updateBrowserMode\(\);\n\s*refreshHotkeyCombo\(\);")

    def test_the_one_time_rewrite_has_a_marker(self):
        migrate = dual.function(self.added(self.MANAGER) + "\n}\n", "void GamepadManager::migrateUserTriggerRules(")
        self.assertIn('"persist.gammaos.gamepad.triggers_v2"', migrate)
        self.assertLess(migrate.index("if (!mTriggerAxesOnly) return;"), migrate.index("SetProperty(kMarker"))
        # A failed write leaves the marker unset, so it runs again.
        self.assertLess(migrate.index("if (!ok) {"), migrate.index('SetProperty(kMarker, "1");'))
        # remap_btn is never rewritten (btn_axis is looked up after it).
        self.assertNotIn('SetProperty("persist.gammaos.gamepad.remap_btn"', migrate)
        # Rules with L2/R2 as their source (combos, actions, per-app ones, btn_axis) are logged once,
        # before the marker: step 2t drops the built-in pad's switch before them.
        for want in ('"persist.gammaos.gamepad.combo_map"', '"persist.gammaos.gamepad.act_count"',
                     '"persist.gammaos.gamepad.pa_count"', 'sources.combos.push_back({pa + "_combo"',
                     "sources.btnAxis = rules.btnAxis;", "gammapad::triggerSourceRules(sources)"):
            self.assertIn(want, migrate)
        self.assertLess(migrate.index("gammapad::triggerSourceRules(sources)"), migrate.index('SetProperty(kMarker, "1");'))
        rules = arrangement.shipped_text(util.thimsy_patch(text=True), f"{GP}/AnalogTriggers.h")
        body = dual.function(rules, "inline bool migrateTriggerRules(")
        self.assertNotIn("r.remapBtn =", body)

    def test_the_function_keys_are_device_keys_jsons(self):
        """The gate's function keys (after remap_btn, as PhoneWindowManager sees them) cover every
        function entry of mods/device-keys.json; F9 counts only on the RG Rotate, matched as there."""
        import json
        gate = arrangement.shipped_text(util.thimsy_patch(text=True), f"{GP}/TriggerGate.h")
        listed = re.search(r"constexpr int kFunctionKeys\[\] = \{([^}]*)\};", gate).group(1)
        # inline: one table for every file including the header (fnBit indexes it at run time).
        self.assertIn("inline constexpr int kFunctionKeys[] = {", gate)
        names = [n.strip() for n in listed.split(",")]
        codes = {"KEY_F10": 68, "BTN_MODE": 316, "KEY_DASHBOARD": 204, "KEY_HOMEPAGE": 172, "KEY_F9": 67}
        self.assertEqual(set(codes), set(names))
        with open(os.path.join(util.MODS, "device-keys.json"), encoding="utf-8") as f:
            table = json.load(f)
        always = {codes[n] for n in names if n != "KEY_F9"}
        for dev in [table["default"]] + table["devices"]:
            for entry in dev.get("function", []):
                if not entry.get("android"):
                    continue   # a raw code with no Android key (AYANEO's 753): reached only via remap_btn
                code = entry["linux"]
                if code == codes["KEY_F9"]:
                    self.assertEqual("anbernic-rgrotate", dev.get("id"), entry)
                else:
                    self.assertIn(code, always, (dev.get("id"), entry))
        rotate = next(d for d in table["devices"] if d["id"] == "anbernic-rgrotate")
        for match in rotate["match"]:
            ((prop, value),) = match.items()
            arg = {"ro.gammaos.device": 'gammaosDevice == "%s"', "ro.product.vendor.model": 'vendorModel == "%s"'}
            self.assertIn(arg[prop] % value, gate)
        apply = dual.function(self.added(self.MANAGER) + "\n}\n", "void GamepadManager::applyTriggerMode() {")
        self.assertIn('c.f9Function = rotateF9IsFunction(android::base::GetProperty("ro.gammaos.device", ""),\n'
                      '                                      android::base::GetProperty("ro.product.vendor.model", ""));',
                      apply)

    def test_browser_mode_and_the_screen_mapper_use_the_shared_threshold(self):
        browser = self.left(f"{GP}/BrowserMode.cpp")
        self.assertIn('#include "TriggerThreshold.h"', browser)
        self.assertIn("mLtAxis = triggerPressed(mLtAxis, value);", browser)
        self.assertIn("mRtAxis = triggerPressed(mRtAxis, value);", browser)
        self.assertNotIn("TRIGGER_PRESS = 16000", browser)
        screen = self.left(f"{GP}/ScreenMapMode.cpp")
        self.assertIn("bool pressed = ev.value >= kTriggerPress;", screen)
        self.assertIn("bool released = ev.value < kTriggerRelease;", screen)
        self.assertNotIn("ev.value > 8000", screen)


class PadAxesWiring(util.TestCase):
    """padaxes53: GamepadManager, the transformer and VirtualGamepad use the identity's axis list (the files
    as the release ships them)."""

    MANAGER = "GamepadManager.cpp"

    def left(self, rel):
        (text,) = texts_or_skip(self, (rel.rsplit("/", 1)[-1] if rel.startswith(GP) else rel,))
        return text

    def test_both_builders_use_the_identitys_axes(self):
        left = self.left(self.MANAGER)
        self.assertNotIn("kDefaultAxes", left)
        create = dual.function(left, "void GamepadManager::createVirtualGamepadFromDiscovery() {")
        # Slot 1's device is the fixed set, like every slot's: the identity's axes at their default ranges, not
        # what the plugged-in pads report (GP-3), so no axis loop over the discovered maps is left.
        self.assertIn("const std::set<int> axes = identityAxes(kIdentityPid);", create)
        self.assertIn("mVirtualGamepad->create(buttons, axes)", create)
        for gone in ("mAbsMap) {\n        if (finalCode", "axisSetups", "finalAxes", "setup.fuzz = stick.fuzz"):
            self.assertNotIn(gone, create)
        # An axis_remap target outside the identity (RX/RY from the axis remap screen) is never declared.
        self.assertNotIn("setup.code = to;", create)
        required = dual.function(left, "std::pair<std::set<int>, std::set<int>> GamepadManager::computeRequiredCodes()")
        self.assertIn("identityAxes(kIdentityPid)", required)
        self.assertNotIn("mAbsMap", required)
        self.assertNotIn("axes.insert(to)", required)
        vg = self.left(f"{GP}/VirtualGamepad.cpp")
        self.assertNotIn("kDefaultAxes", vg)
        self.assertIn("createDevice(kDefaultButtons, identityAxes(kDefaultPid))", vg)
        self.assertIn("const PadAxisRange r = defaultRange(code, kDefaultPid);", vg)

    def test_each_pads_map_ends_on_the_identity_and_only_the_built_in_sticks_are_centred(self):
        rebuild = dual.function(self.left(self.MANAGER), "void GamepadManager::rebuildGlobalMaps() {")
        self.assertIn("KeyLayoutParser::mapDeviceAxes(dev.absMap, dev.discoveredAxes, dev.absInfo, presetPid);", rebuild)
        self.assertIn("markRestingSticks(dev.absMap, dev.absInfo, presetPid);", rebuild)
        self.assertIn("if (dev.builtIn) {", rebuild)
        # The centres at open are logged, so a logcat shows whether the centring worked.
        self.assertIn('LOG(INFO) << "Built-in stick sc=" << sc << " rested at "', rebuild)
        self.assertNotIn("KeyLayoutParser::resolveAxisCollisions(", rebuild)
        self.assertIn("if (fc == kAxisDropped) continue;", rebuild)
        discover = dual.function(self.left(self.MANAGER), "void GamepadManager::discoverDeviceCapabilities(")
        self.assertIn("ai.value = info.value;", discover)

    def test_the_transformer_drops_and_centres_first(self):
        transform = dual.function(self.left(f"{GP}/InputTransformer.cpp"), "bool InputTransformer::transform(")
        self.assertIn("if (klIt->second == kAxisDropped) return false;", transform)
        centre = transform.index("if (info.restStick && code >= 0 && code < ABS_CNT) {")
        self.assertIn("learnRestCentre(rest.learn, value, nowUs) == RestLearn::kFar", transform)
        self.assertIn("if (transform(again, deviceAbsInfo)) mExtraEvents.push_back(again);", transform)
        self.assertLess(transform.index("if (klIt->second == kAxisDropped) return false;"), centre)
        self.assertLess(centre, transform.index("suppressAxis = processAxisButton("))
        self.assertLess(centre, transform.index("value = applyCalibration(code, value);"))

    def test_old_stick_calibrations_are_moved_once_before_the_transformer_reads_them(self):
        left = self.left(self.MANAGER)
        load = left.index("migrateStickCalibrations();")
        self.assertLess(left.index("migrateUserTriggerRules();"), load)
        self.assertLess(load, left.index("mTransformer->loadConfig();"))
        move = dual.function(left, "void GamepadManager::migrateStickCalibrations() {")
        self.assertIn('"persist.gammaos.gamepad.cal_rest"', move)
        self.assertIn("if (!isStickAxis(code, pid)) continue;", move)
        self.assertIn("migrateStickCalibration(before)", move)
        # The marker only once every calibration was written: a failed write is tried again next start.
        self.assertIn('return;\n    }\n    SetProperty(kMarker, "1");', move)

    def test_the_layouts_in_the_unit_test_are_the_real_ones(self):
        """The test's copy of the Cube's layout is Thimsy's .kl; its Generic.kl copy is the AOSP tree's
        when there is one."""
        (test,) = texts_or_skip(self, ("test/PadAxes_test.cpp",))

        def axis_lines(text):
            return [" ".join(line.split()) for line in text.splitlines() if line.strip().startswith("axis ")]

        def literal(name):
            block = test[test.index(f"const char* {name} =") : test.index(";", test.index(f"const char* {name} ="))]
            return [" ".join(s.replace("\\n", "").split()) for s in re.findall(r'"([^"]*)"', block)]

        cube = util.slurp(os.path.join(util.ROOT, "mods", "keylayout", "Vendor_484b_Product_1101.kl"), text=True)
        self.assertEqual(sorted(axis_lines(cube)), sorted(literal("kCubeLayout")))
        generic = os.path.join(util.AOSP, "frameworks", "base", "data", "keyboards", "Generic.kl")
        if os.path.isfile(generic):
            self.assertEqual(axis_lines(util.slurp(generic, text=True)), literal("kGenericLayout"))


class Docs(util.TestCase):
    def test_abxy_swap_and_rumble_are_explained(self):
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        hotkeys = util.slurp(os.path.join(util.ROOT, "HOTKEYS.md"), text=True)
        for text in (readme, hotkeys):
            self.assertIn("ABXY Swap", text)
            self.assertIn("by position", text)
        self.assertRegex(readme, r"on player 1, in every app and\s+emulator")
        self.assertIn("Vibration Device", readme)

    def test_the_virtual_pad_is_an_xbox_wireless_controller(self):
        """The README says so: per-model profiles in apps are shared with a real Xbox pad."""
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        self.assertIn("Xbox Wireless Controller", readme)
        self.assertIn("045e:0b13", readme)
        (manager,) = texts_or_skip(self, ("GamepadManager.cpp",))
        # padmerge56: the identity is fixed (Thimsy Player 1, 045e:0b13), and nothing reads the old settings.
        # Player 1's device is created with that identity: its name from the slot, 045e:0b13 from the constants
        # (VirtualGamepad::createDevice's set overload), the same call every slot makes.
        self.assertIn("const int vid = kIdentityVid;\n    const int pid = kIdentityPid;", manager)
        self.assertIn("android::padslots::slotName(1)", manager)
        (vg,) = texts_or_skip(self, ("VirtualGamepad.cpp",))
        self.assertIn("setup.id.vendor = 0x045e;", vg)
        self.assertIn("setup.id.product = 0x0b13;", vg)
        (header,) = texts_or_skip(self, ("GamepadManager.h",))
        self.assertIn("static constexpr int kIdentityVid = 0x045e;", header)
        self.assertIn("static constexpr int kIdentityPid = 0x0b13;", header)
        for name in ("device_pid", "device_vid", "device_name"):
            for line in manager.splitlines():
                if f"persist.gammaos.gamepad.{name}" in line:
                    # only the one-time migration reads the retired pid (to move a 02fd user's calibration)
                    self.assertIn("device_pid", line, line)
