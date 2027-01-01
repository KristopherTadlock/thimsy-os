"""BUILD-14: Wi-Fi and Bluetooth firmware on the RG ARC cards.

tools/fw_install.py on scratch trees (the install itself), and the committed tree: the RK3566
pack selects package/thimsy-firmware for the family, whose firmware.json lists the ARC-D's
RTL8821CS files and can be installed, generated/rk3566/firmware.mk is what the import's module
renders from it, every download and licence file has its sum, the kernel keeps the chip's
drivers and the ARC-D's device file loads them. No Buildroot, no download.
"""
from __future__ import annotations

import contextlib
import hashlib
import io
import json
import os
import re
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from types import ModuleType

LINUX = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(LINUX / "tools"))
sys.path.insert(0, str(LINUX / "tools" / "thimsy-import"))

import defconfig  # noqa: E402
import fw_install  # noqa: E402
import lint_packages as lp  # noqa: E402
import tree_changes  # noqa: E402
from thimsy_import import fwinstall  # noqa: E402

GEN = LINUX / "generated" / "rk3566"
PKG = LINUX / "package" / "thimsy-firmware"
COMMIT = "1f458414f03e0ae6ce946c742f1580d1421c93b8"
OV = "projects/ROCKNIX/packages/linux-firmware/kernel-firmware/extra-firmware/rtl_bt/rtl8761b_config.bin"


def can_symlink() -> bool:
    with tempfile.TemporaryDirectory() as tmp:
        try:
            os.symlink("x", os.path.join(tmp, "l"))
            return True
        except (OSError, NotImplementedError):
            return False


SYMLINKS = can_symlink()


def small_doc() -> dict:
    sha = "ab" * 32
    return {
        "format": 2, "family": "rk3566", "rocknix_tag": "20261202", "rocknix_commit": COMMIT,
        "linux_firmware": {"tag": "20260309", "whence": "given", "expanded": True},
        "packages": [],
        "downloads": [
            {"kind": "linux-firmware", "name": "linux-firmware-20260309.tar.gz",
             "url": "https://cdn.kernel.org/pub/linux/kernel/firmware/linux-firmware-20260309.tar.gz",
             "sha256": sha},
            {"kind": "rocknix", "name": "rtl8761b_config.bin", "path": OV,
             "url": "https://raw.githubusercontent.com/ROCKNIX/distribution/%s/%s" % (COMMIT, OV),
             "sha256": sha}],
        "entries": [
            {"path": "regulatory.db", "load": "builtin",
             "source": {"kind": "upstream", "package": "wireless-regdb", "path": "regulatory.db"}},
            {"path": "LICENCES/LICENCE.ibt_firmware", "purpose": "licence", "load": "file",
             "source": {"kind": "linux-firmware", "tag": "20260309", "path": "LICENCE.ibt_firmware"}},
            {"path": "brcm/brcmfmac43012-sdio.bin", "load": "file", "link_to": "cypress/cyfmac43012-sdio.bin",
             "source": {"kind": "linux-firmware", "tag": "20260309", "path": "cypress/cyfmac43012-sdio.bin"}},
            {"path": "rtl_bt/rtl8761b_config.bin", "load": "file", "source": {"kind": "rocknix", "path": OV}},
            {"path": "rtl_bt/rtl8821cs_config.bin", "load": "file", "link_to": "rtl_bt/rtl8761b_config.bin",
             "source": {"kind": "linux-firmware", "tag": "20260309", "path": "rtl_bt/rtl8761b_config.bin"}},
            {"path": "rtl_bt/rtl8821cs_fw.bin", "load": "file",
             "source": {"kind": "linux-firmware", "tag": "20260309", "path": "rtl_bt/rtl8821cs_fw.bin"}},
            {"path": "rtw88/rtw8821c_fw.bin", "load": "file",
             "source": {"kind": "linux-firmware", "tag": "20260309", "path": "rtw88/rtw8821c_fw.bin"}}]}


