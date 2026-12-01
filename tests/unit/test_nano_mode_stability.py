"""Nano mode stability (build 43 owner bug fixes, item nanomode). Four crashes and hangs seen on the
Cube on 2026-11-27 to 29:

- A stale SystemUI activity (WifiDebuggingActivity) came forward under a finished app in Nano mode.
  SystemUI crashed at once there, so the screen stayed gray with no focus. Any record of an app
  that never runs in Nano mode is now finished when it comes forward, and the next task or Nano's
  home comes forward instead.
- A HOME start reached Android's launcher (Trebuchet), which crash-looped about three times a
  second. NanoProcessGuard now refuses it in Nano mode, and Nano's home fallback shows Nano.
- system_server aborted in PointerChoreographer: "There is no mouse controller created for display
  0". A mouse event for a display without a controller now gets one, as in Android 15.
- SurfaceFlinger aborted on an fdsan error: the NV12 converter's wait() still owned the fence fd
  that Mali closed inside eglCreateSyncKHR. The fd is now released before the call.

Reads the sections of patches/thimsy/0001-thimsy.patch. The inputflinger cases run in the AOSP
build's inputflinger_tests.
"""
import re

from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_screen_arrangement as arrangement

PATCH = arrangement.PATCH
SERVER = "frameworks/base/services/core/java/com/android/server/"
GUARD = SERVER + "gammaos/NanoProcessGuard.java"
SUPERVISOR = SERVER + "wm/ActivityTaskSupervisor.java"
RWC = SERVER + "wm/RootWindowContainer.java"
IF = "frameworks/native/services/inputflinger/"
CHOREOGRAPHER = IF + "PointerChoreographer.cpp"
CHOREOGRAPHER_TEST = IF + "tests/PointerChoreographer_test.cpp"
CONVERTER = "frameworks/native/services/surfaceflinger/CompositionEngine/src/ThimsyYuv420Converter.cpp"
CHOREOGRAPHER_TESTS = ("MouseEventBeforeTheDeviceIsKnownCreatesPointerController",
                       "MouseEventForAnotherDisplayCreatesPointerControllerThere",
                       "TouchpadEventBeforeTheDeviceIsKnownCreatesPointerController")


class NanoMode(dual.Sections):
    def test_androids_launcher_never_runs_in_nano_mode(self):
        guard = arrangement.new_file(util.slurp(PATCH, text=True), GUARD)
        self.assertIn('public static final String LAUNCHER3 = "com.android.launcher3";', guard)
        self.assertIn("public static final Set<String> EXTRA = Set.of(SEEDVAULT, LAUNCHER3);", guard)

    def test_a_refused_apps_record_is_finished_when_it_comes_forward(self):
        body = self.left(SUPERVISOR)
        # The first thing it does, before any process lookup or start.
        self.assertRegex(body, r"void startSpecificActivity\(ActivityRecord r, boolean andResume, "
                               r"boolean checkConfig\) \{\n(\s+//.*\n)+\s+if \(com\.android\.server\.gammaos\."
                               r"NanoProcessGuard\.refusesNow\(r\.packageName\)\) \{")
        guard = body.index("NanoProcessGuard.refusesNow(r.packageName)")
        self.assertLess(guard, body.index("mService.getProcessController("))
        branch = body[guard:body.index("// Is this activity's application already running?")]
        # Posted out of the resume pass, under the lock; then the next one is resumed.
        self.assertRegex(branch, r"mService\.mH\.post\(\(\) -> \{\n\s+synchronized \(mService\.mGlobalLock\) \{\n"
                                 r"\s+if \(r\.finishing \|\| r\.attachedToProcess\(\)\) return;\n"
                                 r"\s+r\.finishIfPossible\(")
        self.assertIn("mRootWindowContainer.resumeFocusedTasksTopActivities();", branch)
        self.assertRegex(branch, r"\}\);\n\s+return;\n\s+\}\n\s*$")
        self.assertIn('NanoProcessGuard.shouldLog("finish " + component,', branch)

    def test_nano_mode_shows_nano_instead_of_androids_home(self):
        body = self.left(RWC)
        nano = body.index('Slog.i(TAG, "GammaOS Nano: no Android home in Nano mode, showing Nano");')
        # After every Nano branch (the last, the locked user's, returns false), right before the
        # standard home is resolved.
        home = body.index("if (taskDisplayArea == getDefaultTaskDisplayArea()", nano)
        self.assertRegex(body, r"return false;\n\s+\}\n\n(\s+//.*\n)+\s+if \(minimalBoot\) \{\n"
                               r"\s+Slog\.i\(TAG, \"GammaOS Nano: no Android home")
        self.assertLess(nano, home)
        branch = body[body.rindex("if (minimalBoot) {", 0, nano):home]
        self.assertRegex(branch, r"if \(!nanoRaiseOverlay\(\)\) \{\n\s+showNanoBlankOverlay\(\);\n"
                                 r'\s+android\.os\.SystemProperties\.set\("sys\.gammaos\.nano\.restart", "1"\);\n'
                                 r"\s+\}\n\s+return true;\n\s+\}")


