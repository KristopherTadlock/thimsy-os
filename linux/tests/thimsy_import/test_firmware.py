"""E.7: firmware per family in ROCKNIX's order, every file kept, licences recorded
(owner, 2026-11-29; docs/linux/DEVICE-CATALOG.md 4.2, 5.1, 8)."""

from __future__ import annotations

import contextlib
import io
import json
import os
import sys
import unittest
from collections import OrderedDict
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _common as c  # noqa: E402
from thimsy_import import firmware  # noqa: E402
from thimsy_import.linuxmk import LinuxMk  # noqa: E402
from thimsy_import.rocknix import RocknixTree  # noqa: E402

EXTRA = c.LINUX / "tests" / "fixtures" / "extra-firmware"
KF = "projects/ROCKNIX/packages/linux-firmware/kernel-firmware"


def fw(tmp: Path, family: str) -> dict:
    return json.loads((tmp / "generated" / family.lower() / "firmware.json").read_text(encoding="utf-8"))


def by_path(doc: dict, load: str = "file") -> dict:
    return {e["path"]: e for e in doc["entries"] if e["load"] == load}


def whence() -> firmware.Whence:
    return firmware.parse_whence((c.FIXTURE / "linux-firmware" / "WHENCE").read_text(encoding="utf-8"))


def main_quiet(argv: list) -> int:
    with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
        return c.cli.main(argv)


class ListsTest(unittest.TestCase):
    def test_rk3566_reads_only_any_dat(self):
        with c.TempDir() as tmp:
            code, out, err = c.run(tmp, "RK3566")
            self.assertEqual(code, 0, err)
            lists = fw(tmp, "RK3566")["lists"]
            self.assertEqual([(l["path"], l["read"]) for l in lists], [
                (KF + "/firmwares/any.dat", True),
                (KF + "/firmwares/aarch64.dat", False),
                ("projects/ROCKNIX/config/kernel-firmware-any.dat", False),
                ("projects/ROCKNIX/config/kernel-firmware-aarch64.dat", False),
                ("projects/ROCKNIX/devices/RK3566/config/kernel-firmware-any.dat", False),
                ("projects/ROCKNIX/devices/RK3566/config/kernel-firmware-aarch64.dat", False)])

    def test_lists_read_in_order_when_present(self):
        with c.TempDir() as tmp:
            src = c.copy_fixture(tmp)
            (src / KF / "firmwares" / "aarch64.dat").write_text("mt7662.bin\n", encoding="utf-8")
            for d in ("projects/ROCKNIX/config", "projects/ROCKNIX/devices/RK3566/config"):
                (src / d).mkdir(parents=True, exist_ok=True)
                (src / d / "kernel-firmware-any.dat").write_text("rtw88/*\n", encoding="utf-8")
                (src / d / "kernel-firmware-aarch64.dat").write_text("ath3k-1.fw\n", encoding="utf-8")
            out = tmp / "out"
            code, _o, err = c.run(out, "RK3566", src)
            self.assertEqual(code, 0, err)
            doc = fw(out, "RK3566")
            self.assertTrue(all(l["read"] for l in doc["lists"]))
            self.assertEqual(doc["lists"][1]["path"], KF + "/firmwares/aarch64.dat")
            origin = by_path(doc)["rtw88/rtw8821c_fw.bin"]["origin"]
            self.assertEqual(origin, [KF + "/firmwares/any.dat: rt*/*",
                                      "projects/ROCKNIX/config/kernel-firmware-any.dat: rtw88/*",
                                      "projects/ROCKNIX/devices/RK3566/config/kernel-firmware-any.dat: rtw88/*"])

    def test_device_dat_replaces_package_lists(self):
        with c.TempDir() as tmp:
            code, _o, err = c.run(tmp, "H700")
            self.assertEqual(code, 0, err)
            doc = fw(tmp, "H700")
            self.assertEqual(doc["lists"][0]["path"], "projects/ROCKNIX/devices/H700/config/kernel-firmware.dat")
            self.assertNotIn(KF + "/firmwares/any.dat", [l["path"] for l in doc["lists"]])
            files = by_path(doc)
            self.assertNotIn("ath3k-1.fw", files)          # any.dat's, not H700's
            self.assertIn("rtw88/rtw8821c_fw.bin", files)

    def test_find_file_path_order(self):
        places = ["projects/ROCKNIX/devices/RK3566/packages/kernel-firmware",
                  "projects/ROCKNIX/devices/RK3566",
                  "projects/ROCKNIX/packages/kernel-firmware",
                  "projects/ROCKNIX",
                  "distributions/ROCKNIX/packages/kernel-firmware",
                  "distributions/ROCKNIX",
                  KF]
        with c.TempDir() as tmp:
            src = c.copy_fixture(tmp)
            for p in places:
                (src / p / "config").mkdir(parents=True, exist_ok=True)
                (src / p / "config" / "kernel-firmware.dat").write_text("rtw88/*\n", encoding="utf-8")
            tree = RocknixTree(str(src), "next", c.COMMIT)
            kf = firmware.find_package(tree, "kernel-firmware")
            self.assertEqual(tree.rel(kf), KF)
            for p in places:
                got = firmware.find_file_path(tree, "RK3566", "config/kernel-firmware.dat", "kernel-firmware", kf)
                self.assertEqual(tree.rel(got), p + "/config/kernel-firmware.dat")
                (src / p / "config" / "kernel-firmware.dat").unlink()
            self.assertIsNone(firmware.find_file_path(tree, "RK3566", "config/kernel-firmware.dat",
                                                      "kernel-firmware", kf))

    def test_blanks_around_a_line_are_stripped_as_read_does(self):
        self.assertEqual(firmware.parse_dat("# WIFI\n  brcm/*\n\n   \n#x\nrt*/*\n"),
                         [("WIFI", "brcm/*"), ("x", "rt*/*")])

    def test_a_last_line_without_a_line_end_is_read(self):
        """ROCKNIX's read loop drops it: at tag 20261202 SM6450's only Wi-Fi line (this one) and
        SM8750's gen80000_aqe.fw. The device needs the file, so the import keeps it."""
        self.assertEqual(firmware.parse_dat("# WCN3990\nath10k/WCN3990/hw1.0/*.bin"),
                         [("WCN3990", "ath10k/WCN3990/hw1.0/*.bin")])

    def test_only_a_kconfig_symbol_comment_is_a_driver(self):
        for comment in ("RTW_88", "DRM_MSM", "RTL_8821CS", "BRCMFMAC"):
            self.assertEqual(firmware.dat_driver(comment), comment)
        for comment in ("aarch64", "mediatek", "Panthor GPU firmware", "Amlogic hwdec firmware", "Panels",
                        "", None, "RTW 88", "_RTW", "RTW_", "rtw_88"):
            self.assertIsNone(firmware.dat_driver(comment), comment)

    def test_any_dat_section_labels_are_comments_not_drivers(self):
        """any.dat's comments are section labels ("#aarch64", "#mediatek"); H700's
        kernel-firmware.dat names Kconfig symbols ("#RTW_88") and labels ("#Panels")."""
        with c.TempDir() as tmp:
            for fam in ("RK3566", "H700"):
                code, _o, err = c.run(tmp, fam)
                self.assertEqual(code, 0, err)
            rk = by_path(fw(tmp, "RK3566"))
            self.assertEqual((rk["ath3k-1.fw"]["driver"], rk["ath3k-1.fw"]["comment"]), (None, "aarch64"))
            self.assertEqual((rk["rtw88/rtw8821c_fw.bin"]["driver"], rk["rtw88/rtw8821c_fw.bin"]["comment"]),
                             (None, "mediatek"))
            self.assertTrue(all(e["driver"] is None for e in rk.values()))
            h7 = by_path(fw(tmp, "H700"))
            self.assertEqual((h7["rtw88/rtw8821c_fw.bin"]["driver"], h7["rtw88/rtw8821c_fw.bin"]["comment"]),
                             ("RTW_88", "RTW_88"))
            panels = [e for e in h7.values() if e["path"].endswith(".panel")]
            self.assertTrue(panels)
            self.assertTrue(all(e["driver"] is None and e["comment"] == "Panels" for e in panels))


