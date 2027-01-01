"""cli.py: each device gets its own model and file, and an input that is wrong stops the import.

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
DTB = "      <file>rk3566-anbernic-rg-arc-s</file>\n"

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

    def refused(self, *extra):
        """The import stops with exit 2 and writes nothing; its message."""
        before = c.tree_bytes(self.out)
        code, _o, err = c.run(self.out, "RK3566", self.src, *extra)
        self.assertEqual(code, 2, err)
        self.assertEqual(c.tree_bytes(self.out), before)
        return err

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

    def test_two_device_trees_with_one_id_stop(self):
        edit(self.src, PRJ + "config.xml", DTB, DTB + DTB.replace("rk3566-", "rk3566s-"))
        err = self.refused()
        self.assertIn("rk3566s-anbernic-rg-arc-s", err)
        self.assertIn("the id anbernic-rg-arc-s", err)

    def test_a_fragment_or_kernel_that_is_not_there_stops(self):
        """Else the import passes with the conformance check off, or with devices missing."""
        self.assertIn("no kernel fragment there", self.refused("--fragment", str(self.root / "linux.dd")))
        (self.root / "empty").mkdir()
        self.assertIn("no kernel fragment there", self.refused("--fragment", str(self.root / "empty")))
        self.assertIn("--kernel-src", self.refused("--kernel-src", str(self.root / "linux-7.3")))

    def test_a_firmware_list_the_shell_computes_stops(self):
        """Read as absent, it would leave the family without its extra firmware."""
        edit(self.src, PRJ + "devices/RK3566/options", 'FIRMWARE="extra-firmware"', 'FIRMWARE="$(get_firmware)"')
        self.assertIn("FIRMWARE=$(get_firmware) needs the shell", self.refused())

    def test_a_damaged_record_of_a_refreshed_series_stops(self):
        self.assertEqual(c.run(self.out, "RK3566", self.src)[0], 0)
        rj = self.out / "generated/rk3566/rocknix.json"
        rj.write_bytes(b"<<<<<<< HEAD\n" + rj.read_bytes())
        self.assertIn("cannot be read", self.refused())

    def test_a_module_cfg80211_keeps_the_built_in_regulatory_database(self):
        """RK3566's config has cfg80211 built in; as our module, its database stays in the kernel."""
        frag, critical = self.root / "f.fragment", self.root / "critical.conf"
        critical.write_text("[all]\nCONFIG_EROFS_FS=y\n", encoding="utf-8")
        frag.write_text("CONFIG_EROFS_FS=y\nCONFIG_CFG80211=m\n", encoding="utf-8")
        code, _o, err = c.run(self.out, "RK3566", self.src, "--fragment", str(frag),
                              "--critical", str(critical), "--accept-guards")
        self.assertEqual(code, 0, err)
        text = (self.out / "generated/rk3566/linux-firmware.fragment").read_text(encoding="utf-8")
        self.assertIn("regulatory.db regulatory.db.p7s", text)

    def test_the_regulatory_database_follows_the_kernel_we_build(self):
        """RK3326's config has cfg80211 as a module; built in by our fragment, it needs its database."""
        frag, critical = self.root / "f.fragment", self.root / "critical.conf"
        critical.write_text("[all]\nCONFIG_EROFS_FS=y\n", encoding="utf-8")
        edit(self.src, PRJ + "devices/RK3566/linux/linux.aarch64.conf", "CONFIG_CFG80211=y", "CONFIG_CFG80211=m")
        for ours, built_in in (("", False), ("CONFIG_CFG80211=y\n", True)):
            with self.subTest(ours=ours):
                frag.write_text("CONFIG_EROFS_FS=y\n" + ours, encoding="utf-8")
                code, _o, err = c.run(self.out, "RK3566", self.src, "--fragment", str(frag),
                                      "--critical", str(critical), "--accept-guards")
                self.assertEqual(code, 0, err)
                text = (self.out / "generated/rk3566/linux-firmware.fragment").read_text(encoding="utf-8")
                self.assertEqual("regulatory.db" in text, built_in)


if __name__ == "__main__":
    unittest.main()
