"""A monitor that shows nothing new (test 43, item dualscreens). The vendor composer commits nothing
for a display with no layers ("No job to commit"), so the monitor kept its last frame: with Main
Screen = Built-in Screen in Dual Screen, the monitor (the second screen) showed a frozen image until
Main Screen went back to the monitor. And once, Dual Screen to Docked left the monitor black until
the dock was plugged in again. SurfaceFlinger now gives an empty monitor one black layer after 2 s,
and switches a monitor that shows nothing at all off and on at the composer, as a sleep and a wake
do. The rules are GammaMonitorWatch.h, which the patch creates; its host test
(tests/fixtures/sf_monitor/GammaMonitorWatch_test.cpp) runs here with g++. SurfaceFlinger.cpp's
use of it is checked in the patch's text.
"""
import os
import re
import shutil
import tempfile

from tests import util
from tests.unit import test_monitor_audio as audio
from tests.unit import test_nano_units as nano
from tests.unit import test_screen_arrangement as arrangement
from tests.unit.test_surfaceflinger_vsync import post_hunks

PATCH = arrangement.PATCH
SF = "frameworks/native/services/surfaceflinger/"
HEADER = SF + "GammaMonitorWatch.h"
TEST = os.path.join(util.TESTS, "fixtures", "sf_monitor", "GammaMonitorWatch_test.cpp")
TESTS = ("Constants", "TheLastFrameStaysThroughAGameStart", "AnEmptyMonitorTurnsBlack",
         "TheBackdropGoesWhenSomethingShows", "NoBackdropForAMonitorOffOrMirroring",
         "RefusedFramesWithALayer", "AFrameWithNoLayerIsNoRefusal",
         "APendingFenceNeedsTimeAndLaterFrames", "AStoppedVsyncAloneIsNoStall", "TwoTriesTenSecondsApart",
         "FramesThatReachTheScreenGiveTheTriesBack", "AStallEndsAHealthyRun", "StallNames")