class ExpansionTest(unittest.TestCase):
    def tree(self) -> firmware.CopiedTree:
        return firmware.build_tree(whence(), "20260309", [], [])

    def test_patterns_expand_against_whence(self):
        t = self.tree()
        files = sorted(f for m in t.glob("rt*/*") for f in t.walk(m))
        self.assertEqual(files, ["rtl_bt/rtl8723ds_fw.bin", "rtl_bt/rtl8821cs_config.bin",
                                 "rtl_bt/rtl8821cs_fw.bin", "rtl_bt/unknown_example.bin",
                                 "rtw88/rtw8821c_fw.bin"])
        self.assertEqual(t.glob("arm/mali*"), ["arm/mali"])
        self.assertEqual(t.walk("arm/mali"), ["arm/mali/arch10.8/mali_csffw.bin"])
        self.assertEqual(t.glob("mt7662*.bin"), ["mt7662.bin", "mt7662_rom_patch.bin"])
        link = t.nodes["brcm/brcmfmac43430-sdio.anbernic,rg-arc-d.bin"]
        self.assertEqual(link.link_to, "brcm/brcmfmac43430-sdio.bin")
        self.assertEqual(link.source["path"], "brcm/brcmfmac43430-sdio.bin")

    def test_glob_skips_dot_names_and_does_not_cross_slashes(self):
        w = firmware.Whence()
        for p in ("a/.hidden", "a/x/deep.bin", "a/top.bin"):
            w.files[p] = "L"
        t = firmware.build_tree(w, "t", [], [])
        self.assertEqual(t.glob("a/*"), ["a/top.bin", "a/x"])
        self.assertEqual(t.glob("a/*.bin"), ["a/top.bin"])
        self.assertEqual(t.glob("a/.h*"), ["a/.hidden"])
        self.assertEqual(t.walk("a/x"), ["a/x/deep.bin"])

    def test_pattern_without_match_stops(self):
        with c.TempDir() as tmp:
            src = c.copy_fixture(tmp)
            with open(str(src / KF / "firmwares" / "any.dat"), "a", encoding="utf-8") as f:
                f.write("nosuch/*.bin\n")
            code, _o, err = c.run(tmp / "out", "RK3566", src)
            self.assertEqual(code, 2)
            self.assertIn("Firmware pattern does not exist: nosuch/*.bin", err)

    def test_overlay_replaces_upstream(self):
        with c.TempDir() as tmp:
            self.assertEqual(c.run(tmp, "RK3566")[0], 0)
            e = by_path(fw(tmp, "RK3566"))["rtl_bt/rtl8821cs_config.bin"]
            self.assertEqual(e["source"], {"kind": "rocknix",
                                           "path": KF + "/extra-firmware/rtl_bt/rtl8821cs_config.bin"})
            self.assertEqual(e["replaces"], "linux-firmware rtl_bt/rtl8821cs_config.bin")
            self.assertIsNone(e["licence"])
            self.assertIn("overlay", e["licence_note"])

    def test_overlay_file_outside_the_lists_is_not_installed(self):
        with c.TempDir() as tmp:
            self.assertEqual(c.run(tmp, "RK3566")[0], 0)
            self.assertFalse(any(p.startswith("panels/") for p in by_path(fw(tmp, "RK3566"))))

    def test_patch_file_without_a_whence_entry_is_not_installed(self):
        """ROCKNIX's 02 patch adds brcm/brcmfmac43430-sdio.txt and no WHENCE line, so
        copy-firmware.sh never copies it and ROCKNIX's image does not carry it."""
        with c.TempDir() as tmp:
            code, out, _err = c.run(tmp, "RK3566")
            self.assertEqual(code, 0)
            doc = fw(tmp, "RK3566")
            self.assertNotIn("brcm/brcmfmac43430-sdio.txt", by_path(doc))
            self.assertEqual(doc["patch_files_not_installed"], [{
                "path": "brcm/brcmfmac43430-sdio.txt",
                "patch": KF + "/patches/kernel-firmware-02-add-brcmfmac-43xxx-configs.patch", "change": "added"}])
            self.assertIn("brcm/brcmfmac43430-sdio.txt, added by", out)
            self.assertIn("has no WHENCE entry", out)
        text = (c.FIXTURE / KF / "patches" / "kernel-firmware-02-add-brcmfmac-43xxx-configs.patch").read_text(
            encoding="utf-8")
        self.assertEqual(firmware.patch_added_text(text, "brcm/brcmfmac43430-sdio.txt"),
                         "# fixture NVRAM\nboardtype=0x0726\nboardrev=0x1202\n")

    def test_patch_file_with_its_whence_entry_is_thimsy_release(self):
        with c.TempDir() as tmp:
            src = c.copy_fixture(tmp)
            (src / KF / "patches" / "kernel-firmware-03-with-whence.patch").write_text(
                "diff --git a/WHENCE b/WHENCE\n"
                "index 1111111..2222222 100644\n"
                "--- a/WHENCE\n"
                "+++ b/WHENCE\n"
                "@@ -35,2 +35,4 @@\n"
                " File: brcm/brcmfmac43430-sdio.bin\n"
                "+File: brcm/brcmfmac43455-sdio.txt\n"
                "+Link: brcm/brcmfmac43455-sdio.board.txt -> brcmfmac43455-sdio.txt\n"
                " File: \"brcm/brcmfmac4356-pcie.bin\"\n"
                "diff --git a/brcm/brcmfmac43455-sdio.txt b/brcm/brcmfmac43455-sdio.txt\n"
                "new file mode 100644\n"
                "index 0000000..3333333\n"
                "--- /dev/null\n"
                "+++ b/brcm/brcmfmac43455-sdio.txt\n"
                "@@ -0,0 +1,1 @@\n"
                "+boardtype=0x6e4\n", encoding="utf-8")
            code, _o, err = c.run(tmp / "out", "RK3566", src)
            self.assertEqual(code, 0, err)
            doc = fw(tmp / "out", "RK3566")
            files = by_path(doc)
            e = files["brcm/brcmfmac43455-sdio.txt"]
            self.assertEqual(e["source"]["kind"], "thimsy-release")
            self.assertEqual(e["made_from"], {
                "patch": KF + "/patches/kernel-firmware-03-with-whence.patch", "change": "added"})
            self.assertIn("WHENCE entry", e["note"])
            self.assertEqual(files["brcm/brcmfmac43455-sdio.board.txt"]["link_to"], "brcm/brcmfmac43455-sdio.txt")
            self.assertNotIn("brcm/brcmfmac43430-sdio.txt", files)     # the 02 patch's file still is not
            self.assertEqual([n["path"] for n in doc["patch_files_not_installed"]], ["brcm/brcmfmac43430-sdio.txt"])

    def test_patch_whence_reads_added_entries(self):
        w = firmware.patch_whence(
            "diff --git a/WHENCE b/WHENCE\n--- a/WHENCE\n+++ b/WHENCE\n@@ -1,1 +1,5 @@\n"
            " Driver: x\n+File: a/b.txt\n+RawFile: a/c.bin\n+Link: a/d.txt -> b.txt\n+Licence: Redistributable.\n"
            "diff --git a/a/b.txt b/a/b.txt\n+File: not/whence.txt\n", "p.patch")
        self.assertEqual(list(w.files), ["a/b.txt", "a/c.bin", "a/d.txt"])
        self.assertEqual(w.links, {"a/d.txt": "a/b.txt"})
        self.assertEqual(w.licence("a/b.txt"), "Redistributable.")
        self.assertEqual(firmware.patch_files("diff --git a/WHENCE b/WHENCE\n+File: a/b.txt\n", "p.patch"), [])
        self.assertEqual(list(firmware.patch_whence("diff --git a/x b/x\n@@ -1 +1 @@\n+File: y\n", "p").files), [])

    def test_binary_patch_stops(self):
        with c.TempDir() as tmp:
            src = c.copy_fixture(tmp)
            (src / KF / "patches" / "kernel-firmware-03-bin.patch").write_text(
                "diff --git a/brcm/brcmfmac43430-sdio.bin b/brcm/brcmfmac43430-sdio.bin\n"
                "index 1111111..2222222 100644\nGIT binary patch\nliteral 4\nLcmZ?d00001\n",
                encoding="utf-8")
            code, _o, err = c.run(tmp / "out", "RK3566", src)
            self.assertEqual(code, 2)
            self.assertIn("changes the binary brcm/brcmfmac43430-sdio.bin", err)
        for text, what in (("diff --git a/x b/x\ndeleted file mode 100644\n", "deletes"),
                           ("diff --git a/x b/y\n", "renames")):
            with self.assertRaises(firmware.ImportError_) as cm:
                firmware.patch_files(text, "p.patch")
            self.assertIn(what, str(cm.exception))
        with self.assertRaises(firmware.ImportError_) as cm:
            firmware.patch_whence("diff --git a/WHENCE b/WHENCE\n@@ -1,2 +1,1 @@\n-File: a/b.txt\n", "p.patch")
        self.assertIn("removes or changes WHENCE", str(cm.exception))


    def test_a_patch_the_import_would_not_see_stops(self):
        new = "diff --git a/brcm/a.txt b/brcm/a.txt\nnew file mode 100644\n"
        kf_dev = "projects/ROCKNIX/devices/RK3566/patches/kernel-firmware"
        for where in (KF + "/patches/aarch64", KF + "/patches/20260309", KF + "/patches/20260309/aarch64",
                      "projects/ROCKNIX/patches/kernel-firmware", "projects/ROCKNIX/patches/kernel-firmware/aarch64",
                      "projects/ROCKNIX/patches/kernel-firmware/20260309", kf_dev):
            with self.subTest(where=where), c.TempDir() as tmp:
                src = c.copy_fixture(tmp)
                (src / where).mkdir(parents=True)
                (src / where / "01-x.patch").write_text(new, encoding="utf-8")
                code, _o, err = c.run(tmp / "out", "RK3566", src)
                self.assertEqual(code, 2)
                self.assertIn(where + "/01-x.patch", err)
        with c.TempDir() as tmp:
            src = c.copy_fixture(tmp)
            # other families' and other packages' folders are not RK3566's
            for where in ("projects/ROCKNIX/devices/H700/patches/kernel-firmware", KF + "/patches/x86_64"):
                (src / where).mkdir(parents=True)
                (src / where / "01-x.patch").write_text(new, encoding="utf-8")
            code, _o, err = c.run(tmp / "out", "RK3566", src)
            self.assertEqual(code, 0, err)
            mk = src / KF / "package.mk"
            mk.write_text(mk.read_text(encoding="utf-8").replace(
                'PKG_TOOLCHAIN="manual"', 'PKG_TOOLCHAIN="manual"\nPKG_PATCH_DIRS="brcm"'), encoding="utf-8")
            code, _o, err = c.run(tmp / "out2", "RK3566", src)
            self.assertEqual(code, 2)
            self.assertIn("sets PKG_PATCH_DIRS", err)

    def test_a_patch_whose_files_cannot_be_named_stops(self):
        for text, what in (
                ("--- a/brcm/x.txt\n+++ b/brcm/x.txt\n@@ -1 +1 @@\n-a\n+b\n", "not a git patch"),
                ("diff --git a/a b.txt b/a b.txt\n@@ -1 +1 @@\n-a\n+b\n", "file name not understood"),
                ('diff --git "a/\\303.txt" "b/\\303.txt"\n', "file name not understood")):
            with self.subTest(what=what), self.assertRaises(firmware.ImportError_) as cm:
                firmware.patch_files(text, "p.patch")
            self.assertIn(what, str(cm.exception))

    def test_a_patch_that_changes_a_licence_line_stops(self):
        with self.assertRaises(firmware.ImportError_) as cm:
            firmware.patch_whence("diff --git a/WHENCE b/WHENCE\n@@ -1,2 +1,2 @@\n File: a/b.txt\n"
                                  "-Licence: Redistributable.\n+Licence: Unknown\n", "p.patch")
        self.assertIn("removes or changes WHENCE", str(cm.exception))


    def test_a_chosen_link_must_lead_to_a_file(self):
        for links in ({"a/l.bin": "a/missing.bin"}, {"a/l.bin": "a/l.bin"}, {"a/l.bin": "a/m.bin", "a/m.bin": "a/l.bin"},
                      {"a/l.bin": "a/folder"}):
            w = firmware.Whence()
            for p in list(links) + ["a/folder/x.bin"]:
                w.files[p] = "L"
            w.links.update(links)
            t = firmware.build_tree(w, "t", [], [])
            with self.subTest(links=links), self.assertRaises(firmware.ImportError_) as cm:
                t.chosen("a/l.bin")
            self.assertIn("WHENCE's link a/l.bin leads to", str(cm.exception))
            self.assertEqual(t.chosen("a/folder/x.bin").path, "a/folder/x.bin")   # the others stay usable

    def test_overlay_over_a_link_changes_the_links_target(self):
        """cp -r writes through a link that is already there (tried with GNU cp 8.32)."""
        w = firmware.Whence()
        for p in ("a/real.bin", "a/l.bin", "a/other.bin"):
            w.files[p] = "L"
        w.links.update({"a/l.bin": "a/real.bin", "a/other.bin": "a/real.bin"})
        t = firmware.build_tree(w, "t", [("a/l.bin", "ov/a/l.bin")], [])
        self.assertEqual(t.nodes["a/real.bin"].source, {"kind": "rocknix", "path": "ov/a/l.bin"})
        self.assertEqual(t.nodes["a/real.bin"].replaces, "linux-firmware a/real.bin")
        self.assertEqual((t.nodes["a/l.bin"].link_to, t.nodes["a/other.bin"].link_to), ("a/real.bin", "a/real.bin"))

    def test_link_to_a_file_the_overlay_replaces(self):
        """The RTL8821CS's Bluetooth config: WHENCE links it to rtl8761b_config.bin, which
        ROCKNIX's overlay replaces. RK3566's lists install both; H700's only the link, which
        was recorded with linux-firmware's own bytes."""
        with c.TempDir() as tmp:
            src = c.copy_fixture(tmp)
            overlay = src / KF / "extra-firmware" / "rtl_bt"
            (overlay / "rtl8821cs_config.bin").rename(overlay / "rtl8761b_config.bin")
            wh = tmp / "WHENCE"
            wh.write_text((c.FIXTURE / "linux-firmware" / "WHENCE").read_text(encoding="utf-8").replace(
                "File: rtl_bt/rtl8821cs_config.bin\n",
                "File: rtl_bt/rtl8761b_config.bin\nLink: rtl_bt/rtl8821cs_config.bin -> rtl8761b_config.bin\n"),
                encoding="utf-8")
            for fam in ("RK3566", "H700"):
                code, _o, err = c.run(tmp / "out", fam, src, "--whence", str(wh))
                self.assertEqual(code, 0, err)
            path, target = "rtl_bt/rtl8821cs_config.bin", "rtl_bt/rtl8761b_config.bin"
            replaced = {"kind": "rocknix", "path": KF + "/extra-firmware/" + target}
            rk = by_path(fw(tmp / "out", "RK3566"))
            self.assertEqual(rk[target]["source"], replaced)
            self.assertEqual((rk[path]["link_to"], rk[path]["source"]["kind"]), (target, "linux-firmware"))
            doc = fw(tmp / "out", "H700")
            for load in ("file", "builtin"):
                e = by_path(doc, load)[path]
                self.assertEqual(e["source"], replaced, load)
                self.assertNotIn("link_to", e)
                self.assertIn("a WHENCE link to " + target, e["note"])
                self.assertNotIn(target, by_path(doc, load))
            self.assertIn("rtl8761b_config.bin", [d["name"] for d in doc["downloads"]])

    def link(self, path: Path, target: str, real: bool) -> None:
        if real:
            os.symlink(target, str(path))
        else:
            path.write_bytes(target.encode("utf-8"))       # a checkout with core.symlinks=false

    def test_a_link_in_rocknix_s_own_files_stops(self):
        """GitHub's raw address of a link gives its target's name, not the target's bytes."""
        for real in (False,) if os.name == "nt" else (False, True):
            with self.subTest(real=real), c.TempDir() as tmp:
                src = c.copy_fixture(tmp)
                ov = src / KF / "extra-firmware"
                self.link(ov / "panels" / "x.panel", "anbernic,rg28xx-panel.panel", real)
                code, _o, err = c.run(tmp / "out", "RK3566", src)     # RK3566 takes no panel
                self.assertEqual(code, 0, err)
                self.link(ov / "rtl_bt" / "rtl8723ds_config.bin", "rtl8821cs_config.bin", real)
                code, _o, err = c.run(tmp / "out", "RK3566", src)
                self.assertEqual(code, 2)
                self.assertIn("extra-firmware/rtl_bt/rtl8723ds_config.bin is a symbolic link", err)
                ef = tmp / "ef" / "RK3566"
                ef.mkdir(parents=True)
                (ef / "a.bin").write_bytes(b"\0a")
                self.link(ef / "b.bin", "a.bin", real)
                code, _o, err = c.run(tmp / "out2", "RK3566", None, "--extra-firmware", str(tmp / "ef"))
                self.assertEqual(code, 2)
                self.assertIn("RK3566/b.bin is a symbolic link", err)