class Scratch:
    """A fake unpacked tarball, download folder and destination."""

    def __enter__(self):
        self._tmp = tempfile.TemporaryDirectory()
        root = Path(self._tmp.name)
        self.tree, self.dl, self.dest = root / "lf", root / "dl", root / "target" / "lib" / "firmware"
        for rel, data in (("LICENCE.ibt_firmware", b"licence\n"),
                          ("cypress/cyfmac43012-sdio.bin", b"cypress"),
                          ("rtl_bt/rtl8761b_config.bin", b"upstream config"),
                          ("rtl_bt/rtl8821cs_fw.bin", b"bt fw"),
                          ("rtw88/rtw8821c_fw.bin", b"wifi fw")):
            p = self.tree / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(data)
        self.dl.mkdir()
        (self.dl / "rtl8761b_config.bin").write_bytes(b"rocknix config")
        return self

    def __exit__(self, *exc):
        self._tmp.cleanup()

    def run(self, doc: dict, tag: str = "20260309") -> "tuple[int, str]":
        with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False, encoding="utf-8") as f:
            json.dump(doc, f)
            name = f.name
        try:
            err = io.StringIO()
            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(err):
                code = fw_install.main(["install", "--doc", name, "--tag", tag, "--tree", str(self.tree),
                                        "--dl", str(self.dl), "--dest", str(self.dest)])
            return code, err.getvalue()
        finally:
            os.unlink(name)


@unittest.skipUnless(SYMLINKS, "this system cannot make symbolic links")
class InstallTest(unittest.TestCase):
    def test_installs_the_arc_ds_files(self):
        with Scratch() as s:
            code, err = s.run(small_doc())
            self.assertEqual(code, 0, err)
            self.assertEqual((s.dest / "rtw88" / "rtw8821c_fw.bin").read_bytes(), b"wifi fw")
            self.assertEqual((s.dest / "rtl_bt" / "rtl8821cs_fw.bin").read_bytes(), b"bt fw")
            # ROCKNIX's overlay replaced rtl8761b_config.bin, and the 8821CS's config is a link
            # to it: the overlay's bytes, as ROCKNIX's cp -L gave
            cfg = s.dest / "rtl_bt" / "rtl8821cs_config.bin"
            self.assertTrue(cfg.is_symlink())
            self.assertEqual(os.readlink(str(cfg)), "rtl8761b_config.bin")
            self.assertEqual(cfg.read_bytes(), b"rocknix config")
            # a link whose target is not listed is a copy of its source
            copy = s.dest / "brcm" / "brcmfmac43012-sdio.bin"
            self.assertFalse(copy.is_symlink())
            self.assertEqual(copy.read_bytes(), b"cypress")
            self.assertFalse((s.dest / "cypress").exists())
            self.assertEqual((s.dest / "LICENCES" / "LICENCE.ibt_firmware").read_bytes(), b"licence\n")
            self.assertFalse((s.dest / "regulatory.db").exists())     # wireless-regdb's
            self.assertEqual((s.dest / "rtw88" / "rtw8821c_fw.bin").stat().st_mode & 0o777, 0o644)
            self.assertEqual((s.dest / "rtw88").stat().st_mode & 0o777, 0o755)

    def test_a_second_install_replaces_files_and_links(self):
        with Scratch() as s:
            self.assertEqual(s.run(small_doc())[0], 0)
            (s.tree / "rtw88" / "rtw8821c_fw.bin").write_bytes(b"new")
            code, err = s.run(small_doc())
            self.assertEqual(code, 0, err)
            self.assertEqual((s.dest / "rtw88" / "rtw8821c_fw.bin").read_bytes(), b"new")
            self.assertTrue((s.dest / "rtl_bt" / "rtl8821cs_config.bin").is_symlink())

    def test_installs_the_rk3566_document(self):
        # The committed list, each source file holding its own path: every listed file is there,
        # with the bytes of the source the document gives it (a link's, those of its target).
        doc = json.loads((GEN / "firmware.json").read_text(encoding="utf-8"))
        names = {d["path"]: d["name"] for d in doc["downloads"] if d["kind"] != "linux-firmware"}
        entries = [e for e in doc["entries"] if e["source"]["kind"] != "upstream"]
        with Scratch() as s:
            for e in entries:
                src = e["source"]
                f = s.tree / src["path"] if src["kind"] == "linux-firmware" else s.dl / names[src["path"]]
                f.parent.mkdir(parents=True, exist_ok=True)
                f.write_bytes(src["path"].encode("utf-8"))
            source = {e["path"]: e["source"]["path"] for e in entries}
            want = {e["path"]: source.get(e.get("link_to"), source[e["path"]]) for e in entries}
            code, err = s.run(doc, doc["linux_firmware"]["tag"])
            self.assertEqual(code, 0, err)
            got = {p.relative_to(s.dest).as_posix(): p.read_bytes().decode("utf-8")
                   for p in s.dest.rglob("*") if p.is_file()}
            self.assertEqual({p: (got.get(p), want.get(p)) for p in sorted(set(got) | set(want))
                              if got.get(p) != want.get(p)}, {}, "path: (installed, listed)")