class Input(dual.Sections):
    def test_no_abort_for_a_display_without_a_mouse_controller(self):
        body = self.left(CHOREOGRAPHER)
        self.assertIn("auto it = mMousePointersByDisplay.find(displayId);", body)
        self.assertNotIn("LOG_ALWAYS_FATAL", body)
        self.assertRegex(body, r"if \(it == mMousePointersByDisplay\.end\(\)\) \{\n(\s+//.*\n)+"
                               r"\s+LOG\(WARNING\) << \"There is no mouse controller created for display \" << "
                               r"displayId\n\s+<< \": creating one\";\n"
                               r"\s+it = mMousePointersByDisplay\n\s+\.try_emplace\(displayId, "
                               r"getMouseControllerConstructor\(displayId\)\)\n\s+\.first;\n\s+\}")
        # The removed line is the abort, and nothing else in the file changes.
        removed = [l[1:].strip() for l in self.section(CHOREOGRAPHER)
                   if l.startswith("-") and not l.startswith("---")]
        self.assertEqual(removed, ["LOG_ALWAYS_FATAL_IF(it == mMousePointersByDisplay.end(),",
                                   '"There is no mouse controller created for display %d", displayId);'])

    def test_inputflinger_tests_for_the_aosp_build(self):
        t = self.added(CHOREOGRAPHER_TEST)
        for name in CHOREOGRAPHER_TESTS:
            self.assertIn(f"TEST_F(PointerChoreographerTest, {name}) {{", t)
        self.assertEqual(t.count("assertPointerControllerCreated(ControllerType::MOUSE);"), 4)
        self.assertFalse([l for l in self.section(CHOREOGRAPHER_TEST)
                          if l.startswith("-") and not l.startswith("---")])


class SurfaceFlinger(dual.Sections):
    def test_the_fence_fd_is_let_go_before_the_driver_takes_it(self):
        text = arrangement.new_file(util.slurp(PATCH, text=True), CONVERTER)
        body = text[text.index("    void wait(base::unique_fd fd) {"):text.index("    // As SkiaGLRenderEngine::flush.")]
        self.assertIn("const EGLint attribs[] = {EGL_SYNC_NATIVE_FENCE_FD_ANDROID, fd.release(), EGL_NONE};", body)
        self.assertNotIn("fd.get(), EGL_NONE", body)
        # After eglCreateSyncKHR the fd is never used again: the waits there use the dup.
        after = body[body.index("eglCreateSyncKHR("):]
        self.assertNotIn("fd.get()", after.replace("cpuFd.get()", ""))
        self.assertEqual(re.findall(r"sync_wait\((\w+)\.get\(\), -1\);", after), ["cpuFd", "cpuFd"])
        # A driver that fails once is not asked again.
        self.assertIn("cpuWaitsOnly = true;", after)
        self.assertRegex(body, r"if \(cpuWaitsOnly\) \{\n\s+sync_wait\(fd\.get\(\), -1\);\n\s+return;\n\s+\}")