class PackagesTest(unittest.TestCase):
    def test_extra_firmware_takes_what_the_shells_star_takes(self):
        with c.TempDir() as tmp:
            ef = tmp / "ef" / "RK3566"
            (ef / "d").mkdir(parents=True)
            (ef / ".git").mkdir()
            for name in ("a.bin", ".gitattributes", ".git/x", "d/.kept"):
                (ef / name).write_bytes(b"\0")
            code, _o, err = c.run(tmp / "out", "RK3566", None, "--extra-firmware", str(tmp / "ef"))
            self.assertEqual(code, 0, err)
            self.assertEqual([e["path"] for e in fw(tmp / "out", "RK3566")["entries"]
                              if e["source"]["kind"] == "rocknix-extra-firmware"], ["a.bin", "d/.kept"])

    def test_extra_firmware_checkout_without_the_familys_folder_stops(self):
        with c.TempDir() as tmp:
            (tmp / "ef").mkdir()
            code, _o, err = c.run(tmp / "out", "RK3566", None, "--extra-firmware", str(tmp / "ef"))
            self.assertEqual(code, 2)
            self.assertIn("has no files in RK3566", err)

    def test_package_variables(self):
        def var(text):
            return firmware.package_var(text, "PKG_VERSION", "x/package.mk")
        self.assertIsNone(var('#PKG_VERSION="1"\nMY_PKG_VERSION="2"\nPKG_URL="${PKG_VERSION}"\n'))
        for text in ('PKG_VERSION="1.2"', "PKG_VERSION='1.2'", "PKG_VERSION=1.2", 'PKG_VERSION="1.2"  # pin'):
            self.assertEqual(var('PKG_NAME="x"\n%s\n' % text), "1.2", text)
        # the first was taken, whatever the shell ended with
        for text in ('PKG_VERSION="2"', '  PKG_VERSION="2"', 'PKG_VERSION+="-rc1"',
                     '[ "${DEVICE}" = "RK3566" ] && PKG_VERSION="2"'):
            with self.subTest(text=text), self.assertRaises(firmware.ImportError_) as cm:
                var('PKG_VERSION="1"\n%s\n' % text)
            self.assertIn("x/package.mk, line 2: PKG_VERSION set twice", str(cm.exception))

    def test_extra_firmware_by_family(self):
        with c.TempDir() as tmp:
            code, _o, err = c.run(tmp, "RK3566", None, "--extra-firmware", str(EXTRA))
            self.assertEqual(code, 0, err)
            doc = fw(tmp, "RK3566")
            e = by_path(doc)["aw88166_acf.bin"]
            self.assertEqual(e["source"], {"kind": "rocknix-extra-firmware",
                                           "commit": "925dfb5efbe5d6c3ca654f81e3e1f367f8492777",
                                           "path": "RK3566/aw88166_acf.bin"})
            self.assertEqual(e["licence"], "proprietary")
            self.assertEqual(e["purpose"], "audio")
            self.assertEqual(doc["packages"][0]["files"], 1)

    def test_downloads_name_each_rocknix_file_with_its_sum(self):
        # BUILD-14: what package/thimsy-firmware downloads: linux-firmware's tarball from
        # kernel-firmware's PKG_URL with its PKG_SHA256, and each ROCKNIX file an entry takes, at
        # its commit, with the sum of the bytes the import read.
        import hashlib
        with c.TempDir() as tmp:
            code, _o, err = c.run(tmp, "RK3566", None, "--extra-firmware", str(EXTRA))
            self.assertEqual(code, 0, err)
            dls = {d["name"]: d for d in fw(tmp, "RK3566")["downloads"]}
            tar = dls["linux-firmware-20260309.tar.gz"]
            self.assertEqual(tar["kind"], "linux-firmware")
            self.assertEqual(tar["url"], "https://cdn.kernel.org/pub/linux/kernel/firmware/"
                                         "linux-firmware-20260309.tar.gz")
            self.assertEqual(tar["sha256"], "0" * 64)    # the fixture's PKG_SHA256
            aw = dls["aw88166_acf.bin"]
            data = (EXTRA / "RK3566" / "aw88166_acf.bin").read_bytes()
            self.assertEqual((aw["sha256"], aw["bytes"]), (hashlib.sha256(data).hexdigest(), len(data)))
            self.assertEqual(aw["url"], "https://raw.githubusercontent.com/ROCKNIX/extra-firmware/"
                                        "925dfb5efbe5d6c3ca654f81e3e1f367f8492777/RK3566/aw88166_acf.bin")
            ov = dls["rtl8821cs_config.bin"]
            self.assertEqual(ov["path"], KF + "/extra-firmware/rtl_bt/rtl8821cs_config.bin")
            self.assertEqual(ov["url"], "https://raw.githubusercontent.com/ROCKNIX/distribution/%s/%s"
                             % (c.COMMIT, ov["path"]))
            data = (c.FIXTURE / ov["path"]).read_bytes()
            self.assertEqual(ov["sha256"], hashlib.sha256(data).hexdigest())
            # only the files an entry takes: the overlay's panels are not RK3566's
            self.assertFalse([n for n in dls if n.endswith(".panel")])

    def test_extra_firmware_unexpanded_without_its_checkout(self):
        with c.TempDir() as tmp:
            code, out, err = c.run(tmp, "RK3566")
            self.assertEqual(code, 0, err)
            e = [x for x in fw(tmp, "RK3566")["entries"] if x["source"]["kind"] == "rocknix-extra-firmware"]
            self.assertEqual(len(e), 1)
            self.assertTrue(e[0]["unexpanded"])
            self.assertEqual(e[0]["source"]["path"], "RK3566/*")
            self.assertIn("firmware: unexpanded rocknix-extra-firmware RK3566/*", out)

    def test_unknown_extra_firmware_line_stops(self):
        with self.assertRaises(firmware.ImportError_):
            firmware.extra_firmware_dirs(["makeinstall_target() {", "  rsync -a RK3566/ x", "}"], "blk")

    def test_extra_firmware_one_line_branches(self):
        """The shape at tag 20261202: each case branch on one line, its label quoted."""
        lines = ["makeinstall_target() {", "  mkdir -p ${INSTALL}/$(get_full_firmware_dir)", "",
                 '  case "${DEVICE}" in',
                 '    "SM4450") cp -a SM4450/* ${INSTALL}/$(get_full_firmware_dir) ;;',
                 '    "RK3566") cp -a RK3566/* ${INSTALL}/$(get_full_firmware_dir) ;;',
                 "  esac", "}"]
        self.assertEqual(firmware.extra_firmware_dirs(lines, "blk"),
                         OrderedDict([("SM4450", "SM4450"), ("RK3566", "RK3566")]))

    def test_extra_firmware_one_line_branch_with_another_command_stops(self):
        with self.assertRaises(firmware.ImportError_):
            firmware.extra_firmware_dirs(['  case "${DEVICE}" in',
                                          '    "RK3566") rsync -a RK3566/ x ;;', "  esac"], "blk")


    def test_extra_firmware_label_that_is_a_pattern_stops(self):
        # read as a literal name, "*" or RK35* matched no family: "copies nothing for RK3566"
        for lab in ("*", "RK35*", "RK3566|SM*"):
            for lines in (["  %s) cp -a COMMON/* ${INSTALL}/$(get_full_firmware_dir) ;;" % lab],
                          ["  %s)" % lab, "    cp -a COMMON/* ${INSTALL}/$(get_full_firmware_dir)", "  ;;"]):
                with self.subTest(lab=lab, lines=len(lines)), self.assertRaises(firmware.ImportError_) as cm:
                    firmware.extra_firmware_dirs(["  case ${DEVICE} in"] + lines, "p.mk:f()", 13)
                self.assertIn("p.mk:f(), line 14: ", str(cm.exception))

    def test_extra_firmware_second_copy_for_a_family_stops(self):
        cp = "cp -a %s/* ${INSTALL}/$(get_full_firmware_dir)"
        for lines in (["RK3566)", cp % "RK3566", cp % "COMMON", ";;"],
                      ["RK3566) %s ;;" % (cp % "RK3566"), "SM8550|RK3566) %s ;;" % (cp % "COMMON")]):
            with self.assertRaises(firmware.ImportError_) as cm:
                firmware.extra_firmware_dirs(lines, "blk")
            self.assertIn("a second copy for RK3566", str(cm.exception))


