"""A dock removed while the device sleeps in Dual Screen: the platform learns the monitor is gone although the
vendor composer never says so (dockghost52, owner build 51 finding, after dockwake52 was not enough).

The device log of 2026-12-14 shows the unplug in the kernel and in Nano, and no hotplug-out from the composer ever, so
SurfaceFlinger, system_server and display 0 keep the monitor and the built-in panel stays off. Nano publishes whether
the USB-C partner has the DisplayPort alternate mode (sys.gammaos.dock.dpalt); LocalDisplayAdapter removes the
monitor's display device as a hotplug-out would once that has been gone for GONE_MS. The decisions run on the host
(GammaosDockGhostCheck, NanoUsbGuard_test.cpp); this file compiles and runs the check and pins the wiring a host
build cannot run. There is no Dual Screen on Linux, so nothing to match there.
"""
import os
import re
import tempfile

from tests import util
from tests.unit import test_dual_screen as dual
from tests.unit import test_monitor_audio as monaudio
from tests.unit import test_screen_arrangement as arrangement

NANO = dual.NANO
REL_GHOST = arrangement.REL_DISPLAY + "/GammaosDockGhost.java"
REL_CHECK = NANO + "test/java/GammaosDockGhostCheck.java"
REL_ADAPTER = arrangement.REL_DISPLAY + "/LocalDisplayAdapter.java"
REL_MTP = NANO + "NanoMenuMtp.cpp"
REL_GUARD = NANO + "NanoUsbGuard.h"
PROP = "sys.gammaos.dock.dpalt"


def method(text, signature):
    """The body of the member method whose definition starts with SIGNATURE (4-space indent)."""
    start = text.index(signature)
    return text[start:text.index("\n    }\n", start)]


