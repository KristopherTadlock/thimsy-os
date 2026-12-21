"""Phase 2a: the RK3566 import and what the hardware pack needs to build it.

Checks the committed tree only (no Buildroot, no download): the import is
complete and from one ROCKNIX tag, the hardware target names it once, the
kernel and U-Boot downloads have hashes (BR2_DOWNLOAD_FORCE_CHECK_HASHES), the
built-in firmware reaches the kernel tree, and rkbin's file names are ones
Buildroot's rkbin pin has. DECISIONS.md P2A-1 to P2A-6.
"""
from __future__ import annotations

import json
import re
import sys
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(LINUX / "tools"))

import defconfig  # noqa: E402

GEN = LINUX / "generated" / "rk3566"
GPL = LINUX / "gpl" / "generated" / "rk3566"
EXT = "$(BR2_EXTERNAL_THIMSY_PATH)/"

# rkbin at Buildroot 2026.08.2's pin (package/rockchip-rkbin, f43a462e): the
# RK3568 DDR and BL31 files of bin/rk35, listed from that tree on 2026-12-21.
RKBIN_PIN = "f43a462e7a1429a9d407ae52b4745033034a6cf9"
RKBIN_RK35 = {
    "rk3568_bl31_cpu3_v1.01.elf", "rk3568_bl31_l3_part_ecc_v1.00.elf", "rk3568_bl31_rt_v1.02.elf",
    "rk3568_bl31_ultra_v2.17.elf", "rk3568_bl31_v1.44.elf", "rk3568_bl32_v2.15.bin",
    "rk3568_ddr_1056MHz_D3_LP3_eyescan_v1.23.bin", "rk3568_ddr_1056MHz_v1.23.bin",
    "rk3568_ddr_1332MHz_v1.23.bin", "rk3568_ddr_1560MHz_D4_LP4_4x_eyescan_v1.23.bin",
    "rk3568_ddr_1560MHz_v1.23.bin", "rk3568_ddr_920MHz_v1.23.bin",
}


def merged(target: str) -> dict:
    """The target's merged settings: symbol -> value (None for 'is not set')."""
    tree = defconfig.Tree(LINUX)
    m = tree.merge(target)
    out = {}
    for s in m.settings.values():
        v = s.value
        if v is not None and len(v) >= 2 and v[0] == v[-1] == '"':
            v = v[1:-1]
        out[s.symbol] = v
    return out


def hash_lines(path: Path) -> dict:
    out = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        s = line.strip()
        if s and not s.startswith("#"):
            algo, digest, name = s.split()
            out[name] = (algo, digest)
    return out


class ImportTest(unittest.TestCase):
    def test_one_tag_everywhere(self):
        rj = json.loads((GEN / "rocknix.json").read_text(encoding="utf-8"))
        tag, commit = rj["tag"], rj["commit"]
        self.assertRegex(tag, r"^\d{8}$", "a released ROCKNIX tag, never next (Q30)")
        for name in ("catalog.json", "firmware.json", "guards.json"):
            doc = json.loads((GEN / name).read_text(encoding="utf-8"))
            self.assertEqual(doc.get("rocknix_tag", doc.get("tag")), tag, name)
            self.assertEqual(doc.get("rocknix_commit", doc.get("commit")), commit, name)
        for f in ("defconfig.fragment", "linux-firmware.fragment"):
            self.assertIn("ROCKNIX %s (%s)" % (tag, commit[:12]), (GEN / f).read_text(encoding="utf-8"))
        self.assertIn("tag %s, commit %s" % (tag, commit), (GPL / "PROVENANCE").read_text(encoding="utf-8"))

    def test_every_patch_and_tree_says_where_it_came_from(self):
        series = (GPL / "linux" / "series").read_text(encoding="utf-8").split()
        self.assertTrue(series)
        on_disk = sorted(p.relative_to(GPL / "linux" / "patches").as_posix()
                         for p in (GPL / "linux" / "patches").rglob("*.patch"))
        self.assertEqual(sorted(series), on_disk)
        rj = json.loads((GEN / "rocknix.json").read_text(encoding="utf-8"))
        for rel in series:
            head = (GPL / "linux" / "patches" / rel).read_text(encoding="utf-8").split("\n", 1)[0]
            self.assertIn("Thimsy-Import-Provenance: ROCKNIX ", head, rel)
            self.assertIn("(tag %s)" % rj["tag"], head, rel)
        for p in sorted((GPL / "dts").rglob("*.dts*")):
            self.assertIn("Thimsy-Import-Provenance: ROCKNIX ", p.read_text(encoding="utf-8")[:600], p.name)
        self.assertIn("Thimsy-Import-Provenance: ROCKNIX ", (GPL / "linux" / "config").read_text(encoding="utf-8")[:400])

    def test_the_arcs_are_in_the_import(self):
        frag = (GEN / "defconfig.fragment").read_text(encoding="utf-8")
        dts = re.search(r'^BR2_LINUX_KERNEL_INTREE_DTS_NAME="([^"]*)"', frag, re.M).group(1).split()
        for dev in ("anbernic-rg-arc-d", "anbernic-rg-arc-s"):
            self.assertIn("rockchip/rk3566-" + dev, dts)
            self.assertTrue((GEN / "devices" / (dev + ".json")).is_file(), dev)
            board = json.loads((LINUX / "board/rk3566/devices" / (dev + ".json")).read_text(encoding="utf-8"))
            self.assertIn(board["dtb"][:-len(".dtb")], dts)