class RefusalTest(unittest.TestCase):
    def test_a_missing_source_stops_before_anything_is_written(self):
        with Scratch() as s:
            (s.tree / "rtw88" / "rtw8821c_fw.bin").unlink()
            code, err = s.run(small_doc())
            self.assertEqual(code, 1)
            self.assertIn("rtw88/rtw8821c_fw.bin: its source", err)
            self.assertFalse(s.dest.exists())

    def test_a_missing_download_stops(self):
        with Scratch() as s:
            (s.dl / "rtl8761b_config.bin").unlink()
            code, err = s.run(small_doc())
            self.assertEqual(code, 1)
            self.assertIn("rtl_bt/rtl8761b_config.bin: its source", err)

    def test_another_tag_stops(self):
        with Scratch() as s:
            code, err = s.run(small_doc(), tag="20261124")
            self.assertEqual(code, 1)
            self.assertIn("linux-firmware 20260309, the package unpacked 20261124", err)

    def test_a_document_with_problems_stops(self):
        doc = small_doc()
        doc["downloads"].pop()
        with Scratch() as s:
            code, err = s.run(doc)
            self.assertEqual(code, 1)
            self.assertIn("no download for rocknix", err)

    def test_a_folder_in_a_files_place_stops(self):
        if not SYMLINKS:
            self.skipTest("this system cannot make symbolic links")
        with Scratch() as s:
            (s.dest / "rtw88" / "rtw8821c_fw.bin").mkdir(parents=True)
            code, err = s.run(small_doc())
            self.assertEqual(code, 1)
            self.assertIn("a folder is in the way", err)


