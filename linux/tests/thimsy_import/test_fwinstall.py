"""BUILD-14: what package/thimsy-firmware installs from a family's firmware.json
(thimsy_import/fwinstall.py), each case on a small document; the importer's choice to select
the package, and the generated firmware.mk, golden."""

from __future__ import annotations

import copy
import os
import sys
import unittest
from collections import OrderedDict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _common as c  # noqa: E402
from thimsy_import import firmware, fwinstall  # noqa: E402

SHA = "ab" * 32
OV = "projects/ROCKNIX/packages/linux-firmware/kernel-firmware/extra-firmware/rtl_bt/rtl8761b_config.bin"
COMMIT = "1f458414f03e0ae6ce946c742f1580d1421c93b8"


def lf(path, src=None, **kw):
    e = OrderedDict([("path", path), ("purpose", kw.pop("purpose", "wifi")), ("load", kw.pop("load", "file")),
                     ("source", OrderedDict([("kind", "linux-firmware"), ("tag", kw.pop("tag", "20260309")),
                                             ("path", src or path)]))])
    e.update(kw)
    return e


def doc() -> dict:
    """The RG ARC-D's own files, as the RK3566 import lists them, and one copy-only link."""
    return OrderedDict([
        ("format", 2), ("family", "rk3566"), ("rocknix_tag", "20261202"), ("rocknix_commit", COMMIT),
        ("linux_firmware", OrderedDict([("tag", "20260309"), ("whence", "given"), ("expanded", True)])),
        ("packages", []),
        ("downloads", [
            OrderedDict([("kind", "linux-firmware"), ("name", "linux-firmware-20260309.tar.gz"),
                         ("url", "https://cdn.kernel.org/pub/linux/kernel/firmware/linux-firmware-20260309.tar.gz"),
                         ("sha256", SHA)]),
            OrderedDict([("kind", "rocknix"), ("name", "rtl8761b_config.bin"), ("path", OV),
                         ("url", "https://raw.githubusercontent.com/ROCKNIX/distribution/%s/%s" % (COMMIT, OV)),
                         ("sha256", SHA), ("bytes", 25)])]),
        ("entries", [
            OrderedDict([("path", "regulatory.db"), ("purpose", "regdb"), ("load", "builtin"),
                         ("source", OrderedDict([("kind", "upstream"), ("package", "wireless-regdb"),
                                                 ("path", "regulatory.db")]))]),
            lf("LICENCES/LICENCE.ibt_firmware", "LICENCE.ibt_firmware", purpose="licence"),
            lf("brcm/brcmfmac43012-sdio.bin", "cypress/cyfmac43012-sdio.bin",
               link_to="cypress/cyfmac43012-sdio.bin"),
            OrderedDict([("path", "rtl_bt/rtl8761b_config.bin"), ("purpose", "bluetooth"), ("load", "file"),
                         ("source", OrderedDict([("kind", "rocknix"), ("path", OV)])),
                         ("replaces", "linux-firmware rtl_bt/rtl8761b_config.bin")]),
            lf("rtl_bt/rtl8821cs_config.bin", "rtl_bt/rtl8761b_config.bin", purpose="bluetooth",
               link_to="rtl_bt/rtl8761b_config.bin"),
            lf("rtl_bt/rtl8821cs_fw.bin", purpose="bluetooth"),
            lf("rtw88/rtw8821c_fw.bin"),
        ])])


class PlanTest(unittest.TestCase):
    def test_the_arc_ds_files(self):
        p = fwinstall.plan(doc())
        self.assertEqual(p.tag, "20260309")
        self.assertEqual(p.files, [
            ("LICENCES/LICENCE.ibt_firmware", "tree", "LICENCE.ibt_firmware"),
            ("brcm/brcmfmac43012-sdio.bin", "tree", "cypress/cyfmac43012-sdio.bin"),
            ("rtl_bt/rtl8761b_config.bin", "dl", "rtl8761b_config.bin"),
            ("rtl_bt/rtl8821cs_fw.bin", "tree", "rtl_bt/rtl8821cs_fw.bin"),
            ("rtw88/rtw8821c_fw.bin", "tree", "rtw88/rtw8821c_fw.bin")])
        # A link whose target is listed points at it, so it takes the overlay's bytes as cp -L
        # did; one whose target is not listed is a copy of its source.
        self.assertEqual(p.links, [("rtl_bt/rtl8821cs_config.bin", "rtl8761b_config.bin")])

    def test_regdb_is_wireless_regdbs(self):
        self.assertNotIn("regulatory.db", fwinstall.plan(doc()).dests())

    def test_a_path_listed_twice_with_one_source_is_installed_once(self):
        d = doc()
        d["entries"].append(lf("rtw88/rtw8821c_fw.bin", load="builtin"))
        self.assertEqual(fwinstall.plan(d).dests().count("rtw88/rtw8821c_fw.bin"), 1)
        self.assertEqual(fwinstall.builtin_files(d), ["rtw88/rtw8821c_fw.bin"])

    def test_relative_links(self):
        self.assertEqual(fwinstall.relative_link("rtl_bt/a.bin", "rtl_bt/b.bin"), "b.bin")
        self.assertEqual(fwinstall.relative_link("brcm/a.bin", "cypress/b.bin"), "../cypress/b.bin")
        self.assertEqual(fwinstall.relative_link("a.bin", "x/y/b.bin"), "x/y/b.bin")
        self.assertEqual(fwinstall.relative_link("x/y/a.bin", "x/b.bin"), "../b.bin")

    def test_licence_files(self):
        self.assertEqual(fwinstall.licence_files(doc()), ["LICENCE.ibt_firmware"])