class HardwareTargetTest(unittest.TestCase):
    def setUp(self):
        self.m = merged("thimsy_rk3566_hw")

    def test_nothing_is_missing(self):
        info = defconfig.Tree(LINUX)
        m = info.merge("thimsy_rk3566_hw")
        self.assertEqual(defconfig.missing_paths(info, m), [])

    def test_kernel_patches_named_once_rocknix_first_then_thimsy(self):
        hw = (LINUX / "configs/fragments/hw-rk3566.fragment").read_text(encoding="utf-8")
        self.assertNotRegex(hw, r"(?m)^BR2_LINUX_KERNEL_PATCH=")
        self.assertNotRegex(hw, r"(?m)^BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES=")
        dirs = self.m["BR2_LINUX_KERNEL_PATCH"].split()
        self.assertEqual(dirs[-1], EXT + "gpl/board/rk3566/linux/patches")
        self.assertTrue(all(d.startswith(EXT + "gpl/generated/rk3566/linux/patches/") for d in dirs[:-1]))
        for d in dirs:
            self.assertTrue((LINUX / d[len(EXT):]).is_dir(), d)

    def test_kernel_tarball_has_a_hash(self):
        ver = self.m["BR2_LINUX_KERNEL_CUSTOM_VERSION_VALUE"]
        h = hash_lines(LINUX / "gpl/patches/linux" / ver / "linux.hash")
        name = "linux-%s.tar.xz" % ver
        self.assertIn(name, h)
        rocknix = hash_lines(GEN / "linux.hash")
        self.assertEqual(h[name], rocknix[name], "the same sum as ROCKNIX's PKG_SHA256")
        for lic in ("COPYING", "LICENSES/preferred/GPL-2.0"):
            self.assertIn(lic, h)

    def test_uboot_tarball_has_a_hash(self):
        ver = self.m["BR2_TARGET_UBOOT_CUSTOM_VERSION_VALUE"]
        h = hash_lines(LINUX / "gpl/patches/uboot" / ver / "uboot.hash")
        self.assertIn("u-boot-%s.tar.bz2" % ver, h)

    def test_rkbin_files_exist_at_buildroots_pin(self):
        for sym in ("BR2_PACKAGE_ROCKCHIP_RKBIN_TPL_FILENAME", "BR2_PACKAGE_ROCKCHIP_RKBIN_BL31_FILENAME"):
            path = self.m[sym]
            self.assertTrue(path.startswith("bin/rk35/"), path)
            self.assertIn(path[len("bin/rk35/"):], RKBIN_RK35, "%s is not in rkbin at %s" % (path, RKBIN_PIN))

    def test_builtin_firmware_reaches_the_kernel_tree(self):
        frag = (GEN / "linux-firmware.fragment").read_text(encoding="utf-8")
        files = re.search(r'^CONFIG_EXTRA_FIRMWARE="([^"]*)"', frag, re.M).group(1).split()
        if not files:
            self.skipTest("nothing built in")
        self.assertIn(EXT + "generated/rk3566/linux-firmware.fragment",
                      self.m["BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES"].split())
        if {"regulatory.db", "regulatory.db.p7s"} & set(files):
            self.assertEqual(self.m.get("BR2_PACKAGE_WIRELESS_REGDB"), "y")
        self.assertEqual(set(files) - {"regulatory.db", "regulatory.db.p7s"}, set(),
                         "a built-in file no selected package installs into /lib/firmware")
        ext = (LINUX / "external.mk").read_text(encoding="utf-8")
        self.assertIn("include $(BR2_EXTERNAL_THIMSY_PATH)/linux-extra-firmware.mk", ext)
        hook = (LINUX / "linux-extra-firmware.mk").read_text(encoding="utf-8")
        self.assertIn("LINUX_PRE_BUILD_HOOKS += THIMSY_LINUX_EXTRA_FIRMWARE", hook)
        self.assertIn("CONFIG_EXTRA_FIRMWARE_DIR", hook)

    def test_uboot_fragment_lets_a_charger_power_on(self):
        frag = (LINUX / "board/rk3566/uboot/uboot.fragment").read_text(encoding="utf-8")
        self.assertIn("# CONFIG_ROCKCHIP_RK8XX_DISABLE_BOOT_ON_POWERON is not set", frag.split("\n"))
        self.assertIn("CONFIG_BOOTDELAY=-2", frag.split("\n"))


if __name__ == "__main__":
    unittest.main()
