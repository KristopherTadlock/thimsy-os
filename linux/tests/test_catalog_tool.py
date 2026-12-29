# SPDX-License-Identifier: MIT
"""tools/catalog.py: build, check, lock and export (docs/linux/DEVICE-CATALOG.md 4, 8).

The committed catalog is checked against the tree; the lock and export run on a small
synthetic family ("tst") with a fake fetcher and a small genimage-shaped image, so
nothing is fetched and nothing is built.

    py -3.12 -B -I -m unittest discover -s linux/tests -t linux -p test_catalog_tool.py
"""
from __future__ import annotations

import hashlib
import contextlib
import copy
import io
import json
import os
import shutil
import sys
import tarfile
import tempfile
import unittest
from collections import OrderedDict
from pathlib import Path
from typing import Dict, List
from unittest import mock

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(LINUX / "tools"))

import catalog  # noqa: E402
import gpt_check  # noqa: E402
import test_gpt_check as tg  # noqa: E402

FIXTURE = LINUX / "tests" / "fixtures" / "rocknix-mini"
PATCH = ("projects/ROCKNIX/packages/linux-firmware/kernel-firmware/patches/"
         "kernel-firmware-02-add-brcmfmac-43xxx-configs.patch")
COMMIT = "cefc14339a4ae18c02bb69888f27835e50664b60"
RELEASE = "0.1.0-test1"
MIB = 1024 * 1024
TST_CFG = """image thimsy-tst.img {
	size = 48M
	hdimage {
		partition-table-type = "gpt"
	}
	partition idbloader {
		in-partition-table = "false"
		image = "idbloader.img"
		offset = 32K
		size = 8160K
	}
	partition uboot {
		partition-type-uuid = "8DA63339-0007-60C0-C436-083AC8230908"
		image = "u-boot.itb"
		offset = 8M
		size = 1M
	}
	partition boot {
		partition-type-uuid = "8DA63339-0007-60C0-C436-083AC8230908"
		image = "boot.img"
		offset = 10M
		size = 1M
	}
	partition root {
		partition-type-uuid = "B921B045-1DF0-41C3-AF44-4C6F280D3FAE"
		image = "rootfs.erofs"
		offset = 12M
		size = 1M
	}
	partition data {
		partition-type-uuid = "933AC7E1-2EB4-4F13-B844-0E14E2AEF915"
		image = "data.ext4"
		offset = 14M
		size = 1M
	}
	partition info {
		partition-type-uuid = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"
		image = "info.vfat"
		offset = 15M
		size = 32M
	}
}
"""
LF = "20260309"


def lf_url(path: str) -> List[str]:
    return ["https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/%s?h=%s" % (path, LF),
            "https://gitlab.com/kernel-firmware/linux-firmware/-/raw/%s/%s" % (LF, path)]


def fw_entry(path: str, source: dict, **kw) -> "OrderedDict":
    e = OrderedDict([("path", path), ("purpose", kw.pop("purpose", "wifi")), ("driver", None), ("load", "file"),
                     ("scope", "device"), ("source", source), ("licence", kw.pop("licence", "Redistributable.")),
                     ("licence_files", []), ("origin", ["test"])])
    e.update(kw)
    return e


def write_json(p: Path, obj) -> None:
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(json.dumps(obj, indent=2) + "\n", encoding="utf-8")


def component(purpose: str, modules: List[str], patterns: List[str]) -> "OrderedDict":
    return OrderedDict([("name", "test " + patterns[0]), ("purpose", purpose), ("modules", modules),
                        ("module_firmware", []), ("patterns", patterns), ("source", "test")])


def synthetic_components() -> "OrderedDict":
    """The synthetic family's components: its Wi-Fi chips, the regdb and one USB adapter."""
    return OrderedDict([
        ("format", 1), ("regdb_component", "wireless-regdb"),
        ("components", OrderedDict([
            ("wireless-regdb", component("regdb", ["cfg80211"], ["wireless-regdb:regulatory.db"])),
            ("tst-rtw", component("wifi", ["rtw88_8821c"], ["rtw88/rtw8821c_fw.bin"])),
            ("tst-brcm", component("wifi", ["brcmfmac"], ["brcm/brcmfmac43430-sdio.bin", "brcm/brcmfmac43430-sdio.board.bin",
                                                           "brcm/brcmfmac43430-sdio.txt"])),
            ("usb-tst", component("wifi", ["mt7601u"], ["mt7601u.bin"]))])),
        ("packs", OrderedDict([("usb-adapters", OrderedDict([
            ("name", "USB Wi-Fi and Bluetooth adapter firmware"), ("components", ["usb-tst"]),
            ("default_for_wifi", ["usb-adapter"])]))]))])


def synthetic_hardware(wifi: str = "built-in") -> "OrderedDict":
    return OrderedDict([("format", 1), ("devices", OrderedDict(
        (d, OrderedDict([("components", ["tst-rtw", "tst-brcm", "wireless-regdb"]),
                         ("files", [OrderedDict([("path", "aw88166_acf.bin"), ("why", "test")])]),
                         ("wifi", wifi), ("hardware_source", "confirmed"), ("note", "test")]))
        for d in ("tst-one", "tst-two")))])


def cards_schema() -> dict:
    return json.loads((LINUX / "schema" / "cards.schema.json").read_text(encoding="utf-8"))


class FakeFetcher:
    def __init__(self, data: Dict[str, bytes]):
        self.data = data
        self.calls: List[str] = []

    def get(self, url: str) -> bytes:
        self.calls.append(url)
        if url not in self.data:
            raise catalog.FetchError("%s: 404" % url)
        return self.data[url]


class Synthetic:
    """A linux/ tree with one synthetic family of two installable devices, and the
    hardware build's images for it."""

    DEVICES = ("tst-one", "tst-two")

    def __init__(self, entries=None, boot_one=None):
        self.tmp = Path(tempfile.mkdtemp(prefix="catalog-tool-"))
        self.linux = self.tmp / "linux"
        for d in ("schema",):
            shutil.copytree(str(LINUX / d), str(self.linux / d))
        write_json(self.linux / "generated" / "catalog-index.json", OrderedDict([
            ("format", 1), ("written_by", "test"), ("rocknix_tag", "20261101"), ("rocknix_commit", COMMIT),
            ("source", "projects/ROCKNIX/config.xml"),
            ("families", [OrderedDict([("family", "TST"), ("dtb_prefix", "rockchip"), ("images", []),
                                       ("entries", [OrderedDict([("id", d), ("product", d),
                                                                 ("dtb", "rockchip/rk3566-%s.dtb" % d),
                                                                 ("image", "Generic")]) for d in self.DEVICES])])])]))
        self.entries = entries if entries is not None else [
            fw_entry("rtw88/rtw8821c_fw.bin", OrderedDict([("kind", "linux-firmware"), ("tag", LF),
                                                           ("path", "rtw88/rtw8821c_fw.bin")])),
            fw_entry("brcm/brcmfmac43430-sdio.bin", OrderedDict([("kind", "linux-firmware"), ("tag", LF),
                                                                 ("path", "brcm/brcmfmac43430-sdio.bin")])),
            fw_entry("brcm/brcmfmac43430-sdio.board.bin", OrderedDict([("kind", "linux-firmware"), ("tag", LF),
                                                                       ("path", "brcm/brcmfmac43430-sdio.bin")]),
                     link_to="brcm/brcmfmac43430-sdio.bin"),
            fw_entry("brcm/brcmfmac43430-sdio.txt", OrderedDict([("kind", "thimsy-release"),
                                                                 ("path", "brcm/brcmfmac43430-sdio.txt")]),
                     made_from=OrderedDict([("patch", PATCH), ("change", "added")])),
            fw_entry("aw88166_acf.bin", OrderedDict([("kind", "rocknix-extra-firmware"),
                                                     ("commit", "925dfb5efbe5d6c3ca654f81e3e1f367f8492777"),
                                                     ("path", "RK3566/aw88166_acf.bin")]), purpose="audio",
                     licence="proprietary"),
            OrderedDict([("path", "regulatory.db"), ("purpose", "regdb"), ("driver", None), ("load", "builtin"),
                         ("scope", "device"), ("source", OrderedDict([("kind", "upstream"), ("package", "wireless-regdb"),
                                                                      ("repo", None), ("commit", None),
                                                                      ("path", "regulatory.db")])),
                         ("licence", "ISC"), ("licence_files", []), ("origin", ["test"])]),
        ]
        write_json(self.linux / "generated" / "tst" / "firmware.json", OrderedDict([
            ("format", 2), ("family", "tst"), ("lists", []), ("fixes", []), ("entries", self.entries)]))
        (self.linux / "board" / "tst").mkdir(parents=True)
        readme = self.linux / catalog.README_TEMPLATE
        readme.parent.mkdir(parents=True)
        shutil.copy(str(LINUX / catalog.README_TEMPLATE), str(readme))
        (self.linux / "board" / "tst" / "genimage.cfg").write_text(TST_CFG, encoding="utf-8")
        for d in self.DEVICES:
            write_json(self.linux / "board" / "tst" / "devices" / (d + ".json"),
                       {"schema_version": 1, "id": d, "family": "tst",
                        "model": "Test %s" % d.split("-")[1].capitalize(), "status": "built"})
        fams = json.loads((LINUX / "catalog" / "families.json").read_text(encoding="utf-8"),
                          object_pairs_hook=OrderedDict)
        fams["families"] = OrderedDict([("TST", OrderedDict([
            ("soc", "Test SoC"), ("target_arch", "aarch64"), ("wave", 0), ("board_check_enforced", True),
            ("status", "catalogued"), ("reason", "test"), ("layout", "board/tst/genimage.cfg"), ("info_mib", 32),
            ("info_fixed", False),
            ("card", {"min_bytes": 64 * MIB, "recommended_bytes": 128 * MIB})]))])
        write_json(self.linux / "catalog" / "families.json", fams)
        write_json(self.linux / "catalog" / "components.json", synthetic_components())
        write_json(self.linux / "catalog" / "hardware.json", synthetic_hardware())
        for d in self.DEVICES:
            boot = OrderedDict([("slots", 1), ("slot", 1), ("slot_label", None), ("internal", "none"),
                                ("start", {"kind": "none"}), ("back_to_internal", {"kind": "none"}),
                                ("first_boot_minutes", 2),
                                ("board_id", OrderedDict([("adc", OrderedDict([("iio", "fe720000.saradc"),
                                                                               ("channel", 1), ("value", 100),
                                                                               ("tolerance", 10)])),
                                                          ("emmc", d == "tst-one"),
                                                          ("uboot_fdtfile", "rockchip/rk3566-%s.dtb" % d),
                                                          ("source", "test")]))])
            if d == "tst-one" and boot_one is not None:
                boot = boot_one
            write_json(self.linux / "catalog" / "devices" / (d + ".json"),
                       OrderedDict([("id", d), ("boot", boot), ("notes", {"/boot": "test"})]))
        self.images = self.tmp / "images"
        self.out = self.tmp / "out"

    def build(self) -> None:
        files, _report = catalog.build(self.linux)
        catalog.write_files(self.linux, files, False)

    def parts(self, dev: str) -> Dict[str, bytes]:
        shared = {"idbloader.img": b"RKNS" + b"\x01" * 3000, "u-boot.itb": b"\xd0\x0d\xfe\xed" + b"\x02" * 9000}
        own = {"boot.img": b"BOOT " + dev.encode() + b"\x03" * 5000,
               "rootfs.erofs": (b"\0" * 1024 + b"\xe2\xe1\xf5\xe0" + dev.encode()).ljust(300000, b"\x04"),
               "data.ext4": b"\0" * 8192 + b"DATA " + dev.encode() + b"\0" * 4096 + b"\x05" * 100,
               "info.vfat": tg.fat12_boot_sector()}
        shared.update(own)
        return shared

    def make_images(self, corrupt: str = "") -> None:
        for dev in self.DEVICES:
            cards = self.images / "cards" / dev
            cards.mkdir(parents=True, exist_ok=True)
            parts = self.parts(dev)
            for name, data in parts.items():
                (cards / name).write_bytes(data)
            names = ["uboot", "boot", "root", "data", "info"]
            pinned = gpt_check.pinned_guids(RELEASE, dev, names)
            img = self.images / ("thimsy-%s.img" % dev)
            layout = [(n, t, first, size * tg.MIB_S) for n, t, first, size in (
                ("uboot", tg.RESERVED, 8 * 2048, 1), ("boot", tg.RESERVED, 10 * 2048, 1),
                ("root", tg.ROOT, 12 * 2048, 1), ("data", tg.HOME, 14 * 2048, 1), ("info", tg.BASIC, 15 * 2048, 32))]
            offsets = {"u-boot.itb": 8, "boot.img": 10, "rootfs.erofs": 12, "data.ext4": 14, "info.vfat": 15}
            fs = {offsets[k] * 2048: v for k, v in parts.items() if k in offsets}
            tg.write_image(str(img), layout, total=48 * 2048, idbloader=parts["idbloader.img"], fs=fs,
                           guids={n: pinned[n] for n in names}, disk=pinned["disk"])
            if corrupt == dev:
                tg.patch(str(img), 12 * MIB + 2000, b"\xff")

    def fetcher(self, **changes) -> FakeFetcher:
        data: Dict[str, bytes] = {}
        for u in lf_url("rtw88/rtw8821c_fw.bin"):
            data[u] = b"rtw8821c firmware"
        for u in lf_url("brcm/brcmfmac43430-sdio.bin"):
            data[u] = b"brcm 43430 sdio"
        data["https://raw.githubusercontent.com/ROCKNIX/extra-firmware/925dfb5efbe5d6c3ca654f81e3e1f367f8492777/"
             "RK3566/aw88166_acf.bin"] = b"aw88166"
        data.update(changes)
        return FakeFetcher(data)

    def lock(self, fetcher=None, **kw):
        return catalog.lock(self.linux, RELEASE, self.images, self.out, fetcher or self.fetcher(),
                            compress=lambda b: b"ZST" + hashlib.sha256(b).digest() + b,
                            rocknix_tree=FIXTURE, epoch=1700000000, **kw)

    def close(self) -> None:
        shutil.rmtree(str(self.tmp), ignore_errors=True)


# --- the committed catalog --------------------------------------------------------------

class CommittedCatalogTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        cls.index = json.loads((LINUX / "generated" / "catalog-index.json").read_text(encoding="utf-8"))
        cls.by = {d["id"]: d for d in cls.doc["devices"]}

    def test_committed_catalog_is_current(self):
        files, _r = catalog.build(LINUX)
        for rel, data in files.items():
            self.assertEqual((LINUX / rel).read_bytes(), data, "%s is stale: run tools/catalog.py build" % rel)

    def test_build_is_deterministic(self):
        a, _ = catalog.build(LINUX)
        b, _ = catalog.build(LINUX)
        self.assertEqual(a, b)

    def test_committed_catalog_passes_check(self):
        problems, _w = catalog.check(LINUX)
        self.assertEqual(problems, [])

    def test_every_config_xml_dtb_has_an_entry(self):
        self.assertEqual(sum(len(f["entries"]) for f in self.index["families"]), 115)
        self.assertEqual(len({e["dtb"] for f in self.index["families"] for e in f["entries"]}), 95)
        self.assertEqual(sorted(e["id"] for f in self.index["families"] for e in f["entries"]), sorted(self.by))
        self.assertEqual(len(self.doc["families"]), 14)

    def test_image_suffix_for_shared_dtbs(self):
        self.assertIn("anbernic-rg35xx-plus-ddr3", self.by)
        self.assertIn("anbernic-rg35xx-plus-ddr4", self.by)
        self.assertNotIn("anbernic-rg35xx-plus", self.by)
        self.assertEqual(self.by["magicx-xu10-a"]["wave"], 4)
        self.assertEqual(self.by["magicx-xu10-b"]["wave"], 2)
        self.assertIn("anbernic-rg-arc-d", self.by)            # one image: no suffix

    def test_variants_grouped_with_questions(self):
        d = self.by["anbernic-rg35xx-plus-rev6-panel-ddr3"]
        self.assertEqual(d["variant_of"], "anbernic-rg35xx-plus")
        self.assertEqual(d["variant"], {"ddr": "ddr3", "panel": "rev6"})
        self.assertEqual(self.by["anbernic-rg35xx-plus-ddr4"]["variant"], {"ddr": "ddr4", "panel": "original"})
        h700 = next(f for f in self.doc["families"] if f["family"] == "h700")
        self.assertEqual([q["id"] for q in h700["questions"]], ["ddr", "panel"])
        self.assertIsNone(self.by["anbernic-rg-arc-d"]["variant_of"])

    def test_status_rules(self):
        self.assertEqual(sorted(d["id"] for d in self.doc["devices"] if d["status"] == "imported"),
                         ["anbernic-rg-arc-d", "anbernic-rg-arc-s"])
        for d in self.doc["devices"]:
            if d["status"] != "imported":
                self.assertTrue(d["reason"], d["id"])
                self.assertFalse(d["installable"])
        self.assertEqual(self.by["ayn-odin2"]["status"], "deferred")
        self.assertIn("OpenABL", self.by["ayn-odin2"]["reason"])
        self.assertEqual(self.by["anbernic-rg-arc-d"]["level"], "imported")
        self.assertEqual(self.by["anbernic-rg-arc-d"]["wave"], 0)

    def test_arc_d_has_its_own_list_and_says_why_it_is_not_installable(self):
        """OA-62: the ARC-D's card holds the pool files its RTL8821CS loads, from ROCKNIX's
        rt*/* line expanded against linux-firmware's WHENCE (the import, Phase 2a), not the
        whole family list. rtl8821cs_config.bin is a WHENCE link, so its target comes along
        (the FAT writes the link as a copy). The regdb is built into the kernel (ROCKNIX's
        cfg80211 is built in), so it is the device's built-in firmware, not a card file."""
        d = self.by["anbernic-rg-arc-d"]
        paths = [e["path"] for e in d["firmware"]]
        self.assertEqual(paths, ["rtw88/rtw8821c_fw.bin", "rtl_bt/rtl8821cs_fw.bin", "rtl_bt/rtl8821cs_config.bin",
                                 "rtl_bt/rtl8761b_config.bin"])
        self.assertEqual(d["firmware"][2]["link_to"], "rtl_bt/rtl8761b_config.bin")
        self.assertEqual(d["builtin_firmware"], ["regulatory.db", "regulatory.db.p7s"])
        self.assertEqual(d["hardware"]["components"], ["rtw88-8821c", "rtl-bt-8821cs", "wireless-regdb"])
        self.assertEqual((d["hardware"]["wifi"], d["hardware"]["source"]), ("built-in", "confirmed"))
        rtw = d["firmware"][0]
        lf_tag = json.loads((LINUX / "generated/rk3566/firmware.json").read_text(encoding="utf-8"))[
            "linux_firmware"]["tag"]
        self.assertEqual(rtw["source"], {"kind": "linux-firmware", "tag": lf_tag, "path": "rtw88/rtw8821c_fw.bin"})
        self.assertTrue(rtw["licence"])
        self.assertNotIn("unexpanded", rtw)
        self.assertTrue(all(e["scope"] == "device" for e in d["firmware"]))
        self.assertEqual([(p["id"], p["default"]) for p in d["packs"]], [("usb-adapters", False)])
        self.assertFalse(d["installable"])
        self.assertFalse(any("unexpanded" in b for b in d["blockers"]), d["blockers"])
        # RK3566's layout has the 64 MiB info the catalog needs (DEVICE-CATALOG.md 6.5)
        self.assertFalse(any("info partition" in b for b in d["blockers"]), d["blockers"])
        self.assertTrue(any("board check is not enforced" in b for b in d["blockers"]))
        self.assertEqual(d["boot"]["board_id"]["adc"]["value"], 183)
        self.assertTrue(d["boot"]["board_id"]["emmc"])
        self.assertFalse(self.by["anbernic-rg-arc-s"]["boot"]["board_id"]["emmc"])

    def test_unread_lists_say_so(self):
        d = self.by["anbernic-rg35xx-plus-ddr4"]
        self.assertIsNone(d["firmware"])
        self.assertEqual(d["firmware_note"], "Firmware list not read yet: its own kernel-firmware.dat replaces the "
                                             "package lists; that file was not read for this pass. The import will "
                                             "list the files.")
        for x in self.doc["devices"]:
            if x["firmware"] is None:
                self.assertTrue(x["firmware_note"].startswith("Firmware list not read yet: "), x["id"])
                self.assertEqual(x["firmware_note"].count("The import will list the files."), 1, x["id"])
                self.assertNotIn("The import lists", x["firmware_note"], x["id"])

    def test_no_family_enforces_the_board_check_yet(self):
        """A Linux card boots only on a perfect device match (owner): no device is installable
        until its family's board check is enforced, and none is yet."""
        for f in self.doc["families"]:
            self.assertIs(f["board_check_enforced"], False, f["family"])
        for d in self.doc["devices"]:
            self.assertFalse(d["installable"], d["id"])
            self.assertTrue(any("board check is not enforced" in b for b in d["blockers"]), d["id"])

    def test_any_dat_comments_are_not_drivers(self):
        """any.dat's comments are section labels ("aarch64", "mediatek"): kept as comment, never
        taken for a driver; the driver is the component's module."""
        d = self.by["anbernic-rg-arc-d"]
        rtw = next(e for e in d["firmware"] if e["path"] == "rtw88/rtw8821c_fw.bin")
        self.assertEqual(rtw["comment"], "mediatek")
        self.assertEqual(rtw["driver"], "rtw88_8821c")
        self.assertEqual([e["driver"] for e in d["firmware"]],
                         ["rtw88_8821c", "btrtl", "btrtl", "btrtl"])   # the link's target: btrtl too

    def test_board_id_files(self):
        text = (LINUX / "board/rk3566/devices/anbernic-rg-arc-d.board-id").read_text(encoding="utf-8")
        self.assertIn("BOARD_ID_ADC_VALUE=183\n", text)
        self.assertIn("BOARD_ID_EMMC=1\n", text)
        self.assertIn("BOARD_ID_ADC_IIO=fe720000.saradc\n", text)
        self.assertIn("BOARD_ID_ENFORCED=0\n", text)   # RK3566's board check is not enforced yet
        # U-Boot's half (fit.py --board-id, boot.cmd): the name mainline U-Boot sets ${fdtfile} to.
        self.assertIn("BOARD_ID_UBOOT_FDTFILE=rockchip/rk3566-anbernic-rg-arc-d.dtb\n", text)
        self.assertIn("BOARD_ID_EMMC=0\n", (LINUX / "board/rk3566/devices/anbernic-rg-arc-s.board-id")
                      .read_text(encoding="utf-8"))

    def test_release_check_refuses_the_arc_d_today(self):
        problems, _w = catalog.check(LINUX, release=True)
        self.assertTrue(any(p.startswith("anbernic-rg-arc-d: imported but not installable") for p in problems))

    def test_rk3566_info_stays_64_mib(self):
        """OA-63: RK3566's largest device is the RG ARC-S with the USB adapter pack, on by
        default for it (4.70 MiB). It fits 32 MiB; with 32 MiB of padding the info partition
        stays 64 MiB, so the games start does not move."""
        fam = next(f for f in self.doc["families"] if f["family"] == "rk3566")
        pd = fam["firmware_measured"]["per_device"]
        self.assertEqual((fam["info_mib"], pd["device"], pd["files"], pd["bytes"], pd["default_packs"]),
                         (64, "anbernic-rg-arc-s", 67, 4928933, ["usb-adapters"]))
        ok, how = catalog.pack_fits([], 32 * MIB, {}, bound=pd)
        self.assertTrue(ok, how)
        self.assertIn("(1024 bytes each)", how)
        self.assertEqual(catalog.fit_step_mib(None, None, pd), 32)
        self.assertEqual(catalog.right_size_mib(None, None, pd), 64)

    def test_every_family_has_its_right_info_size(self):
        """OA-63, firmware-sizes.md: the smallest 32 MiB step that holds the largest single
        device's list (measured at linux-firmware 20261124, default packs included), plus 32 MiB
        of padding. 64 MiB for H700, the Rockchip and Amlogic families, SDM845, SM4450 and
        SM6115; 96 MiB for SM8250, SM8550, SM8650 and SM8750. No size is fixed yet."""
        sizes = {f["family"]: f["info_mib"] for f in self.doc["families"]}
        self.assertEqual(sizes, {"h700": 64, "rk3326": 64, "rk3399": 64, "rk3566": 64, "rk3576": 64, "rk3588": 64,
                                 "s922x": 64, "sdm845": 64, "sm4450": 64, "sm6115": 64, "sm8250": 96, "sm8550": 96,
                                 "sm8650": 96, "sm8750": 96})
        for f in self.doc["families"]:
            with self.subTest(family=f["family"]):
                pd = f["firmware_measured"]["per_device"]
                self.assertIs(f["info_fixed"], False)
                self.assertEqual(pd["linux_firmware_tag"], "20261124")
                step = f["info_mib"] - catalog.INFO_PADDING_MIB
                self.assertEqual(catalog.fit_step_mib(None, None, pd), step)
                self.assertEqual(catalog.right_size_mib(None, None, pd), f["info_mib"])
                self.assertTrue(catalog.pack_fits([], step * MIB, {}, bound=pd)[0])
                if step > 32:
                    self.assertFalse(catalog.pack_fits([], (step - 32) * MIB, {}, bound=pd)[0])
                # the padding is free space on the card: at least 32 MiB more than the step leaves
                self.assertGreaterEqual(catalog.info_free_bytes(f["info_mib"], None, None, pd),
                                        catalog.info_free_bytes(step, None, None, pd) + 31 * MIB)
        sm8550 = next(f for f in self.doc["families"] if f["family"] == "sm8550")["firmware_measured"]["per_device"]
        self.assertEqual((sm8550["device"], sm8550["bytes"]), ("ayn-thor", 44980626))
        # SM8250's largest device needs 33.58 MiB: just over 32, so 64 plus the padding
        sm8250 = next(f for f in self.doc["families"] if f["family"] == "sm8250")["firmware_measured"]["per_device"]
        self.assertEqual(catalog.right_size_mib(None, None, dict(sm8250, bytes=30 * MIB)), 64)

    def test_build_reports_each_familys_size_largest_device_and_padding(self):
        _files, report = catalog.build(LINUX)
        lines = {l.split(":")[0]: l for l in report if ": info_mib " in l}
        self.assertEqual(sorted(lines), sorted(f["family"] for f in self.doc["families"]))
        self.assertEqual(lines["sm8550"], "sm8550: info_mib 96, right size 96 MiB: the largest device, ayn-thor (24 "
                         "files, 44980626 bytes at linux-firmware 20261124), fits 64 MiB, plus 32 MiB of padding; "
                         "52.23 MiB free at 96 MiB")
        self.assertEqual(lines["rk3566"], "rk3566: info_mib 64, right size 64 MiB: the largest device, "
                         "anbernic-rg-arc-s (67 files, 4928933 bytes at linux-firmware 20261124), fits 32 MiB, plus "
                         "32 MiB of padding; 58.64 MiB free at 64 MiB")
        self.assertTrue(lines["h700"].startswith("h700: info_mib 64, right size 64 MiB: the largest device, "
                                                 "anbernic-rg35xx-sp-v2-panel-ddr4 "), lines["h700"])
        self.assertNotIn("check refuses", "".join(report))

    def test_check_refuses_a_size_without_the_padding(self):
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        next(f for f in doc["families"] if f["family"] == "sm8550")["info_mib"] = 64
        problems, _w = catalog.check(LINUX, doc=doc)
        self.assertIn("sm8550: info_mib is 64 MiB, the right size is 96 MiB: the largest device, ayn-thor (24 files, "
                      "44980626 bytes at linux-firmware 20261124), fits 64 MiB, plus 32 MiB of padding; until "
                      "info_fixed is true the size follows the rule (OA-63)", problems)

    def test_check_refuses_an_info_size_not_in_32_mib_steps(self):
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        next(f for f in doc["families"] if f["family"] == "sm8550")["info_mib"] = 200
        problems, _w = catalog.check(LINUX, doc=doc)
        self.assertIn("sm8550: info_mib 200 is not a multiple of 32 MiB (OA-61)", problems)

    def test_check_refuses_more_than_the_right_size_until_fixed(self):
        """While info_fixed is false the size is the rule's; once true it is kept."""
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        h700 = next(f for f in doc["families"] if f["family"] == "h700")
        h700["info_mib"] = 96
        problems, _w = catalog.check(LINUX, doc=doc)
        self.assertIn("h700: info_mib is 96 MiB, the right size is 64 MiB: the largest device, "
                      "anbernic-rg35xx-sp-v2-panel-ddr4 (6 files, 204442 bytes at linux-firmware 20261124), fits "
                      "32 MiB, plus 32 MiB of padding; until info_fixed is true the size follows the rule (OA-63)",
                      problems)
        h700["info_fixed"] = True
        self.assertEqual(catalog.check(LINUX, doc=doc)[0], [])

    def test_the_padding_absorbs_growth_once_fixed(self):
        """A fixed size is kept: growth into the padding is fine, a list that no longer fits is
        refused. Not fixed, the rule moves the size with the list."""
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        sm8550 = next(f for f in doc["families"] if f["family"] == "sm8550")
        pd = sm8550["firmware_measured"]["per_device"]
        sm8550["info_fixed"] = True
        self.assertEqual(catalog.check(LINUX, doc=doc)[0], [])
        pd["bytes"] += 30 * MIB                                  # a newer tag: 72.9 MiB, into the padding
        self.assertEqual(catalog.check(LINUX, doc=doc)[0], [])
        pd["bytes"] += 30 * MIB                                  # 102.9 MiB: more than 96 MiB holds
        problems, _w = catalog.check(LINUX, doc=doc)
        self.assertTrue(any(p.startswith("sm8550: the largest device's list (ayn-thor) does not fit the 96 MiB "
                                         "info FAT (") and p.endswith("The size is fixed: move files to packs")
                            for p in problems), problems)
        sm8550["info_fixed"] = False                            # not fixed: 128 MiB holds it, plus 32
        problems, _w = catalog.check(LINUX, doc=doc)
        self.assertTrue(any(p.startswith("sm8550: info_mib is 96 MiB, the right size is 160 MiB:") for p in problems),
                        problems)

    def test_check_counts_the_devices_lists_once_every_size_is_known(self):
        """The real lists replace the measured largest device once the import has expanded
        them and every size is known (check --sizes): here two devices' lists, the family's
        other devices dropped. The largest list counts, its default pack included."""
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        doc["devices"] = [d for d in doc["devices"]
                          if d["family"] != "rk3566" or d["id"] in ("anbernic-rg-arc-d", "anbernic-rg-arc-s")]
        by = {d["id"]: d for d in doc["devices"]}

        def entry(path):
            return fw_entry(path, {"kind": "linux-firmware", "tag": LF, "path": path}, declared_by=[])

        by["anbernic-rg-arc-d"]["firmware"] = [entry("rtw88/rtw8821c_fw.bin")]
        by["anbernic-rg-arc-s"]["firmware"] = [entry("small.bin")]
        by["anbernic-rg-arc-s"]["packs"] = [{"id": "usb-adapters", "name": "x", "default": True,
                                             "firmware": [dict(entry("usb.bin"), scope="pack")]}]
        sizes = {"rtw88/rtw8821c_fw.bin": 20 * MIB, "small.bin": 1000, "usb.bin": 35 * MIB}
        lists = OrderedDict([("anbernic-rg-arc-d", by["anbernic-rg-arc-d"]["firmware"]),
                             ("anbernic-rg-arc-s", by["anbernic-rg-arc-s"]["firmware"]
                              + by["anbernic-rg-arc-s"]["packs"][0]["firmware"])])
        s = catalog.family_info_size(None, lists, sizes)
        self.assertEqual((s["mib"], s["step"], s["padding"], s["device"], s["files"], s["bytes"], s["basis"]),
                         (96, 64, 32, "anbernic-rg-arc-s", 2, 35 * MIB + 1000, "lists"))
        pd = {"device": "x", "files": 1, "bytes": 1000, "linux_firmware_tag": "t", "default_packs": []}
        self.assertEqual(catalog.family_info_size(pd, lists, {})["basis"], "measured")    # a size not known
        problems = catalog.check(LINUX, doc=doc, sizes={"rk3566": sizes})[0]
        self.assertIn("rk3566: info_mib is 64 MiB, the right size is 96 MiB: the largest device, anbernic-rg-arc-s "
                      "(2 files, 36701160 bytes counted file by file), fits 64 MiB, plus 32 MiB of padding; until "
                      "info_fixed is true the size follows the rule (OA-63)", problems)
        by["anbernic-rg-arc-s"]["packs"][0]["default"] = False  # off: the ARC-D's 20 MiB is the largest
        problems = catalog.check(LINUX, doc=doc, sizes={"rk3566": sizes})[0]
        self.assertFalse([p for p in problems if p.startswith("rk3566:")], problems)