class FixesTest(unittest.TestCase):
    def installed(self) -> "OrderedDict[str, firmware.Node]":
        t = firmware.build_tree(whence(), "20260309", [], [])
        return OrderedDict((p, n.installed()) for p, n in t.nodes.items())

    def facts(self, family="RK3566", arch="aarch64", **kw) -> dict:
        d = {"family": family, "target_arch": arch, "kernel_config": {}, "firmware_packages": []}
        d.update(kw)
        return d

    def fixes(self) -> list:
        mk = (c.FIXTURE / KF / "package.mk").read_text(encoding="utf-8")
        blk = LinuxMk(mk, "package.mk", require_case=False).function_block("makeinstall_target")
        return firmware.read_fixes(blk.lines, blk.name)

    def test_fixes_read_in_rocknix_order(self):
        self.assertEqual([(f["kind"], f["when"]) for f in self.fixes()], [
            ("remove", [{"target_arch": "x86_64", "not": True}]),
            ("link_to", [{"family": "RK3588"}]),
            ("move", [{"family": "SM8250"}]),
            ("copy", [{"family": "SDM845"}])])

    def test_pcie_removed_unless_x86_64(self):
        fx = self.fixes()
        files = self.installed()
        applied = firmware.apply_fixes(files, fx, self.facts())
        self.assertNotIn("brcm/brcmfmac4356-pcie.bin", files)
        self.assertIn("brcm/brcmfmac43430-sdio.bin", files)
        self.assertEqual([f["kind"] for f in applied], ["remove"])
        files = self.installed()
        self.assertEqual(firmware.apply_fixes(files, fx, self.facts("AMD64", "x86_64")), [])
        self.assertIn("brcm/brcmfmac4356-pcie.bin", files)
        with c.TempDir() as tmp:
            self.assertEqual(c.run(tmp, "RK3566")[0], 0)
            doc = fw(tmp, "RK3566")
            self.assertEqual(doc["fixes"], [{"kind": "remove", "pattern": "brcm/*-pcie.*",
                                             "when": [{"target_arch": "x86_64", "not": True}]}])
            self.assertNotIn("brcm/brcmfmac4356-pcie.bin", by_path(doc))

    def test_family_fixes(self):
        fx = self.fixes()
        files = self.installed()
        firmware.apply_fixes(files, fx, self.facts("RK3588"))
        self.assertEqual(files["rtl8821cs_fw"].link_to, "rtl_bt/rtl8821cs_fw.bin")
        self.assertIn("rtl_bt/rtl8821cs_fw.bin", files)
        files = self.installed()
        firmware.apply_fixes(files, fx, self.facts("SM8250"))
        self.assertIn("qcom/sm8250/adsp.mbn", files)
        self.assertNotIn("qcom/sm8250/Thundercomm/RB5/adsp.mbn", files)
        files = self.installed()
        files["qcom/sdm845/adsp.mbn"] = firmware.Node("qcom/sdm845/adsp.mbn", {"kind": "linux-firmware"}, None)
        firmware.apply_fixes(files, fx, self.facts("SDM845"))
        self.assertIn("qcom/sdm845/wlanmdsp.mbn", files)
        self.assertIn("ath10k/WCN3990/hw1.0/wlanmdsp.mbn", files)

    def test_remove_with_kernel_config_condition(self):
        fx = [{"kind": "remove", "pattern": "brcm/brcmfmac43430*-sdio.*",
               "when": [{"kernel_config": "CONFIG_BRCMFMAC_SDIO", "is_not": "y"}]}]
        files = self.installed()
        firmware.apply_fixes(files, fx, self.facts(kernel_config={"CONFIG_BRCMFMAC_SDIO": "y"}))
        self.assertIn("brcm/brcmfmac43430-sdio.bin", files)
        firmware.apply_fixes(files, fx, self.facts(kernel_config={"CONFIG_BRCMFMAC_SDIO": "m"}))
        self.assertNotIn("brcm/brcmfmac43430-sdio.bin", files)
        fx = [{"kind": "remove", "pattern": "ath3k-1.fw", "when": [{"firmware_package": "ibt-firmware"}]}]
        files = self.installed()
        firmware.apply_fixes(files, fx, self.facts())
        self.assertIn("ath3k-1.fw", files)
        firmware.apply_fixes(files, fx, self.facts(firmware_packages=["ibt-firmware"]))
        self.assertNotIn("ath3k-1.fw", files)
        with self.assertRaises(firmware.ImportError_):
            firmware.condition_holds({"moon": "full"}, self.facts())

    def test_cleanup_script_stops(self):
        for place in ("projects/ROCKNIX/devices/RK3566", "projects/ROCKNIX", KF):
            with self.subTest(place=place), c.TempDir() as tmp:
                src = c.copy_fixture(tmp)
                (src / place / "scripts").mkdir(parents=True, exist_ok=True)
                (src / place / "scripts" / "cleanup.sh").write_text("#!/bin/sh\n", encoding="utf-8")
                code, _o, err = c.run(tmp / "out", "RK3566", src)
                self.assertEqual(code, 3, err)
                self.assertIn("cleanup.sh", err)

    def test_the_real_copy_loop_lines_are_known(self):
        """ROCKNIX's loop at tag 20261202 skips directories and stops on a missing file; the
        rocknix-mini fixture cut those lines. They add no fix."""
        lines = ["makeinstall_target() {",
                 '      while read -r fwfile; do',
                 '        [ -d "${PKG_FW_SOURCE}/${fwfile}" ] && continue',
                 '        if [ -f "${PKG_FW_SOURCE}/${fwfile}" ]; then',
                 '          mkdir -p "$(dirname "${FW_TARGET_DIR}/${fwfile}")"',
                 '            cp -Lv "${PKG_FW_SOURCE}/${fwfile}" "${FW_TARGET_DIR}/${fwfile}"',
                 "        else",
                 '          echo "ERROR: Firmware file ${fwfile} does not exist - aborting"',
                 "          exit 1",
                 "        fi",
                 '      done <<<"$(cd ${PKG_FW_SOURCE} && eval "find "${fwline}"")"',
                 '    done <"${fwlist}"',
                 "}"]
        self.assertEqual(firmware.read_fixes(lines, "blk"), [])

    def test_unknown_post_processing_stops(self):
        with self.assertRaises(firmware.ImportError_) as cm:
            firmware.read_fixes(["makeinstall_target() {", "  rm -f ${FW_TARGET_DIR}/brcm/*.txt", "}"], "blk")
        self.assertIn("port it by hand", str(cm.exception))
        with self.assertRaises(firmware.ImportError_):
            firmware.read_fixes(['  if [ "${TARGET_ARCH}" = "arm" ]; then'], "blk")

    REMOVE = '[ "${TARGET_ARCH}" != "x86_64" ] && rm -fr ${FW_TARGET_DIR}/'

    def stops(self, lines, what, first=1):
        with self.assertRaises(firmware.ImportError_) as cm:
            firmware.read_fixes(lines, "p.mk:f()", first)
        self.assertIn(what, str(cm.exception))

    def test_else_of_a_family_if_stops(self):
        # it was read with the if's own condition: b.bin removed for RK3566 only
        self.stops(['if [ ${DEVICE} = "RK3566" ]; then', self.REMOVE + "a.bin", "else", self.REMOVE + "b.bin", "fi"],
                   "p.mk:f(), line 38: the else of a family's if", 36)
        self.stops(["else"], "the else of a family's if")

    def test_a_fix_inside_the_copy_loops_own_if_stops(self):
        head = "if find_file_path config/kernel-firmware.dat; then"
        self.stops([head, self.REMOVE + "a.bin", "fi"], "a condition this import does not model")
        self.stops([head, 'FW_LISTS="x"', "else", self.REMOVE + "a.bin", "fi"],
                   "a condition this import does not model")
        self.stops([head, 'if [ ${DEVICE} = "SM8250" ]; then',
                    "mv ${FW_TARGET_DIR}/a/* ${FW_TARGET_DIR}/b/", "fi", "fi"],
                   "a condition this import does not model")

    def test_remove_of_a_folder_with_a_slash(self):
        fx = firmware.read_fixes([self.REMOVE + "brcm/"], "blk")
        files = self.installed()
        firmware.apply_fixes(files, fx, self.facts())
        self.assertFalse([p for p in files if p.startswith("brcm/")])
        self.assertIn("rtw88/rtw8821c_fw.bin", files)

    def test_a_pattern_the_import_reads_otherwise_than_the_shell_stops(self):
        for pat in ("brcm/{a,b}.bin", "${X}/a.bin", "a[[:digit:]].bin", "a\\*.bin", "/"):
            with self.subTest(pat=pat):
                self.stops([self.REMOVE + pat], "pattern not understood")
        self.stops(["for i in ${FW_TARGET_DIR}/rtl_bt/{a,b}.bin; do"], "pattern not understood")

    def test_a_move_or_copy_that_cannot_be_done_stops(self):
        adsp = "qcom/sm8250/Thundercomm/RB5"
        for fx, what in (({"kind": "move", "from": "nosuch", "to": "brcm"}, "nothing is installed under nosuch"),
                         ({"kind": "move", "from": "brcm*", "to": "brcm"}, "nothing is installed under brcm*"),
                         ({"kind": "move", "from": adsp, "to": "nosuch"}, "nosuch is not a folder"),
                         ({"kind": "copy", "from": "ath3k-1.fw", "to": "brcm/renamed.fw"}, "is not a folder"),
                         ({"kind": "copy", "from": "nosuch.fw", "to": "brcm"}, "nosuch.fw is not installed")):
            with self.subTest(fx=fx), self.assertRaises(firmware.ImportError_) as cm:
                firmware.apply_fixes(self.installed(), [fx], self.facts())
            self.assertIn(what, str(cm.exception))
        files = self.installed()
        files["rtl8821cs_fw"] = files["ath3k-1.fw"]
        with self.assertRaises(firmware.ImportError_) as cm:
            firmware.apply_fixes(files, self.fixes(), self.facts("RK3588"))
        self.assertIn("rtl8821cs_fw is already installed", str(cm.exception))


