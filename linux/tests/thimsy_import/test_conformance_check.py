"""E.7: a fragment that flips a Thimsy-critical option fails the conformance check;
--check reports differences without writing."""

from __future__ import annotations

import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _common as c  # noqa: E402


# The idmapped-mount options (decision OA-29), which the fixture's ROCKNIX configs leave unset.
USER_NS = "CONFIG_NAMESPACES=y\nCONFIG_USER_NS=y\n"
# The info FAT and the firmware loader (DEVICE-CATALOG.md 6.2).
VFAT = ("CONFIG_FAT_FS=y\nCONFIG_VFAT_FS=y\nCONFIG_NLS=y\nCONFIG_NLS_CODEPAGE_437=y\n"
        "CONFIG_NLS_ISO8859_1=y\nCONFIG_NLS_UTF8=y\nCONFIG_FW_LOADER=y\n")
# thimsy-sharefs's WebDAV and FTP shares (kernel-critical.d/fuse.conf, every family), which the
# fixture's H700 config leaves unset.
FUSE = "CONFIG_FUSE_FS=y\n"
# The launch cgroups, the Bluetooth loopback card and the share clients (kernel-critical.d's
# cgroup.conf, bt-audio.conf and shares.conf, every family since W40-D16a), which the fixture's
# H700 config may leave unset.
EVERY_FAMILY = ("CONFIG_CGROUPS=y\nCONFIG_SND_DRIVERS=y\nCONFIG_SND_ALOOP=m\nCONFIG_CIFS=y\nCONFIG_NLS_UTF8=y\n"
                "CONFIG_CRYPTO_CMAC=y\nCONFIG_CRYPTO_GCM=y\nCONFIG_CRYPTO_CCM=y\nCONFIG_NFS_FS=y\n"
                "CONFIG_NFS_V3=y\nCONFIG_NFS_V4=y\n")
# Compressed memory and the swap file (kernel-critical.d/swap.conf), which board/common/linux.d
# states for every board (CU-MEMORY).
EVERY_FAMILY += (c.LINUX / "board/common/linux.d/swap.fragment").read_text(encoding="utf-8")
# The programs' files on the games drive (kernel-critical.d/programs.conf), stated there too.
EVERY_FAMILY += (c.LINUX / "board/common/linux.d/programs.fragment").read_text(encoding="utf-8")


MODULE_SHARES = ("CONFIG_CIFS", "CONFIG_NFS_FS", "CONFIG_NFS_V3", "CONFIG_NFS_V4")

