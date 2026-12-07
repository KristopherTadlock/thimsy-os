"""The overlay's suspend, Close Game / Close App and the CPU Quick Menu (nano-rescue), PLAN.md sections 1, 2
and 4: Nano's pure modules and their AOSP tests (test/unit/*_test.cpp, test/e2e/NanoRescue_e2e_test.cpp),
built with g++ against tests/fixtures/nano_gtest from the files patches/thimsy/0001-thimsy.patch creates, as
test_nano_units.py builds Nano's other helpers. The end-to-end test is the GPU lock itself: a fake overlay
thread blocked inside its "GPU call" on a real heartbeat file, with the real stall detector, menu, drawing
and actions behind fakes for SurfaceFlinger, binder and init.

Text checks on the patch cover the wiring a host build can't: nano-rescue links no EGL or GLES, init starts
it in Nano mode with the shared /dev/nano, the overlay writes the heartbeat and hands raises to it, the
setting is in both settings trees, the overlay's Close row and dialog, PhoneWindowManager's focus rule, and
the translations of every new string.
"""
import json
import re

from tests import util
from tests.unit import test_nano_units as units
from tests.unit import test_screen_arrangement as arrangement

NANO = units.NANO
PATCH = units.PATCH
# Every header of the rescue modules: each program gets them all (they include one another).
# NanoOverlayPause.h holds nano-144's suspend plan and request rules since W34-1 (NanoSuspendPlan.h, folded
# into the shared pause: the firmware GamePause's appctl driver).
HEADERS = ("NanoFocus.h", "NanoCloseLabel.h", "NanoConfirm.h", "NanoOverlayPause.h", "NanoPackageMatch.h",
           "NanoRetroArchCmd.h", "NanoRescueShm.h", "NanoGpuStall.h", "NanoRescueMenu.h", "NanoRescueInput.h",
           "NanoCpuRaster.h", "NanoBitmapFont.h", "NanoRescueCore.h", "NanoRescueAsyncSurface.h",
           "NanoRescueProcs.h")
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
    "cpuraster": (("NanoCpuRaster.cpp",), "test/unit/NanoCpuRaster_test.cpp"),
    "rescue_e2e": (("NanoCpuRaster.cpp", "NanoRescueCore.cpp"), "test/e2e/NanoRescue_e2e_test.cpp"),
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
    "game locks up the graphics.", "DS game", "Quick Menu", "Resume", "Restart", "Power Off", "No", "Yes")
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
                           "Focus.ADrasticNanoSessionIsTheNativeGame", "Focus.SystemPackagesNeverHaveFocus")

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
        self.run_program("rescueinput")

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
                           "CpuRaster.AFull1080pFrameIsFast")

    def test_gpu_lock_end_to_end(self):
        """The GPU lock: a game holds the GPU, the overlay's frame never comes, the CPU Quick Menu opens,
        freezes the game, and Close (after Yes) kills it, through system_server or directly when that is
        stuck too; blind when SurfaceFlinger is stuck."""
        self.expect_passed(self.run_program("rescue_e2e"), "RescueE2E.AGpuLockedGameIsClosedFromTheCpuQuickMenu",
                           "RescueE2E.SystemServerStuckTooKillsTheGameDirectly",
                           "RescueE2E.AnOverlayThatStaysStuckAfterTheCloseIsRestarted",
                           "RescueE2E.BlindModeStillClosesWithARightA", "RescueE2E.AHealthyOverlayIsNeverReplaced",
                           "RescueE2E.TheSmallestPanelFitsTheMenuAndDialog")

    def test_a_stuck_display_never_stops_the_recovery_controls(self):
        """SurfaceFlinger stuck inside the menu's buffer call (dequeue or post): only the render thread
        waits; input, the blind timer and Close go on (and with no buffer at all)."""
        self.expect_passed(self.run_program("rescue_e2e"), "RescueE2E.ADisplayStuckInABufferCallStillTakesTheClose",
                           "RescueE2E.AHealthyDisplayGetsTheMenuFromTheRenderThread",
                           "RescueE2E.NoBufferAtAllStillGoesBlind")

    def test_suspend_timeouts_and_refusals(self):
        """A suspend with no answer is still resumed; a refused close kills nothing."""
        self.expect_passed(self.run_program("rescue_e2e"), "RescueE2E.ASuspendWithNoAnswerIsStillResumed",
                           "RescueE2E.ARefusedCloseKillsNothing")


class Wiring(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.slurp(PATCH, text=True)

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
        self.assertIn("nanorescuecore::AsyncSurface surface(backend, backend.geometry(), [] {", src)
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
        self.assertLess(thaw.index("unfreezeBinder(pid)"), thaw.index("freezeNative(pid, false)"))
        self.assertIn("resumeWhenAnswering(f.pkg, at)", thaw)
        # The overlay's Close goes through the firmware GamePause since W34-1 (its appctl driver).
        pause = self.shipped(NANO + "/platform/firmware/GamePause.cpp")
        self.assertIn("if (nanoappctl::closeFallbackAllowed(st)) {", pause)

    def test_the_unit_tests_build_the_rescue_sources(self):
        bp = self.shipped(BP)
        unit = self.module(bp, "gammaos_nano_unit_tests")
        for src in ("NanoCpuRaster.cpp", "NanoRescueCore.cpp"):
            self.assertIn(f'"{src}"', unit)
        e2e = self.module(bp, "gammaos_nano_rescue_e2e_tests")
        self.assertIn('"test/e2e/NanoRescue_e2e_test.cpp"', e2e)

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
        text = self.shipped(PWM)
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