class CommittedTest(unittest.TestCase):
    """The RK3566 import as committed."""

    @classmethod
    def setUpClass(cls):
        cls.doc = json.loads((GEN / "firmware.json").read_text(encoding="utf-8"))
        cls.plan = fwinstall.plan(cls.doc)

    def test_the_rk3566_document_can_be_installed(self):
        self.assertEqual(fwinstall.problems(self.doc), [])
        self.assertEqual(self.plan.tag, "20260309")

    def test_every_listed_file_is_installed_and_nothing_else(self):
        # The family's whole list after ROCKNIX's fixes, the regulatory database aside (built
        # into the kernel from wireless-regdb, P2A-6).
        want = {e["path"] for e in self.doc["entries"]
                if not (e["source"]["kind"] == "upstream" and e["source"].get("package") == "wireless-regdb")}
        got = self.plan.dests()
        self.assertEqual(len(got), len(set(got)))
        self.assertEqual(set(got), want)
        self.assertFalse([p for p in got if re.match(r"brcm/.*-pcie\.", p)], "ROCKNIX's fix removes them")

    def test_the_arc_ds_wifi_and_bluetooth_files(self):
        # The RTL8821CS: Wi-Fi by rtw88_8821cs, Bluetooth by hci_uart's H5 with btrtl, which
        # asks for rtl_bt/rtl8821cs_fw.bin and rtl_bt/rtl8821cs_config.bin.
        files = {d: (k, r) for d, k, r in self.plan.files}
        links = dict(self.plan.links)
        self.assertEqual(files["rtw88/rtw8821c_fw.bin"], ("tree", "rtw88/rtw8821c_fw.bin"))
        self.assertEqual(files["rtl_bt/rtl8821cs_fw.bin"], ("tree", "rtl_bt/rtl8821cs_fw.bin"))
        self.assertEqual(links["rtl_bt/rtl8821cs_config.bin"], "rtl8761b_config.bin")
        self.assertEqual(files["rtl_bt/rtl8761b_config.bin"], ("dl", "rtl8761b_config.bin"))
        self.assertIn("LICENCES/LICENCE.rtlwifi_firmware.txt", files)
        # WHENCE gives the RTL8821CS's Bluetooth files Realtek's licence, not the Intel licence
        # of the files before them in the rtl_bt block (BUILD-14 review)
        by_path = {e["path"]: e for e in self.doc["entries"]}
        for p in ("rtw88/rtw8821c_fw.bin", "rtl_bt/rtl8821cs_fw.bin", "rtl_bt/rtl8821cs_config.bin"):
            self.assertEqual(by_path[p]["licence_files"], ["LICENCE.rtlwifi_firmware.txt"], p)

    def test_every_licence_text_named_is_installed(self):
        # GPL-2 (brcm's NVRAM .txt files) and open-ath9k-htc's licence among them
        files = {d for d, _k, _r in self.plan.files}
        named = {n for e in self.doc["entries"] for n in e.get("licence_files") or []}
        self.assertIn("GPL-2", named)
        self.assertIn("LICENCE.open-ath9k-htc-firmware", named)
        for n in named:
            self.assertIn("LICENCES/" + n, files, n)

    def test_names_have_no_backslash(self):
        # copy-firmware.sh's read drops WHENCE's escapes (BUILD-14)
        names = self.plan.dests()
        self.assertFalse([n for n in names if "\\" in n])
        self.assertIn("brcm/brcmfmac43455-sdio.Raspberry Pi Foundation-Raspberry Pi 4 Model B.txt", names)

    def test_firmware_mk_is_rendered_from_the_document(self):
        self.assertEqual((GEN / "firmware.mk").read_text(encoding="utf-8"), fwinstall.package_mk(self.doc, "RK3566"))

    def test_downloads_are_pinned(self):
        dls = {d["name"]: d for d in self.doc["downloads"]}
        tar = dls["linux-firmware-20260309.tar.gz"]
        self.assertEqual(tar["url"], "https://cdn.kernel.org/pub/linux/kernel/firmware/linux-firmware-20260309.tar.gz")
        self.assertEqual(tar["sha256"], "28fb1b57fa9531edbd001a2462068267f10622e613abd40f952344b3f1fc5a16")
        for d in self.doc["downloads"]:
            if d["kind"] == "rocknix":
                self.assertTrue(d["url"].startswith("https://raw.githubusercontent.com/ROCKNIX/distribution/%s/" % COMMIT))
            elif d["kind"] == "rocknix-extra-firmware":
                self.assertTrue(d["url"].startswith("https://raw.githubusercontent.com/ROCKNIX/extra-firmware/"
                                                    "8834a0c80f5b24fee5ed9e18c1560dc48a6f1bd9/"), d["url"])

    def test_hash_file_has_every_download_and_licence_file(self):
        lines = {}
        for raw in (PKG / "thimsy-firmware.hash").read_text(encoding="utf-8").splitlines():
            s = raw.strip()
            if s and not s.startswith("#"):
                algo, digest, name = s.split()
                self.assertEqual(algo, "sha256")
                self.assertNotIn(name, lines, "one line per file")
                lines[name] = digest
        for fam in sorted((LINUX / "generated").glob("*/firmware.mk")):
            doc = json.loads((fam.parent / "firmware.json").read_text(encoding="utf-8"))
            for d in doc["downloads"]:
                with self.subTest(family=fam.parent.name, download=d["name"]):
                    self.assertEqual(lines.get(d["name"]), d["sha256"])
            for lic in ["WHENCE"] + fwinstall.licence_files(doc):
                with self.subTest(family=fam.parent.name, licence=lic):
                    self.assertIn(lic, lines)

    def test_the_hw_pack_selects_it_for_the_family(self):
        tree = defconfig.Tree(LINUX)
        m = tree.merge("thimsy_rk3566_hw")
        vals = {s.symbol: s.value for s in m.settings.values()}
        self.assertEqual(vals.get("BR2_PACKAGE_THIMSY_FIRMWARE"), "y")
        self.assertEqual(vals.get("BR2_PACKAGE_THIMSY_FIRMWARE_FAMILY"), '"rk3566"')
        self.assertEqual(vals.get("BR2_PACKAGE_WIRELESS_REGDB"), "y")
        committed = (LINUX / "configs" / "thimsy_rk3566_hw_defconfig").read_text(encoding="utf-8")
        self.assertIn('BR2_PACKAGE_THIMSY_FIRMWARE_FAMILY="rk3566"', committed)

    def test_the_recipe(self):
        rep = lp.lint(LINUX, None)
        self.assertEqual([e for e in rep.errors if "thimsy-firmware" in e], [])
        mk = (PKG / "thimsy-firmware.mk").read_text(encoding="utf-8")
        # read with $(file <), never include: generic-package names the package after the
        # folder of the last makefile read, which an include would make "rk3566" (BUILD-14 review)
        self.assertIn("$(eval $(file <$(BR2_EXTERNAL_THIMSY_PATH)/generated/$(THIMSY_FIRMWARE_FAMILY)/firmware.mk))", mk)
        self.assertNotRegex(mk, r"(?m)^\s*-?s?include\b")
        self.assertLess(mk.index("$(file <"), mk.index("$(eval $(generic-package))"))
        self.assertNotIn("'", recipe_licence(mk), "legal-info echoes the licence in single quotes")
        self.assertIn("tools/fw_install.py install", mk)
        self.assertIn("--dest $(TARGET_DIR)/lib/firmware", mk)
        recipe = lp.Recipe(PKG / "thimsy-firmware.mk")
        self.assertEqual(recipe.vars["THIMSY_FIRMWARE_DEPENDENCIES"], "host-python3")
        self.assertEqual(recipe.vars["THIMSY_FIRMWARE_LICENSE_FILES"], "WHENCE $(THIMSY_FIRMWARE_LF_LICENCES)")
        # firmware.mk sets only the recipe's own variables
        for line in (GEN / "firmware.mk").read_text(encoding="utf-8").splitlines():
            m = re.match(r"^([A-Za-z0-9_]+)\s*=", line)
            if m:
                self.assertTrue(m.group(1).startswith("THIMSY_FIRMWARE_"), line)

    def test_a_change_of_the_list_or_the_install_builds_it_again(self):
        # Buildroot keeps an installed package while its version stays (ROCKNIX's tag and commit):
        # build.sh cleans those whose inputs tree_changes.py finds changed. Its inputs are the
        # list and every file of ours the install runs.
        modules = [m for t in (fw_install, fwinstall) for m in [t] + list(vars(t).values()) if isinstance(m, ModuleType)]
        files = {Path(m.__file__).resolve() for m in modules if getattr(m, "__file__", None)}
        inputs = {f.relative_to(LINUX) for f in files if LINUX in f.parents}
        self.assertIn(Path("tools/thimsy-import/thimsy_import/fwinstall.py"), inputs)
        inputs |= {Path("generated/rk3566/firmware.json"), Path("generated/rk3566/firmware.mk")}
        with tempfile.TemporaryDirectory() as tmp:
            for rel in inputs | {Path("package/thimsy-firmware/thimsy-firmware.mk")}:
                (Path(tmp) / rel).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(str(LINUX / rel), str(Path(tmp) / rel))
            for rel in sorted(inputs):
                with self.subTest(path=rel.as_posix()):
                    old = tree_changes.state(Path(tmp), {}, None)
                    with open(str(Path(tmp) / rel), "ab") as f:
                        f.write(b"\n")
                    self.assertEqual(tree_changes.changed(old, tree_changes.state(Path(tmp), {}, None)),
                                     ["thimsy-firmware"])

    def test_the_kernel_waits_for_the_firmware(self):
        # linux.mk takes the extension files of BR2_EXTERNAL trees before its own evaluation, so
        # CONFIG_EXTRA_FIRMWARE files thimsy-firmware installs are there when the kernel builds.
        ext = (LINUX / "linux" / "linux-ext-thimsy-firmware.mk").read_text(encoding="utf-8")
        self.assertIn("LINUX_DEPENDENCIES += $(if $(BR2_PACKAGE_THIMSY_FIRMWARE),thimsy-firmware)", ext)