class ConformanceTest(unittest.TestCase):
    def test_good_fragment_passes(self):
        with c.TempDir() as tmp:
            good = (c.DATA / "good.fragment").read_text(encoding="utf-8")
            # RK3566 has the share clients as modules, which its late-modules list loads.
            small = good
            for opt in MODULE_SHARES:
                small = small.replace(opt + "=y", opt + "=m")
            for fam in c.FAMILIES:
                frag = tmp / (fam + ".fragment")
                frag.write_text(small if fam == "RK3566" else good, encoding="utf-8")
                code, out, err = c.run(tmp, fam, None, "--fragment", str(frag))
                self.assertEqual(code, 0, err)
                self.assertNotIn("conformance:", out)

    def test_flipped_option_fails_and_writes_nothing(self):
        with c.TempDir() as tmp:
            code, out, err = c.run(tmp, "RK3566", None, "--fragment", str(c.DATA / "flips-erofs.fragment"))
            self.assertEqual(code, 4)
            self.assertIn("conformance: CONFIG_EROFS_FS want y, base n, fragment n (flipped)", out)
            self.assertIn("fails the conformance check", err)
            self.assertEqual(c.tree_bytes(tmp), {})

    def test_uncovered_base_value_fails(self):
        with c.TempDir() as tmp:
            code, out, _e = c.run(tmp, "H700", None, "--fragment", str(c.DATA / "misses-erofs.fragment"))
            self.assertEqual(code, 4)
            self.assertIn("CONFIG_EROFS_FS want y, base n (not-covered)", out)

    def test_idmapped_mount_options_are_critical(self):
        """OA-29: ext4 drives from a PC are mounted idmapped, which needs user namespaces;
        a fragment that leaves them out (the base has neither) fails every family."""
        crit = c.cli.kconfig.read_critical(c.cli.CRITICAL, "RK3566")
        self.assertEqual(crit["CONFIG_NAMESPACES"][0], "y")
        self.assertEqual(crit["CONFIG_USER_NS"][0], "y")
        self.assertIn("user namespaces", crit["CONFIG_USER_NS"][1])
        with c.TempDir() as tmp:
            frag = tmp / "f.fragment"
            frag.write_text('CONFIG_INITRAMFS_SOURCE=""\nCONFIG_EROFS_FS=y\n',
                            encoding="utf-8")
            for fam in c.FAMILIES:
                code, out, _e = c.run(tmp / fam, fam, None, "--fragment", str(frag))
                self.assertEqual(code, 4, fam)
                self.assertIn("CONFIG_NAMESPACES want y, base n (not-covered)", out)
                self.assertIn("CONFIG_USER_NS want y, base n (not-covered)", out)
            frag.write_text('CONFIG_INITRAMFS_SOURCE=""\nCONFIG_EROFS_FS=y\n'
                            '# CONFIG_USER_NS is not set\nCONFIG_NAMESPACES=y\n', encoding="utf-8")
            code, out, _e = c.run(tmp / "flip", "RK3566", None, "--fragment", str(frag))
            self.assertEqual(code, 4)
            self.assertIn("CONFIG_USER_NS want y, base n, fragment n (flipped)", out)
            self.assertNotIn("CONFIG_NAMESPACES want", out)

    def test_family_section_applies(self):
        """RK3566 needs Panfrost as a module, as ROCKNIX has it: built in, it can take card0."""
        with c.TempDir() as tmp:
            frag = tmp / "f.fragment"
            frag.write_text('CONFIG_INITRAMFS_SOURCE=""\nCONFIG_EROFS_FS=y\n' + USER_NS + VFAT + FUSE
                            + EVERY_FAMILY, encoding="utf-8")
            code, out, _e = c.run(tmp / "o", "RK3566", None, "--fragment", str(frag))
            self.assertEqual(code, 4)
            self.assertNotIn("CONFIG_DRM_PANFROST", out)
            built_in = tmp / "y.fragment"
            built_in.write_text(frag.read_text(encoding="utf-8") + "CONFIG_DRM_PANFROST=y\n", encoding="utf-8")
            code, out, _e = c.run(tmp / "y", "RK3566", None, "--fragment", str(built_in))
            self.assertEqual(code, 4)
            self.assertIn("CONFIG_DRM_PANFROST want m, base m, fragment y (flipped)", out)
            code, _o, err = c.run(tmp / "o", "H700", None, "--fragment", str(frag))
            self.assertEqual(code, 0, err)

    def test_launch_audio_and_share_options_are_every_familys(self):
        """W40-D16a: a family whose config lacks the launch cgroups, the loopback card or the
        share clients fails, H700 included, until its fragment states them."""
        for fam in c.FAMILIES:
            crit = c.cli.kconfig.read_critical_set(c.cli.CRITICAL, fam)
            share = "m" if fam == "RK3566" else "y"
            for opt, val in (("CONFIG_CGROUPS", "y"), ("CONFIG_SND_ALOOP", "m"), ("CONFIG_CIFS", share)):
                self.assertEqual(crit[opt][0], val, (fam, opt))


    def test_every_boards_fragments_come_before_the_familys(self):
        """CU-MEMORY: the import reads <out>/board/common/linux.d, then the family's linux.d, and names
        both for Buildroot in that order."""
        with c.TempDir() as tmp:
            for name, text in (("common", 'CONFIG_EROFS_FS=m\nCONFIG_ZRAM=m\n'), ("h700", "CONFIG_EROFS_FS=y\n")):
                d = tmp / "board" / name / "linux.d"
                d.mkdir(parents=True)
                (d / "a.fragment").write_text(text, encoding="utf-8")
            args = type("Args", (), {"fragment": None, "out": str(tmp)})
            merged, used = c.cli._thimsy_fragment(args, "h700")
            self.assertEqual(dict(merged), {"CONFIG_ZRAM": "m", "CONFIG_EROFS_FS": "y"})
            self.assertEqual(used, str(tmp / "board" / "h700" / "linux.d"))
        for fam in ("h700", "rk3566"):
            text = (c.EXPECTED / "generated" / fam / "defconfig.fragment").read_text(encoding="utf-8")
            self.assertIn("/board/common/linux.d $(BR2_EXTERNAL_THIMSY_PATH)/board/%s/linux.d " % fam, text)

    def test_vfat_and_firmware_loader_are_critical(self):
        crit = c.cli.kconfig.read_critical(c.cli.CRITICAL, "H700")
        for opt in ("CONFIG_FAT_FS", "CONFIG_VFAT_FS", "CONFIG_NLS", "CONFIG_NLS_CODEPAGE_437",
                    "CONFIG_NLS_ISO8859_1", "CONFIG_NLS_UTF8", "CONFIG_FW_LOADER"):
            self.assertEqual(crit[opt][0], "y", opt)

    def test_fat_default_iocharset_needs_its_nls(self):
        """vfat loads CONFIG_FAT_DEFAULT_IOCHARSET's NLS even with utf8: a family config that
        sets another charset needs that charset's NLS built in."""
        kc = c.cli.kconfig
        crit = kc.read_critical(c.cli.CRITICAL, "H700")
        good = kc.parse((c.DATA / "good.fragment").read_text(encoding="utf-8"))
        h700 = kc.parse((c.FIXTURE / "projects/ROCKNIX/devices/H700/linux/linux.aarch64.conf")
                        .read_text(encoding="utf-8"))
        self.assertEqual(kc.conformance(h700, good, crit)["violations"], [])
        base = dict(h700)
        base["CONFIG_FAT_DEFAULT_IOCHARSET"] = '"iso8859-15"'
        v = kc.conformance(base, good, crit)["violations"]
        self.assertEqual([r["option"] for r in v], ["CONFIG_NLS_ISO8859_15"])
        self.assertIn("iso8859-15", v[0]["problem"])
        frag = dict(good)
        frag["CONFIG_NLS_ISO8859_15"] = "y"
        self.assertEqual(kc.conformance(base, frag, crit)["violations"], [])
        self.assertEqual(kc.nls_option('"cp437"'), "CONFIG_NLS_CODEPAGE_437")
        self.assertEqual(kc.nls_option("utf8"), "CONFIG_NLS_UTF8")
        self.assertEqual(kc.nls_option("koi8-r"), "CONFIG_NLS_KOI8_R")
        # the default charset is iso8859-1, a critical option itself: reported once
        frag = dict(good)
        del frag["CONFIG_NLS_ISO8859_1"]
        v = kc.conformance(h700, frag, crit)["violations"]
        self.assertEqual([r["option"] for r in v], ["CONFIG_NLS_ISO8859_1"])