class ProblemsTest(unittest.TestCase):
    def check(self, change, want):
        d = doc()
        change(d)
        got = fwinstall.problems(d)
        self.assertTrue(any(want in g for g in got), got)
        with self.assertRaises(ValueError):
            fwinstall.plan(d)

    def test_the_arc_ds_document_has_none(self):
        self.assertEqual(fwinstall.problems(doc()), [])

    def test_unexpanded_lists(self):
        self.check(lambda d: d["linux_firmware"].update(expanded=False), "not expanded")

    def test_an_unexpanded_entry(self):
        self.check(lambda d: d["entries"].append(OrderedDict([
            ("path", "*"), ("load", "file"), ("unexpanded", True),
            ("source", OrderedDict([("kind", "rocknix-extra-firmware"), ("path", "RK3566/*")]))])),
            "rocknix-extra-firmware RK3566/* is not expanded")

    def test_a_package_whose_files_are_not_listed(self):
        self.check(lambda d: d["packages"].append({"name": "extra-firmware", "files": "unexpanded"}),
                   "package extra-firmware: files not listed")

    def test_another_packages_file(self):
        self.check(lambda d: d["entries"].append(OrderedDict([
            ("path", "x.bin"), ("load", "builtin"),
            ("source", OrderedDict([("kind", "upstream"), ("package", "rtl8188fu-firmware"), ("path", "x.bin")]))])),
            "package rtl8188fu-firmware")

    def test_a_file_made_from_rocknixs_patch(self):
        self.check(lambda d: d["entries"].append(OrderedDict([
            ("path", "brcm/x.txt"), ("load", "file"),
            ("source", OrderedDict([("kind", "thimsy-release"), ("path", "brcm/x.txt")]))])),
            "thimsy-release file")

    def test_a_rocknix_file_without_its_download(self):
        self.check(lambda d: d["downloads"].pop(), "no download for rocknix")

    def test_no_tarball(self):
        self.check(lambda d: d["downloads"].pop(0), "no linux-firmware tarball")

    def test_a_download_without_a_sum(self):
        self.check(lambda d: d["downloads"][1].update(sha256=None), "rtl8761b_config.bin: no sha256")

    def test_a_download_whose_address_ends_in_another_name(self):
        self.check(lambda d: d["downloads"][1].update(url="https://example.com/other.bin"),
                   "does not end in its name")

    def test_two_downloads_of_one_name(self):
        def dup(d):
            x = copy.deepcopy(d["downloads"][1])
            x["path"] = OV.replace("rtl_bt/", "other/")
            d["downloads"].append(x)
        self.check(dup, "two downloads named rtl8761b_config.bin")

    def test_paths_outside_the_firmware_folder(self):
        for bad in ("../etc/passwd", "/lib/x.bin", "a//b.bin", "a\\b.bin", "a/./b.bin"):
            with self.subTest(path=bad):
                self.check(lambda d: d["entries"].append(lf(bad, "rtw88/rtw8821c_fw.bin")), repr(bad))

    def test_make_lists_take_plain_names_only(self):
        for bad in ("LICENCE a", "LICENCE.$(shell id)", "LICENCE#x"):
            with self.subTest(path=bad):
                self.check(lambda d: d["entries"].append(lf("LICENCES/x", bad, purpose="licence")), repr(bad))
                self.check(lambda d: d["entries"].append(lf(bad, load="builtin")), repr(bad))

    def test_another_linux_firmware_tag(self):
        self.check(lambda d: d["entries"].append(lf("x.bin", tag="20261124")), "linux-firmware 20261124")

    def test_one_path_two_sources(self):
        self.check(lambda d: d["entries"].append(lf("rtw88/rtw8821c_fw.bin", "rtw88/rtw8822c_fw.bin")),
                   "two different sources")