class DockGhost(dual.Sections):
    def test_check_passes(self):
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts")
        work = tempfile.mkdtemp(prefix="thimsy-dockghost-")
        try:
            patch = util.thimsy_patch(text=True)
            sources = []
            for rel in (REL_GHOST, REL_CHECK):
                text = arrangement.new_file(patch, rel)
                self.assertIsNotNone(text, f"the patch doesn't create {rel}")
                sources.append(os.path.join(work, os.path.basename(rel)))
                with open(sources[-1], "w", encoding="utf-8") as f:
                    f.write(text)
            classes = os.path.join(work, "classes")
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", classes] + sources, timeout=300))
            proc = self.assertOk(util.run([java, "-cp", classes, "com.android.server.display.GammaosDockGhostCheck"]))
            self.assertIn("all passed", proc.stdout)
        finally:
            util.rmtree(work)

    def test_nano_and_system_server_agree_on_the_property(self):
        patch = util.thimsy_patch(text=True)
        ghost = arrangement.new_file(patch, REL_GHOST)
        self.assertIsNotNone(ghost)
        self.assertEqual(monaudio.java_constant(ghost, "ALT_PROP"), PROP)
        self.assertIn(f'constexpr const char* kDpAltProp = "{PROP}";', self.left(REL_GUARD))

    def test_nano_publishes_the_flag_not_the_connector(self):
        tick = dual.function(self.left(REL_MTP), "void NanoMenu::dockTick() {")
        # From the same look that logs "the dock or monitor changed", on the boot clock (runs asleep).
        self.assertIn("mDpAlt.look(dpAltMode,", tick)
        self.assertIn("clock_gettime(CLOCK_BOOTTIME, &bt);", tick)
        self.assertIn("if (!alt.empty() && property_set(usbguard::kDpAltProp, alt.c_str()) != 0) {\n"
                      "            mDpAlt.notSet();", tick)
        # What the Nano before said is read before this one's first look replaces it.
        self.assertLess(tick.index("mDpAlt.carryOn(before);"), tick.index("mDpAlt.look("))
        self.assertLess(tick.index("dockedNow(&dpLink, &dpAltMode)"), tick.index("mDpAlt.look("))

    def test_the_adapter_removes_through_the_hotplug_out_path_and_adds_through_the_hotplug_in_path(self):
        ad = self.left(REL_ADAPTER)
        check = method(ad, "    private void gammaosDockCheckLocked() {")
        self.assertIn("tryConnectDisplayLocked(id);", check)
        self.assertIn('gammaosDockRemoveLocked(id, device, watch, "DisplayPort link/alt mode lost for "', check)
        self.assertIn("while HWC reported nothing", check)
        # dock53: the flag path, the detach check and the wake gate share one removal.
        remove = method(ad, "    private void gammaosDockRemoveLocked(")
        self.assertIn("tryDisconnectDisplayLocked(id);", remove)
        self.assertIn('"GammaOS: monitor gone: " + why + "; removing it (display "', remove)
        self.assertIn("watch.removedHere();", remove)
        self.assertIn("gammaosDockGhostLocked(id, true);", remove)
        # The panel's frames are not composed twice: the gone monitor is switched off, off the lock.
        self.assertIn("getHandler().post(() -> {", remove)
        self.assertIn("SurfaceControl.POWER_MODE_OFF", remove)
        # The boot clock, as Nano stamps it.
        self.assertIn("SystemClock.elapsedRealtime()", check)
        # A monitor is watched from the device's add; the composer's own hotplug-out ends the watch.
        self.assertIn("gammaosDockConnectedLocked(device);", ad)
        self.assertRegex(ad, r"tryDisconnectDisplayLocked\(physicalDisplayId\);\n\s*"
                                   r"gammaosDockDisconnectedLocked\(physicalDisplayId\);")
        # Armed only while a monitor device exists or one removed here waits; the interval comes from
        # Watch.pollMs (1 s with a device, 30 s while a removed one waits). These asserts pin the
        # wiring text; the interval's logic is run by GammaosDockGhostCheck.
        arm = method(ad, "    private void gammaosArmDockCheckLocked() {")
        self.assertIn("if (delay == 0) return;", arm)
        self.assertIn(".pollMs(reading, present)", arm)
        self.assertIn("postDelayed(mGammaosDockCheck, delay)", arm)

    def test_the_choices_are_left_alone(self):
        # Nothing here writes the mode or the Main Screen: a re-plug is Dual Screen with the same roles.
        text = self.left(REL_ADAPTER)
        start = text.index("// GammaOS (dockghost52")
        block = text[start:text.index("static int getPowerModeForState", start)]
        # The only property written is the ghost's name for Nano (review 52), never a choice.
        self.assertEqual(re.findall(r"SystemProperties\.set\(([A-Za-z_.]+)", block),
                         ["GammaosDockGhost.GHOST_PROP", "GammaosDockGhost.GHOST_PROP"])
        self.assertNotRegex(block, r"persist\.gammaos\.display")
        ghost = arrangement.new_file(util.thimsy_patch(text=True), REL_GHOST)
        self.assertIsNotNone(ghost)
        self.assertNotIn("SystemProperties", ghost)

    def test_the_ghost_handling_in_nano_stays(self):
        # dockwake52's Nano side is the second line of defence.
        self.assertIn("d.ghost = isGhostMonitor(external, connected, hasInfo, dual) || (external && ghostNamed(ghostProp, id.value));",
                      self.left(NANO + "NanoDisplayTargetSf.h"))


class GhostAcrossRestart(dual.Sections):
    def test_a_removed_monitor_stays_removed_after_a_system_server_restart(self):
        """Review 52: SurfaceFlinger outlives system_server, so a monitor removed here is still listed at the next
        start: while Nano's flag shows no monitor (0, or 1: the dock alone, READD's rule) it is not added, and is
        watched as removed; otherwise the stale property is cleared."""
        text = self.left(REL_ADAPTER)
        start = text.index("final String ghost = SystemProperties.get(GammaosDockGhost.GHOST_PROP, \"\");")
        body = text[start:text.index("if (ghostKept) gammaosArmDockCheckLocked();", start)]
        self.assertIn("if (!ghostKept && reading != null && !reading.monitor", body)
        self.assertIn("watch.removedHere();", body)
        self.assertIn('if (!ghostKept && !ghost.isEmpty()) SystemProperties.set(GammaosDockGhost.GHOST_PROP, "");', body)