def recipe_licence(mk: str) -> str:
    return "\n".join(l for l in mk.splitlines() if l.startswith("THIMSY_FIRMWARE_LICENSE"))


class ArcDeviceTest(unittest.TestCase):
    def test_the_arc_d_loads_the_chips_drivers(self):
        d = json.loads((LINUX / "board" / "rk3566" / "devices" / "anbernic-rg-arc-d.json").read_text(encoding="utf-8"))
        self.assertTrue(d["bluetooth"])
        self.assertEqual(d["modules"], ["panfrost", "goodix_ts", "pwrseq_simple", "rtw88_8821cs", "hci_uart"])
        s = json.loads((LINUX / "board" / "rk3566" / "devices" / "anbernic-rg-arc-s.json").read_text(encoding="utf-8"))
        self.assertFalse(s["bluetooth"])
        self.assertEqual(s["modules"], ["panfrost"])

    def test_rtw88_runs_with_deep_lps_off_as_on_rocknix(self):
        # ROCKNIX's RK3566 linux package installs modprobe.d/rtw88.conf: with Wi-Fi power saving
        # on, rtw88_core needs disable_lps_deep=y or the chip crashes (BUILD-14 review). The
        # family's overlay is in every RK3566 root; BusyBox's full modprobe reads /etc/modprobe.d.
        conf = LINUX / "board" / "rk3566" / "common" / "rootfs-overlay" / "etc" / "modprobe.d" / "rtw88.conf"
        lines = [l.strip() for l in conf.read_text(encoding="utf-8").splitlines()
                 if l.strip() and not l.startswith("#")]
        self.assertEqual(lines, ["options rtw88_core disable_lps_deep=y"])
        bb = (LINUX / "board" / "common" / "busybox.fragment").read_text(encoding="utf-8")
        self.assertIn("CONFIG_MODPROBE=y\n", bb)
        self.assertNotIn("CONFIG_MODPROBE_SMALL=y", bb)

    def test_the_kernel_keeps_the_chips_drivers(self):
        want = {}
        for raw in (LINUX / "board" / "rk3566" / "linux.d" / "wifi-bt.fragment").read_text(encoding="utf-8").splitlines():
            m = re.match(r"^(CONFIG_[A-Z0-9_]+)=(\S+)$", raw)
            if m:
                want[m.group(1)] = m.group(2)
        for opt, val in (("CONFIG_RTW88_8821CS", "m"), ("CONFIG_BT_HCIUART", "m"), ("CONFIG_BT_HCIUART_RTL", "y"),
                         ("CONFIG_BT_HCIUART_3WIRE", "y"), ("CONFIG_SERIAL_DEV_BUS", "y"),
                         ("CONFIG_SERIAL_DEV_CTRL_TTYPORT", "y"), ("CONFIG_CFG80211", "m"),
                         ("CONFIG_PWRSEQ_SIMPLE", "m"), ("CONFIG_MMC_DW_ROCKCHIP", "y")):
            self.assertEqual(want.get(opt), val, opt)
        crit = (LINUX / "tools" / "thimsy-import" / "kernel-critical.d" / "wifi-bt.conf").read_text(encoding="utf-8")
        self.assertIn("[RK3566]", crit)
        # ROCKNIX's RK3566 config, as imported, already has each one
        base = (LINUX / "gpl" / "generated" / "rk3566" / "linux" / "config").read_text(encoding="utf-8")
        for opt, val in want.items():
            # The power sequence and the Wi-Fi stack are built in there; ours are modules that load after the menu.
            self.assertIn("%s=%s\n" % (opt, "y" if opt in ("CONFIG_PWRSEQ_SIMPLE", "CONFIG_CFG80211", "CONFIG_MAC80211") else val), base, opt)

    def test_the_device_tree_describes_both_halves(self):
        # Mainline's rgxx3 dtsi (included by the ARC's) has the SDIO node and the Bluetooth node;
        # ROCKNIX's 1009 maps the Wi-Fi host-wake interrupt.
        patch = (LINUX / "gpl" / "generated" / "rk3566" / "linux" / "patches" / "04-device" /
                 "1009-arm64-dts-rockchip-Map-wifi-host-wake-interrupt-for-.patch").read_text(encoding="utf-8")
        self.assertIn("rtl8821cs wifi", patch)
        self.assertIn("rk3566-anbernic-rgxx3.dtsi", patch)


if __name__ == "__main__":
    unittest.main()
