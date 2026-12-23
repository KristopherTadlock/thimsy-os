"""A dock removed while the device sleeps in Dual Screen goes back to a single screen (dockwake52, owner build 51
finding: "removing a dock while the device is asleep in dual screen mode does not change it back to single screen mode,
and the menu is inaccessible").

SurfaceFlinger hears of an unplug only after the wake, so the monitor is still listed with its connector reading
disconnected, and Nano took it for a second built-in panel (and for display 0). The decisions run on the host
(NanoDisplayTarget_test.cpp, NanoDockState_test.cpp, test_nano_units.test_dock_removed_while_asleep); this file pins
the wiring a host build cannot run. There is no Dual Screen on Linux, so nothing to match there.
"""
from tests.unit import test_dual_screen as dual

NANO = dual.NANO
OVERLAY = NANO + "NanoMenuOverlay.cpp"
LAYER = NANO + "platform/firmware/SfOverlay.cpp"
SECOND = NANO + "platform/firmware/SfSecondScreens.cpp"
SF = NANO + "NanoDisplayTargetSf.h"
RESCUE = NANO + "rescue/nano_rescue.cpp"


class DockWake(dual.Sections):
    def test_a_listed_monitor_with_nothing_on_its_connector_is_a_ghost_not_a_panel(self):
        sf = self.left(SF)
        self.assertIn("d.ghost = isGhostMonitor(external, connected, hasInfo, dual) || (external && ghostNamed(ghostProp, id.value));", sf)
        self.assertIn("&& !d.ghost;", sf)
        # It does not count as a monitor in use either.
        self.assertIn("if (!d.internal && !d.ghost) return true;", sf)
        render = dual.function(self.left(SECOND), "static bool nanoInternalDisplay(const PhysicalDisplayId& id) {")
        self.assertIn("!nanodisplay::isGhostMonitor(external, connected, hasInfo, two)", render)
        # nano-rescue sees the change of the list, so its menu layer follows too.
        self.assertIn('(d.ghost ? "g" : d.internal ? "p" : "m")', self.left(RESCUE))

    def test_every_look_works_the_screens_out_from_the_live_displays(self):
        follow = dual.function(self.left(LAYER), "void NanoMenu::followDisplay0() {")
        self.assertIn("nanodock::derive(c, mainScreenNow() == \"panel\", mDualPanel,", follow)
        self.assertIn("if (!screens.keepDual) setDualPanel(screens.dual,", follow)
        self.assertIn("nanodock::secondScreenGone(mDualPanel, screens)", follow)
        self.assertIn("mMonitorSecond = screens.monitorSecond;", follow)
        # The look is not skipped for the ghost: only when no display shows anything (asleep).
        self.assertIn("if (c.target < 0 || !c.shown) return;", follow)

    def test_the_second_screens_state_goes_with_it(self):
        ov = self.left(OVERLAY)
        setdual = dual.function(ov, "void NanoMenu::setDualPanel(bool on, uint64_t id) {")
        self.assertIn("uiToPanel(false);", setdual)
        self.assertIn("releaseSecondarySurfaces();", setdual)
        self.assertIn("mOverlayPendingShow = true;", setdual)
        # An app on the second screen ends when no second screen is left and the connector reads empty.
        tick = dual.function(ov, "void NanoMenu::panelAppTick() {")
        self.assertIn("leaving = strcmp(mode, \"dual\") != 0 || !nanomonitor::monitorConnected();", tick)