class PolicyTest(unittest.TestCase):
    def test_first_pass_scope_is_device(self):
        with c.TempDir() as tmp:
            self.assertEqual(c.run(tmp, "RK3566")[0], 0)
            doc = fw(tmp, "RK3566")
            self.assertTrue(all(e["scope"] == "device" for e in doc["entries"]))
            self.assertNotIn("packs", doc)

    def test_arc_d_default_card_has_its_wifi_and_bt(self):
        with c.TempDir() as tmp:
            self.assertEqual(c.run(tmp, "RK3566")[0], 0)
            files = by_path(fw(tmp, "RK3566"))
            for p in ("rtw88/rtw8821c_fw.bin", "rtl_bt/rtl8821cs_fw.bin", "rtl_bt/rtl8821cs_config.bin"):
                self.assertIn(p, files)
            self.assertEqual(files["rtw88/rtw8821c_fw.bin"]["purpose"], "wifi")
            self.assertEqual(files["rtl_bt/rtl8821cs_fw.bin"]["purpose"], "bluetooth")

    def test_licences_recorded_never_excluded(self):
        with c.TempDir() as tmp:
            code, out, err = c.run(tmp, "H700")
            self.assertEqual(code, 0, err)
            doc = fw(tmp, "H700")
            self.assertNotIn("policy", doc)
            for e in doc["entries"]:
                for gone in ("decision", "reason", "fetch_candidate"):
                    self.assertNotIn(gone, e)
            panel = by_path(doc, "builtin")["panels/anbernic,rg40xx-panel.panel"]
            self.assertIsNone(panel["licence"])
            self.assertIn("no licence stated", panel["licence_note"])
            rtw = by_path(doc, "builtin")["rtw88/rtw8821c_fw.bin"]
            self.assertIn("LICENCE.rtlwifi_firmware.txt", rtw["licence"])
            self.assertEqual(rtw["licence_files"], ["LICENCE.rtlwifi_firmware.txt"])
            self.assertIn("LICENCES/LICENCE.rtlwifi_firmware.txt", by_path(doc))
            frag = (tmp / "generated/h700/linux-firmware.fragment").read_text(encoding="utf-8")
            self.assertIn('CONFIG_EXTRA_FIRMWARE="panels/anbernic,rg40xx-panel.panel '
                          'panels/anbernic,rg40xx-v2-panel.panel rtl_bt/rtl8821cs_config.bin '
                          'rtl_bt/rtl8821cs_fw.bin rtw88/rtw8821c_fw.bin regulatory.db regulatory.db.p7s"', frag)
            self.assertNotIn("excluded", out)
        with c.TempDir() as tmp:
            self.assertEqual(c.run(tmp, "RK3566")[0], 0)
            unk = by_path(fw(tmp, "RK3566"))["rtl_bt/unknown_example.bin"]
            self.assertIsNone(unk["licence"])
            self.assertIn("no usable licence", unk["licence_note"])

    def test_without_whence_patterns_stay_unexpanded(self):
        with c.TempDir() as tmp:
            argv = ["--rocknix", str(c.FIXTURE), "--tag", "next", "--commit", c.COMMIT,
                    "--family", "RK3566", "--out", str(tmp), "--fragment", "none", "-q"]
            self.assertEqual(main_quiet(argv), 0)
            doc = fw(tmp, "RK3566")
            self.assertEqual(doc["linux_firmware"], {"tag": "20260309", "whence": "not given", "expanded": False})
            pats = {e["path"]: e for e in doc["entries"] if e.get("unexpanded")}
            self.assertIn("rt*/*", pats)
            self.assertIn("brcm/*", pats)
            self.assertNotIn("ath3k-1.fw", pats)     # no glob: a plain path, kept as it is
            self.assertEqual(doc["fixes"][0]["kind"], "remove")

    def test_linux_firmware_dir_reads_its_whence(self):
        with c.TempDir() as tmp:
            argv = ["--rocknix", str(c.FIXTURE), "--tag", "next", "--commit", c.COMMIT,
                    "--family", "RK3566", "--out", str(tmp), "--fragment", "none", "-q",
                    "--linux-firmware", str(c.FIXTURE / "linux-firmware")]
            self.assertEqual(main_quiet(argv), 0)
            self.assertTrue(fw(tmp, "RK3566")["linux_firmware"]["expanded"])
            argv[-1] = str(tmp)
            self.assertEqual(main_quiet(argv), 2)       # no WHENCE there

    def test_whence_parser(self):
        w = whence()
        self.assertIn("rtl_bt/rtl8821cs_config.bin", w.files)
        self.assertEqual(w.files["rtl_bt/unknown_example.bin"], "", "listed, but with no usable licence")
        self.assertEqual(w.files["brcm/brcmfmac4356-pcie.bin"],
                         "Redistributable. See LICENCE.broadcom_bcm43xx for details.")
        self.assertIn("mt7662_rom_patch.bin", w.files)   # RawFile
        self.assertEqual(firmware.licence_files("See LICENSE.QualcommAtheros_ar3k for details."),
                         ["LICENSE.QualcommAtheros_ar3k"])

    def test_whence_licence_follows_the_files_it_covers(self):
        # BUILD-14 review: WHENCE writes each Licence line after the files it covers, and a
        # block may have several (linux-firmware 20260309's rtl_bt block: Intel's files, then
        # Realtek's, where the RTL8821CS's are). Files after the last Licence line take it.
        w = firmware.parse_whence(
            "Driver: btrtl - Realtek Bluetooth\n"
            "File: rtl_bt/rtl8723a_fw.bin\n"
            "Licence: Redistributable. See LICENCE.ibt_firmware for details\n"
            "File: rtl_bt/rtl8821cs_fw.bin\n"
            "Link: rtl_bt/rtl8821cs_config.bin -> rtl8761b_config.bin\n"
            "Licence: Redistributable. See LICENCE.rtlwifi_firmware.txt for details.\n"
            "File: rtl_bt/after_the_last.bin\n"
            "--------------------------------------------------------------------------\n"
            "File: brcm/brcmfmac43430-sdio.AP6212.txt\n"
            "Licence: GPLv2. See GPL-2 for details.\n"
            "--------------------------------------------------------------------------\n"
            "File: ath9k_htc/htc_9271-1.4.0.fw\n"
            "Licence: Free software. See LICENCE.open-ath9k-htc-firmware for details\n")
        self.assertEqual(firmware.licence_files(w.licence("rtl_bt/rtl8723a_fw.bin")), ["LICENCE.ibt_firmware"])
        for p in ("rtl_bt/rtl8821cs_fw.bin", "rtl_bt/rtl8821cs_config.bin", "rtl_bt/after_the_last.bin"):
            self.assertEqual(firmware.licence_files(w.licence(p)), ["LICENCE.rtlwifi_firmware.txt"], p)
        self.assertEqual(firmware.licence_files(w.licence("brcm/brcmfmac43430-sdio.AP6212.txt")), ["GPL-2"])
        self.assertEqual(firmware.licence_files(w.licence("ath9k_htc/htc_9271-1.4.0.fw")),
                         ["LICENCE.open-ath9k-htc-firmware"])
        # the GPL texts by their file names; a licence version is not a file
        self.assertEqual(firmware.licence_files("GPLv2 or later. See GPL-2 and GPL-3 for details."),
                         ["GPL-2", "GPL-3"])
        self.assertEqual(firmware.licence_files("GPL-2.0-only, see GPL-2."), ["GPL-2"])

    def test_whence_names_are_read_as_the_shells_read_reads_them(self):
        # BUILD-14: copy-firmware.sh reads WHENCE with "while read l t" (no -r), so an escaped
        # blank stays in the name and the backslash goes: linux-firmware 20260309's Raspberry Pi
        # links are named with blanks, not backslashes.
        w = firmware.parse_whence(
            "File: brcm/brcmfmac43455-sdio.raspberrypi,4-model-b.txt\n"
            "Link: brcm/brcmfmac43455-sdio.Raspberry\\ Pi\\ Foundation-Raspberry\\ Pi\\ 4\\ Model\\ B.txt"
            " -> brcmfmac43455-sdio.raspberrypi,4-model-b.txt\n"
            'File: "brcm/brcmfmac43241b4-sdio.Intel Corp.-VALLEYVIEW C0 PLATFORM.txt"\n'
            "Licence: Redistributable. See LICENCE.broadcom_bcm43xx for details.\n")
        link = "brcm/brcmfmac43455-sdio.Raspberry Pi Foundation-Raspberry Pi 4 Model B.txt"
        self.assertIn(link, w.links)
        self.assertEqual(w.links[link], "brcm/brcmfmac43455-sdio.raspberrypi,4-model-b.txt")
        self.assertIn("brcm/brcmfmac43241b4-sdio.Intel Corp.-VALLEYVIEW C0 PLATFORM.txt", w.files)
        self.assertFalse([n for n in w.files if "\\" in n])

    def test_unknown_builtin_line_stops(self):
        lines = ['elif [ "${DEVICE}" = "X" ]; then',
                 "  cp $(get_build_dir kernel-firmware)/.copied-firmware/qcom/a/* ${PKG_BUILD}/external-firmware/"]
        with self.assertRaises(firmware.ImportError_) as cm:
            firmware.parse_builtin_block(lines, "p.mk:elif#1", 93)
        self.assertIn("p.mk:elif#1, line 94: glob copy not supported", str(cm.exception))

    def test_builtin_block_reads_what_the_block_does(self):
        head = 'elif [ "${DEVICE}" = "X" ]; then'
        mkdir = "mkdir -p ${PKG_BUILD}/external-firmware"
        cp = "cp -Lv $(get_build_dir kernel-firmware)/.copied-firmware/%s ${PKG_BUILD}/external-firmware%s"
        self.assertEqual(firmware.parse_builtin_block(
            [head, mkdir + "/qcom/a", cp % ("qcom/a/b.mbn", "/qcom/a"), cp % ("c.bin", "/qcom/"),
             cp % ("d.bin", "")], "blk"),
            [("kernel-firmware", "qcom/a/b.mbn", "qcom/a/b.mbn"), ("kernel-firmware", "c.bin", "qcom/c.bin"),
             ("kernel-firmware", "d.bin", "d.bin")])
        for line, what in (
                (cp % ("a/b.bin", "/a/renamed.bin"), "a folder the block does not make"),
                (cp % ("a/{b,c}.bin", "/a"), "glob copy not supported"),
                ('FW_LIST="a/b.bin"', "firmware line not understood"),
                ("FW_LIST=\"$(find ${PKG_BUILD}/external-firmware -type f -name '*.bin' | sort | xargs)\"",
                 "firmware line not understood"),
                ('${PKG_BUILD}/scripts/config --set-str CONFIG_EXTRA_FIRMWARE "${FW_LIST} more.bin"',
                 "firmware line not understood")):
            with self.subTest(line=line), self.assertRaises(firmware.ImportError_) as cm:
                firmware.parse_builtin_block([head, mkdir + "/a", line], "blk")
            self.assertIn(what, str(cm.exception))

    def test_builtin_file_nobody_supplies_or_two_do_stops(self):
        cp = ("      cp -Lv $(get_build_dir kernel-firmware)/.copied-firmware/%s "
              "${PKG_BUILD}/external-firmware/rtl_bt\n")
        fw_bin = cp % "rtl_bt/rtl8821cs_fw.bin"
        for more, what in ((cp % "rtl_bt", "rtl_bt is not a file of WHENCE"),
                           (cp % "rtl_bt/nosuch.bin", "rtl_bt/nosuch.bin is not a file of WHENCE"),
                           (cp % "other/rtl8821cs_fw.bin", "rtl_bt/rtl8821cs_fw.bin comes from two places")):
            with self.subTest(more=more), c.TempDir() as tmp:
                src = c.copy_fixture(tmp)
                mk = src / "projects/ROCKNIX/packages/linux/package.mk"
                text = mk.read_text(encoding="utf-8")
                self.assertIn(fw_bin, text)
                mk.write_text(text.replace(fw_bin, fw_bin + more), encoding="utf-8")
                wh = tmp / "WHENCE"
                wh.write_text("File: other/rtl8821cs_fw.bin\n" + (c.FIXTURE / "linux-firmware" / "WHENCE").read_text(
                    encoding="utf-8"), encoding="utf-8")
                code, _o, err = c.run(tmp / "out", "H700", src, "--whence", str(wh))
                self.assertEqual(code, 2)
                self.assertIn(what, err)


