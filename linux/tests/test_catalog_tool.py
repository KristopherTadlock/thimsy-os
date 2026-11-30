# SPDX-License-Identifier: MIT
"""tools/catalog.py: build, check, lock and export (docs/linux/DEVICE-CATALOG.md 4, 8).

The committed catalog is checked against the tree; the lock and export run on a small
synthetic family ("tst") with a fake fetcher and a small genimage-shaped image, so
nothing is fetched and nothing is built.

    py -3.12 -B -I -m unittest discover -s linux/tests -t linux -p test_catalog_tool.py
"""
from __future__ import annotations

import hashlib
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
                       {"id": d, "model": "Test %s" % d.split("-")[1].capitalize(), "status": "built"})
        fams = json.loads((LINUX / "catalog" / "families.json").read_text(encoding="utf-8"),
                          object_pairs_hook=OrderedDict)
        fams["families"] = OrderedDict([("TST", OrderedDict([
            ("soc", "Test SoC"), ("target_arch", "aarch64"), ("wave", 0), ("board_check_enforced", True),
            ("status", "catalogued"), ("reason", "test"), ("layout", "board/tst/genimage.cfg"), ("info_mib", 32),
            ("info_fixed", False),
            ("card", {"min_bytes": 64 * MIB, "recommended_bytes": 128 * MIB})]))])
        write_json(self.linux / "catalog" / "families.json", fams)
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

    def test_first_pass_arc_d_has_rocknix_list_and_says_why_it_is_not_installable(self):
        d = self.by["anbernic-rg-arc-d"]
        paths = [e["path"] for e in d["firmware"]]
        for p in ("brcm/*", "rt*/*", "aw88166_acf.bin"):
            self.assertIn(p, paths)
        self.assertTrue(all(e["scope"] == "device" for e in d["firmware"]))
        self.assertFalse(d["installable"])
        self.assertTrue(any("unexpanded" in b for b in d["blockers"]))
        self.assertTrue(any("info partition" in b for b in d["blockers"]))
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
        taken for a driver."""
        d = self.by["anbernic-rg-arc-d"]
        brcm = next(e for e in d["firmware"] if e["path"] == "brcm/*")
        self.assertIsNone(brcm["driver"])
        self.assertEqual(brcm["comment"], "mediatek")
        self.assertTrue(all(e["driver"] is None for e in d["firmware"]))

    def test_board_id_files(self):
        text = (LINUX / "board/rk3566/devices/anbernic-rg-arc-d.board-id").read_text(encoding="utf-8")
        self.assertIn("BOARD_ID_ADC_VALUE=183\n", text)
        self.assertIn("BOARD_ID_EMMC=1\n", text)
        self.assertIn("BOARD_ID_ADC_IIO=fe720000.saradc\n", text)
        self.assertIn("BOARD_ID_EMMC=0\n", (LINUX / "board/rk3566/devices/anbernic-rg-arc-s.board-id")
                      .read_text(encoding="utf-8"))

    def test_release_check_refuses_the_arc_d_today(self):
        problems, _w = catalog.check(LINUX, release=True)
        self.assertTrue(any(p.startswith("anbernic-rg-arc-d: imported but not installable") for p in problems))

    def test_rk3566_first_pass_fits_info(self):
        """ROCKNIX's whole RK3566 list (docs/linux/firmware-sizes.md: any.dat, the overlay,
        extra-firmware's aw88166_acf.bin, regulatory.db) fits the 64 MiB info FAT."""
        fam = next(f for f in self.doc["families"] if f["family"] == "rk3566")
        meas = fam["firmware_measured"]
        self.assertEqual((fam["info_mib"], meas["files"], meas["bytes"]), (64, 293, 43853548))
        ok, how = catalog.pack_fits([], 64 * MIB, {}, bound=meas)
        self.assertTrue(ok, how)
        self.assertIn("(2048 bytes each)", how)
        ok, how = catalog.pack_fits([], 32 * MIB, {}, bound=meas)
        self.assertFalse(ok, how)

    def test_every_family_has_its_right_info_size(self):
        """OA-61, firmware-sizes.md: the smallest 32 MiB step that holds the measured list.
        H700 32 MiB, SM8550 192 (its 160.2 MiB list misses 160 by the cluster slack), the rest
        64. No size is fixed yet: no card has shipped."""
        sizes = {f["family"]: f["info_mib"] for f in self.doc["families"]}
        self.assertEqual(sizes, {f: {"h700": 32, "sm8550": 192}.get(f, 64) for f in sizes})
        for f in self.doc["families"]:
            with self.subTest(family=f["family"]):
                self.assertIs(f["info_fixed"], False)
                self.assertEqual(catalog.right_size_mib(None, None, f["firmware_measured"]), f["info_mib"])
                ok, how = catalog.pack_fits([], f["info_mib"] * MIB, {}, bound=f["firmware_measured"])
                self.assertTrue(ok, how)
                if f["info_mib"] > 32:
                    ok, how = catalog.pack_fits([], (f["info_mib"] - 32) * MIB, {}, bound=f["firmware_measured"])
                    self.assertFalse(ok, how)
        rk3588 = next(f for f in self.doc["families"] if f["family"] == "rk3588")["firmware_measured"]
        self.assertEqual(catalog.right_size_mib(None, None, dict(rk3588, bytes=rk3588["bytes"] + 2 * MIB)), 96)

    def test_build_reports_each_familys_right_size(self):
        _files, report = catalog.build(LINUX)
        lines = {l.split(":")[0]: l for l in report}
        self.assertEqual(len([f for f in self.doc["families"] if f["family"] in lines]), 14)
        self.assertIn("sm8550: info_mib 192, right size 192 MiB from the measured list, 29.42 MiB free at that size",
                      lines["sm8550"])
        self.assertTrue(lines["h700"].startswith("h700: info_mib 32, right size 32 MiB"), lines["h700"])
        self.assertNotIn("check refuses", "".join(report))

    def test_check_refuses_a_family_whose_measured_list_does_not_fit(self):
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        next(f for f in doc["families"] if f["family"] == "sm8550")["info_mib"] = 160
        problems, _w = catalog.check(LINUX, doc=doc)
        self.assertTrue(any(p.startswith("sm8550: the measured firmware (133 files, 167933203 bytes) does not "
                                         "fit the 160 MiB info FAT") and p.endswith("the right size is 192 MiB")
                            for p in problems), problems)

    def test_check_refuses_an_info_size_not_in_32_mib_steps(self):
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        next(f for f in doc["families"] if f["family"] == "sm8550")["info_mib"] = 200
        problems, _w = catalog.check(LINUX, doc=doc)
        self.assertIn("sm8550: info_mib 200 is not a multiple of 32 MiB (OA-61)", problems)

    def test_check_refuses_more_than_the_right_size_until_fixed(self):
        """While info_fixed is false the size is the rule's; once true it is kept."""
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        h700 = next(f for f in doc["families"] if f["family"] == "h700")
        h700["info_mib"] = 64
        problems, _w = catalog.check(LINUX, doc=doc)
        self.assertIn("h700: info_mib is 64 MiB, the right size for the measured firmware (15 files, 210118 bytes) "
                      "is 32 MiB; until info_fixed is true the size follows the rule (OA-61)", problems)
        h700["info_fixed"] = True
        self.assertEqual(catalog.check(LINUX, doc=doc)[0], [])

    def test_check_refuses_a_fixed_size_the_list_outgrew(self):
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        rk3588 = next(f for f in doc["families"] if f["family"] == "rk3588")
        rk3588["info_fixed"] = True
        self.assertEqual(catalog.check(LINUX, doc=doc)[0], [])
        rk3588["firmware_measured"]["bytes"] += 2 * MIB          # a newer linux-firmware tag
        problems, _w = catalog.check(LINUX, doc=doc)
        self.assertTrue(any(p.startswith("rk3588: the measured firmware (371 files, 66465479 bytes) does not fit "
                                         "the 64 MiB info FAT") and p.endswith(
                                             "the right size is 96 MiB. The size is fixed: narrow it to per-device "
                                             "lists or move files to packs") for p in problems), problems)
        rk3588["info_fixed"] = False                            # not fixed: the rule moves it to 96
        problems, _w = catalog.check(LINUX, doc=doc)
        self.assertTrue(any(p.startswith("rk3588:") and p.endswith("the right size is 96 MiB") for p in problems),
                        problems)

    def test_check_counts_the_devices_lists_once_every_size_is_known(self):
        """The real list replaces the measured total once the import has expanded it and every
        size is known (check --sizes): here one device's list, the other devices dropped."""
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        doc["devices"] = [d for d in doc["devices"] if d["family"] != "rk3566" or d["id"] == "anbernic-rg-arc-d"]
        d = next(x for x in doc["devices"] if x["id"] == "anbernic-rg-arc-d")
        d["firmware"] = [fw_entry("rtw88/rtw8821c_fw.bin", {"kind": "linux-firmware", "tag": LF,
                                                            "path": "rtw88/rtw8821c_fw.bin"}, declared_by=[])]
        lists = [[e for e in d["firmware"]]]
        self.assertEqual(catalog.family_right_size(None, lists, {"rtw88/rtw8821c_fw.bin": 139472}),
                         (32, "the devices' lists"))
        self.assertEqual(catalog.family_right_size({"files": 293, "bytes": 43853548}, lists, {}),
                         (64, "the measured list"))                # a size not known: the measured total
        problems = catalog.check(LINUX, doc=doc, sizes={"rk3566": {"rtw88/rtw8821c_fw.bin": 139472}})[0]
        self.assertIn("rk3566: info_mib is 64 MiB, the right size for the devices' lists is 32 MiB; until "
                      "info_fixed is true the size follows the rule (OA-61)", problems)