# --- check rules --------------------------------------------------------------------------

class CheckRulesTest(unittest.TestCase):
    def check_with(self, firmware, info_mib=32, board=True, enforced=True, packs=(), **changes) -> List[str]:
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        d = next(x for x in doc["devices"] if x["id"] == "anbernic-rg-arc-d")
        d["firmware"] = firmware
        d["packs"] = [OrderedDict([("id", pid), ("name", pid), ("default", False), ("firmware", files)])
                      for pid, files in packs]
        d["level"] = "built"
        d["blockers"] = []
        d["installable"] = True
        d.update(changes)
        if not board:
            d["boot"]["board_id"] = None
        fam = next(f for f in doc["families"] if f["family"] == "rk3566")
        fam["info_mib"] = info_mib
        fam.pop("firmware_measured", None)      # the device's own list only
        fam["board_check_enforced"] = enforced
        problems, _w = catalog.check(LINUX, doc=doc)
        return problems

    def entry(self, path: str, **kw) -> dict:
        e = fw_entry(path, {"kind": "linux-firmware", "tag": LF, "path": path})
        e["declared_by"] = []
        e.update(kw)
        return e

    def test_good_entry_passes(self):
        self.assertEqual(self.check_with([self.entry("rtw88/rtw8821c_fw.bin", bytes=1000)]), [])

    def test_check_refuses_case_clash(self):
        p = self.check_with([self.entry("brcm/A.bin"), self.entry("brcm/a.bin")])
        self.assertTrue(any("differ only by case" in x for x in p), p)

    def test_check_refuses_bad_fat_name(self):
        for bad in ("brcm/a:b.bin", "brcm/a?.bin", 'x"y', "brcm/a|b", "trailing.", "a\\b"):
            with self.subTest(path=bad):
                p = self.check_with([self.entry(bad)])
                self.assertTrue(any("firmware path" in x for x in p), p)

    def test_check_refuses_absolute_or_dotdot(self):
        for bad in ("/lib/firmware/x.bin", "../x.bin", "a/../b.bin", "a//b.bin"):
            with self.subTest(path=bad):
                self.assertTrue(any("firmware path" in x for x in self.check_with([self.entry(bad)])))

    def test_check_refuses_too_large_for_info(self):
        p = self.check_with([self.entry("big.bin", bytes=33 * MIB)])
        self.assertTrue(any("does not fit" in x for x in p), p)

    def test_check_refuses_unexpanded_pattern(self):
        p = self.check_with([self.entry("rt*/*", unexpanded=True)])
        self.assertTrue(any("unexpanded pattern rt*/*" in x for x in p), p)

    def test_check_refuses_no_board_id(self):
        p = self.check_with([self.entry("a.bin", bytes=1)], board=False)
        self.assertTrue(any("no board identity" in x for x in p), p)

    def test_check_refuses_an_installable_device_of_a_family_not_enforcing_the_board_check(self):
        p = self.check_with([self.entry("a.bin", bytes=1)], enforced=False)
        self.assertIn("anbernic-rg-arc-d: installable, but the family's board check is not enforced", p)

    def test_check_refuses_a_link_to_a_file_not_on_the_card(self):
        p = self.check_with([self.entry("rtl_bt/a.bin", bytes=1, link_to="rtl_bt/b.bin")])
        self.assertIn("anbernic-rg-arc-d: rtl_bt/a.bin links to rtl_bt/b.bin, which is not on the card", p)
        self.assertEqual(self.check_with([self.entry("rtl_bt/a.bin", bytes=1, link_to="rtl_bt/b.bin"),
                                          self.entry("rtl_bt/b.bin", bytes=1)]), [])

    def test_check_holds_a_packs_files_to_the_same_rules(self):
        dev = [self.entry("brcm/a.bin", bytes=1)]

        def pack(*files):
            return self.check_with(dev, packs=[("usb-adapters", list(files))])
        self.assertEqual(pack(self.entry("mt7601u.bin", bytes=1)), [])
        for bad, want in ((self.entry("mt/a?.bin", bytes=1), "firmware path"),
                          (self.entry("brcm/A.bin", bytes=1), "differ only by case"),
                          (self.entry("brcm/a.bin", bytes=1), "is there twice"),
                          (self.entry("rt*/*", unexpanded=True), "unexpanded pattern rt*/*"),
                          (self.entry("brcm", bytes=1), "is a file and also the folder of brcm/a.bin")):
            with self.subTest(path=bad["path"]):
                p = pack(bad)
                self.assertEqual(len(p), 1, p)
                self.assertIn(want, p[0])

    def test_check_refuses_a_path_given_twice(self):
        p = self.check_with([self.entry("a.bin", bytes=1), self.entry("a.bin", bytes=1)])
        self.assertEqual(p, ["anbernic-rg-arc-d: a.bin is there twice"])

    def test_check_refuses_a_link_to_a_file_only_a_pack_has(self):
        """The pack may be off: the link's target is then not on the card."""
        link = self.entry("a.bin", bytes=1, link_to="b.bin")
        p = self.check_with([link], packs=[("usb-adapters", [self.entry("b.bin", bytes=1)])])
        self.assertEqual(p, ["anbernic-rg-arc-d: a.bin links to b.bin, which is not on the card"])
        # the other way round is fine: the device's own files are always there
        self.assertEqual(self.check_with([self.entry("b.bin", bytes=1)], packs=[("usb-adapters", [link])]), [])

    def test_check_refuses_an_installable_device_no_build_was_reported_for(self):
        fw = [self.entry("a.bin", bytes=1)]
        for changes in ({"level": "none"}, {"level": "imported"}, {"status": "catalogued", "reason": "x"}):
            with self.subTest(**changes):
                p = self.check_with(fw, **changes)
                self.assertTrue(any("no build of it was reported" in x for x in p), p)
        p = self.check_with(fw, card={"layout": None, "min_bytes": 1, "recommended_bytes": 1})
        self.assertIn("anbernic-rg-arc-d: installable with no card layout", p)

    def test_check_refuses_an_installable_device_without_its_boot_facts(self):
        """DEVICE-CATALOG.md 4.5: export would refuse it, but only after the whole lock."""
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        boot = next(x for x in doc["devices"] if x["id"] == "anbernic-rg-arc-d")["boot"]
        p = self.check_with([self.entry("a.bin", bytes=1)], boot=dict(boot, slots=None))
        self.assertEqual(p, ["anbernic-rg-arc-d: installable without all of its boot facts"])
        self.assertIn("anbernic-rg-arc-d: installable with no firmware list", self.check_with(None))

    def test_check_holds_the_devices_to_the_index_and_to_their_own_state(self):
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        by = {d["id"]: d for d in doc["devices"]}
        by["anbernic-rg-arc-d"]["installable"] = True           # its blockers say otherwise
        by["ayn-odin2"]["reason"] = None
        by["ayn-odin3"]["status"] = "imported"                  # it has no descriptor
        by["anbernic-rg35xx-plus-ddr4"]["variant"] = dict(by["anbernic-rg35xx-plus-ddr3"]["variant"])
        doc["devices"].remove(by["anbernic-rg-arc-s"])
        problems = catalog.check(LINUX, doc=doc)[0]
        for want in ("the devices are not exactly the index's entries",
                     "anbernic-rg-arc-d: installable does not match its blockers",
                     "ayn-odin2: deferred needs a reason",
                     "ayn-odin3: imported, but board/sm8750/devices/ayn-odin3.json does not exist",
                     "h700/anbernic-rg35xx-plus: two variants with the same answers"):
            self.assertIn(want, problems)

    def test_check_refuses_a_schema_breach(self):
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        doc["devices"][0]["status"] = "maybe"
        problems, _w = catalog.check(LINUX, doc=doc)
        self.assertTrue(problems and problems[0].startswith("schema:"))

    def test_fat_geometry(self):
        """The installer's fatpack.rs rule: the smallest cluster giving a FAT12 of 16 to 4,068
        clusters or a FAT16 of 4,101 to 32,768."""
        g = catalog.fat_geometry(1 * MIB)
        self.assertEqual((g["bits"], g["cluster_bytes"]), (12, 512))   # card_image.py's 1 MiB FAT12
        g = catalog.fat_geometry(64 * MIB)
        self.assertEqual((g["bits"], g["cluster_bytes"], g["clusters"]), (16, 2048, 32695))  # RK3566's info
        g = catalog.fat_geometry(128 * MIB)
        self.assertEqual((g["bits"], g["cluster_bytes"]), (16, 4096))  # 2 KiB would give 65,000-odd clusters
        self.assertTrue(4101 <= g["clusters"] <= 32768, g)
        self.assertEqual(catalog.fat_geometry(256 * MIB)["cluster_bytes"], 8192)   # SM8550's info
        self.assertEqual(catalog.fat_geometry(16 * MIB)["bits"], 16)
        self.assertEqual(catalog.fat_geometry(32 * MIB)["cluster_bytes"], 1024)
        with self.assertRaises(catalog.CatalogError):
            catalog.fat_geometry(1000)

    def test_fat_geometry_at_the_32_mib_steps(self):
        """The sizes OA-63's rule gives or tests (docs/linux/firmware-sizes.md 3), by fatpack.rs's
        rule: the cluster doubles when the count would pass 32,768."""
        want = {32: (1024, 32623), 64: (2048, 32695), 96: (4096, 24547), 128: (4096, 32731),
                160: (8192, 20467), 192: (8192, 24561), 256: (8192, 32749)}
        for mib, (cluster, clusters) in want.items():
            with self.subTest(mib=mib):
                g = catalog.fat_geometry(mib * MIB)
                self.assertEqual((g["bits"], g["cluster_bytes"], g["clusters"], g["root_entries"]),
                                 (16, cluster, clusters, 512))

    def test_fat_geometry_at_96_mib(self):
        """The Snapdragon families' 96 MiB info FAT, worked by hand: 196,608 sectors; 2 KiB
        clusters would give about 49,000, past FAT16's 32,768, so 4 KiB (8 sectors). Each FAT
        is 96 sectors ((24,547 + 2) * 2 bytes = 49,098, 95.9 sectors); 1 reserved sector, two
        FATs and 32 root sectors put the data at sector 225 (byte 115,200), leaving 196,383
        sectors: 24,547 clusters, 100,544,512 bytes (95.89 MiB)."""
        g = catalog.fat_geometry(96 * MIB)
        self.assertEqual(g, {"bits": 16, "cluster_bytes": 4096, "clusters": 24547, "root_entries": 512})
        total = 96 * MIB // 512
        fat_sectors = ((g["clusters"] + 2) * 2 + 511) // 512
        data_start = 1 + 2 * fat_sectors + 512 * 32 // 512
        self.assertEqual((total, fat_sectors, data_start), (196608, 96, 225))
        self.assertEqual((total - data_start) // (g["cluster_bytes"] // 512), g["clusters"])
        self.assertEqual(g["clusters"] * g["cluster_bytes"], 100544512)
        self.assertGreater((96 * MIB // 512 - 1 - 2 * 192 - 32) // 4, 32768)       # 2 KiB is too small

    def test_right_size_steps(self):
        """A measured list just under a step takes it, plus 32 MiB of padding; just over takes
        the next step, plus the padding. The count holds README.TXT, firmware.json, and for each
        total (the list's, the licence bound's) its bytes, a cluster a file and 64 for folders."""
        def fits(mib, files, nbytes):
            return catalog.pack_fits([], mib * MIB, {}, bound={"files": files, "bytes": nbytes})[0]

        for mib in (32, 64, 96, 160, 192):
            with self.subTest(mib=mib):
                g = catalog.fat_geometry(mib * MIB)
                cb = g["cluster_bytes"]
                # README.TXT, firmware.json (200 + 220 a name, 10 files and 20 licence texts) and the totals
                fixed = (4096 + cb - 1) // cb + (200 + 220 * 30 + cb - 1) // cb
                room = (g["clusters"] - fixed - (10 + 64) - (catalog.LICENCE_BOUND["files"] + 64)
                        - catalog.LICENCE_BOUND["bytes"] // cb)
                under = room * cb + cb - 1                     # the most bytes that fit
                self.assertTrue(fits(mib, 10, under))
                self.assertFalse(fits(mib, 10, under + 1))
                self.assertEqual(catalog.fit_step_mib(None, None, {"files": 10, "bytes": under}), mib)
                self.assertEqual(catalog.fit_step_mib(None, None, {"files": 10, "bytes": under + 1}), mib + 32)
                self.assertEqual(catalog.right_size_mib(None, None, {"files": 10, "bytes": under}), mib + 32)
                self.assertEqual(catalog.right_size_mib(None, None, {"files": 10, "bytes": under + 1}), mib + 64)
        self.assertIsNone(catalog.right_size_mib(None, None, None))
        self.assertEqual(catalog.right_size_mib(None, None, {"files": 10, "bytes": 200 * MIB}), 256)
        for nbytes in (230 * MIB, 300 * MIB):                  # 224 MiB has no room for the padding
            with self.assertRaises(catalog.CatalogError) as cm:
                catalog.right_size_mib(None, None, {"files": 10, "bytes": nbytes})
            self.assertIn("with 32 MiB of padding: move files to packs", str(cm.exception))

    def test_right_size_from_a_list(self):
        """A list with every size known is counted file by file; a list with an unknown size
        or an unexpanded pattern falls back to the measured total. The padding comes on top."""
        meas = {"files": 2, "bytes": 40 * MIB}
        known = [{"path": "a/x.bin", "bytes": 20 * MIB}, {"path": "b/y.bin", "bytes": 1000}]
        self.assertEqual(catalog.right_size_mib(known, None, meas), 64)
        self.assertEqual(catalog.right_size_mib([{"path": "a/x.bin"}], {"a/x.bin": 40 * MIB}, None), 96)
        self.assertEqual(catalog.right_size_mib([{"path": "a/x.bin"}], {}, meas), 96)
        self.assertEqual(catalog.right_size_mib([{"path": "rt*/*", "unexpanded": True}], {}, meas), 96)
        self.assertIsNone(catalog.right_size_mib([{"path": "a/x.bin"}], {}, None))
        self.assertEqual(catalog.right_size_mib([], None, meas), 64)    # nothing on the FAT but README
        free = catalog.info_free_bytes(32, known)
        g = catalog.fat_geometry(32 * MIB)
        self.assertTrue(0 < free < g["clusters"] * g["cluster_bytes"] - 20 * MIB, free)
        self.assertGreater(catalog.info_free_bytes(64, known), free + 31 * MIB)


# --- build, lock, export on the synthetic family -----------------------------------------------

class SyntheticTest(unittest.TestCase):
    def setUp(self) -> None:
        self.s = Synthetic()
        self.s.build()
        self.s.make_images()

    def tearDown(self) -> None:
        self.s.close()

    def cat(self) -> dict:
        return json.loads((self.s.linux / "catalog" / "catalog.json").read_text(encoding="utf-8"))

    def test_build_merges_generated_and_overrides(self):
        doc = self.cat()
        one = next(d for d in doc["devices"] if d["id"] == "tst-one")
        self.assertEqual(one["status"], "imported")
        self.assertEqual(one["level"], "built")
        self.assertEqual(one["name"], "Test One")
        self.assertTrue(one["installable"], one["blockers"])
        self.assertEqual(one["boot"]["first_boot_minutes"], 2)
        self.assertEqual(one["notes"], {"/boot": "test"})
        self.assertEqual([e["path"] for e in one["firmware"]],
                         ["rtw88/rtw8821c_fw.bin", "brcm/brcmfmac43430-sdio.bin", "brcm/brcmfmac43430-sdio.board.bin",
                          "brcm/brcmfmac43430-sdio.txt", "aw88166_acf.bin"])
        self.assertEqual(one["builtin_firmware"], ["regulatory.db"])
        bid = (self.s.linux / "board/tst/devices/tst-one.board-id").read_text(encoding="utf-8")
        self.assertIn("BOARD_ID_ENFORCED=1\n", bid)   # TST enforces its board check: S04board stops a mismatch

    def test_override_moves_a_file_to_a_pack(self):
        p = self.s.linux / "catalog" / "devices" / "tst-two.json"
        o = json.loads(p.read_text(encoding="utf-8"))
        o["firmware"] = {"scope": {"rtw88/*": "usb-adapters"}, "remove": ["aw88166_acf.bin"]}
        write_json(p, o)
        self.s.build()
        two = next(d for d in self.cat()["devices"] if d["id"] == "tst-two")
        self.assertNotIn("rtw88/rtw8821c_fw.bin", [e["path"] for e in two["firmware"]])
        self.assertNotIn("aw88166_acf.bin", [e["path"] for e in two["firmware"]])
        self.assertEqual(two["packs"][0]["id"], "usb-adapters")
        self.assertEqual(two["packs"][0]["firmware"][0]["scope"], "pack")
        self.assertIs(two["packs"][0]["default"], False)
        o["firmware"] = {"scope": {"rtw88/*": "usb-wifi"}}           # a pack components.json does not name
        write_json(p, o)
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.build(self.s.linux)
        self.assertIn("which catalog/components.json does not name", str(cm.exception))

    def test_an_override_that_names_no_file_stops(self):
        p = self.s.linux / "catalog" / "devices" / "tst-two.json"
        o = json.loads(p.read_text(encoding="utf-8"))
        for ch in ({"remove": ["aw88166_acf.bim"]}, {"scope": {"rtw89/*": "usb-adapters"}},
                   {"replace": [fw_entry("gone.bin", {"kind": "rocknix", "path": "gone.bin"})]}):
            with self.subTest(**ch):
                o["firmware"] = ch
                write_json(p, o)
                with self.assertRaises(catalog.CatalogError) as cm:
                    catalog.build(self.s.linux)
                self.assertIn("which is not in the device's list", str(cm.exception))

    def test_a_key_written_twice_stops(self):
        p = self.s.linux / "catalog" / "devices" / "tst-two.json"
        p.write_text('{"id": "tst-two", "wave": 1, "wave": 2}', encoding="utf-8")
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.build(self.s.linux)
        self.assertIn("'wave' is there twice", str(cm.exception))

    def test_no_device_installable_until_its_family_enforces_the_board_check(self):
        fp = self.s.linux / "catalog" / "families.json"
        fams = json.loads(fp.read_text(encoding="utf-8"), object_pairs_hook=OrderedDict)
        fams["families"]["TST"]["board_check_enforced"] = False
        write_json(fp, fams)
        self.s.build()
        doc = self.cat()
        self.assertIs(doc["families"][0]["board_check_enforced"], False)
        self.assertIn("BOARD_ID_ENFORCED=0\n", (self.s.linux / "board/tst/devices/tst-one.board-id")
                      .read_text(encoding="utf-8"))
        for d in doc["devices"]:
            self.assertFalse(d["installable"])
            self.assertIn("the family's board check is not enforced yet: a card must start only on its own "
                          "device (DEVICE-CATALOG.md 7)", d["blockers"])
        with self.assertRaises(catalog.CatalogError) as cm:
            self.s.lock()
        self.assertIn("no installable device", str(cm.exception))
        del fams["families"]["TST"]["board_check_enforced"]
        write_json(fp, fams)
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.build(self.s.linux)
        self.assertIn("needs board_check_enforced", str(cm.exception))

    def test_build_needs_info_fixed(self):
        fp = self.s.linux / "catalog" / "families.json"
        fams = json.loads(fp.read_text(encoding="utf-8"), object_pairs_hook=OrderedDict)
        del fams["families"]["TST"]["info_fixed"]
        write_json(fp, fams)
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.build(self.s.linux)
        self.assertIn("TST needs info_fixed, true or false", str(cm.exception))

    def test_a_device_not_built_yet_is_not_installable(self):
        p = self.s.linux / "board" / "tst" / "devices" / "tst-two.json"
        write_json(p, {"schema_version": 1, "id": "tst-two", "family": "tst", "model": "Test Two",
                       "status": "imported"})
        self.s.build()
        two = next(d for d in self.cat()["devices"] if d["id"] == "tst-two")
        self.assertFalse(two["installable"])
        self.assertIn("level imported: no build of it reported yet", two["blockers"])

    def test_check_holds_each_descriptor_to_the_device_schema(self):
        """CU-REG-BUILD: an imported device's board/<family>/devices/<id>.json is checked against
        device.schema.json with its device.d/ blocks inlined."""
        self.s.build()
        self.assertEqual(catalog.check(self.s.linux)[0], [])
        p = self.s.linux / "board" / "tst" / "devices" / "tst-two.json"
        write_json(p, {"schema_version": 1, "id": "tst-two", "family": "tst", "model": "Test Two",
                       "status": "built", "panel": {"width": 0, "height": 640, "rotation": 90},
                       "gpu": {"devfreq": "/sys/class/devfreq/fde60000.gpu", "thermal_zone": "gpu-thermal"}})
        self.s.build()
        problems = catalog.check(self.s.linux)[0]
        self.assertTrue(any(x.startswith("tst-two: board/tst/devices/tst-two.json: /panel/width")
                            for x in problems), problems)
        self.assertFalse(any("/gpu" in x for x in problems), problems)  # device.d/gpu: DEVINFO's block

    def test_unknown_override_key_stops(self):
        write_json(self.s.linux / "catalog" / "devices" / "tst-two.json", {"id": "tst-two", "colour": "red"})
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.build(self.s.linux)
        self.assertIn("unknown keys colour", str(cm.exception))

    def test_lock_with_fake_fetcher(self):
        f = self.s.fetcher(**{lf_url("rtw88/rtw8821c_fw.bin")[1]: None})
        del f.data[lf_url("rtw88/rtw8821c_fw.bin")[1]]          # GitLab fails: dropped
        lp, report = self.s.lock(f)
        lk = json.loads(lp.read_text(encoding="utf-8"))
        rtw = lk["files"]["linux-firmware||%s|rtw88/rtw8821c_fw.bin" % LF]
        self.assertEqual(rtw["bytes"], len(b"rtw8821c firmware"))
        self.assertEqual(rtw["sha256"], hashlib.sha256(b"rtw8821c firmware").hexdigest())
        self.assertEqual(rtw["urls"], lf_url("rtw88/rtw8821c_fw.bin")[:1])
        self.assertTrue(any("dropped" in r for r in report))
        self.assertEqual(lk["manifest_version"], 1)
        # each source is fetched once, for both devices
        self.assertEqual(sum(1 for u in f.calls if "rtw8821c" in u), 2)
        # a second lock of the same release raises manifest_version
        lp2, _ = self.s.lock(self.s.fetcher(), previous=lp)
        self.assertEqual(json.loads(lp2.read_text(encoding="utf-8"))["manifest_version"], 2)

        # a mistyped path must not start the count again
        with self.assertRaises(catalog.CatalogError) as cm:
            self.s.lock(self.s.fetcher(), previous=lp.with_name("nothing.json"))
        self.assertIn("no lock at", str(cm.exception))

    def test_a_board_id_of_a_dropped_device_is_found_and_removed(self):
        old = self.s.linux / "board/tst/devices/tst-gone.board-id"
        old.write_text("BOARD_ID_DEVICE=tst-gone\n", encoding="utf-8")
        with contextlib.redirect_stdout(io.StringIO()) as out:
            rc = catalog.main(["--linux", str(self.s.linux), "build", "--check"])
        self.assertEqual(rc, 1)
        self.assertIn("tst-gone.board-id (no device in the catalog)", out.getvalue())
        self.assertTrue(old.exists())
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(catalog.main(["--linux", str(self.s.linux), "build"]), 0)
        self.assertFalse(old.exists())
        self.assertTrue(old.with_name("tst-one.board-id").exists())

    def test_lock_fails_with_no_working_url(self):
        f = self.s.fetcher()
        for u in lf_url("rtw88/rtw8821c_fw.bin"):
            del f.data[u]
        with self.assertRaises(catalog.CatalogError) as cm:
            self.s.lock(f)
        self.assertIn("no URL works", str(cm.exception))

    def test_lock_fails_when_two_urls_disagree(self):
        f = self.s.fetcher(**{lf_url("rtw88/rtw8821c_fw.bin")[1]: b"other bytes"})
        with self.assertRaises(catalog.CatalogError) as cm:
            self.s.lock(f)
        self.assertIn("other bytes than", str(cm.exception))

    def test_link_entry_has_its_targets_bytes(self):
        lp, _ = self.s.lock()
        lk = json.loads(lp.read_text(encoding="utf-8"))
        src = lk["devices"]["tst-one"]["firmware"]["brcm/brcmfmac43430-sdio.board.bin"]["source"]
        self.assertEqual(lk["files"][src]["sha256"], hashlib.sha256(b"brcm 43430 sdio").hexdigest())

    def test_lock_publishes_parts_once_by_hash(self):
        lp, _ = self.s.lock()
        lk = json.loads(lp.read_text(encoding="utf-8"))
        names = sorted(p["name"] for p in lk["parts"])
        # idbloader and uboot shared by both devices; boot, root and data per device
        self.assertEqual(names, ["boot", "boot", "data", "data", "idbloader", "root", "root", "uboot"])
        one, two = lk["devices"]["tst-one"]["parts"], lk["devices"]["tst-two"]["parts"]
        self.assertEqual(one["uboot"], two["uboot"])
        self.assertNotEqual(one["root"], two["root"])
        self.assertNotIn("info", one)
        by_sha = {p["sha256"]: p for p in lk["parts"]}
        self.assertEqual(len(by_sha), len(lk["parts"]))
        self.assertEqual(by_sha[one["root"]]["name"], "root")
        for p in lk["parts"]:
            z = (self.s.out / p["file"]).read_bytes()
            self.assertEqual((len(z), hashlib.sha256(z).hexdigest()), (p["bytes"], p["sha256"]))
            raw = z[3 + 32:]                                   # the fake compressor's frame
            self.assertEqual((len(raw), hashlib.sha256(raw).hexdigest()), (p["image_bytes"], p["image_sha256"]))
            bm = (self.s.out / p["bmap"]["file"]).read_bytes()
            self.assertEqual((len(bm), hashlib.sha256(bm).hexdigest()), (p["bmap"]["bytes"], p["bmap"]["sha256"]))
            self.assertIn(b'<bmap version="2.0">', bm)

    def test_parts_reproduce_genimage_image(self):
        self.s.lock()                                       # passes on the true image
        self.s.make_images(corrupt="tst-two")
        with self.assertRaises(catalog.CatalogError) as cm:
            self.s.lock()
        self.assertIn("tst-two: the parts do not give genimage's image", str(cm.exception))
        self.assertIn("root: the image's bytes differ", str(cm.exception))

    def test_parity_checks_the_pinned_guids(self):
        img = self.s.images / "thimsy-tst-one.img"
        lay = catalog.layout_info(self.s.linux, "board/tst/genimage.cfg")
        cards = self.s.images / "cards" / "tst-one"
        parts = {p["name"]: cards / p["image"] for p in lay["partitions"]
                 if catalog.PART_OF_IMAGE.get(p["image"])}
        self.assertEqual(catalog.parity(img, lay, parts, cards / "info.vfat", RELEASE, "tst-one"), [])
        probs = catalog.parity(img, lay, parts, cards / "info.vfat", "9.9.9", "tst-one")
        names = [p["name"] for p in lay["partitions"] if p["in_table"]]
        self.assertEqual([p.split(" GUID ")[0] for p in probs if "not the pinned" in p],
                         ["disk"] + [n + ":" for n in names])

    def test_parity_names_every_difference(self):
        """Each way genimage's image can differ from the parts and the layout, alone."""
        img = self.s.images / "thimsy-tst-one.img"
        lay = catalog.layout_info(self.s.linux, "board/tst/genimage.cfg")
        cards = self.s.images / "cards" / "tst-one"
        files = {p["name"]: cards / p["image"] for p in lay["partitions"]
                 if catalog.PART_OF_IMAGE.get(p["image"])}

        def probs(layout=lay, **parts):
            return catalog.parity(img, layout, dict(files, **parts), cards / "info.vfat", RELEASE, "tst-one")

        def part_changed(which, **changes):
            c = copy.deepcopy(lay)
            next(p for p in c["partitions"] if p["name"] == which).update(changes)
            return c
        self.assertEqual(probs(), [])
        for at, want in ((32 * 1024 + 100, "idbloader: the image's bytes differ from the part"),
                         (15 * MIB + 3, "info: the image's bytes differ from the part"),
                         (12 * MIB + 500000, "root: the image has bytes after the part in its region"),
                         (8 * MIB - 600, "idbloader: the image has bytes after the part in its region"),
                         (8 * MIB - 500, "idbloader: the image has bytes after the part in its region"),   # its record
                         (512, "no primary GPT"),
                         (512 + 16, "gpt: ")):                       # the header's checksum
            with self.subTest(at=at):
                with open(str(img), "rb") as f:
                    f.seek(at)
                    was = f.read(1)
                tg.patch(str(img), at, bytes([was[0] ^ 0xFF]))
                got = probs()
                tg.patch(str(img), at, was)
                self.assertTrue(len(got) == 1 and got[0].startswith(want), got)
        big = self.s.tmp / "big"
        big.write_bytes(b"x" * (MIB + 1))
        self.assertEqual(probs(root=big), ["root: part is 1048577 bytes, its region 1048576"])
        self.assertEqual(probs(dict(lay, size=lay["size"] + 512)), ["image is 50331648 bytes, the layout 50332160"])
        self.assertEqual(probs(part_changed("root", type=tg.HOME)),
                         ["root: type %s, the layout %s" % (tg.ROOT, tg.HOME)])
        self.assertEqual(probs(part_changed("uboot", size=2 * MIB)),
                         ["uboot: at 8388608, 1048576 bytes; the layout 8388608, 2097152"])
        self.assertTrue(probs(part_changed("info", name="notes"))[0].startswith("GPT names "))

    def test_declared_by_from_modinfo(self):
        mi = self.s.tmp / "modinfo.txt"
        mi.write_text("rtw88_8821c\trtw88/rtw8821c_fw.bin\nbtrtl\trtl_bt/rtl8821cs_fw.bin\n", encoding="utf-8")
        lp, report = self.s.lock(modinfo=mi)
        lk = json.loads(lp.read_text(encoding="utf-8"))
        fw = lk["devices"]["tst-one"]["firmware"]
        self.assertEqual(fw["rtw88/rtw8821c_fw.bin"]["declared_by"], ["rtw88_8821c"])
        self.assertEqual(fw["aw88166_acf.bin"]["declared_by"], [])
        self.assertIn("aw88166_acf.bin", fw)                   # undeclared files are kept
        self.assertTrue(any("4 of 5 files declared by no built driver" in r for r in report), report)
        self.assertTrue(any("rtl_bt/rtl8821cs_fw.bin" in r for r in report), report)

    def test_fixes_tar_is_deterministic(self):
        lp, _ = self.s.lock()
        lk = json.loads(lp.read_text(encoding="utf-8"))
        tar1 = (self.s.out / lk["fixes_tar"]["file"]).read_bytes()
        text = b"# fixture NVRAM\nboardtype=0x0726\nboardrev=0x1202\n"
        member = hashlib.sha256(text).hexdigest()
        # members are named by their sha256: the installer finds a file's member by its hash
        self.assertEqual(lk["fixes_tar"]["members"], {"brcm/brcmfmac43430-sdio.txt": member})
        shutil.rmtree(str(self.s.out))
        self.s.lock()
        self.assertEqual((self.s.out / lk["fixes_tar"]["file"]).read_bytes(), tar1)
        with tarfile.open(fileobj=io.BytesIO(tar1)) as t:
            self.assertEqual(t.getnames(), [member])
            m = t.getmember(member)
            self.assertEqual((m.mtime, m.uid, m.gid, m.mode), (1700000000, 0, 0, 0o644))
            self.assertEqual(t.extractfile(m).read(), text)
        self.assertEqual(catalog.fixes_tar({"b": b"2", "a": b"1"}, 5), catalog.fixes_tar({"a": b"1", "b": b"2"}, 5))

    def export(self) -> List[Path]:
        lp, _ = self.s.lock()
        return catalog.export(self.s.linux, lp, "https://example.invalid/releases/download/v0/", self.s.out)

    def test_unversioned_cards_file_on_fixed_tag(self):
        versioned, fixed = self.export()
        self.assertEqual(versioned.name, "thimsy-linux-%s-cards.json" % RELEASE)
        self.assertEqual(fixed.name, "thimsy-linux-cards.json")
        self.assertEqual(versioned.read_bytes(), fixed.read_bytes())

    def test_cards_json_matches_schema(self):
        versioned, _ = self.export()
        doc = json.loads(versioned.read_text(encoding="utf-8"))
        self.assertEqual(catalog.devicejson.validate(doc, cards_schema()), [])
        self.assertEqual(doc["kind"], "thimsy-linux-cards")
        self.assertEqual(doc["source_date_epoch"], 1700000000)
        self.assertEqual(doc["sources"], {"rocknix_tag": "20261101", "rocknix_commit": COMMIT,
                                          "linux_firmware_tag": LF})

    def test_cards_json_has_the_installers_shape(self):
        """The shape linuxcat.rs reads (installer docs/engine-protocol.md, "The cards file")."""
        versioned, _ = self.export()
        doc = json.loads(versioned.read_text(encoding="utf-8"))
        self.assertEqual(list(doc), ["kind", "format", "release", "manifest_version", "min_installer",
                                     "source_date_epoch", "sources", "fixes", "layouts", "parts", "questions",
                                     "devices"])
        one = next(d for d in doc["devices"] if d["id"] == "tst-one")
        self.assertNotIn("installable", one)
        self.assertNotIn("blockers", one)
        self.assertEqual(one["level"], "built")
        self.assertEqual(one["soc"], "Test SoC")
        # parts: a list, each once; a card names its parts by the compressed file's sha256
        parts = {p["sha256"]: p for p in doc["parts"]}
        self.assertEqual(len(parts), len(doc["parts"]))
        card = one["card"]
        self.assertEqual(list(card), ["layout", "min_bytes", "recommended_bytes", "parts", "pinned_guids",
                                      "info_serial"])
        self.assertEqual(sorted(card["parts"]), ["boot", "data", "idbloader", "root", "uboot"])
        root = parts[card["parts"]["root"]]
        self.assertEqual(root["name"], "root")
        self.assertEqual(root["urls"], ["https://example.invalid/releases/download/v0/" + root["file"]])
        self.assertEqual(root["bmap"]["urls"], ["https://example.invalid/releases/download/v0/" + root["bmap"]["file"]])
        self.assertEqual(card["pinned_guids"]["disk"], gpt_check.pinned_guid(RELEASE, "tst-one", "disk"))
        self.assertEqual(sorted(card["pinned_guids"]["entries"]), ["boot", "data", "info", "root", "uboot"])
        self.assertEqual(card["pinned_guids"]["entries"]["info"], gpt_check.pinned_guid(RELEASE, "tst-one", "part:info"))
        self.assertEqual(card["info_serial"], catalog.card_image.volume_serial(RELEASE, "tst-one"))
        # the layout: raw regions, the table's entries (info has no part), games, the info volume
        lay = doc["layouts"]["tst"]
        self.assertEqual(list(lay), ["image_bytes", "games_start", "regions", "entries", "info"])
        self.assertEqual(lay["image_bytes"], 48 * MIB)
        self.assertEqual(lay["games_start"], 49 * MIB)
        self.assertEqual(lay["regions"], [{"name": "idbloader", "offset": 32 * 1024, "bytes": 8160 * 1024,
                                           "part": "idbloader"}])
        self.assertEqual([e["name"] for e in lay["entries"]], ["uboot", "boot", "root", "data", "info"])
        info = lay["entries"][-1]
        self.assertEqual(info, {"name": "info", "type_guid": "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7",
                                "offset": 15 * MIB, "bytes": 32 * MIB})
        self.assertEqual(lay["entries"][2]["part"], "root")
        self.assertEqual(lay["info"]["label"], "THIMSY-INFO")
        self.assertEqual(lay["info"]["readme"],
                         (LINUX / catalog.README_TEMPLATE).read_text(encoding="utf-8"))
        for ph in ("@MODEL@", "@VERSION@", "@DEVICE@"):
            self.assertIn(ph, lay["info"]["readme"])
        # firmware: a fixes-tar file names its member (its sha256) in source, and has no URL
        txt = next(f for f in one["firmware"] if f["path"] == "brcm/brcmfmac43430-sdio.txt")
        self.assertEqual(txt["urls"], [])
        self.assertNotIn("fixes_tar_member", txt)
        self.assertEqual(txt["source"], {"kind": "thimsy-release", "path": "brcm/brcmfmac43430-sdio.txt",
                                         "made_from": PATCH, "member": txt["sha256"]})
        self.assertEqual(doc["fixes"]["urls"], ["https://example.invalid/releases/download/v0/" + doc["fixes"]["file"]])
        link = next(f for f in one["firmware"] if f["path"] == "brcm/brcmfmac43430-sdio.board.bin")
        target = next(f for f in one["firmware"] if f["path"] == "brcm/brcmfmac43430-sdio.bin")
        self.assertEqual(link["link_to"], target["path"])
        self.assertEqual((link["bytes"], link["sha256"]), (target["bytes"], target["sha256"]))
        rtw = one["firmware"][0]
        self.assertEqual(list(rtw), ["path", "purpose", "driver", "load", "scope", "declared_by", "source",
                                     "licence", "licence_files", "origin", "bytes", "sha256", "urls"])
        self.assertEqual(rtw["source"], {"kind": "linux-firmware", "tag": LF, "path": "rtw88/rtw8821c_fw.bin"})
        aw = next(f for f in one["firmware"] if f["path"] == "aw88166_acf.bin")
        self.assertEqual(aw["source"]["commit"], "925dfb5efbe5d6c3ca654f81e3e1f367f8492777")
        self.assertEqual(one["builtin_firmware"], [{"path": "regulatory.db"}])
        self.assertEqual(one["boot"]["board_id"]["adc"]["value"], 100)

    def test_cards_json_for_a_device_not_locked(self):
        """A device the lock does not hold has no card, no firmware and no packs; the installer
        does not offer it."""
        p = self.s.linux / "catalog" / "devices" / "tst-two.json"
        o = json.loads(p.read_text(encoding="utf-8"))
        o["boot"]["board_id"] = None
        write_json(p, o)
        self.s.build()
        versioned, _ = self.export()
        doc = json.loads(versioned.read_text(encoding="utf-8"))
        self.assertEqual(catalog.devicejson.validate(doc, cards_schema()), [])
        two = next(d for d in doc["devices"] if d["id"] == "tst-two")
        self.assertIsNone(two["card"])
        self.assertEqual((two["firmware"], two["packs"]), ([], []))
        self.assertIsNone(two["boot"]["board_id"])
        self.assertEqual(sorted(doc["layouts"]), ["tst"])

    def test_lock_fails_when_the_fetched_firmware_does_not_fit_the_info_fat(self):
        big = b"x" * (33 * MIB)                 # the synthetic info FAT is 32 MiB
        f = self.s.fetcher(**{u: big for u in lf_url("rtw88/rtw8821c_fw.bin")})
        with self.assertRaises(catalog.CatalogError) as cm:
            self.s.lock(f)
        self.assertIn("tst-one: the firmware does not fit the 33554432-byte info FAT", str(cm.exception))
        # the catalog's own check could not see it: the sizes were not known before the lock
        self.assertEqual(catalog.check(self.s.linux)[0], [])
        lp, report = self.s.lock()                              # the real sizes fit
        self.assertTrue(any(r.startswith("tst-one: info FAT ") and "(1024 bytes each)" in r for r in report), report)

    def test_cards_sample_golden(self):
        """fixtures/catalog/cards-sample.json: the synthetic family's cards file, the sample the
        installer's linuxcat.rs tests copy (regenerate with THIMSY_REGEN_GOLDEN=1)."""
        versioned, _ = self.export()
        golden = LINUX / "tests" / "fixtures" / "catalog" / "cards-sample.json"
        if os.environ.get("THIMSY_REGEN_GOLDEN"):
            golden.parent.mkdir(parents=True, exist_ok=True)
            golden.write_bytes(versioned.read_bytes())
        self.assertEqual(versioned.read_bytes(), golden.read_bytes())

    def test_export_refuses_a_stale_lock(self):
        lp, _ = self.s.lock()
        p = self.s.linux / "catalog" / "devices" / "tst-two.json"
        o = json.loads(p.read_text(encoding="utf-8"))
        o["notes"] = {"/boot": "changed"}
        write_json(p, o)
        self.s.build()
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.export(self.s.linux, lp, "https://example.invalid/x/", self.s.out)
        self.assertIn("lock again", str(cm.exception))

    def test_export_refuses_a_layout_or_readme_changed_since_the_lock(self):
        lp, _ = self.s.lock()
        for rel in ("board/tst/genimage.cfg", catalog.README_TEMPLATE):
            p = self.s.linux / rel
            was = p.read_bytes()
            p.write_bytes(was + b"\n")
            with self.subTest(file=rel), self.assertRaises(catalog.CatalogError) as cm:
                catalog.export(self.s.linux, lp, "https://example.invalid/x/", self.s.out)
            self.assertIn("%s changed since the lock" % rel, str(cm.exception))
            p.write_bytes(was)
        catalog.export(self.s.linux, lp, "https://example.invalid/x/", self.s.out)

    def test_export_refuses_what_an_installer_could_not_use(self):
        lp, _ = self.s.lock()
        cat, lk = self.cat(), json.loads(lp.read_text(encoding="utf-8"))
        h700 = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))["families"]
        questions = next(f for f in h700 if f["family"] == "h700")["questions"]

        def export(url="https://example.invalid/x/", change=lambda c, k: None, **kw):
            c, k = copy.deepcopy(cat), copy.deepcopy(lk)
            change(c, k)
            p = self.s.linux / "catalog" / "catalog.json"
            write_json(p, c)
            k["catalog_sha256"] = hashlib.sha256(p.read_bytes()).hexdigest()
            write_json(lp, k)
            return catalog.export(self.s.linux, lp, url, self.s.out, **kw)

        def picture(c, k):
            c["families"][0]["questions"] = copy.deepcopy(questions)
            c["families"][0]["questions"][0]["answers"][0]["picture"] = "ddr.png"
        for want, kw in (
                ("must be an https://", {"url": "http://example.invalid/x/"}),
                ("must be an https://", {"url": "https://example.invalid/x"}),
                ("must be an https://", {"url": ""}),
                ("fails its schema", {"min_installer": "0.2"}),
                ("is not a format 1 lock", {"change": lambda c, k: k.update(kind="thimsy-linux-cards")}),
                ("is not a format 1 lock", {"change": lambda c, k: k.update(format=2)}),
                ("leaves no room for games", {"change": lambda c, k: c["devices"][0]["card"].update(min_bytes=49 * MIB)}),
                ("without all of its boot facts", {"change": lambda c, k: c["devices"][0]["boot"].update(slots=None)}),
                ("is not in the fixes tar", {"change": lambda c, k: k["fixes_tar"].update(members={})}),
                ("pictures are not in the cards file yet", {"change": picture})):
            with self.subTest(want, **kw), self.assertRaises(catalog.CatalogError) as cm:
                export(**kw)
            self.assertIn(want, str(cm.exception))
        self.assertFalse(list(self.s.out.glob("*cards.json")))

        # the H700's own questions, the only ones there are, go through
        paths = export(change=lambda c, k: c["families"][0].update(questions=questions), min_installer="0.2.0")
        doc = json.loads(paths[0].read_text(encoding="utf-8"))
        self.assertEqual(doc["min_installer"], "0.2.0")
        self.assertEqual([(q["id"], [a["value"] for a in q["answers"]]) for q in doc["questions"]["tst"]],
                         [("ddr", ["ddr4", "ddr3"]), ("panel", ["original", "rev6", "v2"])])

    def test_a_partition_with_no_part_stops_the_lock(self):
        """Left out, the installer would write a card with an empty partition."""
        p = self.s.linux / "board" / "tst" / "genimage.cfg"
        p.write_text(TST_CFG.replace('"data.ext4"', '"other.ext4"'), encoding="utf-8")
        with self.assertRaises(catalog.CatalogError) as cm:
            self.s.lock()
        self.assertIn("the partition data holds other.ext4", str(cm.exception))
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.layout_doc(catalog.layout_info(self.s.linux, "board/tst/genimage.cfg"), "")
        self.assertIn("the entry data has no part", str(cm.exception))

    def test_games_start_after_the_last_region_whatever_the_order(self):
        lay = catalog.layout_info(self.s.linux, "board/tst/genimage.cfg")
        want = catalog.layout_doc(lay, "")["games_start"]
        lay["partitions"].reverse()
        self.assertEqual(catalog.layout_doc(lay, "")["games_start"], want)
        next(p for p in lay["partitions"] if p["name"] == "root")["size"] = 3 * MIB
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.layout_doc(lay, "")
        self.assertIn("root overlaps data", str(cm.exception))

    def test_a_write_that_is_cut_short_leaves_the_old_file(self):
        p = self.s.tmp / "old.json"
        p.write_bytes(b"old")
        with mock.patch.object(catalog.os, "replace", side_effect=OSError("cut")), self.assertRaises(OSError):
            catalog.put_file(p, b"new")
        self.assertEqual(p.read_bytes(), b"old")
        catalog.put_file(p, b"new")
        self.assertEqual(p.read_bytes(), b"new")

    def test_lock_refuses_a_catalog_with_no_installable_device(self):
        p = self.s.linux / "catalog" / "devices"
        for d in Synthetic.DEVICES:
            o = json.loads((p / (d + ".json")).read_text(encoding="utf-8"))
            o["boot"]["board_id"] = None
            write_json(p / (d + ".json"), o)
        self.s.build()
        with self.assertRaises(catalog.CatalogError) as cm:
            self.s.lock()
        self.assertIn("no installable device", str(cm.exception))

    def test_bmap_maps_non_zero_blocks(self):
        data = b"\0" * 4096 + b"x" * 5000 + b"\0" * 8192 + b"y"
        text = catalog.bmap(data).decode("utf-8")
        self.assertIn("<MappedBlocksCount> 3 </MappedBlocksCount>", text)
        self.assertIn("> 1-2 </Range>", text)
        self.assertIn("> 4 </Range>", text)               # the last, short block
        self.assertIn("<BlocksCount> 5 </BlocksCount>", text)
        for chunk, blocks in ((data[4096:12288], "1-2"), (data[16384:], "4")):
            self.assertIn('<Range chksum="%s"> %s </Range>' % (hashlib.sha256(chunk).hexdigest(), blocks), text)
        field = text.split("<BmapFileChecksum> ")[1].split(" ")[0]
        self.assertEqual(hashlib.sha256(text.replace(field, "0" * 64).encode()).hexdigest(), field)


# --- per-device lists (OA-62) ------------------------------------------------------------------

def pool_entry(path: str, kind: str = "linux-firmware", package: str = None, unexpanded: bool = False,
               **kw) -> "OrderedDict":
    if kind == "upstream":
        src = OrderedDict([("kind", "upstream"), ("package", package), ("repo", None), ("commit", None),
                           ("path", path)])
    elif kind == "rocknix-extra-firmware":
        src = OrderedDict([("kind", kind), ("commit", "925dfb5"), ("path", "RK3566/" + path)])
    else:
        src = OrderedDict([("kind", kind), ("tag", None), ("path", path)])
    e = fw_entry(path, src, **kw)
    if unexpanded:
        e["unexpanded"] = True
        e["note"] = "files not listed"
    return e


WHAT = {"name": "component x", "module": "mod_x", "purpose": "wifi"}


class PoolMatchTest(unittest.TestCase):
    """catalog.pool_match: what a component's pattern names in a family's pool."""

    def test_a_concrete_entry_matches_its_path_or_a_glob(self):
        e = pool_entry("rtw88/rtw8821c_fw.bin")
        self.assertIs(catalog.pool_match("rtw88/rtw8821c_fw.bin", e), e)
        self.assertIs(catalog.pool_match("rtw88/rtw8821c_*.bin", e), e)
        self.assertIsNone(catalog.pool_match("rtw88/rtw8822c_fw.bin", e))
        self.assertIsNone(catalog.pool_match("rtw8821c_fw.bin", e))            # one folder level each

    def test_a_pool_pattern_gives_the_narrower_name(self):
        """ROCKNIX's rt*/* not expanded yet: a concrete name lies within it and is named, with
        its source path, purpose and origin; the pattern's own note goes."""
        e = pool_entry("rt*/*", unexpanded=True, purpose="other")
        m = catalog.pool_match("rtw88/rtw8821c_fw.bin", e)
        self.assertEqual(m["path"], "rtw88/rtw8821c_fw.bin")
        self.assertEqual(m["source"]["path"], "rtw88/rtw8821c_fw.bin")
        self.assertEqual(m["purpose"], "wifi")
        self.assertNotIn("unexpanded", m)
        self.assertNotIn("note", m)
        self.assertEqual(m["origin"][-1], "named from the pool's rt*/* by catalog/components.json")
        self.assertEqual(e["path"], "rt*/*")                                     # the pool is not changed
        glob = catalog.pool_match("rtw89/rtw8852b_fw*.bin", e)                  # a pattern stays one
        self.assertEqual((glob["path"], glob["unexpanded"]), ("rtw89/rtw8852b_fw*.bin", True))
        self.assertIs(catalog.pool_match("rt*/*", e), e)                        # the whole pattern
        self.assertIsNone(catalog.pool_match("brcm/brcmfmac4373.bin", e))

    def test_a_package_is_named_with_its_prefix_only(self):
        pkg = pool_entry("*", kind="upstream", package="ap6256-firmware", unexpanded=True)
        m = catalog.pool_match("ap6256-firmware:brcm/BCM4345C5.hcd", pkg)      # "*": a package at any depth
        self.assertEqual((m["path"], m["source"]["path"], m["source"]["package"]),
                         ("brcm/BCM4345C5.hcd", "brcm/BCM4345C5.hcd", "ap6256-firmware"))
        self.assertIsNone(catalog.pool_match("brcm/BCM4345C5.hcd", pkg))         # a bare pattern: not a package
        self.assertIsNone(catalog.pool_match("ap6611s-firmware:brcm/x.hcd", pkg))
        lf = pool_entry("brcm/BCM4345C5.hcd")
        self.assertIsNone(catalog.pool_match("ap6256-firmware:brcm/BCM4345C5.hcd", lf))
        regdb = pool_entry("regulatory.db", kind="upstream", package="wireless-regdb")
        self.assertIs(catalog.pool_match("wireless-regdb:regulatory.db", regdb), regdb)
        self.assertEqual(catalog.split_pattern("wireless-regdb:regulatory.db"), ("wireless-regdb", "regulatory.db"))
        self.assertEqual(catalog.split_pattern("rtw88/x.bin"), (None, "rtw88/x.bin"))

    def test_a_folder_prefixed_source_keeps_its_folder(self):
        e = pool_entry("*", kind="rocknix-extra-firmware", unexpanded=True)
        m = catalog.pool_match("aw88166_acf.bin", e)
        self.assertEqual(m["source"]["path"], "RK3566/aw88166_acf.bin")
        odd = pool_entry("x/*", unexpanded=True)
        odd["source"]["path"] = "elsewhere"
        with self.assertRaises(catalog.CatalogError):
            catalog.pool_match("x/y.bin", odd)


class PickFirmwareTest(unittest.TestCase):
    """catalog.pick_firmware: a device's list from its patterns."""

    def test_a_pattern_naming_nothing_is_an_error(self):
        pool = [pool_entry("rtw88/rtw8821c_fw.bin")]
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.pick_firmware(pool, [("rtw88/rtw8822c_fw.bin", WHAT)], "dev", "fam")
        self.assertIn("dev: component x's pattern rtw88/rtw8822c_fw.bin matches nothing in the fam pool",
                      str(cm.exception))
        self.assertEqual(catalog.pick_firmware(pool, [("rtw88/rtw8822c_fw.bin", WHAT)], "p", "fam", strict=False),
                         ([], set()))

    def test_each_path_once_in_pattern_order_with_the_module_as_driver(self):
        pool = [pool_entry("b.bin"), pool_entry("a.bin", driver="given")]
        got, used = catalog.pick_firmware(pool, [("a.bin", WHAT), ("*.bin", WHAT)], "dev", "fam")
        self.assertEqual([e["path"] for e in got], ["a.bin", "b.bin"])
        self.assertEqual([e["driver"] for e in got], ["given", "mod_x"])
        self.assertEqual(used, {0, 1})

    def test_two_sources_for_one_path_is_an_error(self):
        pool = [pool_entry("x.bin"), pool_entry("x.bin", kind="rocknix")]
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.pick_firmware(pool, [("x.bin", WHAT)], "dev", "fam")
        self.assertIn("two pool entries give x.bin", str(cm.exception))

    def test_a_links_target_outside_the_pool_comes_from_the_links_source(self):
        """ROCKNIX's lists may name a WHENCE link without its target (cp -L copies the bytes):
        the target comes along from the link's own source, so the card can write the copy."""
        link = pool_entry("mt7601u.bin", link_to="mediatek/mt7601u.bin")
        link["source"]["path"] = "mediatek/mt7601u.bin"
        link["driver"] = "mt7601u"
        got, used = catalog.pick_firmware([link], [("mt7601u.bin", WHAT)], "dev", "fam")
        self.assertEqual([(e["path"], e.get("link_to")) for e in got],
                         [("mt7601u.bin", "mediatek/mt7601u.bin"), ("mediatek/mt7601u.bin", None)])
        self.assertEqual(got[1]["source"]["path"], "mediatek/mt7601u.bin")
        self.assertEqual(got[1]["driver"], "mt7601u")
        self.assertIn("the target of mt7601u.bin", got[1]["origin"][-1])
        self.assertEqual(used, {0})

    def test_a_links_target_comes_along(self):
        pool = [pool_entry("rtl_bt/rtl8761b_config.bin"),
                pool_entry("rtl_bt/rtl8821cs_config.bin", link_to="rtl_bt/rtl8761b_config.bin")]
        got, used = catalog.pick_firmware(pool, [("rtl_bt/rtl8821cs_config.bin", WHAT)], "dev", "fam")
        self.assertEqual([e["path"] for e in got], ["rtl_bt/rtl8821cs_config.bin", "rtl_bt/rtl8761b_config.bin"])
        self.assertEqual(used, {0, 1})


class DeviceListsTest(unittest.TestCase):
    """catalog.device_lists and the hardware rules, on the synthetic components."""

    def setUp(self) -> None:
        self.comps = synthetic_components()
        self.pool = [pool_entry("rtw88/rtw8821c_fw.bin"), pool_entry("brcm/brcmfmac43430-sdio.bin"),
                     pool_entry("brcm/brcmfmac43430-sdio.board.bin"), pool_entry("brcm/brcmfmac43430-sdio.txt"),
                     pool_entry("aw88166_acf.bin"), pool_entry("mt7601u.bin"), pool_entry("unused.bin"),
                     pool_entry("regulatory.db", kind="upstream", package="wireless-regdb", load="builtin")]

    def lists(self, wifi="built-in", **hw):
        h = synthetic_hardware(wifi)["devices"]["tst-one"]
        h.update(hw)
        return catalog.device_lists(self.pool, h, self.comps, "tst-one", "tst")

    def test_the_list_is_the_pool_files_the_hardware_loads(self):
        fw, packs, used = self.lists()
        self.assertEqual([e["path"] for e in fw], ["rtw88/rtw8821c_fw.bin", "brcm/brcmfmac43430-sdio.bin",
                                                    "brcm/brcmfmac43430-sdio.board.bin", "brcm/brcmfmac43430-sdio.txt",
                                                    "regulatory.db", "aw88166_acf.bin"])
        self.assertNotIn(6, used)                                              # unused.bin
        self.assertEqual(catalog.unused_report("tst", self.pool, used), "tst: 1 pool entry no device or pack uses: unused.bin")
        self.assertIsNone(catalog.unused_report("tst", self.pool, set(range(len(self.pool)))))

    def test_the_pack_is_off_unless_wifi_comes_from_a_usb_adapter(self):
        _fw, packs, _u = self.lists()
        self.assertEqual([(p["id"], p["default"], [e["path"] for e in p["firmware"]]) for p in packs],
                         [("usb-adapters", False, ["mt7601u.bin"])])
        self.assertEqual(packs[0]["firmware"][0]["scope"], "pack")
        _fw, packs, _u = self.lists(wifi="usb-adapter")
        self.assertIs(packs[0]["default"], True)

    def test_the_pack_leaves_out_what_the_list_holds_and_a_pack_with_nothing_goes(self):
        self.comps["components"]["usb-tst"]["patterns"] = ["mt7601u.bin", "rtw88/rtw8821c_fw.bin", "nothing.bin"]
        _fw, packs, _u = self.lists()
        self.assertEqual([e["path"] for e in packs[0]["firmware"]], ["mt7601u.bin"])
        self.pool = [e for e in self.pool if e["path"] != "mt7601u.bin"]
        _fw, packs, _u = self.lists()
        self.assertEqual(packs, [])

    def test_an_unread_pool_gives_no_list(self):
        h = synthetic_hardware()["devices"]["tst-one"]
        self.assertEqual(catalog.device_lists(None, h, self.comps, "d", "f"), (None, [], set()))

    def hardware_error(self, change) -> str:
        tmp = Path(tempfile.mkdtemp(prefix="catalog-hw-"))
        try:
            shutil.copytree(str(LINUX / "schema"), str(tmp / "schema"))
            hw = synthetic_hardware()
            change(hw["devices"]["tst-one"])
            write_json(tmp / "catalog" / "hardware.json", hw)
            with self.assertRaises(catalog.CatalogError) as cm:
                catalog.load_hardware(tmp, self.comps)
            return str(cm.exception)
        finally:
            shutil.rmtree(str(tmp), ignore_errors=True)

    def test_hardware_rules(self):
        self.assertIn("names unknown components: nope",
                      self.hardware_error(lambda h: h["components"].append("nope")))
        self.assertIn("has built-in Wi-Fi but no Wi-Fi component or file",
                      self.hardware_error(lambda h: h.update(components=["wireless-regdb"], files=[])))
        self.assertIn("has no Wi-Fi but the Wi-Fi parts tst-rtw",
                      self.hardware_error(lambda h: h.update(wifi="none", components=["tst-rtw"])))
        self.assertIn("wireless-regdb goes with Wi-Fi",
                      self.hardware_error(lambda h: h["components"].remove("wireless-regdb")))
        self.assertIn("wireless-regdb goes with Wi-Fi",
                      self.hardware_error(lambda h: h.update(wifi="none", components=["wireless-regdb"], files=[])))
        self.assertIn("fails its schema", self.hardware_error(lambda h: h.update(hardware_source="guessed")))
        self.assertIn("fails its schema", self.hardware_error(lambda h: h.pop("note")))

    def test_own_wifi_files_count_as_wifi(self):
        """A board whose Wi-Fi files sit in its own folder (the Mangmi Air X) has built-in Wi-Fi
        with no Wi-Fi component."""
        tmp = Path(tempfile.mkdtemp(prefix="catalog-hw-"))
        try:
            shutil.copytree(str(LINUX / "schema"), str(tmp / "schema"))
            hw = synthetic_hardware()
            hw["devices"]["tst-one"].update(components=["wireless-regdb"], files=[
                {"path": "ath10k/WCN3990/hw1.0/board/board-2.bin", "why": "test"}])
            write_json(tmp / "catalog" / "hardware.json", hw)
            self.assertIn("tst-one", catalog.load_hardware(tmp, self.comps))
        finally:
            shutil.rmtree(str(tmp), ignore_errors=True)


class OA62CatalogTest(unittest.TestCase):
    """The committed hardware, components and per-device lists (DEVICE-CATALOG.md 4.8)."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        cls.by = {d["id"]: d for d in cls.doc["devices"]}
        cls.comps = catalog.load_components(LINUX)
        cls.hw = catalog.load_hardware(LINUX, cls.comps)

    def test_every_device_has_its_hardware(self):
        self.assertEqual(sorted({d["product"] for d in self.doc["devices"]}), sorted(self.hw))
        for d in self.doc["devices"]:
            h = d["hardware"]
            self.assertTrue(h["note"], d["id"])
            self.assertIn(h["source"], ("confirmed", "inferred"))
            self.assertEqual(h["modules"], sorted({m for c in h["components"] for m in self.comps["components"][c]["modules"]}))

    def test_the_inferred_devices(self):
        """Hardware not read from a device tree is marked inferred, to be confirmed on the device."""
        inferred = sorted(p for p, h in self.hw.items() if h["hardware_source"] == "inferred")
        self.assertEqual(inferred, ["anbernic-rg-arc-s", "anbernic-rg-vita-pro", "anbernic-rg28xx", "anbernic-rg351m",
                                    "anbernic-rg351v", "anbernic-rg35xx-2024", "anbernic-rg35xx-2024-rev6-panel",
                                    "anbernic-rg552", "retro-lite-cm5", "retroled-cm5"])

    def test_every_component_says_where_its_facts_come_from(self):
        for cid, c in self.comps["components"].items():
            with self.subTest(component=cid):
                self.assertTrue(c["source"])
                self.assertTrue(c["patterns"])
                self.assertTrue(c["modules"])

    def test_wifi_devices_keep_the_regdb(self):
        for d in self.doc["devices"]:
            paths = [e["path"] for e in d["firmware"] or []]
            if d["firmware"] is None:
                continue
            with self.subTest(device=d["id"]):
                if d["hardware"]["wifi"] != "none":
                    # on the card, or built into the kernel (an imported family whose
                    # cfg80211 is built in: RK3566's linux-firmware.fragment)
                    have = paths + list(d.get("builtin_firmware") or [])
                    self.assertIn("regulatory.db", have)
                    self.assertIn("regulatory.db.p7s", have)

    def test_the_pack_is_on_only_where_wifi_comes_from_a_usb_adapter(self):
        seen = 0
        for d in self.doc["devices"]:
            for p in d["packs"]:
                seen += 1
                self.assertEqual(p["id"], "usb-adapters")
                self.assertEqual(p["default"], d["hardware"]["wifi"] == "usb-adapter", d["id"])
                self.assertFalse(set(e["path"] for e in p["firmware"]) & set(e["path"] for e in d["firmware"]))
        self.assertGreater(seen, 0)
        r36s = self.by["gameconsole-r36s"]
        self.assertEqual([e["path"] for e in r36s["firmware"]], ["regulatory.db", "regulatory.db.p7s"])
        self.assertIs(r36s["packs"][0]["default"], True)
        self.assertIs(self.by["anbernic-rg-arc-s"]["packs"][0]["default"], True)
        pack = [e["path"] for e in r36s["packs"][0]["firmware"]]
        for p in ("rtlwifi/rtl8188fufw.bin", "rtw88/rtw8821c_fw.bin", "mt7601u.bin", "ath9k_htc/htc_9271-1.4.0.fw",
                  "rtl_bt/rtl8761bu_fw.bin", "brcm/brcmfmac43569.bin", "mediatek/mt7610u.bin", "mt7662.bin"):
            self.assertIn(p, pack)
        self.assertFalse([p for p in pack if p.startswith(("rtw89/", "rtl_nic/")) or p == "vntwusb.fw"], pack)
        self.assertNotIn("rtlwifi/rtl8188fufw.bin", [e["path"] for e in self.by["anbernic-rg351m"]["packs"][0]["firmware"]])

    def test_rtw89_keeps_every_format_until_the_kernel_is_pinned(self):
        d = self.by["anbernic-rg-vita-pro"]
        self.assertEqual([e["path"] for e in d["firmware"] if e["path"].startswith("rtw89/")],
                         ["rtw89/rtw8852b_fw.bin", "rtw89/rtw8852b_fw-1.bin", "rtw89/rtw8852b_fw-2.bin"])
        for x in self.doc["devices"]:
            if x["product"] != "anbernic-rg-vita-pro":
                self.assertFalse([e for e in x["firmware"] or [] if e["path"].startswith("rtw89/")], x["id"])

    def test_packages_and_board_files(self):
        ace = [(e["path"], e["source"].get("package")) for e in self.by["gameforce-ace"]["firmware"]]
        self.assertIn(("brcm/BCM4345C5.hcd", "ap6256-firmware"), ace)
        self.assertIn(("mali_csffw.bin", "g610-mali-csffw"), ace)
        rg552 = [(e["path"], e["source"].get("package")) for e in self.by["anbernic-rg552"]["firmware"]]
        self.assertEqual(rg552[0], ("rtlwifi/rtl8188fufw.bin", "RTL8188FU-firmware"))
        self.assertIn("aw88166_acf.bin", [e["path"] for e in self.by["anbernic-rg-ds-plus"]["firmware"]])
        self.assertNotIn("aw88166_acf.bin", [e["path"] for e in self.by["anbernic-rg-ds"]["firmware"]])
        self.assertEqual([e["path"] for e in self.by["odroid-go-ultra"]["firmware"]],
                         ["meson/vdec/g12a_h264.bin", "meson/vdec/g12a_vp9.bin", "meson/vdec/gxl_mpeg12.bin",
                          "regulatory.db", "regulatory.db.p7s"])
        self.assertIsNone(self.by["ayn-thor"]["firmware"])                      # the pool is not read yet
        self.assertIn("qcom/sm8550/ayn/thor/adsp.mbn", self.by["ayn-thor"]["hardware"]["files"])

    def test_oa65_s922x_carries_gxl_mpeg12_as_a_thimsy_addition(self):
        """OA-65 item 5: the decoder asks for meson/vdec/gxl_mpeg12.bin and ROCKNIX's any.dat
        misses it, so both S922X devices carry it from linux-firmware, marked as a Thimsy
        addition with the driver source that names it."""
        for did in ("odroid-go-ultra", "powkiddy-rgb10-max-3-pro"):
            with self.subTest(device=did):
                e = next(x for x in self.by[did]["firmware"] if x["path"] == "meson/vdec/gxl_mpeg12.bin")
                self.assertEqual((e["source"]["kind"], e["source"]["path"], e["purpose"], e["scope"]),
                                 ("linux-firmware", "meson/vdec/gxl_mpeg12.bin", "video", "device"))
                self.assertTrue(e["origin"][0].startswith("Thimsy addition beyond ROCKNIX's pool (OA-65): "
                                                          "drivers/staging/media/meson/vdec/vdec_platform.c"))
                self.assertTrue(e["note"].startswith("Thimsy addition: "))
        fam = next(f for f in self.doc["families"] if f["family"] == "s922x")
        self.assertEqual([a["path"] for a in fam["thimsy_additions"]], ["meson/vdec/gxl_mpeg12.bin"])
        self.assertIn("meson/vdec/gxl_mpeg12.bin", self.comps["components"]["meson-vdec-g12a"]["patterns"])
        # no other family's devices carry it
        for d in self.doc["devices"]:
            if d["family"] != "s922x":
                self.assertNotIn("meson/vdec/gxl_mpeg12.bin", [e["path"] for e in d["firmware"] or []], d["id"])

    def test_oa65_sm8750_names_gen80000_aqe_as_a_thimsy_addition(self):
        """OA-65 item 6: the Adreno 830 driver asks for qcom/gen80000_aqe.fw; ROCKNIX's install
        drops it. SM8750's pool is not read yet, so the family records the addition and the
        component names it; the measured list counts it (20 files, 36,552,166 bytes)."""
        fam = next(f for f in self.doc["families"] if f["family"] == "sm8750")
        add = fam["thimsy_additions"]
        self.assertEqual([(a["path"], a["purpose"]) for a in add], [("qcom/gen80000_aqe.fw", "gpu")])
        self.assertIn("a8xx_catalog.c", add[0]["citation"])
        self.assertIn("qcom/gen80000_aqe.fw", self.comps["components"]["adreno-a830"]["patterns"])
        pd = fam["firmware_measured"]["per_device"]
        self.assertEqual((pd["files"], pd["bytes"]), (20, 36527122 + 25044))
        self.assertIsNone(self.by["ayn-odin3"]["firmware"])

    def test_oa65_the_cm5_boards_carry_only_the_ax210s_intel_files(self):
        """OA-65 item 7: the Retro Lite CM5 and RetroLED CM5 carry the Intel AX210's Wi-Fi and
        Bluetooth files only, none of the other Intel cards' files ROCKNIX ships."""
        for did in ("retro-lite-cm5", "retroled-cm5"):
            with self.subTest(device=did):
                d = self.by[did]
                intel = [e["path"] for e in d["firmware"] + [x for p in d["packs"] for x in p["firmware"]]
                         if e["source"].get("package") in ("iwlwifi-firmware", "ibt-firmware")]
                self.assertEqual(intel, ["iwlwifi-ty-a0-gf-a0-59.ucode", "intel/ibt-0041-0041.sfi",
                                         "intel/ibt-0041-0041.ddc"])

    def test_build_reports_the_pool_files_no_device_uses(self):
        _files, report = catalog.build(LINUX)
        line = next(l for l in report if l.startswith("rk3588: ") and "no device or pack uses" in l)
        self.assertIn("ap6611s-firmware:*", line)
        self.assertIn("vntwusb.fw", line)

    def test_each_family_has_its_largest_device_at_the_newest_tag(self):
        """OA-63's measure: the largest single device's list at linux-firmware 20261124, with
        the packs that are on by default for it. On the USB adapter devices the pack is on, so
        it is counted: RK3326's, RK3566's and S922X's largest devices are USB adapter devices."""
        want = {"h700": ("anbernic-rg35xx-sp-v2-panel-ddr4", 6, 204442, []),
                "rk3326": ("gameconsole-r33s", 65, 4872260, ["usb-adapters"]),
                "rk3399": ("anbernic-rg552", 3, 28485, []),
                "rk3566": ("anbernic-rg-arc-s", 67, 4928933, ["usb-adapters"]),
                "rk3576": ("anbernic-rg-vita-pro", 7, 4035198, []),
                "rk3588": ("retro-lite-cm5", 6, 2428190, []),
                "s922x": ("odroid-go-ultra", 68, 4941892, ["usb-adapters"]),
                "sdm845": ("ayn-odin-m0", 15, 24821984, []),
                "sm4450": ("anbernic-rg55g1", 14, 23199691, []),
                "sm6115": ("mangmi-air-x-mq66", 22, 27617806, []),
                "sm8250": ("retroidpocket-rp5", 14, 35216094, []),
                "sm8550": ("ayn-thor", 24, 44980626, []),
                "sm8650": ("ayaneo-ps2", 25, 39251525, []),
                "sm8750": ("ayn-odin3", 20, 36552166, [])}
        got = {}
        for f in self.doc["families"]:
            pd = f["firmware_measured"]["per_device"]
            self.assertEqual(pd["linux_firmware_tag"], "20261124", f["family"])
            self.assertNotIn("rule_mib", pd)
            got[f["family"]] = (pd["device"], pd["files"], pd["bytes"], pd["default_packs"])
            dev = self.by[pd["device"]]
            self.assertEqual(dev["family"], f["family"])
            self.assertEqual(pd["default_packs"], [p["id"] for p in dev["packs"] if p["default"]], pd["device"])
            for pid in pd["default_packs"]:
                self.assertEqual(dev["hardware"]["wifi"], "usb-adapter")
        self.assertEqual(got, want)
        # the pack counted once: the ARC-S's list holds rtw88/rtw8821c_fw.bin (139,472 bytes)
        rk3326 = next(f for f in self.doc["families"] if f["family"] == "rk3326")["firmware_measured"]
        pack = rk3326["packs"]["usb-adapters"]
        self.assertEqual((pack["files"], pack["bytes"]), (63, 4864795))
        self.assertEqual(4928933, 203610 + pack["bytes"] - 139472)
        self.assertEqual(4872260, 7465 + pack["bytes"])

    def test_check_reports_whether_each_pack_fits(self):
        _p, warnings = catalog.check(LINUX)
        self.assertIn("rk3566: the largest device's list (anbernic-rg-arc-s, 67 files, 4928933 bytes at linux-firmware "
                      "20261124, with the usb-adapters pack on by default) fits the 64 MiB info FAT (2672 of 32695 "
                      "clusters (2048 bytes each))", warnings)
        self.assertIn("rk3566: with the usb-adapters pack added (63 files, 4864795 bytes) it fits (5118 of 32695 "
                      "clusters (2048 bytes each))", warnings)
        self.assertFalse([w for w in warnings if "rule gives" in w], warnings)
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        fam = next(f for f in doc["families"] if f["family"] == "rk3566")
        fam["firmware_measured"]["packs"]["usb-adapters"]["bytes"] = 70 * MIB
        warnings = catalog.check(LINUX, doc=doc)[1]
        self.assertTrue(any(w.startswith("rk3566: with the usb-adapters pack added") and
                            w.endswith("; the installer refuses the pack") for w in warnings), warnings)

    def test_check_counts_a_default_pack_in_the_fit(self):
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        d = next(x for x in doc["devices"] if x["id"] == "anbernic-rg-arc-d")
        e = fw_entry("rtw88/rtw8821c_fw.bin", {"kind": "linux-firmware", "tag": LF, "path": "rtw88/rtw8821c_fw.bin"},
                     declared_by=[], bytes=1000)
        big = fw_entry("big.bin", {"kind": "linux-firmware", "tag": LF, "path": "big.bin"}, declared_by=[],
                       bytes=40 * MIB, scope="pack")
        d.update(firmware=[e], blockers=[], installable=True, level="built",
                 packs=[{"id": "usb-adapters", "name": "x", "default": False, "firmware": [big]}])
        fam = next(f for f in doc["families"] if f["family"] == "rk3566")
        fam.update(info_mib=32, board_check_enforced=True)
        fam.pop("firmware_measured")
        self.assertEqual(catalog.check(LINUX, doc=doc)[0], [])                  # off: not counted
        d["packs"][0]["default"] = True
        self.assertTrue(any(p.startswith("anbernic-rg-arc-d: the firmware does not fit the 32 MiB info FAT")
                            for p in catalog.check(LINUX, doc=doc)[0]))


class OA62BuildTest(unittest.TestCase):
    """build's OA-62 rules on the synthetic family."""

    def setUp(self) -> None:
        self.s = Synthetic()

    def tearDown(self) -> None:
        self.s.close()

    def write_hw(self, hw) -> None:
        write_json(self.s.linux / "catalog" / "hardware.json", hw)

    def test_a_device_with_no_hardware_stops_the_build(self):
        hw = synthetic_hardware()
        del hw["devices"]["tst-two"]
        self.write_hw(hw)
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.build(self.s.linux)
        self.assertIn("tst-two: no hardware for tst-two in catalog/hardware.json", str(cm.exception))

    def test_hardware_for_a_product_not_in_the_index_stops_the_build(self):
        hw = synthetic_hardware()
        hw["devices"]["tst-three"] = hw["devices"]["tst-one"]
        self.write_hw(hw)
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.build(self.s.linux)
        self.assertIn("hardware for products not in the index: tst-three", str(cm.exception))

    def test_a_component_pattern_naming_nothing_stops_the_build(self):
        comps = synthetic_components()
        comps["components"]["tst-rtw"]["patterns"].append("rtw88/rtw8822c_fw.bin")
        write_json(self.s.linux / "catalog" / "components.json", comps)
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.build(self.s.linux)
        self.assertIn("tst-one: component tst-rtw's pattern rtw88/rtw8822c_fw.bin matches nothing in the tst pool",
                      str(cm.exception))

    def test_a_pack_naming_an_unknown_component_stops_the_build(self):
        comps = synthetic_components()
        comps["packs"]["usb-adapters"]["components"].append("nope")
        write_json(self.s.linux / "catalog" / "components.json", comps)
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.build(self.s.linux)
        self.assertIn("pack usb-adapters names the unknown component nope", str(cm.exception))

    def test_an_override_replaces_and_adds_files(self):
        p = self.s.linux / "catalog" / "devices" / "tst-two.json"
        o = json.loads(p.read_text(encoding="utf-8"))
        o["firmware"] = {"replace": [fw_entry("aw88166_acf.bin", {"kind": "rocknix", "path": "fix/aw.bin"},
                                              purpose="audio", declared_by=[])],
                         "add": [fw_entry("extra.bin", {"kind": "rocknix", "path": "fix/extra.bin"}, declared_by=[])]}
        write_json(p, o)
        self.s.build()
        self.assertEqual(catalog.check(self.s.linux)[0], [])
        doc = json.loads((self.s.linux / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        got = {d["id"]: {e["path"]: e["source"]["path"] for e in d["firmware"]} for d in doc["devices"]}
        self.assertEqual(got["tst-two"]["aw88166_acf.bin"], "fix/aw.bin")
        self.assertEqual(got["tst-two"]["extra.bin"], "fix/extra.bin")
        self.assertEqual(got["tst-one"]["aw88166_acf.bin"], "RK3566/aw88166_acf.bin")
        self.assertNotIn("extra.bin", got["tst-one"])

    def set_additions(self, additions) -> None:
        p = self.s.linux / "catalog" / "families.json"
        fams = json.loads(p.read_text(encoding="utf-8"), object_pairs_hook=OrderedDict)
        fams["families"]["TST"]["thimsy_additions"] = additions
        write_json(p, fams)

    def test_a_thimsy_addition_joins_the_pool_marked_with_its_citation(self):
        """OA-65: a linux-firmware file beyond ROCKNIX's pool, from families.json, at the
        import's linux-firmware tag; a component names it as any pool file."""
        write_json(self.s.linux / "generated" / "tst" / "firmware.json", OrderedDict([
            ("format", 2), ("family", "tst"), ("lists", []), ("fixes", []),
            ("linux_firmware", OrderedDict([("tag", LF)])), ("entries", self.s.entries)]))
        self.set_additions([OrderedDict([("path", "meson/vdec/gxl_mpeg12.bin"), ("purpose", "video"),
                                         ("why", "the decoder asks for it"), ("citation", "vdec_platform.c")])])
        comps = synthetic_components()
        comps["components"]["tst-vdec"] = component("video", ["meson_vdec"], ["meson/vdec/gxl_mpeg12.bin"])
        write_json(self.s.linux / "catalog" / "components.json", comps)
        hw = synthetic_hardware()
        hw["devices"]["tst-one"]["components"].append("tst-vdec")
        self.write_hw(hw)
        files, report = catalog.build(self.s.linux)
        doc = json.loads(files[catalog.CATALOG].decode("utf-8"))
        by = {d["id"]: d for d in doc["devices"]}
        e = next(x for x in by["tst-one"]["firmware"] if x["path"] == "meson/vdec/gxl_mpeg12.bin")
        self.assertEqual(e["source"], {"kind": "linux-firmware", "tag": LF, "path": "meson/vdec/gxl_mpeg12.bin"})
        self.assertEqual((e["purpose"], e["driver"], e["load"]), ("video", "meson_vdec", "file"))
        self.assertEqual(e["origin"], ["Thimsy addition beyond ROCKNIX's pool (OA-65): vdec_platform.c"])
        self.assertEqual(e["note"], "Thimsy addition: the decoder asks for it")
        self.assertNotIn("meson/vdec/gxl_mpeg12.bin", [x["path"] for x in by["tst-two"]["firmware"]])
        self.assertEqual(doc["families"][0]["thimsy_additions"][0]["citation"], "vdec_platform.c")
        self.assertEqual(catalog.check(self.s.linux, doc=doc)[0], [])
        self.assertFalse([l for l in report if "Thimsy addition" in l], report)

    def test_a_thimsy_addition_the_pool_holds_is_reported_not_added_twice(self):
        self.set_additions([OrderedDict([("path", "rtw88/rtw8821c_fw.bin"), ("why", "x"), ("citation", "y")])])
        files, report = catalog.build(self.s.linux)
        self.assertIn("tst: the Thimsy addition rtw88/rtw8821c_fw.bin is in the pool already: drop it from "
                      "catalog/families.json", report)
        doc = json.loads(files[catalog.CATALOG].decode("utf-8"))
        one = next(d for d in doc["devices"] if d["id"] == "tst-one")
        rtw = [e for e in one["firmware"] if e["path"] == "rtw88/rtw8821c_fw.bin"]
        self.assertEqual([e["origin"] for e in rtw], [["test"]])

    def test_a_thimsy_addition_needs_a_citation_and_a_plain_path(self):
        for bad in (OrderedDict([("path", "x.bin"), ("why", "x")]),
                    OrderedDict([("path", "x/*.bin"), ("why", "x"), ("citation", "y")]),
                    OrderedDict([("path", "../x.bin"), ("why", "x"), ("citation", "y")])):
            with self.subTest(addition=bad["path"]):
                self.set_additions([bad])
                with self.assertRaises(catalog.CatalogError):
                    catalog.build(self.s.linux)

    def test_unused_pool_files_are_reported_not_refused(self):
        self.s.entries.append(fw_entry("spare.bin", {"kind": "linux-firmware", "tag": LF, "path": "spare.bin"}))
        write_json(self.s.linux / "generated" / "tst" / "firmware.json", OrderedDict([
            ("format", 2), ("family", "tst"), ("lists", []), ("fixes", []), ("entries", self.s.entries)]))
        _files, report = catalog.build(self.s.linux)
        self.assertIn("tst: 1 pool entry no device or pack uses: spare.bin", report)

    def test_the_pack_reaches_the_cards_file_and_the_lock_reports_its_fit(self):
        self.s.entries.append(fw_entry("mt7601u.bin", {"kind": "linux-firmware", "tag": LF, "path": "mt7601u.bin"}))
        write_json(self.s.linux / "generated" / "tst" / "firmware.json", OrderedDict([
            ("format", 2), ("family", "tst"), ("lists", []), ("fixes", []), ("entries", self.s.entries)]))
        hw = synthetic_hardware()
        hw["devices"]["tst-two"]["wifi"] = "usb-adapter"
        self.write_hw(hw)
        self.s.build()
        self.s.make_images()
        f = self.s.fetcher(**{u: b"mt7601u" for u in lf_url("mt7601u.bin")})
        lp, report = self.s.lock(f)
        self.assertTrue(any(r.startswith("tst-one: with the usb-adapters pack the info FAT holds") for r in report),
                        report)
        self.assertFalse(any(r.startswith("tst-two: with the usb-adapters pack") for r in report))   # on: counted
        paths = catalog.export(self.s.linux, lp, "https://example.invalid/x/", self.s.out)
        doc = json.loads(paths[0].read_text(encoding="utf-8"))
        self.assertEqual(catalog.devicejson.validate(doc, cards_schema()), [])
        packs = {d["id"]: d["packs"] for d in doc["devices"]}
        self.assertEqual([(p["id"], p["default"], [x["path"] for x in p["firmware"]]) for p in packs["tst-two"]],
                         [("usb-adapters", True, ["mt7601u.bin"])])
        self.assertIs(packs["tst-one"][0]["default"], False)
        self.assertEqual(packs["tst-two"][0]["firmware"][0]["bytes"], len(b"mt7601u"))

    def test_lock_warns_on_a_file_no_module_of_the_hardware_declares(self):
        self.s.build()
        self.s.make_images()
        mi = self.s.tmp / "modinfo.txt"
        mi.write_text("rtw88_8821c\trtw88/rtw8821c_fw.bin\nbrcmfmac\tbrcm/brcmfmac43430-sdio.bin\n"
                      "other_mod\taw88166_acf.bin\n", encoding="utf-8")
        _lp, report = self.s.lock(modinfo=mi)
        warn = [r for r in report if r.startswith("tst-one: warning:")]
        self.assertIn("tst-one: warning: aw88166_acf.bin is declared by no module its hardware loads (brcmfmac, "
                      "cfg80211, rtw88_8821c): check the device's components", warn)
        self.assertFalse(any("rtw88/rtw8821c_fw.bin" in r for r in warn), warn)
        self.assertFalse(any(" brcm/brcmfmac43430-sdio.bin " in r for r in warn), warn)
        _lp, report = self.s.lock()                                            # no modinfo: no warnings
        self.assertFalse(any("warning:" in r for r in report))


class CardsSchemaTest(unittest.TestCase):
    def test_cards_sample_validates_against_the_schema(self):
        """fixtures/catalog/cards-sample.json (the sample the installer's tests copy) is a valid
        cards file by schema/cards.schema.json."""
        doc = json.loads((LINUX / "tests" / "fixtures" / "catalog" / "cards-sample.json").read_text(encoding="utf-8"))
        self.assertEqual(catalog.devicejson.validate(doc, cards_schema()), [])
        self.assertTrue(any(d.get("card") for d in doc["devices"]))

    def test_schema_refuses_what_the_installer_refuses(self):
        doc = json.loads((LINUX / "tests" / "fixtures" / "catalog" / "cards-sample.json").read_text(encoding="utf-8"))
        schema = cards_schema()
        bad = json.loads(json.dumps(doc))
        bad["devices"][0]["installable"] = True                 # an unknown field
        self.assertTrue(catalog.devicejson.validate(bad, schema))
        bad = json.loads(json.dumps(doc))
        bad["devices"][0]["level"] = "imported"                  # not one of the installer's levels
        self.assertTrue(catalog.devicejson.validate(bad, schema))
        bad = json.loads(json.dumps(doc))
        fw = next(d for d in bad["devices"] if d["firmware"])["firmware"][0]
        fw["fixes_tar_member"] = "x"                              # the member belongs in source
        self.assertTrue(catalog.devicejson.validate(bad, schema))
        bad = json.loads(json.dumps(doc))
        bad["parts"] = {p["sha256"]: p for p in bad["parts"]}     # parts are a list
        self.assertTrue(catalog.devicejson.validate(bad, schema))
        bad = json.loads(json.dumps(doc))
        del bad["source_date_epoch"]
        self.assertTrue(catalog.devicejson.validate(bad, schema))
        bad = json.loads(json.dumps(doc))
        bad["min_installer"] = "0.1.0 or later"                   # a plain version only
        self.assertTrue(catalog.devicejson.validate(bad, schema))


class UrlsTest(unittest.TestCase):
    def test_urls_by_source(self):
        self.assertEqual(catalog.urls_for({"kind": "linux-firmware", "tag": LF, "path": "a/b.bin"}, COMMIT),
                         lf_url("a/b.bin"))
        self.assertEqual(catalog.urls_for({"kind": "linux-firmware", "tag": LF, "path": "a/b #1,x.bin"}, COMMIT),
                         lf_url("a/b%20%231,x.bin"))
        self.assertEqual(catalog.urls_for({"kind": "rocknix", "path": "projects/x"}, COMMIT),
                         ["https://raw.githubusercontent.com/ROCKNIX/distribution/%s/projects/x" % COMMIT])
        self.assertEqual(catalog.urls_for({"kind": "upstream", "package": "p", "repo": "https://github.com/o/r.git",
                                           "commit": "abc", "path": "f"}, COMMIT),
                         ["https://raw.githubusercontent.com/o/r/abc/f"])
        with self.assertRaises(catalog.CatalogError):
            catalog.urls_for({"kind": "upstream", "package": "p", "repo": None, "commit": None, "path": "f"}, COMMIT)
        with self.assertRaises(catalog.CatalogError):
            catalog.urls_for({"kind": "linux-firmware", "tag": None, "path": "f"}, COMMIT)
        self.assertEqual(catalog.urls_for({"kind": "thimsy-release", "path": "f"}, COMMIT), [])
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.urls_for({"kind": "git", "path": "f"}, COMMIT)
        self.assertIn("source kind git not known", str(cm.exception))

    def test_a_file_comes_from_the_urls_that_work(self):
        data, urls, notes = catalog.fetch_one(["u1", "u2", "u3"], FakeFetcher({"u2": b"x", "u3": b"x"}), "f")
        self.assertEqual((data, urls, notes), (b"x", ["u2", "u3"], ["dropped u1: 404"]))


class LockInputTest(unittest.TestCase):
    def test_lock_refuses_a_release_that_cannot_name_its_files(self):
        for bad in ("", "../1.0", "1.0/2", "1.0 test", "-1.0", 'v"1'):
            with self.subTest(release=bad), self.assertRaises(catalog.CatalogError) as cm:
                catalog.lock(LINUX, bad, LINUX, LINUX, None, compress=None)
            self.assertIn("is not a plain version", str(cm.exception))

    def test_a_failing_zstd_stops_the_lock(self):
        """Python stands in for zstd: it refuses zstd's options."""
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.zstd_cli(sys.executable)(b"x")
        self.assertIn("zstd failed", str(cm.exception))


if __name__ == "__main__":
    unittest.main()