class CheckModeTest(unittest.TestCase):
    def test_check_writes_nothing(self):
        with c.TempDir() as tmp:
            code, out, _e = c.run(tmp, "RK3566", None, "--check")
            self.assertEqual(code, 1)
            self.assertIn("A generated/rk3566/catalog.json", out)
            self.assertEqual(c.tree_bytes(tmp), {})

    def test_check_after_import_is_clean_then_reports_edits(self):
        with c.TempDir() as tmp:
            self.assertEqual(c.run(tmp, "RK3566")[0], 0)
            code, out, _e = c.run(tmp, "RK3566", None, "--check")
            self.assertEqual(code, 0)
            self.assertIn("check: no differences", out)
            f = tmp / "generated/rk3566/catalog.json"
            f.write_bytes(f.read_bytes() + b" ")
            extra = tmp / "generated/rk3566/devices/old.json"
            extra.write_text("{}\n", encoding="utf-8")
            snap = c.snapshot(tmp)
            code, out, _e = c.run(tmp, "RK3566", None, "--check")
            self.assertEqual(code, 1)
            self.assertIn("M generated/rk3566/catalog.json", out)
            self.assertIn("D generated/rk3566/devices/old.json", out)
            self.assertEqual(c.snapshot(tmp), snap)


if __name__ == "__main__":
    unittest.main()