class GuardTest(unittest.TestCase):
    def test_install_block_guard(self):
        with c.TempDir() as tmp:
            src = c.copy_fixture(tmp)
            out = tmp / "out"
            self.assertEqual(c.run(out, "RK3566", src)[0], 0)
            guards = json.loads((out / "generated/rk3566/guards.json").read_text(encoding="utf-8"))
            self.assertIn(KF + "/package.mk:makeinstall_target()", guards["blocks"])
            self.assertIn(KF + "/package.mk:post_patch()", guards["blocks"])
            mk = src / KF / "package.mk"
            text = mk.read_text(encoding="utf-8")
            mk.write_text(text.replace("  if [ ${DEVICE} = \"SM8250\" ]; then",
                                       "  # a comment does not count\n  if [ ${DEVICE} = \"SM8350\" ]; then"),
                          encoding="utf-8")
            code, _o, err = c.run(out, "RK3566", src)
            self.assertEqual(code, 3, err)
            self.assertIn("makeinstall_target()", err)


class ListOnlyTest(unittest.TestCase):
    def test_list_only_writes_the_index(self):
        with c.TempDir() as tmp:
            argv = ["--rocknix", str(c.FIXTURE), "--tag", "next", "--commit", c.COMMIT, "--list-only",
                    "--out", str(tmp), "-q"]
            self.assertEqual(main_quiet(argv), 0)
            before = (tmp / "generated/catalog-index.json").read_bytes()
            self.assertEqual(main_quiet(argv + ["--check"]), 0)   # a second run finds no difference
            self.assertEqual((tmp / "generated/catalog-index.json").read_bytes(), before)
            doc = json.loads(before.decode("utf-8"))
            self.assertEqual(sorted(os.listdir(str(tmp / "generated"))), ["catalog-index.json"])
            fams = {f["family"]: f for f in doc["families"]}
            self.assertEqual([e["id"] for e in fams["H700"]["entries"]],
                             ["anbernic-rg40xx-h-ddr4", "anbernic-rg40xx-h-ddr3"])
            self.assertEqual([e["id"] for e in fams["RK3566"]["entries"]],
                             ["anbernic-rg-arc-d", "anbernic-rg-arc-s"])
            self.assertEqual(fams["RK3566"]["entries"][0]["dtb"], "rockchip/rk3566-anbernic-rg-arc-d.dtb")


if __name__ == "__main__":
    unittest.main()
