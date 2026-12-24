"""SurfaceFlinger's monitor vsync watchdog (refresh_matching_plan.md 5.5, phase 1). After a mode
switch, a connect or a power-on, a monitor gets a 10 s grace for its first hardware vsync; a grace
that ends without one turns vsync off and on, and only 3 s later is the monitor's vsync given up
on. Before, a monitor that took 3 s to show a picture after a switch was paced from predicted vsync
until it was unplugged (test 42 B4, A1, A2, q1440, T3).
The timing is GammaVsyncWatch.h, which the patch creates; its host test
(tests/fixtures/sf_vsync/GammaVsyncWatch_test.cpp) runs here with g++. SurfaceFlinger.cpp's use of it
is checked in the patch's text.
"""
import os
import re
import shutil
import tempfile

from tests import util
from tests.unit import test_monitor_audio as audio
from tests.unit import test_nano_units as nano
from tests.unit import test_screen_arrangement as arrangement

PATCH = arrangement.PATCH
SF = "frameworks/native/services/surfaceflinger/"
WATCH = SF + "GammaVsyncWatch.h"
TEST = os.path.join(util.TESTS, "fixtures", "sf_vsync", "GammaVsyncWatch_test.cpp")


def post_hunks(section_lines):
    """The section's hunks as the patched file has them (context and + lines, without their first
    character), one string each."""
    out, hunk = [], None
    for line in section_lines:
        if line.startswith("@@"):
            hunk = []
            out.append(hunk)
        elif hunk is not None and line[:1] in (" ", "+"):
            hunk.append(line[1:])
    return ["\n".join(h) + "\n" for h in out]