class MonitorWatch(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.slurp(PATCH, text=True)
        cls.sections = audio.sections(cls.patch)
        cls.header = arrangement.new_file(cls.patch, HEADER)
        cls.cpp = post_hunks(cls.sections[SF + "SurfaceFlinger.cpp"])
        cls.h = post_hunks(cls.sections[SF + "SurfaceFlinger.h"])

    def assertInHunk(self, needle, hunks):
        self.assertTrue(any(needle in h for h in hunks), needle)

    def function(self, signature):
        """The body of the SurfaceFlinger.cpp function SIGNATURE starts, as the patch has it."""
        hunk = next(h for h in self.cpp if signature in h)
        body = hunk[hunk.index(signature):]
        return body[:body.index("\n}\n") + 3]

    def test_host_test(self):
        """The backdrop's timing and the recovery's triggers, tries and reset."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        self.assertIsNotNone(self.header, "the patch doesn't create " + HEADER)
        work = tempfile.mkdtemp(prefix="thimsy-sf-")
        try:
            with open(os.path.join(work, "GammaMonitorWatch.h"), "w", encoding="utf-8") as f:
                f.write(self.header)
            exe = os.path.join(work, "monitor")
            self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", nano.GTEST,
                                    "-I", work, TEST, "-o", exe], timeout=300))
            proc = self.assertOk(util.run([exe]))
        finally:
            util.rmtree(work)
        self.assertRegex(proc.stdout, r"\n%d tests, 0 failed\n$" % len(TESTS))
        for name in TESTS:
            self.assertIn("[       OK ] GammaMonitorWatch.%s\n" % name, proc.stdout)

    def test_header_stands_alone(self):
        """Only <cstdint>, so the host test runs the shipped file; SurfaceFlinger.h includes it."""
        self.assertEqual(re.findall(r"#include .*", self.header), ["#include <cstdint>"])
        for line in ("constexpr Nsecs kEmptyHold = 2'000'000'000;", "constexpr uint32_t kRefusedFrames = 120;",
                     "constexpr Nsecs kPendingTooLong = 2'000'000'000;", "constexpr uint32_t kPendingFrames = 30;",
                     "constexpr Nsecs kRetry = 10'000'000'000;", "constexpr int kMaxTries = 2;"):
            self.assertIn(line, self.header)
        self.assertInHunk('#include "GammaDpuBypass.h"\n#include "GammaMonitorWatch.h"\n'
                          '#include "GammaRgbSampler.h"\n', self.h)
        self.assertInHunk("std::unordered_map<PhysicalDisplayId, GammaMonitor> mGammaMonitors "
                          "GUARDED_BY(kMainThreadContext);\n", self.h)

    def test_the_backdrop_in_each_frame(self):
        """Decided before the layer stacks are built (so they are rebuilt for it), put under every
        other layer of the frame, and looked at again after the frame."""
        self.assertInHunk("    gammaPrepareBackdrops(refreshArgs);\n"
                          "    refreshArgs.updatingOutputGeometryThisFrame = mVisibleRegionsDirty;\n", self.cpp)
        self.assertInHunk("    const auto layers = moveSnapshotsToCompositionArgs(refreshArgs, kCursorOnly);\n"
                          "    gammaAddBackdrops(refreshArgs);\n", self.cpp)
        self.assertInHunk("    mCompositionEngine->present(refreshArgs);\n"
                          "    moveSnapshotsFromCompositionArgs(refreshArgs, layers);\n"
                          "    gammaAfterBackdrops();\n", self.cpp)
        prepare = self.function("void SurfaceFlinger::gammaPrepareBackdrops(")
        self.assertIn("gammamonitor::due(it->second.backdrop, now)", prepare)
        self.assertIn("        mVisibleRegionsDirty = true;\n", prepare)

    def test_the_backdrop_is_one_black_layer(self):
        """A solid opaque black colour over the monitor's whole layer stack, first in the frame's
        layers (the bottom), so an opaque app over the whole monitor hides it."""
        add = self.function("void SurfaceFlinger::gammaAddBackdrops(")
        for line in ("        s.color.r = 0.0f;\n", "        s.color.g = 0.0f;\n", "        s.color.b = 0.0f;\n",
                     "        s.color.a = 1.0f;\n", "        s.isOpaque = true;\n", "        s.alpha = 1.f;\n",
                     "        s.compositionType = aidl::android::hardware::graphics::composer3::Composition::"
                     "SOLID_COLOR;\n",
                     "        s.outputFilter.layerStack = device->getLayerStack();\n",
                     "        s.outputFilter.toInternalDisplay = false;\n",
                     "        const FloatRect bounds = device->getLayerStackSpaceRect().toFloatRect();\n",
                     "        refreshArgs.layers.insert(refreshArgs.layers.begin(), monitor.backdropFE);\n"):
            self.assertIn(line, add)
        self.assertIn("if (!monitor.backdrop.shown) continue;", add)

    def test_only_an_empty_monitor_that_is_on(self):
        """A monitor switched on, enabled and not mirroring; the backdrop doesn't count as something
        on it; its release fences are dropped each frame; a monitor that just became empty is looked
        at again once the hold has passed."""
        after = self.function("void SurfaceFlinger::gammaAfterBackdrops(")
        self.assertIn("const bool eligible = display && device->getPowerMode() == hal::PowerMode::ON &&\n"
                      "                display->getState().isEnabled && !gammaIsMirror(*device) &&\n"
                      "                device->getLayerStack() != ui::INVALID_LAYER_STACK;", after)
        self.assertIn("if (&layer->getLayerFE() != backdrop) ++others;", after)
        # Moved out each frame, so the fences don't pile up (a bare call would move nothing).
        self.assertIn("CompositionResult released{monitor.backdropFE->stealCompositionResult()};", after)
        self.assertIn("gammamonitor::onComposed(monitor.backdrop, now, eligible, others)", after)
        self.assertIn("}, gammamonitor::kEmptyHold + ms2ns(20));", after)
        self.assertIn("if (idOpt && gammaIsMonitor(*idOpt)) mGammaMonitors.try_emplace(*idOpt);", after)

    def test_each_monitor_present_is_watched(self):
        self.assertInHunk("        auto fenceTime = targeter->setPresentFence(std::move(presentFence));\n"
                          "        gammaWatchPresent(id, fenceTime);   // GammaOS: a monitor that shows nothing\n"
                          "        if (fenceTime->isValid()) {\n"
                          "            presentFences.try_emplace(id, std::move(fenceTime));\n", self.cpp)
        watch = self.function("void SurfaceFlinger::gammaWatchPresent(")
        self.assertIn("if (getHwComposer().hasCapability(Capability::PRESENT_FENCE_IS_NOT_RELIABLE)) return;",
                      watch)
        self.assertIn("if (!device || !gammaIsMonitor(id)) return;", watch)
        self.assertIn("gammamonitor::onPresented(monitor.recovery, hasLayers, fence->isValid())", watch)
        self.assertIn("display->getOutputLayerCount() > 0", watch)

    def test_the_check_runs_each_frame_but_not_while_retraining(self):
        self.assertInHunk("    gammaCheckMonitorVsync();\n    gammaCheckMonitorFrames();\n", self.cpp)
        check = self.function("void SurfaceFlinger::gammaCheckMonitorFrames(")
        self.assertIn("gammamonitor::pendingTooLong(now, monitor.pendingAt, monitor.framesAfter)", check)
        self.assertIn("if (mGammaVsyncGrace.count(id)) continue;   // retraining after a switch or a power-on",
                      check)
        self.assertIn("if (gammamonitor::tryRecover(monitor.recovery, now)) stalls.emplace_back(id, *stall);",
                      check)
        self.assertIn("gammamonitor::onSignalled(monitor.recovery, now);", check)

    def test_a_monitor_whose_vsync_stopped_is_tried_first(self):
        """The vsync watchdog switches the monitor off and on before it gives its vsync up, but only
        when its frames don't reach the screen either."""
        fn = self.function("void SurfaceFlinger::gammaCheckMonitorVsync(")
        self.assertIn("            if (gammamonitor::vsyncStallShowsNothing(now, pendingSince, "
                      "watch.recovery.refused) &&\n"
                      "                gammamonitor::tryRecover(watch.recovery, now)) {\n"
                      "                recover.push_back(id);\n                continue;\n            }\n"
                      "            mGammaVsyncBroken.insert(id);\n", fn)
        self.assertIn("watch.pendingFence->getSignalTime() == Fence::SIGNAL_TIME_PENDING", fn)
        self.assertIn("    for (const auto id : recover) {\n"
                      "        gammaRecoverMonitor(id, gammamonitor::Stall::NoVsync);\n    }\n}\n", fn)

    def test_the_recovery_is_a_sleep_and_wake_at_the_composer(self):
        """Off and on at the composer only (Android keeps the display on), a new grace for its first
        vsync, its vsync asked for again, and a full frame."""
        fn = self.function("void SurfaceFlinger::gammaRecoverMonitor(")
        self.assertIn("if (!display || display->getPowerMode() != hal::PowerMode::ON || !gammaIsMonitor(id)) "
                      "return;", fn)
        off = fn.index("getHwComposer().setPowerMode(id, hal::PowerMode::OFF);")
        on = fn.index("getHwComposer().setPowerMode(id, hal::PowerMode::ON);")
        self.assertLess(off, on)
        self.assertGreater(fn.index("gammaStartVsyncGrace(id, /*switched=*/false);"), on)
        for line in ("mGammaVsyncBroken.erase(id);", "requestHardwareVsync(id, enable);",
                     "mScheduler->resyncToHardwareVsync(id, kAllowToEnable, activeMode.get());",
                     "mVisibleRegionsDirty = true;", "scheduleComposite(FrameHint::kActive);"):
            self.assertIn(line, fn)
        self.assertNotIn("setPowerModeInternal", fn)
        self.assertIn('"GammaOS: monitor %s shows nothing (%s); switching it off and on (%d of %d)"', fn)

    def test_the_panel_switched_off_gives_the_monitor_a_frame(self):
        self.assertInHunk("        // from this point on, SF will stop drawing on this display\n"
                          "        // GammaOS: the panel switched off beside a monitor (Dual Screen to Docked): "
                          "the monitor gets\n"
                          "        // a frame now, so one that shows nothing is noticed (gammaCheckMonitorFrames).\n"
                          "        if (isInternalDisplay) scheduleComposite(FrameHint::kNone);\n", self.cpp)


if __name__ == "__main__":
    import unittest
    unittest.main()