# --- check rules --------------------------------------------------------------------------

class CheckRulesTest(unittest.TestCase):
    def check_with(self, firmware, info_mib=32, board=True, enforced=True) -> List[str]:
        doc = json.loads((LINUX / "catalog" / "catalog.json").read_text(encoding="utf-8"))
        d = next(x for x in doc["devices"] if x["id"] == "anbernic-rg-arc-d")
        d["firmware"] = firmware
        d["blockers"] = []
        d["installable"] = True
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
        """The sizes OA-61's rule gives or tests (docs/linux/firmware-sizes.md 2), by fatpack.rs's
        rule: the cluster doubles when the count would pass 32,768."""
        want = {32: (1024, 32623), 64: (2048, 32695), 96: (4096, 24547), 128: (4096, 32731),
                160: (8192, 20467), 192: (8192, 24561), 256: (8192, 32749)}
        for mib, (cluster, clusters) in want.items():
            with self.subTest(mib=mib):
                g = catalog.fat_geometry(mib * MIB)
                self.assertEqual((g["bits"], g["cluster_bytes"], g["clusters"], g["root_entries"]),
                                 (16, cluster, clusters, 512))

    def test_right_size_steps(self):
        """A measured list just under a step takes it; just over takes the next. The count
        holds README.TXT, firmware.json, and for each total (the list's, the licence bound's) its
        bytes, a cluster a file and 64 for folders."""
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
                self.assertEqual(catalog.right_size_mib(None, None, {"files": 10, "bytes": under}), mib)
                self.assertEqual(catalog.right_size_mib(None, None, {"files": 10, "bytes": under + 1}), mib + 32)
        self.assertIsNone(catalog.right_size_mib(None, None, None))
        with self.assertRaises(catalog.CatalogError) as cm:
            catalog.right_size_mib(None, None, {"files": 10, "bytes": 300 * MIB})
        self.assertIn("narrow it to per-device lists or move files to packs", str(cm.exception))

    def test_right_size_from_a_list(self):
        """A list with every size known is counted file by file; a list with an unknown size
        or an unexpanded pattern falls back to the measured total."""
        meas = {"files": 2, "bytes": 40 * MIB}
        known = [{"path": "a/x.bin", "bytes": 20 * MIB}, {"path": "b/y.bin", "bytes": 1000}]
        self.assertEqual(catalog.right_size_mib(known, None, meas), 32)
        self.assertEqual(catalog.right_size_mib([{"path": "a/x.bin"}], {"a/x.bin": 40 * MIB}, None), 64)
        self.assertEqual(catalog.right_size_mib([{"path": "a/x.bin"}], {}, meas), 64)
        self.assertEqual(catalog.right_size_mib([{"path": "rt*/*", "unexpanded": True}], {}, meas), 64)
        self.assertIsNone(catalog.right_size_mib([{"path": "a/x.bin"}], {}, None))
        self.assertEqual(catalog.right_size_mib([], None, meas), 32)    # nothing on the FAT but README
        free = catalog.info_free_bytes(32, known)
        g = catalog.fat_geometry(32 * MIB)
        self.assertTrue(0 < free < g["clusters"] * g["cluster_bytes"] - 20 * MIB, free)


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
        self.assertTrue((self.s.linux / "board/tst/devices/tst-one.board-id").is_file())

    def test_override_moves_a_file_to_a_pack(self):
        p = self.s.linux / "catalog" / "devices" / "tst-two.json"
        o = json.loads(p.read_text(encoding="utf-8"))
        o["firmware"] = {"scope": {"rtw88/*": "usb-wifi"}, "remove": ["aw88166_acf.bin"]}
        write_json(p, o)
        self.s.build()
        two = next(d for d in self.cat()["devices"] if d["id"] == "tst-two")
        self.assertNotIn("rtw88/rtw8821c_fw.bin", [e["path"] for e in two["firmware"]])
        self.assertNotIn("aw88166_acf.bin", [e["path"] for e in two["firmware"]])
        self.assertEqual(two["packs"][0]["id"], "usb-wifi")
        self.assertEqual(two["packs"][0]["firmware"][0]["scope"], "pack")

    def test_no_device_installable_until_its_family_enforces_the_board_check(self):
        fp = self.s.linux / "catalog" / "families.json"
        fams = json.loads(fp.read_text(encoding="utf-8"), object_pairs_hook=OrderedDict)
        fams["families"]["TST"]["board_check_enforced"] = False
        write_json(fp, fams)
        self.s.build()
        doc = self.cat()
        self.assertIs(doc["families"][0]["board_check_enforced"], False)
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
        write_json(p, {"id": "tst-two", "model": "Test Two", "status": "imported"})
        self.s.build()
        two = next(d for d in self.cat()["devices"] if d["id"] == "tst-two")
        self.assertFalse(two["installable"])
        self.assertIn("level imported: no build of it reported yet", two["blockers"])

    def test_unknown_override_key_stops(self):
        write_json(self.s.linux / "catalog" / "devices" / "tst-two.json", {"id": "tst-two", "colour": "red"})
        with self.assertRaises(catalog.CatalogError):
            catalog.build(self.s.linux)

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
        self.assertTrue(any("not the pinned" in p for p in probs), probs)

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
        field = text.split("<BmapFileChecksum> ")[1].split(" ")[0]
        self.assertEqual(hashlib.sha256(text.replace(field, "0" * 64).encode()).hexdigest(), field)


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


class UrlsTest(unittest.TestCase):
    def test_urls_by_source(self):
        self.assertEqual(catalog.urls_for({"kind": "linux-firmware", "tag": LF, "path": "a/b.bin"}, COMMIT),
                         lf_url("a/b.bin"))
        self.assertEqual(catalog.urls_for({"kind": "rocknix", "path": "projects/x"}, COMMIT),
                         ["https://raw.githubusercontent.com/ROCKNIX/distribution/%s/projects/x" % COMMIT])
        self.assertEqual(catalog.urls_for({"kind": "upstream", "package": "p", "repo": "https://github.com/o/r.git",
                                           "commit": "abc", "path": "f"}, COMMIT),
                         ["https://raw.githubusercontent.com/o/r/abc/f"])
        with self.assertRaises(catalog.CatalogError):
            catalog.urls_for({"kind": "upstream", "package": "p", "repo": None, "commit": None, "path": "f"}, COMMIT)
        with self.assertRaises(catalog.CatalogError):
            catalog.urls_for({"kind": "linux-firmware", "tag": None, "path": "f"}, COMMIT)


if __name__ == "__main__":
    unittest.main()