class VsyncWatch(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.slurp(PATCH, text=True)
        cls.sections = audio.sections(cls.patch)
        cls.cpp = post_hunks(cls.sections[SF + "SurfaceFlinger.cpp"])
        cls.h = post_hunks(cls.sections[SF + "SurfaceFlinger.h"])

    def assertInHunk(self, needle, hunks):
        self.assertTrue(any(needle in h for h in hunks), needle)

    def test_host_test(self):
        """GammaVsyncWatch.h's rules: no trip during the grace, the toggle before broken, the first
        vsync ends the grace (not one timestamped before it began), the plain 3 s rule without one."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        text = arrangement.new_file(self.patch, WATCH)
        self.assertIsNotNone(text, "the patch doesn't create " + WATCH)
        work = tempfile.mkdtemp(prefix="thimsy-sf-")
        try:
            with open(os.path.join(work, "GammaVsyncWatch.h"), "w", encoding="utf-8") as f:
                f.write(text)
            exe = os.path.join(work, "watch")
            self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", nano.GTEST,
                                    "-I", work, TEST, "-o", exe], timeout=300))
            proc = self.assertOk(util.run([exe]))
        finally:
            util.rmtree(work)
        self.assertRegex(proc.stdout, r"\n8 tests, 0 failed\n$")
        for name in ("NoGraceTripsAfterThreeSeconds", "GraceSetOnASwitchAndAtConnect", "NoTripDuringTheGrace",
                     "TogglesBeforeBroken", "FirstVsyncEndsTheGrace", "AVsyncAfterTheToggleEndsItToo",
                     "AVsyncFromBeforeTheSwitchDoesNotEndIt", "ATimestampOnAnotherClockCountsWhenItCame"):
            self.assertIn("[       OK ] GammaVsyncWatch.%s\n" % name, proc.stdout)

    def test_header_stands_alone(self):
        """Only <cstdint>: SurfaceFlinger's types stay out, so the host test runs the shipped file."""
        text = arrangement.new_file(self.patch, WATCH)
        self.assertEqual(re.findall(r"#include .*", text), ["#include <cstdint>"])
        self.assertIn("constexpr Nsecs kStale = 3'000'000'000;", text)
        self.assertIn("constexpr Nsecs kGrace = 10'000'000'000;", text)
        self.assertInHunk('#include "GammaRgbSampler.h"\n#include "GammaVsyncWatch.h"\n', self.h)
        self.assertInHunk("std::unordered_map<PhysicalDisplayId, gammavsync::Grace> mGammaVsyncGrace\n"
                          "            GUARDED_BY(mGammaVsyncMutex);\n", self.h)

    def test_grace_on_a_switch_a_connect_and_a_power_on(self):
        """A same-size switch starts it once the mode is the active one, as do a new display and a
        power-on. A new size recreates the display (a connect and a power-on for this): a given-up
        monitor is tried again before that, so the power-on enables its vsync, and the grace starts
        again as a switch after it. Only a switch toggles vsync at the composer, with an enable
        first (HWComposer thinks vsync is off on a recreated display)."""
        self.assertInHunk("    display.finalizeModeChange(activeMode.modePtr->getId(), "
                          "activeMode.modePtr->getVsyncRate(),\n"
                          "                               activeMode.fps);\n"
                          "    gammaStartVsyncGrace(displayId, /*switched=*/true);\n", self.cpp)
        self.assertInHunk("        state.physical->activeMode = activeMode.modePtr.get();\n"
                          "        {   // GammaOS: tried again, so the recreated display's power-on enables its vsync\n"
                          "            std::lock_guard lock(mGammaVsyncMutex);\n"
                          "            mGammaVsyncBroken.erase(displayId);\n"
                          "        }\n"
                          "        processDisplayChangesLocked();\n"
                          "        // GammaOS: the recreated display started a grace as for a connect; it is a switch.\n"
                          "        gammaStartVsyncGrace(displayId, /*switched=*/true);\n", self.cpp)
        self.assertInHunk("        updateDisplayDelayLocked(physical->id);\n"
                          "        gammaStartVsyncGrace(physical->id, /*switched=*/false);", self.cpp)
        self.assertInHunk("                it->second = systemTime();\n            }\n        }\n"
                          "        gammaStartVsyncGrace(displayId, /*switched=*/false);\n", self.cpp)
        fn = next(h for h in self.cpp if "void SurfaceFlinger::gammaStartVsyncGrace(" in h)
        body = fn[fn.index("void SurfaceFlinger::gammaStartVsyncGrace("):]
        body = body[:body.index("\n}\n") + 3]
        self.assertIn("    if (!gammaIsMonitor(id)) return;\n", body)
        self.assertIn("        mGammaVsyncGrace[id] = gammavsync::start(now, switched);\n", body)
        self.assertIn("        if (switched) mGammaVsyncBroken.erase(id);\n", body)
        self.assertIn("        if (enabled) it->second = now;\n", body)
        self.assertIn("    if (switched && enabled) gammaToggleVsync(id);\n}\n", body)
        self.assertInHunk("void SurfaceFlinger::gammaToggleVsync(PhysicalDisplayId id) {\n"
                          "    getHwComposer().setVsyncEnabled(id, hal::Vsync::ENABLE);\n"
                          "    getHwComposer().setVsyncEnabled(id, hal::Vsync::DISABLE);\n"
                          "    getHwComposer().setVsyncEnabled(id, hal::Vsync::ENABLE);\n}\n", self.cpp)
        self.assertInHunk("    void gammaToggleVsync(PhysicalDisplayId) EXCLUDES(mGammaVsyncMutex);\n", self.h)
        # 4 calls, the monitor recovery's (test_surfaceflinger_monitor.py) and itself
        self.assertEqual(sum(h.count("gammaStartVsyncGrace(") for h in self.cpp), 6)
        self.assertEqual(sum(h.count("gammaToggleVsync(") for h in self.cpp), 3)   # 2 calls and itself

    def test_the_watchdog_uses_it(self):
        """The first vsync is recorded where every vsync is, with the composer's timestamp; the check
        waits during a grace, toggles at its end, logs the first vsync's time, and forgets the grace
        with the monitor."""
        self.assertInHunk("            mGammaLastHwVsync[*displayIdOpt] = now;\n"
                          "            if (const auto grace = mGammaVsyncGrace.find(*displayIdOpt);\n"
                          "                grace != mGammaVsyncGrace.end()) {\n"
                          "                gammavsync::onVsync(grace->second, now, timestamp);\n", self.cpp)
        self.assertInHunk("        return gammavsync::check(grace == mGammaVsyncGrace.end() ? nullptr : "
                          "&grace->second, now,\n", self.cpp)
        self.assertInHunk("            if (v == Verdict::Broken) candidates.push_back(id);\n"
                          "            if (v == Verdict::Toggle) toggles.push_back(id);\n", self.cpp)
        self.assertInHunk("            mGammaVsyncGrace[id].toggledAt = now;\n"
                          "            mGammaVsyncEnabledAt[id] = now;\n", self.cpp)
        self.assertInHunk("              to_string(id).c_str(), ns2s(gammavsync::kGrace));\n"
                          "        gammaToggleVsync(id);\n", self.cpp)
        self.assertInHunk('        ALOGI("GammaOS: first vsync from monitor %s %" PRId64 " ms after its %s"', self.cpp)
        self.assertInHunk("            if (verdict(id) != Verdict::Broken) continue;   // one came meanwhile\n",
                          self.cpp)
        self.assertInHunk("    mGammaVsyncNotMonitor.erase(id);\n    mGammaVsyncGrace.erase(id);\n}\n", self.cpp)
        self.assertInHunk("            mGammaVsyncEnabledAt.erase(id);\n            mGammaVsyncGrace.erase(id);\n",
                          self.cpp)
        added = audio.added(self.sections[SF + "SurfaceFlinger.cpp"])
        self.assertNotIn("stale(id)", added)
        self.assertNotIn("ms2ns(3000)", added)


if __name__ == "__main__":
    import unittest
    unittest.main()
