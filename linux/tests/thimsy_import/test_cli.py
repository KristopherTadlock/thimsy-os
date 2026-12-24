"""cli.py: each device gets its own model and file.

The device-tree shapes are ROCKNIX's at tag 20261202: the RG55G1's sound card with a `model` of its
own, the H700's rev6-panel trees that include the kernel's, the Gameforce Ace's patch by `diff -N`."""

from __future__ import annotations

import json
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _common as c  # noqa: E402
from thimsy_import import dts  # noqa: E402

PRJ = "projects/ROCKNIX/"

SOUND_CARD_DTS = """/dts-v1/;
#include "board.dtsi"
/ {
	model = "Anbernic RG 55G1";	/* { the root's */
	compatible = "anbernic,rg55g1", "qcom,sm4450";
};
/ {
	sound {
		compatible = "qcom,sm4450-sndcard";
		model = "AnbernicRG55G1";
	};
};
&sound {
	model = "AirYPro";
	rockchip,model = "rk817";
};
"""

DIFF_N_PATCH = b"""diff -rupbN linux.orig/arch/arm64/boot/dts/rockchip/rk3588s-gameforce-ace.dts linux/arch/arm64/boot/dts/rockchip/rk3588s-gameforce-ace.dts
--- linux.orig/arch/arm64/boot/dts/rockchip/rk3588s-gameforce-ace.dts\t1970-01-01 00:00:00.000000000 +0000
+++ linux/arch/arm64/boot/dts/rockchip/rk3588s-gameforce-ace.dts\t2024-09-26 21:36:21.267779675 +0000
@@ -0,0 +1,5 @@
+/ {
+\tmodel = "GameForce ACE";
+\tjoypad: gameforce-ace-joypad {
+\t\tcompatible = "rocknix-joypad";
+\t\tjoypad-name = "GameForce ACE Gamepad";
"""


def edit(src, rel, old, new):
    p = src / rel
    text = p.read_text(encoding="utf-8")
    assert old in text, old
    p.write_bytes(text.replace(old, new).encode("utf-8"))


class DeviceTreeTest(unittest.TestCase):
    def test_a_sound_cards_model_is_not_the_devices(self):
        self.assertEqual(dts.facts(SOUND_CARD_DTS)["model"], "Anbernic RG 55G1")

    def test_a_board_file_overrides_the_model_it_includes(self):
        text = '/ {\n\tmodel = "Anbernic RG35XX Plus";\n};\n/ {\n\tmodel = "Anbernic RG35XX H";\n};\n'
        self.assertEqual(dts.facts(text)["model"], "Anbernic RG35XX H")

    def test_a_tree_a_diff_n_patch_creates_is_read(self):
        (name, text), = dts.from_patch(DIFF_N_PATCH)
        self.assertEqual(name, "rk3588s-gameforce-ace.dts")
        f = dts.facts(text)
        self.assertEqual((f["model"], f["joypad"]["name"]), ("GameForce ACE", "GameForce ACE Gamepad"))

    def test_a_tree_a_patch_only_changes_is_not_a_new_one(self):
        self.assertEqual(dts.from_patch(DIFF_N_PATCH.replace(b"@@ -0,0 +1,5", b"@@ -1,2 +1,7")), [])


class ImportTest(unittest.TestCase):
    def setUp(self):
        tmp = c.TempDir()
        self.root = tmp.__enter__()
        self.addCleanup(tmp.__exit__, None, None, None)
        self.src = c.copy_fixture(self.root)
        self.out = self.root / "out"

    def test_a_tree_that_includes_the_kernels_gets_its_device(self):
        """ROCKNIX's rev6-panel tree has no model line: it includes the kernel's board file."""
        name = "sun50i-h700-anbernic-rg35xx-plus"
        edit(self.src, PRJ + "config.xml", "    </DDR4>", "        <file>%s-rev6-panel</file>\n    </DDR4>" % name)
        (self.src / PRJ / "devices/H700/linux/dts/allwinner" / (name + "-rev6-panel.dts")).write_text(
            '#include "%s.dts"\n&panel {\n\tcompatible = "anbernic,rg35xx-plus-rev6-panel";\n};\n' % name,
            encoding="utf-8")
        code, out, err = c.run(self.out, "H700", self.src)
        self.assertEqual(code, 0, err)
        self.assertIn("no model for %s-rev6-panel, so no device.json" % name, out)
        kdts = self.root / "kernel/arch/arm64/boot/dts/allwinner"
        kdts.mkdir(parents=True)
        (kdts / (name + ".dts")).write_text('/ {\n\tmodel = "Anbernic RG35XX Plus";\n};\n', encoding="utf-8")
        code, out, err = c.run(self.out, "H700", self.src, "--kernel-src", str(self.root / "kernel"))
        self.assertEqual(code, 0, err)
        self.assertNotIn("no model for", out)
        doc = json.loads((self.out / "generated/h700/devices/anbernic-rg35xx-plus-rev6-panel.json")
                         .read_text(encoding="utf-8"))
        self.assertEqual((doc["model"], doc["model_source"]), ("Anbernic RG35XX Plus", "dts"))


if __name__ == "__main__":
    unittest.main()
