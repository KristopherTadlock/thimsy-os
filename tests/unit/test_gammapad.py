"""gammapad's rumble and its single instance (owner bugs 4 and 5, 2026-11-29).

Builds gammapad's host unit tests (frameworks/native/services/gammapad/test/*_test.cpp, as
patches/thimsy/0001-thimsy.patch ships them) with g++ against the GoogleTest stand-in
(tests/fixtures/nano_gtest) and small stand-ins for android-base (tests/fixtures/gammapad):
where a game's rumble goes (RumbleRoute.h), the single-instance guard (InstanceLock.h), the wake
of a docked Cube asleep under an app (DockWake.h), and the face buttons through InputTransformer (every pad by position; ABXY Swap swaps every pad). Checks
the daemon's changed files compile against the stand-ins when the AOSP tree holds what the patch
leaves there, and reads the patch's sections for the wiring: the guard runs first in main, Auto's
rumble follows the pad pressed last, a press wakes a docked Cube when Nano arms it, the Vibration
Device never resolves to gammapad's own pad, and the per-event logs are quiet. The README says what ABXY Swap does.
"""
import os
import shutil
import tempfile

from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_screen_arrangement as arrangement

PATCH = arrangement.PATCH
GP = "frameworks/native/services/gammapad"
GTEST = os.path.join(util.TESTS, "fixtures", "nano_gtest")
STUBS = os.path.join(util.TESTS, "fixtures", "gammapad")
# Each program: the sources it needs (headers and helpers) and its test.
PROGRAMS = {
    "rumble": (("RumbleRoute.h",), "test/RumbleRoute_test.cpp"),
    "instance": (("InstanceLock.h",), "test/InstanceLock_test.cpp"),
    "dockwake": (("DockWake.h",), "test/DockWake_test.cpp"),
    "transformer": (("KeyLayoutParser.h", "InputTransformer.h", "InputTransformer.cpp"),
                    "test/InputTransformer_test.cpp"),
}
# The daemon's files this fix changes, compiled against the stand-ins (-fsyntax-only), with what
# they include.
DAEMON = ("main.cpp", "ForceFeedback.cpp", "GamepadManager.cpp")
HEADERS = ("BrowserMode.h", "DockWake.h", "ForceFeedback.h", "GamepadManager.h", "InputTransformer.h", "InstanceLock.h",
           "KeyLayoutParser.h", "MouseMode.h", "RumbleRoute.h", "ScreenMapMode.h", "VirtualGamepad.h",
           "VirtualKeyboard.h", "VirtualMouse.h", "VirtualTouchscreen.h")


def texts_or_skip(case, rels):
    """The texts of gammapad's files RELS as the release ships them (arrangement.shipped_text). One
    neither the patch creates nor the AOSP tree has as the patch leaves it skips the test."""
    patch = util.slurp(PATCH, text=True)
    out = []
    for rel in rels:
        text = arrangement.shipped_text(patch, f"{GP}/{rel}")
        if text is None:
            case.skipTest(f"no copy of {rel} as the patch leaves it (an AOSP tree at {util.AOSP} synced to it)")
        out.append(text)
    return out


def write_all(work, rels, texts):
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
            exe = os.path.join(work, name)
            srcs = [os.path.join(work, r) for r in rels if r.endswith(".cpp")]
            # As gammapad's Android.bp builds it (-Wall -Werror -Wno-unused-parameter).
            self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Werror", "-Wno-unused-parameter", "-I", GTEST,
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

    def test_the_daemons_changed_files_compile(self):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        rels = list(HEADERS) + list(DAEMON)
        texts = texts_or_skip(self, rels)
        work = tempfile.mkdtemp(prefix="thimsy-gammapad-")
        try:
            write_all(work, rels, texts)
            for rel in DAEMON:
                self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Werror", "-Wno-unused-parameter",
                                        "-fsyntax-only", "-I", STUBS, "-I", work, os.path.join(work, rel)],
                                       timeout=300))
        finally:
            util.rmtree(work)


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
        self.assertIn("if (devIt->second.pad && isPadPress(ev)) mForceFeedback->setLastPad(fd, devIt->second);",
                      manager)
        self.assertIn("mForceFeedback->cancelDevice(fd, it->second);", manager)
        self.assertIn("dev.motor = isVibratorMotor(nameStr);", manager)
        ff = self.left(f"{GP}/ForceFeedback.cpp")
        self.assertIn("chooseRumbleRoute(pads, mLastPadFd, mVibrationDevice, !mDirectFFPath.empty())", ff)
        # The first captured pad with rumble no longer takes every effect.
        self.assertNotIn("findPhysicalWithFF", ff)
        self.assertNotIn("findPhysicalWithFF", self.left(f"{GP}/ForceFeedback.h"))

    def test_a_press_wakes_a_docked_cube(self):
        """Review round 3: Android does not wake on a gamepad button, so gammapad asks Nano's wake on a
        press while Nano's flag says docked and asleep outside its own sleep loop."""
        manager = self.added(f"{GP}/GamepadManager.cpp")
        self.assertIn("if (devIt->second.pad && isPadPress(ev)) dockWakeOnPress();", manager)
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
        for _, test in PROGRAMS.values():
            self.assertIn(f"diff --git a/{GP}/{test} b/{GP}/{test}", util.slurp(PATCH, text=True))


class Docs(util.TestCase):
    def test_abxy_swap_and_rumble_are_explained(self):
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        hotkeys = util.slurp(os.path.join(util.ROOT, "HOTKEYS.md"), text=True)
        for text in (readme, hotkeys):
            self.assertIn("ABXY Swap", text)
            self.assertIn("by position", text)
        self.assertRegex(readme, r"on every controller, in every app and\s+emulator")
        self.assertIn("Vibration Device", readme)

    def test_the_virtual_pad_is_an_xbox_wireless_controller(self):
        """The README says so: per-model profiles in apps are shared with a real Xbox pad."""
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        self.assertIn("Xbox Wireless Controller", readme)
        self.assertIn("045e:0b13", readme)
        (manager,) = texts_or_skip(self, ("GamepadManager.cpp",))
        self.assertRegex(manager, r'"persist\.gammaos\.gamepad\.device_name",\s*"Xbox Wireless Controller"')
        self.assertIn('GetIntProperty("persist.gammaos.gamepad.device_vid", 0x045e)', manager)
        self.assertIn('GetIntProperty("persist.gammaos.gamepad.device_pid", 0x0b13)', manager)
