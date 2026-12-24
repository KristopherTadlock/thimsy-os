"""A dock removed while the device sleeps in Dual Screen goes back to a single screen (dockwake52, owner build 51
finding: "removing a dock while the device is asleep in dual screen mode does not change it back to single screen mode,
and the menu is inaccessible").

SurfaceFlinger hears of an unplug only after the wake, so the monitor is still listed with its connector reading
disconnected, and Nano took it for a second built-in panel (and for display 0). The decisions run on the host
(NanoDisplayTarget_test.cpp, NanoDockState_test.cpp, test_nano_units.test_dock_removed_while_asleep); this file pins
the wiring a host build cannot run. There is no Dual Screen on Linux, so nothing to match there.
"""
import os

from tests import util
from tests.unit import test_dual_screen as dual

NANO = dual.NANO
OVERLAY = NANO + "NanoMenuOverlay.cpp"
RENDER = NANO + "NanoMenuRender.cpp"
SF = NANO + "NanoDisplayTargetSf.h"
RESCUE = NANO + "rescue/nano_rescue.cpp"


def nano_source(name):
    with open(os.path.join(util.ROOT, "nano", name), encoding="utf-8") as f:
        return f.read()


class DockWake(dual.Sections):
    def test_a_listed_monitor_with_nothing_on_its_connector_is_a_ghost_not_a_panel(self):
        sf = self.left(SF)
        self.assertIn("d.ghost = isGhostMonitor(external, connected, hasInfo, dual) || (external && ghostNamed(ghostProp, id.value));", sf)
        self.assertIn("&& !d.ghost;", sf)
        render = dual.function(self.left(RENDER), "static bool nanoInternalDisplay(const PhysicalDisplayId& id) {")
        self.assertIn("!nanodisplay::isGhostMonitor(external, connected, hasInfo, two)", render)
        # nano-rescue sees the change of the list, so its menu layer follows too.
        self.assertIn('(d.ghost ? "g" : d.internal ? "p" : "m")', self.left(RESCUE))

    def test_every_look_works_the_screens_out_from_the_live_displays(self):
        follow = dual.function(self.left(OVERLAY), "void NanoMenu::followDisplay0() {")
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
        self.assertIn("leaving = strcmp(mode, \"dual\") != 0 || !nanodisplay::monitorConnected();", tick)

    def test_no_layer_follows_its_screen_to_a_blanked_layer_stack(self):
        # Around sleep a device with two built-in screens (the RG DS) blanks them one after the other. A layer moved
        # to the blanked layer stack is on no screen until Nano's next look after the wake.
        overlay, menu = (nano_source(n) for n in ("NanoMenuOverlay.cpp", "NanoMenu.cpp"))
        follow = dual.function(overlay, "void NanoMenu::followDisplay0() {")
        self.assertIn("if (nanodisplay::followStack(mAppliedLayerStack, state.layerStack.id)) {", follow)
        # The bottom screen's layer, looked at from the main loop.
        self.assertIn("&& nanodisplay::followStack(mSecondaryAppliedLayerStacks[i], state.layerStack.id)) {", menu)
        self.assertNotIn("state.layerStack.id != mSecondaryAppliedLayerStacks", menu)
        # The built-in screen's beside a monitor (Dual Screen).
        tick = dual.function(overlay, "void NanoMenu::dualPanelTick() {")
        self.assertIn("st.layerStack != ui::INVALID_LAYER_STACK) {", tick)
