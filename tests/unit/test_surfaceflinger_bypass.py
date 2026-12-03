"""One layer for a monitor in DPU1's bypass (build 43, bug 3: hakuX at 2560x1440 rebooted the Cube).
A mode wider than 1920 runs the second display controller in bypass (scripts/sprd_drm.py P2), which
shows one hardware layer. Two device layers there (a game's SurfaceView over its window) hung it
until the watchdog reset the Cube; with HW overlays off the same game ran (dp_dock_findings.md 13).
So SurfaceFlinger composes every layer of such a monitor on the GPU into the one client target.
The width rule is GammaDpuBypass.h, which the patch creates; its host test
(tests/fixtures/sf_bypass/GammaDpuBypass_test.cpp) runs here with g++. Its use is checked in the
patch's text.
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
CE = SF + "CompositionEngine/"
HEADER = SF + "GammaDpuBypass.h"
TEST = os.path.join(util.TESTS, "fixtures", "sf_bypass", "GammaDpuBypass_test.cpp")


class DpuBypass(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.slurp(PATCH, text=True)
        cls.sections = audio.sections(cls.patch)
        cls.header = arrangement.new_file(cls.patch, HEADER)

    def hunks(self, path):
        return post_hunks(self.sections[path])

    def assertInHunk(self, needle, path):
        self.assertTrue(any(needle in h for h in self.hunks(path)), needle)

    def function(self, path, signature):
        """The body of the function SIGNATURE starts, as the patched PATH has it."""
        hunk = next(h for h in self.hunks(path) if signature in h)
        body = hunk[hunk.index(signature):]
        return body[:body.index("\n}\n") + 3]

    def test_host_test(self):
        """1920 and narrower keep the normal mode; 1921 and wider (1440p, 4K, DCI 4K) run in bypass."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        self.assertIsNotNone(self.header, "the patch doesn't create " + HEADER)
        work = tempfile.mkdtemp(prefix="thimsy-sf-")
        try:
            with open(os.path.join(work, "GammaDpuBypass.h"), "w", encoding="utf-8") as f:
                f.write(self.header)
            exe = os.path.join(work, "bypass")
            self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", nano.GTEST,
                                    "-I", work, TEST, "-o", exe], timeout=300))
            proc = self.assertOk(util.run([exe]))
        finally:
            util.rmtree(work)
        self.assertRegex(proc.stdout, r"\n3 tests, 0 failed\n$")
        for name in ("NarrowModesKeepTheNormalMode", "WiderModesRunInBypass", "UsableInConstantExpressions"):
            self.assertIn("[       OK ] GammaDpuBypass.%s\n" % name, proc.stdout)

    def test_header_stands_alone(self):
        """Only <cstdint>, so the host test runs the shipped file; SurfaceFlinger.h includes it."""
        self.assertEqual(re.findall(r"#include .*", self.header), ["#include <cstdint>"])
        self.assertIn("constexpr int32_t kNormalMaxWidth = 1920;\n", self.header)
        self.assertIn("constexpr bool bypass(int32_t width) {\n    return width > kNormalMaxWidth;\n}\n",
                      self.header)
        self.assertInHunk('#include "GammaDpuBypass.h"\n#include "GammaMonitorWatch.h"\n'
                          '#include "GammaRgbSampler.h"\n', SF + "SurfaceFlinger.h")

    def test_the_width_is_the_drivers(self):
        """P2 sends exactly the modes wider than kNormalMaxWidth to bypass: dpu_modeset compares the
        mode's width (w8) with it and takes the normal mode when lower or the same (b.ls)."""
        drm = util.load_script("sprd_drm")
        self.assertTrue(drm.WIDE)
        self.assertIn(drm.P2, drm.WIDE_PATCHES)
        cmp, branch = drm.P2[2][:2]
        self.assertEqual(cmp & 0xffc003ff, 0x7100011f)   # cmp w8, #imm12 (subs wzr, w8, #imm12)
        width = int(re.search(r"kNormalMaxWidth = (\d+);", self.header).group(1))
        self.assertEqual((cmp >> 10) & 0xfff, width)
        self.assertEqual(branch & 0xff00001f, 0x54000009)   # b.ls
        self.assertIn("    if (gammadpu::bypass(display.getWidth()) ||\n"
                      "        gammadpu::bypass(display.getActiveMode().modePtr->getWidth())) {\n",
                      self.function(SF + "SurfaceFlinger.cpp", "bool SurfaceFlinger::gammaNeedsSingleLayer("))

    def test_every_layer_is_client(self):
        """The output's flag forces client composition for each of its layers on every frame, as the
        4:2:0 mode and mirror mode do, a blurring layer included."""
        out = CE + "src/Output.cpp"
        self.assertInHunk("    bool forceClientComposition = mLayerRequestingBackgroundBlur != nullptr ||\n"
                          "            getState().thimsyMirror || getState().thimsyYuv420 == ThimsyYuv420::ClientTarget ||\n"
                          "            getState().thimsySingleLayer;\n", out)
        self.assertInHunk("        if (mLayerRequestingBackgroundBlur == layer && !getState().thimsyMirror &&\n"
                          "            getState().thimsyYuv420 == ThimsyYuv420::Off && !getState().thimsySingleLayer) {\n"
                          "            forceClientComposition = false;\n", out)
        setter = self.function(out, "void Output::setThimsySingleLayer(bool singleLayer) {")
        self.assertEqual(setter, "void Output::setThimsySingleLayer(bool singleLayer) {\n"
                                 "    if (getState().thimsySingleLayer == singleLayer) return;\n"
                                 "    editState().thimsySingleLayer = singleLayer;\n"
                                 "    dirtyEntireOutput();\n}\n")
        self.assertInHunk("    bool thimsySingleLayer{false};\n",
                          CE + "include/compositionengine/impl/OutputCompositionState.h")
        self.assertInHunk('    dumpVal(out, "thimsySingleLayer", thimsySingleLayer);\n',
                          CE + "src/OutputCompositionState.cpp")
        self.assertInHunk("    virtual void setThimsySingleLayer(bool) = 0;\n",
                          CE + "include/compositionengine/Output.h")
        self.assertInHunk("    void setThimsySingleLayer(bool) override;\n",
                          CE + "include/compositionengine/impl/Output.h")
        self.assertInHunk("    MOCK_METHOD(void, setThimsySingleLayer, (bool));\n",
                          CE + "include/compositionengine/mock/Output.h")

    def test_set_on_every_frame(self):
        """composite() sets it for each output it composes, after the mirror and 4:2:0 rules, and a
        change redoes every layer's composition in the same frame (a mode switch while a game runs)."""
        self.assertInHunk("                    mVisibleRegionsDirty = true;   // every layer's composition changes\n"
                          "                }\n"
                          "                // GammaOS: a monitor in DPU1's bypass gets one layer, the client target.\n"
                          "                const bool singleLayer = device && gammaNeedsSingleLayer(*device);\n"
                          "                if (display->getState().thimsySingleLayer != singleLayer) {\n"
                          "                    mVisibleRegionsDirty = true;   // every layer's composition changes\n"
                          "                }\n"
                          "                display->setThimsySingleLayer(singleLayer);\n"
                          "                refreshArgs.outputs.push_back(display);\n", SF + "SurfaceFlinger.cpp")
        self.assertInHunk("    bool gammaNeedsSingleLayer(const DisplayDevice&) const REQUIRES(mStateLock, kMainThreadContext);\n",
                          SF + "SurfaceFlinger.h")
        # In composite()'s loop over the outputs, which runs before the frame's geometry is decided
        # (updatingGeometryThisFrame, further down in composite()), so a change takes effect at once.
        self.assertRegex(self.patch, r"\n@@ [^\n]* @@ CompositeResultsPerDisplay SurfaceFlinger::composite\(\n"
                                     r"(?:[ +-][^\n]*\n)*?\+                display->setThimsySingleLayer\(singleLayer\);\n")

    def test_every_external_display_and_mode(self):
        """Any external display, in Mirror, Docked or Dual Screen, for any app: no property or
        display-mode gate. The pending and desired modes count, so the frame that starts a mode
        switch is already one layer, and the display's own width until it is recreated."""
        body = self.function(SF + "SurfaceFlinger.cpp", "bool SurfaceFlinger::gammaNeedsSingleLayer(")
        self.assertIn("mPhysicalDisplays.get(*idOpt).transform(&PhysicalDisplay::isInternal).value_or(true)", body)
        self.assertNotIn("gammaIsMonitor", body)
        self.assertNotIn("GetProperty", body)
        self.assertNotIn("GetBoolProperty", body)
        self.assertNotIn("isPoweredOn", body)
        self.assertIn("display.getPendingMode()", body)
        self.assertIn("gammadpu::bypass(pendingOpt->mode.modePtr->getWidth())", body)
        self.assertIn("const auto desiredOpt = display.getDesiredMode();\n"
                      "    return desiredOpt && gammadpu::bypass(desiredOpt->mode.modePtr->getWidth());\n}\n", body)
        self.assertEqual(sum(h.count("gammaNeedsSingleLayer(") for h in self.hunks(SF + "SurfaceFlinger.cpp")), 2)


if __name__ == "__main__":
    import unittest
    unittest.main()
