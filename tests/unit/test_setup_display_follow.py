"""The setup wizard follows the screen where the platform holds the output (review fix for #44).

On Android the home's loop calls followDisplay0 in every state, the setup wizard included, so a
monitor plugged in or out during setup moves it. On Linux the move is the MonitorModes seam's
renderTick (the session's named output, followRoute, and the monitor's held mode), which the shared
monitorOutputTick runs. It ran only from externalDisplayTick, in the render pass's home branch, so the
setup wizard never moved. The wizard's branch now runs it too; on Android the seam's renderTick does
nothing (SurfaceFlinger sets the mode).

Read from Nano's sources: nothing is built or drawn here.
"""
from tests import util
from tests.unit import test_nano_units as units
from tests.unit import test_screen_arrangement as arrangement


class SetupDisplayFollow(util.TestCase):
    def sources(self, *names):
        patch = util.thimsy_patch(text=True)
        return units.sources_or_skip(self, list(names), patch)

    def test_the_setup_branch_runs_the_output_tick(self):
        render, menu, ps3, firmware = self.sources("NanoMenuRender.cpp", "NanoMenu.cpp", "NanoMenuPS3Menu.cpp",
                                                   "platform/firmware/MonitorModes.cpp")
        start = render.index("    if (mSetupWizardActive) {\n")
        branch = render[start:render.index("    } else if (mPromptStandalone) {", start)]
        code = [line.split("//", 1)[0].strip() for line in branch.split("\n")]
        self.assertIn("monitorOutputTick();", code)
        self.assertLess(code.index("monitorOutputTick();"), code.index("renderSetupWizard();"))
        # The home's branch keeps its own (through externalDisplayTick), once a frame either way.
        self.assertEqual(render.count("monitorOutputTick();"), 1)
        self.assertEqual(render.count("externalDisplayTick();"), 1)
        tick = ps3[ps3.index("void NanoMenu::externalDisplayTick() {"):]
        self.assertTrue(tick.startswith("void NanoMenu::externalDisplayTick() {\n    monitorOutputTick();\n"))
        # What the tick is: the seam's renderTick, then the home's size from the lit output.
        body = menu[menu.index("void NanoMenu::monitorOutputTick() {"):]
        body = body[:body.index("\n}\n")]
        self.assertIn("again = nanoseam::monitormodes::renderTick();\n    if (!again) return;", body)
        # Android is unchanged: its renderTick does nothing.
        self.assertRegex(firmware, r"bool renderTick\(\) \{\s*return false;\s*\}")