class PackageMkTest(unittest.TestCase):
    def test_golden(self):
        self.assertEqual(fwinstall.package_mk(doc(), "RK3566"), "\n".join([
            "# Generated by thimsy-import from ROCKNIX 20261202 (1f458414f03e) for RK3566. Do not edit.",
            "# package/thimsy-firmware's downloads for the files firmware.json lists (DECISIONS.md",
            "# BUILD-14): linux-firmware at ROCKNIX's kernel-firmware PKG_VERSION, and each file of",
            "# ROCKNIX's own at its commit. The hashes are in package/thimsy-firmware/thimsy-firmware.hash.",
            "THIMSY_FIRMWARE_PIN = 20260309-1f458414f03e",
            "THIMSY_FIRMWARE_LF_TAG = 20260309",
            "THIMSY_FIRMWARE_LF_SITE = https://cdn.kernel.org/pub/linux/kernel/firmware",
            "THIMSY_FIRMWARE_LF_SOURCE = linux-firmware-20260309.tar.gz",
            "THIMSY_FIRMWARE_FILE_URLS = \\",
            "\thttps://raw.githubusercontent.com/ROCKNIX/distribution/%s/%s" % (COMMIT, OV),
            "THIMSY_FIRMWARE_LF_LICENCES = \\",
            "\tLICENCE.ibt_firmware",
            "THIMSY_FIRMWARE_BUILTIN =",
            ""]))

    def test_refuses_a_document_with_problems(self):
        d = doc()
        d["downloads"].pop()
        with self.assertRaises(ValueError):
            fwinstall.package_mk(d, "RK3566")


class DownloadsTest(unittest.TestCase):
    def test_raw_addresses(self):
        self.assertEqual(fwinstall.raw_url("https://github.com/ROCKNIX/extra-firmware", "abc", "RK3566/x.bin"),
                         "https://raw.githubusercontent.com/ROCKNIX/extra-firmware/abc/RK3566/x.bin")
        self.assertEqual(fwinstall.raw_url("https://github.com/ROCKNIX/extra-firmware.git/", "abc", "x.bin"),
                         "https://raw.githubusercontent.com/ROCKNIX/extra-firmware/abc/x.bin")
        self.assertIsNone(fwinstall.raw_url("https://gitlab.com/a/b", "abc", "x.bin"))
        self.assertIsNone(fwinstall.raw_url("https://github.com/a/b", "abc", "has space.bin"))
        self.assertIsNone(fwinstall.raw_url("https://github.com/a/b", None, "x.bin"))

    def test_only_the_files_an_entry_takes(self):
        used = firmware.Entry("rtl_bt/rtl8761b_config.bin", "file", OrderedDict([("kind", "rocknix"), ("path", OV)]), [])
        star = firmware.Entry("*", "file", OrderedDict([("kind", "rocknix-extra-firmware"), ("path", "RK3566/*")]), [])
        star.unexpanded = True
        sums = {("rocknix", OV): (SHA, 25), ("rocknix", "projects/other.bin"): (SHA, 1)}
        got = fwinstall.downloads("https://cdn.kernel.org/x/linux-firmware-1.tar.gz", SHA, COMMIT,
                                  [{"name": "extra-firmware", "site": "https://github.com/ROCKNIX/extra-firmware",
                                    "version": "e" * 40}], [used, star], sums)
        self.assertEqual([d["name"] for d in got], ["linux-firmware-1.tar.gz", "rtl8761b_config.bin"])
        self.assertEqual(got[1]["sha256"], SHA)
        self.assertEqual(got[1]["url"], "https://raw.githubusercontent.com/ROCKNIX/distribution/%s/%s" % (COMMIT, OV))


class ImportSelectsTest(unittest.TestCase):
    """The importer writes firmware.mk and selects the package only for a document it can install."""

    def test_unexpanded_extra_firmware_selects_nothing(self):
        with c.TempDir() as tmp:
            code, out, err = c.run(tmp, "RK3566")
            self.assertEqual(code, 0, err)
            gen = tmp / "generated" / "rk3566"
            self.assertFalse((gen / "firmware.mk").exists())
            self.assertNotIn("THIMSY_FIRMWARE", (gen / "defconfig.fragment").read_text(encoding="utf-8"))
            self.assertIn("firmware: thimsy-firmware not selected for RK3566", out)

    def test_with_extra_firmware_it_is_selected(self):
        with c.TempDir() as tmp:
            code, out, err = c.run(tmp, "RK3566", None, "--extra-firmware",
                                   str(c.LINUX / "tests" / "fixtures" / "extra-firmware"))
            self.assertEqual(code, 0, err)
            gen = tmp / "generated" / "rk3566"
            frag = (gen / "defconfig.fragment").read_text(encoding="utf-8").splitlines()
            self.assertEqual(frag[-2:], ["BR2_PACKAGE_THIMSY_FIRMWARE=y",
                                         'BR2_PACKAGE_THIMSY_FIRMWARE_FAMILY="rk3566"'])
            import json
            fwdoc = json.loads((gen / "firmware.json").read_text(encoding="utf-8"))
            self.assertEqual((gen / "firmware.mk").read_text(encoding="utf-8"),
                             fwinstall.package_mk(fwdoc, "RK3566"))
            self.assertIn("aw88166_acf.bin", (gen / "firmware.mk").read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
