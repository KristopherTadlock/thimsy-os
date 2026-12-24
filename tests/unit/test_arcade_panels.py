"""tools/controller-art/arcade_panels.py: the arcade panel drawings of Nano's button map
(arcade_controls_plan.md 7.4, phase 4).

The generator's label rules are the existing panels': from arcade6's and neogeo's geometry it writes
their controllers.json entries exactly as the patch has them. The patch carries the ten new drawings
and their entries exactly as the generator writes them (a stale drawing fails here), each anchor's
shape is in its SVG under the anchor's id, and the SVGs use only the two tones the panel recolours.
"""
import importlib.util
import json
import os
import re
import shutil
import tempfile

from tests import util
from tests.unit import test_screen_arrangement as arrangement

NANO = "frameworks/base/cmds/gammaos-nano"
CTL = NANO + "/ps3xmb/controllers"
TOOL = os.path.join(util.ROOT, "tools", "controller-art", "arcade_panels.py")


def load_tool():
    spec = importlib.util.spec_from_file_location("arcade_panels", TOOL)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class ArcadePanels(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tool = load_tool()
        cls.patch = util.slurp(arrangement.PATCH, text=True)
        cls.catalog_text = arrangement.new_file(cls.patch, CTL + "/controllers.json")
        cls.catalog = json.loads(cls.catalog_text)

    def test_label_rules_are_the_existing_panels(self):
        for ident, panel in self.tool.reference_panels().items():
            have = self.catalog["drawings"][ident]
            self.assertEqual(have, panel.entry(have["file"]), ident)

    def test_patch_has_the_drawings_as_written(self):
        work = tempfile.mkdtemp(prefix="thimsy-panels-")
        try:
            ctl = os.path.join(work, "ps3xmb", "controllers")
            os.makedirs(os.path.join(ctl, "svg"))
            with open(os.path.join(ctl, "controllers.json"), "w", encoding="utf-8", newline="") as f:
                f.write(self.catalog_text)
            for p in self.tool.panels():
                svg = arrangement.new_file(self.patch, CTL + "/svg/%s.svg" % p.id)
                self.assertIsNotNone(svg, p.id)
                with open(os.path.join(ctl, "svg", p.id + ".svg"), "w", encoding="utf-8", newline="") as f:
                    f.write(svg)
            self.assertEqual([], self.tool.write(work, check=True))
        finally:
            shutil.rmtree(work, ignore_errors=True)

    def test_anchors_and_tones(self):
        names = [p.id for p in self.tool.panels()]
        self.assertEqual(["arcade1", "arcade2", "arcade3", "arcade4", "twinstick", "dial", "trackball", "lightgun",
                          "driving", "flight"], names)
        for p in self.tool.panels():
            svg = p.svg()
            self.assertEqual({"#EDEDED", "#2E2E2E"}, set(re.findall(r"#[0-9A-Fa-f]{6}", svg)), p.id)
            entry = self.catalog["drawings"][p.id]
            for a in entry["anchors"]:
                if a["kind"] != "dpad-dir":
                    self.assertIn('id="%s"' % a["id"], svg, (p.id, a["id"]))
                # Every label point is beside the body, on its side.
                lx, ly = a["label"]
                body = entry["body"]
                side = a["side"]
                self.assertTrue((side == "w" and lx < body[0]) or (side == "e" and lx > body[2])
                                or (side == "n" and ly < body[1]) or (side == "s" and ly > body[3]), (p.id, a))
            lb = entry["labelBounds"]
            self.assertAlmostEqual((lb[2] - lb[0]) / (lb[3] - lb[1]), entry["aspectWithLabels"], places=3)
        driving = {a["id"] for a in self.catalog["drawings"]["driving"]["anchors"]}
        self.assertLessEqual({"wheel", "pedal-gas", "pedal-brake", "btn-gear", "btn-coin", "btn-start"}, driving)

    def test_attribution(self):
        """The new drawings are credited as the project's art (ATTRIBUTION.md, CC BY-NC 4.0)."""
        text = util.slurp(os.path.join(util.ROOT, "ATTRIBUTION.md"), text=True)
        self.assertIn("tools/controller-art/arcade_panels.py", text)
