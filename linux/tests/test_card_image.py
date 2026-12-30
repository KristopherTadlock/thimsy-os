# SPDX-License-Identifier: MIT
"""linux/tools/card_image.py: info's FAT (OA-2, docs/linux/info-fat.md) and the pinned
genimage.cfg (OA-9).

The FAT reader below is separate from card_image's writer: it follows the FAT
specification's boot sector, FAT, directory and long-name layout, so a field the writer puts
in the wrong place shows here. FwpackFixtureTest holds the writer to the golden fixture,
tests/fixtures/fwpack/, which the installer's fatpack.rs must reproduce too (info-fat.md 10).
Nothing is built or run but Python.

    py -3.12 -I -m unittest discover -s tests -t . -p test_card_image.py   (from linux/)

The fixture's expected files are written by this module, once, when the spec changes on
purpose (never to make a failing test pass):

    py -3.12 -I tests/test_card_image.py --write-fwpack   (from linux/)
"""
from __future__ import annotations

import hashlib
import io
import json
import os
import shutil
import struct
import sys
import tempfile
import time
import unittest
import uuid
from contextlib import redirect_stderr
from typing import Any, Dict, List, Optional, Tuple

HERE = os.path.dirname(os.path.abspath(__file__))
LINUX = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(LINUX, "tools"))

import card_image  # noqa: E402
import gpt_check  # noqa: E402

BOARDS = {fam: os.path.join(LINUX, "board", fam, "genimage.cfg")
          for fam in ("rk3566", "qemu-aarch64-virt")}
RELEASE = "1.2.0"
DEVICE = "anbernic-rg-arc-d"
EPOCH = 1700000000            # 2023-11-14T22:13:20Z
MIB = 1024 * 1024
INFO_LBA = 744 * MIB // 512   # info's offset in sectors, both boards
FWPACK = os.path.join(HERE, "fixtures", "fwpack")
ENGINE = os.path.join(os.path.dirname(LINUX), "installer", "engine", "crates", "thimsy-engine", "src")
# spec.json's sha256 in the installer's copy of the fixture (branch step/linux-cfw), which its
# fatpack test makes byte for byte. spec.json holds the hash of every input and every image.
INSTALLER_SPEC = "776ad62ee74a5b0de42077fd7e607d809b756903bc7070760e9d7fa9def2f793"
HS = card_image.ATTR_HIDDEN | card_image.ATTR_SYSTEM


# --------------------------------------------------------------------------
# An independent FAT12/FAT16 reader


def read_fat(blob: bytes) -> Dict[str, Any]:
    """The boot sector's fields, the volume label, and every folder and file with its
    attributes, short name, time stamps and bytes. Checks the long-name checksums and order,
    each folder's "." and "..", and that no chain loops."""
    (bps, spc, rsvd, nfats, root_ents, tot16, media, fatsz, spt, heads, hidden,
     tot32) = struct.unpack_from("<HBHBHHBHHHII", blob, 11)
    drv, _r, sig, serial, label, fstype = struct.unpack_from("<BBBI11s8s", blob, 36)
    assert blob[510:512] == b"\x55\xaa", "no boot signature"
    total = tot16 or tot32
    root_secs = (root_ents * 32 + bps - 1) // bps
    first_data = rsvd + nfats * fatsz + root_secs
    clusters = (total - first_data) // spc
    fat16 = clusters >= 4085          # the specification's rule, not the label's
    fats = [blob[(rsvd + k * fatsz) * bps:(rsvd + (k + 1) * fatsz) * bps] for k in range(nfats)]
    fat = fats[0]
    cb = spc * bps
    end_mark = 0xFFF8 if fat16 else 0xFF8

    def entry(n: int) -> int:
        if fat16:
            return struct.unpack_from("<H", fat, 2 * n)[0]
        v = struct.unpack_from("<H", fat, n * 3 // 2)[0]
        return v >> 4 if n & 1 else v & 0xFFF

    def chain(first: int) -> List[int]:
        out: List[int] = []
        c = first
        while 2 <= c < end_mark:
            assert c not in out and c < clusters + 2, "bad chain at %d" % c
            out.append(c)
            c = entry(c)
        return out

    def data_of(first: int) -> bytes:
        return b"".join(blob[(first_data + (c - 2) * spc) * bps:(first_data + (c - 1) * spc) * bps]
                        for c in chain(first))

    def checksum(short: bytes) -> int:
        s = 0
        for c in short:
            s = (((s & 1) << 7) + (s >> 1) + c) & 0xFF
        return s

    out: Dict[str, Any] = {"files": {}, "dirs": {}, "shorts": {}, "times": {}, "first": {},
                           "dir_label": None}

    def walk(raw: bytes, prefix: str, self_first: Optional[int], parent_first: int) -> None:
        lfn: List[Tuple[int, int, bytes]] = []
        seen_dots = []
        for off in range(0, len(raw), 32):
            e = raw[off:off + 32]
            if e[0] == 0:
                break
            assert e[0] != 0xE5, "a deleted entry in a volume made whole"
            attr = e[11]
            if attr == 0x0F:
                lfn.append((e[0], e[13], e))
                continue
            short = e[:11]
            if attr & 0x08:
                assert prefix == "", "a volume label below the top folder"
                out["dir_label"] = short.decode("ascii").rstrip()
                assert not lfn
                continue
            wtime, wdate, first, size = struct.unpack_from("<HHHI", e, 22)
            ctime, cdate, adate, high = struct.unpack_from("<HHHH", e, 14)
            assert (ctime, cdate, adate, high) == (wtime, wdate, wdate, 0), short
            assert e[12] == 0 and e[13] == 0, short
            if short in (b".          ", b"..         "):
                assert not lfn and attr == 0x10 and size == 0
                assert first == (self_first if short[1] == 0x20 else parent_first), (prefix, short)
                seen_dots.append(short)
                continue
            if lfn:
                n = len(lfn)
                assert lfn[0][0] == 0x40 | n, "long-name entries out of order"
                units: List[int] = []
                for k, (seq, ck, le) in enumerate(reversed(lfn)):
                    assert seq & 0x1F == k + 1 and ck == checksum(short)
                    assert le[12] == 0 and le[26:28] == b"\0\0"
                    for o in (1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30):
                        units.append(struct.unpack_from("<H", le, o)[0])
                if 0 in units:
                    tail = units[units.index(0) + 1:]
                    assert all(u == 0xFFFF for u in tail), "long-name padding"
                    units = units[:units.index(0)]
                name = struct.pack("<%dH" % len(units), *units).decode("utf-16-le")
                lfn = []
            else:
                base = short[:8].decode("ascii").rstrip()
                ext = short[8:].decode("ascii").rstrip()
                name = base + ("." + ext if ext else "")
            path = prefix + name
            out["shorts"][path] = short
            out["times"][path] = (wdate, wtime)
            out["first"][path] = first
            if attr & 0x10:
                assert size == 0
                out["dirs"][path] = attr
                walk(data_of(first), path + "/", first, self_first or 0)
            else:
                data = data_of(first) if first else b""
                assert len(data) >= size and len(data) - size < max(cb, 1), path
                out["files"][path] = (attr, data[:size])
        if prefix:
            assert seen_dots == [b".          ", b"..         "], (prefix, seen_dots)

    root = blob[(rsvd + nfats * fatsz) * bps:first_data * bps]
    walk(root, "", None, 0)
    used = sum(1 for n in range(2, clusters + 2) if entry(n))
    out.update({"bps": bps, "spc": spc, "reserved": rsvd, "fats": nfats, "root_entries": root_ents,
                "total": total, "total16": tot16, "total32": tot32, "media": media,
                "fat_sectors": fatsz, "spt": spt, "heads": heads, "hidden": hidden,
                "drive": drv, "sig": sig, "serial": serial,
                "label": label.decode("ascii").rstrip(), "fstype": fstype.decode("ascii"),
                "clusters": clusters, "fat16": fat16, "cluster_bytes": cb,
                "fat0": entry(0), "fat1": entry(1), "used": used,
                "fats_equal": len(set(fats)) == 1, "jump": blob[:3], "first_data": first_data})
    return out


def fat_date(epoch: int):
    t = time.gmtime(epoch)
    return (((t.tm_year - 1980) << 9) | (t.tm_mon << 5) | t.tm_mday,
            (t.tm_hour << 11) | (t.tm_min << 5) | (t.tm_sec // 2))


# --------------------------------------------------------------------------


class InfoFatTest(unittest.TestCase):
    """card_image.py info: the volume each board's image carries."""

    def setUp(self) -> None:
        self.tmp = tempfile.mkdtemp(prefix="cardimage")
        self.out = os.path.join(self.tmp, "info.vfat")

    def tearDown(self) -> None:
        shutil.rmtree(self.tmp, ignore_errors=True)

    def make(self, *extra: str, fam: str = "rk3566", device: str = DEVICE) -> int:
        return card_image.main(["info", "--cfg", BOARDS[fam], "--release", RELEASE,
                                "--device", device, "--model", "Anbernic RG ARC-D",
                                "--epoch", str(EPOCH), "-o", self.out] + list(extra))

    def read(self) -> bytes:
        with open(self.out, "rb") as f:
            return f.read()

    def check_readme(self, fat: Dict[str, Any]) -> None:
        attr, readme = fat["files"]["README.TXT"]
        self.assertEqual(attr, card_image.ATTR_ARCHIVE)
        self.assertEqual(fat["shorts"]["README.TXT"], b"README  TXT")
        text = readme.decode("utf-8")
        self.assertTrue(text.startswith("Thimsy OS Linux 1.2.0 for the Anbernic RG ARC-D\r\n"))
        self.assertIn("Device id: anbernic-rg-arc-d", text)
        self.assertIn("THIMSY", text)
        self.assertIn("The firmware folder holds files", text)
        self.assertNotIn("@", text)
        self.assertNotIn("\n", text.replace("\r\n", ""))   # CRLF only, for Notepad
        self.assertEqual(fat["times"]["README.TXT"], fat_date(EPOCH))
        # The hidden, empty firmware folder: no firmware.json in the image (info-fat.md 7).
        self.assertEqual(fat["dirs"], {"firmware": card_image.ATTR_DIR | HS})
        self.assertEqual(sorted(fat["files"]), ["README.TXT"])
        self.assertEqual(fat["shorts"]["firmware"], b"FIRMWA~1   ")

    def test_rk3566_info_is_a_64_mib_fat16(self) -> None:
        """DEVICE-CATALOG.md 6.1: 64 MiB, FAT16 with 2 KiB clusters (32,695 of them)."""
        self.assertEqual(self.make(), 0)
        blob = self.read()
        self.assertEqual(len(blob), 64 * MIB)   # genimage.cfg's info partition
        fat = read_fat(blob)
        self.assertEqual((fat["bps"], fat["spc"], fat["fats"], fat["media"], fat["reserved"]),
                         (512, 4, 2, 0xF8, 1))
        self.assertEqual((fat["total16"], fat["total32"]), (0, 64 * MIB // 512))
        self.assertEqual((fat["fat_sectors"], fat["root_entries"], fat["clusters"]),
                         (128, 512, 32695))
        self.assertTrue(fat["fat16"])
        self.assertEqual(fat["fstype"], "FAT16   ")
        self.assertEqual((fat["spt"], fat["heads"], fat["drive"]), (32, 64, 0x80))
        self.assertEqual((fat["label"], fat["dir_label"]), ("THIMSY-INFO", "THIMSY-INFO"))
        self.assertEqual(fat["sig"], 0x29)
        self.assertEqual(fat["hidden"], INFO_LBA)
        self.assertEqual((fat["fat0"], fat["fat1"]), (0xFFF8, 0xFFFF))
        self.assertTrue(fat["fats_equal"])
        self.assertEqual(fat["jump"], b"\xeb\x3c\x90")
        self.check_readme(fat)
        readme = fat["files"]["README.TXT"][1]
        # README.TXT from cluster 2, then the firmware folder (one cluster), in sorted order.
        n = (len(readme) + 2047) // 2048
        self.assertEqual(fat["first"]["README.TXT"], 2)
        self.assertEqual(fat["first"]["firmware"], 2 + n)
        self.assertEqual(fat["used"], n + 1)

    def test_qemu_info_is_a_1_mib_fat12(self) -> None:
        self.assertEqual(self.make(fam="qemu-aarch64-virt", device="qemu-virt"), 0)
        blob = self.read()
        self.assertEqual(len(blob), MIB)
        fat = read_fat(blob)
        self.assertFalse(fat["fat16"])
        self.assertEqual(fat["fstype"], "FAT12   ")
        self.assertEqual((fat["spc"], fat["fat_sectors"], fat["clusters"]), (1, 6, 2003))
        self.assertEqual((fat["total16"], fat["total32"]), (2048, 0))
        self.assertEqual((fat["fat0"], fat["fat1"]), (0xFF8, 0xFFF))
        self.assertTrue(fat["fats_equal"])
        self.assertEqual(fat["label"], "THIMSY-INFO")
        self.assertIn("Device id: qemu-virt", fat["files"]["README.TXT"][1].decode())
        self.assertEqual(fat["dirs"], {"firmware": card_image.ATTR_DIR | HS})

    def test_serial_is_name_based_and_nonzero(self) -> None:
        self.assertEqual(self.make(), 0)
        serial = read_fat(self.read())["serial"]
        g = uuid.UUID(gpt_check.pinned_guid(RELEASE, DEVICE, "fat:info"))
        self.assertEqual(serial, struct.unpack("<I", g.bytes[:4])[0])
        self.assertNotEqual(serial, 0)
        self.assertEqual(card_image.volume_serial(RELEASE, DEVICE), serial)
        self.assertNotEqual(card_image.volume_serial(RELEASE, "anbernic-rg-arc-s"), serial)

    def test_same_arguments_same_bytes(self) -> None:
        self.assertEqual(self.make(), 0)
        first = self.read()
        self.assertEqual(self.make(), 0)
        self.assertEqual(self.read(), first)
        self.assertEqual(self.make(device="anbernic-rg-arc-s"), 0)
        self.assertNotEqual(self.read(), first)

    def test_gpt_check_sees_fat(self) -> None:
        self.assertEqual(self.make(), 0)
        self.assertEqual(gpt_check.sniff_filesystem(self.read()[:4096]), "vfat")

    def test_epoch_clamped_to_fat(self) -> None:
        self.assertEqual(card_image.fat_datetime(0), (1 << 5 | 1, 0))   # 1980-01-01 00:00
        date, _ = card_image.fat_datetime(2 ** 40)
        self.assertEqual(date >> 9, 2107 - 1980)
        d, t = card_image.fat_datetime(1764374400 + 3 * 3600 + 25 * 60 + 7)
        self.assertEqual(d, ((2025 - 1980) << 9) | (11 << 5) | 29)
        self.assertEqual(t, (3 << 11) | (25 << 5) | 3)

    def test_refusals(self) -> None:
        big = os.path.join(self.tmp, "big.txt")
        with open(big, "w", encoding="utf-8") as f:
            f.write("x" * MIB)
        odd = os.path.join(self.tmp, "odd.txt")
        with open(odd, "w", encoding="utf-8") as f:
            f.write("@SERIAL@\n")
        for readme, needle in ((big, "the info partition is full"),
                               (odd, "unknown placeholder")):
            with self.subTest(readme=readme):
                err = io.StringIO()
                with redirect_stderr(err):
                    self.assertEqual(self.make("--readme", readme, fam="qemu-aarch64-virt"), 1)
                self.assertIn(needle, err.getvalue())
        with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as cm:
            self.make(device="Bad Id")
        self.assertEqual(cm.exception.code, 2)

    def test_readme_template(self) -> None:
        with open(card_image.DEFAULT_README, encoding="utf-8") as f:
            text = f.read()
        for key in ("@MODEL@", "@VERSION@", "@DEVICE@"):
            self.assertIn(key, text)
        text.encode("ascii")   # plain ASCII: every PC and phone shows it the same
        for line in text.splitlines():
            self.assertLessEqual(len(line), 76, line)
        # DEVICE-CATALOG.md 6.1's paragraph on the firmware folder.
        self.assertIn("The firmware folder holds files that make Wi-Fi, Bluetooth and other\n"
                      "parts of the device work. Do not change or delete it.", text)


class FatSpecTest(unittest.TestCase):
    """The rules of docs/linux/info-fat.md, one at a time (the installer's fatpack.rs tests
    the same ones)."""

    SPEC = dict(hidden_sectors=INFO_LBA, serial=0x12345678, epoch=1764374400,
                label="THIMSY-INFO")

    def make(self, size: int, files, dirs=()) -> bytes:
        return card_image.make_fat(size, files=files, dirs=dirs, **self.SPEC)

    def test_geometry_per_size(self) -> None:
        """info-fat.md 2's table; fatpack.rs's tests pin the same numbers (32, 64, 96, 192
        and 256 MiB)."""
        want = {1: (False, 1, 6, 2003), 32: (True, 2, 128, 32623), 64: (True, 4, 128, 32695),
                96: (True, 8, 96, 24547), 192: (True, 16, 96, 24561),
                256: (True, 16, 128, 32749)}
        for mib, (fat16, spc, fat_sectors, clusters) in want.items():
            with self.subTest(mib=mib):
                g = card_image.fat_geometry(mib * MIB)
                self.assertEqual((g.fat16, g.sectors_per_cluster, g.fat_sectors, g.clusters),
                                 (fat16, spc, fat_sectors, clusters))
        for mib in (1, 16, 32, 64, 96, 128, 160, 192, 224, 256):
            with self.subTest(mib=mib):
                g = card_image.fat_geometry(mib * MIB)
                self.assertEqual(g.fat16, mib >= 16)
                self.assertEqual(g.root_sectors, 32)
                self.assertEqual(g.total_sectors, mib * MIB // 512)
                self.assertEqual((g.total_sectors - g.data_offset // 512) // g.sectors_per_cluster,
                                 g.clusters)
                low, high = (4101, 32768) if g.fat16 else (16, 4068)
                self.assertTrue(low <= g.clusters <= high)
                # the smallest cluster: half of it would give too many clusters
                if g.sectors_per_cluster > 1:
                    self.assertGreater((g.total_sectors - g.data_offset // 512)
                                       // (g.sectors_per_cluster // 2), high - 2 * 256)
                entry = 2 if g.fat16 else 1.5
                self.assertGreaterEqual(g.fat_sectors * 512, (g.clusters + 2) * entry)
                self.assertLess((g.fat_sectors - 1) * 512, (g.clusters + 2) * entry)
        for bad in (MIB + 1, 63 * 512, 2 ** 32 * 512):
            with self.assertRaises(card_image.Refused):
                card_image.fat_geometry(bad)

    def test_short_names(self) -> None:
        self.assertEqual(card_image.exact_short("README.TXT"), b"README  TXT")
        self.assertEqual(card_image.exact_short("WHENCE"), b"WHENCE     ")
        self.assertEqual(card_image.exact_short("A~1.B"), b"A~1     B  ")
        for name in ("readme.txt", "README.TEXT", "LONGERNAME.TXT", "A.B.C", ".X", "A.", "A B",
                     "É.TXT", "A+B"):
            self.assertIsNone(card_image.exact_short(name), name)
        used: set = set()
        self.assertEqual(card_image.generated_short("rtl8821cs_fw.bin", used), b"RTL882~1BIN")
        self.assertEqual(card_image.generated_short("rtl8821cs_config.bin", used), b"RTL882~2BIN")
        self.assertEqual(card_image.generated_short("firmware", used), b"FIRMWA~1   ")
        self.assertEqual(card_image.generated_short("firmware.json", used), b"FIRMWA~1JSO")
        self.assertEqual(card_image.generated_short(".hidden", used), b"HIDDEN~1   ")
        self.assertEqual(card_image.generated_short("a+b c.tar.gz", used), b"A_BCTA~1GZ ")
        self.assertEqual(card_image.generated_short("Notice ü.txt", used), b"NOTICE~1TXT")
        self.assertEqual(card_image.generated_short("ü.txt", used), b"_~1     TXT")
        self.assertEqual(card_image.generated_short("...", used), b"_~1        ")
        used = {b"AB~1       "}
        self.assertEqual(card_image.generated_short("ab", used), b"AB~2       ")
        used = {b"ABCDEF~%d   " % n for n in range(1, 10)}
        self.assertEqual(card_image.generated_short("abcdefgh", used), b"ABCDE~10   ")

    def test_an_exact_name_is_kept_and_skipped(self) -> None:
        """fatpack.rs's short_names_follow_the_rule: the exact name is taken, so the long
        names get ~2 and ~3, in sorted order."""
        a = b"a"
        img = self.make(MIB, [card_image.FatFile("firmware/rtl8821cs_fw.bin", a),
                              card_image.FatFile("firmware/rtl8821cs_config.bin", a),
                              card_image.FatFile("firmware/RTL882~1.BIN", a)])
        fat = read_fat(img)
        self.assertEqual(len(fat["files"]), 3)
        self.assertEqual(fat["shorts"]["firmware/RTL882~1.BIN"], b"RTL882~1BIN")
        self.assertEqual(fat["shorts"]["firmware/rtl8821cs_config.bin"], b"RTL882~2BIN")
        self.assertEqual(fat["shorts"]["firmware/rtl8821cs_fw.bin"], b"RTL882~3BIN")

    def test_long_names_read_back(self) -> None:
        names = ["regulatory.db",                                    # 13 units: no terminator
                 "brcm/brcmfmac43455-sdio.AW-CM256SM, rev 2.txt",    # 4 pieces
                 "LICENCES/Notice ü.txt", "LICENCES/WHENCE", "x" * 255]
        files = [card_image.FatFile(n, n.encode("utf-8")) for n in names]
        fat = read_fat(self.make(MIB, files))
        for n in names:
            self.assertEqual(fat["files"][n], (card_image.ATTR_ARCHIVE, n.encode("utf-8")))
        self.assertEqual(fat["shorts"]["LICENCES/WHENCE"], b"WHENCE     ")
        raw = card_image.long_entries("regulatory.db", 0x5A)
        self.assertEqual(len(raw), 1)
        self.assertEqual(raw[0][0], 0x41)
        self.assertEqual(len(card_image.long_entries("a" * 14, 0)), 2)

    def test_sorted_by_utf8_bytes_and_clusters_in_pre_order(self) -> None:
        files = [card_image.FatFile(p, b"x" * 600) for p in
                 ("b/z.bin", "B.TXT", "a.bin", "b/A.BIN", "é.bin", "Z.BIN")]
        img = self.make(MIB, files, [card_image.FatDir("c")])
        fat = read_fat(img)
        # The top folder's order: B.TXT, Z.BIN, a.bin, b, c, é.bin (0x42, 0x5A, 0x61 ...).
        order = sorted(fat["first"], key=lambda p: fat["first"][p])
        self.assertEqual(order, ["B.TXT", "Z.BIN", "a.bin", "b", "b/A.BIN", "b/z.bin", "c",
                                 "é.bin"])
        self.assertEqual(fat["first"]["B.TXT"], 2)
        self.assertEqual(fat["first"]["Z.BIN"], 4)    # two 512-byte clusters each
        self.assertEqual(fat["first"]["b"], 8)
        self.assertEqual(fat["first"]["b/A.BIN"], 9)

    def test_an_empty_folder_and_an_empty_file(self) -> None:
        img = self.make(MIB, [card_image.FatFile("EMPTY.TXT", b"")],
                        [card_image.FatDir("firmware", card_image.ATTR_HIDDEN)])
        fat = read_fat(img)
        self.assertEqual(fat["files"]["EMPTY.TXT"], (card_image.ATTR_ARCHIVE, b""))
        self.assertEqual(fat["first"]["EMPTY.TXT"], 0)
        self.assertEqual(fat["dirs"]["firmware"], card_image.ATTR_DIR | card_image.ATTR_HIDDEN)
        self.assertEqual(fat["first"]["firmware"], 2)
        self.assertEqual(fat["used"], 1)

    def test_full_volume_and_clashes_refused(self) -> None:
        big = card_image.FatFile("BIG.BIN", b"\1" * (MIB + 1))
        with self.assertRaisesRegex(card_image.Refused, "full"):
            self.make(MIB, [big])
        with self.assertRaisesRegex(card_image.Refused, "full"):
            card_image.fat_plan(MIB, [card_image.FatFile("BIG.BIN", size=MIB + 1)])
        many = [card_image.FatFile("f%03d.bin" % i, b"") for i in range(300)]
        with self.assertRaisesRegex(card_image.Refused, "too many names in the top folder"):
            self.make(MIB, many)
        a = b"a"
        for files in ([card_image.FatFile("a/x.bin", a), card_image.FatFile("A/X.BIN", a)],
                      [card_image.FatFile("a", a), card_image.FatFile("a/x", a)],
                      [card_image.FatFile("a/x", a), card_image.FatFile("a", a)]):
            with self.assertRaisesRegex(card_image.Refused, "clashes"):
                self.make(MIB, files)
        for bad in ("../x", "a//b", "a/b:c", "x.", "x ", "a\\b", "/x", "a\tb"):
            with self.assertRaises(card_image.Refused, msg=bad):
                self.make(MIB, [card_image.FatFile(bad, a)])
        with self.assertRaises(card_image.Refused):
            card_image.make_fat(MIB, files=[], hidden_sectors=0, serial=1, epoch=0,
                                label="bad label")
        with self.assertRaises(card_image.Refused):
            self.make(MIB, [card_image.FatFile("X", b"ab", size=3)])
        used, clusters = card_image.fat_plan(MIB, [card_image.FatFile("A.BIN", size=1500)])
        self.assertEqual((used, clusters), (3, 2003))

    def test_firmware_json_format_1(self) -> None:
        """info-fat.md 8: one line, keys sorted, no spaces, UTF-8; files by path, once."""
        files = [{"path": "z.bin", "bytes": 1, "sha256": "b" * 64, "source": "Thimsy"},
                 {"path": "a/ü.bin", "bytes": 2, "sha256": "a" * 64,
                  "source": "linux-firmware 20261124"},
                 {"path": "z.bin", "bytes": 9, "sha256": "c" * 64, "source": "x"}]
        got = card_image.firmware_json(device="anbernic-rg-arc-d", release="0.1.0",
                                       manifest_version=2, written_by="thimsy-installer 0.1.0",
                                       packs=["usb-adapters"], files=files)
        want = ('{"device":"anbernic-rg-arc-d","files":[{"bytes":2,"path":"a/ü.bin",'
                '"sha256":"%s","source":"linux-firmware 20261124"},{"bytes":1,"path":"z.bin",'
                '"sha256":"%s","source":"Thimsy"}],"format":1,"manifest_version":2,'
                '"packs":["usb-adapters"],"release":"0.1.0",'
                '"written_by":"thimsy-installer 0.1.0"}' % ("a" * 64, "b" * 64))
        self.assertEqual(got, want.encode("utf-8"))
        self.assertNotIn(b"\n", got)


# --------------------------------------------------------------------------
# The golden fixture (info-fat.md 10)


def fwpack_spec() -> Dict[str, Any]:
    with open(os.path.join(FWPACK, "spec.json"), encoding="utf-8") as f:
        return json.load(f)


def fwpack_inputs(spec: Dict[str, Any]) -> Tuple[bytes, List[Tuple[str, bytes]], List[dict]]:
    """(README.TXT, [(firmware path, bytes)], firmware.json's file list) from the spec: each
    file from files/, a link_to entry as a copy of its target's bytes."""
    with open(os.path.join(FWPACK, spec["readme_template"]), encoding="utf-8") as f:
        readme = card_image.readme_text(f.read(), model=spec["model"], release=spec["release"],
                                        device=spec["device"])
    data: Dict[str, bytes] = {}
    for e in spec["firmware"]:
        if "file" in e:
            with open(os.path.join(FWPACK, e["file"]), "rb") as f:
                data[e["path"]] = f.read()
    for e in spec["firmware"]:
        if "link_to" in e:
            data[e["path"]] = data[e["link_to"]]
    listed = [{"path": e["path"], "bytes": e["bytes"], "sha256": e["sha256"],
               "source": e["source"]} for e in spec["firmware"]]
    firmware = [(e["path"], data[e["path"]]) for e in spec["firmware"]]
    return readme, firmware, listed


def fwpack_image(spec: Dict[str, Any], case: Dict[str, Any]) -> bytes:
    readme, firmware, _ = fwpack_inputs(spec)
    manifest = None
    if case["firmware"]:
        with open(os.path.join(FWPACK, "expected", "firmware.json"), "rb") as f:
            manifest = f.read()
    return card_image.make_info_fat(case["bytes"], hidden_sectors=case["hidden_sectors"],
                                    serial=spec["serial"], epoch=spec["epoch"], readme=readme,
                                    firmware=firmware if case["firmware"] else None,
                                    manifest=manifest, label=spec["label"])


def tree_hashes(top: str) -> Dict[str, str]:
    """Every file under top: its path from there and its sha256."""
    out: Dict[str, str] = {}
    for folder, _dirs, names in os.walk(top):
        for name in names:
            path = os.path.join(folder, name)
            with open(path, "rb") as f:
                out[os.path.relpath(path, top).replace(os.sep, "/")] = hashlib.sha256(
                    f.read()).hexdigest()
    return out


def hex_dump(blob: bytes, lba: int) -> str:
    sec = blob[lba * 512:(lba + 1) * 512]
    lines = ["sector %d" % lba]
    for off in range(0, 512, 16):
        lines.append(sec[off:off + 16].hex())
    return "\n".join(lines) + "\n"


def read_dumps(path: str) -> Dict[int, bytes]:
    out: Dict[int, bytes] = {}
    lba = None
    with open(path, encoding="ascii") as f:
        for line in f:
            line = line.strip()
            if line.startswith("sector "):
                lba = int(line.split()[1])
                out[lba] = b""
            elif line:
                assert lba is not None
                out[lba] += bytes.fromhex(line)
    return out


def dump_lbas(blob: bytes) -> Dict[str, int]:
    """The sectors a case's dump holds: the boot sector, each FAT's first, the top folder's
    first, and the first of firmware/, of firmware.json and of firmware/rtl_bt/ when the
    volume has them."""
    fat = read_fat(blob)
    first = fat["first"]

    def lba(c: int) -> int:
        return fat["first_data"] + (c - 2) * fat["spc"]

    out = {"boot": 0, "fat1": 1, "fat2": 1 + fat["fat_sectors"],
           "root": 1 + 2 * fat["fat_sectors"]}
    for name, path in (("firmware", "firmware"), ("firmware.json", "firmware.json"),
                       ("rtl_bt", "firmware/rtl_bt")):
        if first.get(path):
            out[name] = lba(first[path])
    return out


def write_fwpack() -> None:
    """Writes the expected files from the spec and files/ (the spec's cases, sizes and
    hashes). Run only when the spec changes on purpose; the installer copies the result."""
    spec = fwpack_spec()
    for e in spec["firmware"]:
        if "file" in e:
            with open(os.path.join(FWPACK, e["file"]), "rb") as f:
                blob = f.read()
            e["bytes"], e["sha256"] = len(blob), hashlib.sha256(blob).hexdigest()
    for e in spec["firmware"]:
        if "link_to" in e:
            t = next(x for x in spec["firmware"] if x["path"] == e["link_to"])
            e["bytes"], e["sha256"] = t["bytes"], t["sha256"]
    _, _, listed = fwpack_inputs(spec)
    manifest = card_image.firmware_json(device=spec["device"], release=spec["release"],
                                        manifest_version=spec["manifest_version"],
                                        written_by=spec["written_by"], packs=spec["packs"],
                                        files=listed)
    os.makedirs(os.path.join(FWPACK, "expected"), exist_ok=True)
    with open(os.path.join(FWPACK, "expected", "firmware.json"), "wb") as f:
        f.write(manifest)
    spec["firmware_json_sha256"] = hashlib.sha256(manifest).hexdigest()
    for case in spec["cases"]:
        blob = fwpack_image(spec, case)
        case["sha256"] = hashlib.sha256(blob).hexdigest()
        case["sectors"] = dump_lbas(blob)
        with open(os.path.join(FWPACK, "expected", case["name"] + ".sectors"), "w",
                  encoding="ascii", newline="\n") as f:
            f.write("".join(hex_dump(blob, lba) for lba in sorted(set(case["sectors"].values()))))
    with open(os.path.join(FWPACK, "spec.json"), "w", encoding="utf-8", newline="\n") as f:
        f.write(json.dumps(spec, indent=2, ensure_ascii=False) + "\n")


class FwpackFixtureTest(unittest.TestCase):
    """card_image.py reproduces tests/fixtures/fwpack/ byte for byte: each case's sha256,
    its sector dumps, and expected/firmware.json; the installer's fatpack test must too."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.spec = fwpack_spec()

    def test_inputs_are_the_spec_s(self) -> None:
        spec = self.spec
        self.assertEqual(spec["format"], 1)
        self.assertEqual(spec["serial"], card_image.volume_serial(spec["release"], spec["device"]))
        self.assertEqual(spec["label"], card_image.INFO_LABEL)
        readme, firmware, listed = fwpack_inputs(spec)
        for (path, data), e in zip(firmware, spec["firmware"]):
            self.assertEqual((len(data), hashlib.sha256(data).hexdigest()),
                             (e["bytes"], e["sha256"]), path)
        self.assertTrue(any("link_to" in e for e in spec["firmware"]))
        with open(os.path.join(FWPACK, "expected", "firmware.json"), "rb") as f:
            manifest = f.read()
        self.assertEqual(hashlib.sha256(manifest).hexdigest(), spec["firmware_json_sha256"])
        self.assertEqual(manifest, card_image.firmware_json(
            device=spec["device"], release=spec["release"],
            manifest_version=spec["manifest_version"], written_by=spec["written_by"],
            packs=spec["packs"], files=listed))
        self.assertTrue(readme.startswith(b"Thimsy OS Linux %s for the %s\r\n"
                                          % (spec["release"].encode(), spec["model"].encode())))

    def test_the_installer_holds_the_same_fixture(self) -> None:
        """This module writes the expected files from the writer it tests; what checks them is
        the installer's own writer, against its copy. So the two copies are one fixture: the
        files compared where the installer's writer is in this tree, else spec.json's hash."""
        with open(os.path.join(FWPACK, "spec.json"), "rb") as f:
            digest = hashlib.sha256(f.read()).hexdigest()
        self.assertEqual(digest, INSTALLER_SPEC, "the fixture changed: the installer's copy and "
                         "INSTALLER_SPEC change with it (docs/linux/info-fat.md 10)")
        if not os.path.exists(os.path.join(ENGINE, "fatpack.rs")):
            return
        self.assertEqual(tree_hashes(os.path.join(ENGINE, "tests", "data", "fwpack")),
                         tree_hashes(FWPACK))

    def test_each_case_byte_for_byte(self) -> None:
        sizes = set()
        for case in self.spec["cases"]:
            with self.subTest(case=case["name"]):
                blob = fwpack_image(self.spec, case)
                self.assertEqual(len(blob), case["bytes"])
                self.assertEqual(hashlib.sha256(blob).hexdigest(), case["sha256"])
                dumps = read_dumps(os.path.join(FWPACK, "expected", case["name"] + ".sectors"))
                self.assertEqual(sorted(dumps), sorted(set(case["sectors"].values())))
                for lba, want in dumps.items():
                    self.assertEqual(blob[lba * 512:(lba + 1) * 512], want, "sector %d" % lba)
                self.assertEqual(dump_lbas(blob), case["sectors"])
                sizes.add((case["bytes"], case["firmware"]))
        # with and without firmware, FAT12 and FAT16, 2 KiB and 4 KiB clusters
        self.assertTrue({(MIB, False), (MIB, True), (64 * MIB, False), (64 * MIB, True),
                         (96 * MIB, True)} <= sizes, sizes)

    def test_each_case_reads_back(self) -> None:
        """The independent reader finds every file, the copies a link_to makes, the hidden
        and system attributes and the time stamps."""
        readme, firmware, _ = fwpack_inputs(self.spec)
        stamp = fat_date(self.spec["epoch"])
        with open(os.path.join(FWPACK, "expected", "firmware.json"), "rb") as f:
            manifest = f.read()
        for case in self.spec["cases"]:
            with self.subTest(case=case["name"]):
                fat = read_fat(fwpack_image(self.spec, case))
                self.assertEqual(fat["label"], "THIMSY-INFO")
                self.assertEqual(fat["files"]["README.TXT"], (card_image.ATTR_ARCHIVE, readme))
                self.assertEqual(fat["dirs"]["firmware"], card_image.ATTR_DIR | HS)
                self.assertEqual(fat["hidden"], case["hidden_sectors"])
                self.assertEqual(set(fat["times"].values()), {stamp})
                want = {"README.TXT"}
                if case["firmware"]:
                    self.assertEqual(fat["files"]["firmware.json"],
                                     (card_image.ATTR_ARCHIVE | HS, manifest))
                    want.add("firmware.json")
                    for path, data in firmware:
                        self.assertEqual(fat["files"]["firmware/" + path],
                                         (card_image.ATTR_ARCHIVE, data), path)
                        want.add("firmware/" + path)
                self.assertEqual(set(fat["files"]), want)


# --------------------------------------------------------------------------


class OneCopyTest(unittest.TestCase):
    """blank and start (linux/docs/update.md; DECISIONS.md CU-ONE-COPY)."""

    def setUp(self) -> None:
        self.tmp = tempfile.mkdtemp(prefix="cardimage")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.pictures = self.path("pictures")
        os.mkdir(self.pictures)
        self.write("pictures/640x480.pack", b"picture")
        self.write("pictures/notes.txt", b"not one")
        self.write("thimsy-start", b"program")

    def path(self, name: str) -> str:
        return os.path.join(self.tmp, name)

    def write(self, name: str, data: bytes) -> str:
        with open(self.path(name), "wb") as f:
            f.write(data)
        return self.path(name)

    def start(self, device: Dict[str, Any], layout: str = "rk3566-1") -> int:
        return card_image.main(["start", "--pictures", self.pictures, "--init", self.path("thimsy-start"), "--device-json",
                                self.write("device.json", json.dumps(device).encode()), "--layout", layout, "-o", self.path("out")])

    def test_blank_writes_the_two_records_and_nothing_else(self) -> None:
        before = bytes(range(256)) * (8 * MIB // 256 + 2)
        card = self.write("card.img", before)
        self.assertEqual(card_image.main(["blank", card]), 0)
        with open(card, "rb") as f:
            after = f.read()
        want = bytearray(before)
        for at in (8 * MIB - 512, 6 * MIB - 512):
            want[at:at + 512] = gpt_check.make_record()
        self.assertTrue(after == bytes(want))

    def test_blank_refuses_a_file_that_is_no_card(self) -> None:
        card = self.write("card.img", bytes(MIB))
        self.assertEqual(card_image.main(["blank", card]), 1)
        self.assertEqual(os.path.getsize(card), MIB)

    def test_start_s_folder(self) -> None:
        self.write("device.json", b"")
        os.mkdir(self.path("out"))
        self.write("out/left-over", b"x")
        self.assertEqual(self.start({"id": "a-device", "family": "rk3566", "panel": {"rotation": 270}}), 0)
        self.assertEqual(sorted(os.listdir(self.path("out"))),
                         ["dev", "games", "init", "pictures", "proc", "start.conf", "sys"])
        self.assertEqual(os.listdir(self.path("out/pictures")), ["640x480.pack"])
        with open(self.path("out/start.conf"), "rb") as f:
            self.assertEqual(f.read(), b"device=a-device\nlayout=rk3566-1\nrotation=270\n")

    def test_start_for_every_rk3566_device(self) -> None:
        folder = os.path.join(LINUX, "board", "rk3566", "devices")
        names = sorted(n for n in os.listdir(folder) if n.endswith(".json"))
        self.assertTrue(names)
        for name in names:
            with self.subTest(name), open(os.path.join(folder, name), encoding="utf-8") as f:
                conf = card_image.start_conf(json.load(f), "rk3566-1")
                self.assertTrue(conf.startswith("device=%s\nlayout=rk3566-1\nrotation=" % name[:-5]), conf)

    def test_start_refuses_what_cannot_be_right(self) -> None:
        good = {"id": "a-device", "family": "rk3566"}
        self.assertEqual(self.start(good), 0)
        self.assertEqual(self.start(good, "qemu-1"), 1)
        self.assertEqual(self.start(dict(good, panel={"rotation": 45})), 1)
        os.unlink(self.path("pictures/640x480.pack"))
        self.assertEqual(self.start(good), 1)


class PinCfgTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.mkdtemp(prefix="cardimage")
        self.out = os.path.join(self.tmp, "genimage.cfg")

    def tearDown(self) -> None:
        shutil.rmtree(self.tmp, ignore_errors=True)

    def board(self, fam: str = "rk3566") -> str:
        with open(BOARDS[fam], encoding="utf-8") as f:
            return f.read()

    def test_every_table_entry_and_the_disk_pinned(self) -> None:
        for fam in BOARDS:
            with self.subTest(family=fam):
                text = card_image.pin_cfg(self.board(fam), RELEASE, DEVICE)
                images, problems = gpt_check.genimage_layout(text)
                self.assertEqual(problems, [])
                im = images[0]
                self.assertEqual(im["hdimage"]["disk-uuid"],
                                 gpt_check.pinned_guid(RELEASE, DEVICE, "disk"))
                for e in im["partitions"]:
                    if e["in_table"]:
                        self.assertEqual(e["uuid"], gpt_check.pinned_guid(
                            RELEASE, DEVICE, "part:" + e["name"]))
                    else:
                        self.assertEqual(e["uuid"], "")   # the raw idbloader has none
                # Only the GUID lines are added.
                added = [ln for ln in text.split("\n") if ln not in self.board(fam).split("\n")]
                self.assertEqual(len(added), 1 + len([e for e in im["partitions"]
                                                      if e["in_table"]]))
                self.assertTrue(all("-uuid = " in ln for ln in added), added)
                with open(self.out, "w", encoding="utf-8") as f:
                    f.write(text)
                rep = gpt_check.check_genimage(self.out, family=fam, release=RELEASE,
                                               device=DEVICE)
                self.assertEqual(rep.errors, [])

    def bundle_conf(self, **change: str) -> str:
        path = os.path.join(self.tmp, "bundle.conf")
        conf = {"bundle.start": str(1000 * 2048), "bundle.size": str(5 * MIB), "bundle.copy": str(100 * MIB),
                "bundle.id": "0a" * 32}
        with open(path, "w", encoding="utf-8") as f:
            f.write("".join("%s=%s\n" % kv for kv in dict(conf, **change).items()))
        return path

    def test_a_cfg_with_a_bundle(self) -> None:
        """linux/docs/programs.md 2: the guard where games will be and the bundle, raw, and the image's end."""
        for fam, games in (("rk3566", 810), ("qemu-aarch64-virt", 747)):
            with self.subTest(family=fam):
                rc = card_image.main(["cfg", BOARDS[fam], "--family", fam, "--release", RELEASE, "--device", DEVICE,
                                      "--bundle", self.bundle_conf(), "-o", self.out])
                self.assertEqual(rc, 0)
                with open(self.out, encoding="utf-8") as f:
                    text = f.read()
                images, problems = gpt_check.genimage_layout(text)
                self.assertEqual(problems, [])
                self.assertEqual(images[0]["size"], 1006 * MIB)
                raw = {p["name"]: (p["offset"], p["size"], p["image"]) for p in images[0]["partitions"]
                       if not p["in_table"] and p["name"] in ("guard", "bundle")}
                self.assertEqual(raw, {"guard": (games * MIB, 65536, "guard.img"),
                                       "bundle": (1000 * MIB, 5 * MIB, "bundle.img")})
                # The rest is the cfg without one, but for the image's size.
                plain = card_image.pin_cfg(self.board(fam), RELEASE, DEVICE).split("\n")
                self.assertEqual([a for a, b in zip(plain, text.split("\n")) if a != b][0].split("=")[0].strip(), "size")
                self.assertFalse(gpt_check.check_genimage(self.out, family=fam, release=RELEASE, device=DEVICE).ok)

    def test_a_bundle_that_does_not_fit(self) -> None:
        for change in ({"bundle.start": str(812 * 2048)}, {"bundle.copy": str(191 * MIB)}, {"bundle.id": "x"}):
            with self.subTest(change=change), redirect_stderr(io.StringIO()):
                self.assertNotEqual(0, card_image.main(
                    ["cfg", BOARDS["rk3566"], "--family", "rk3566", "--release", RELEASE, "--device", DEVICE,
                     "--bundle", self.bundle_conf(**change), "-o", self.out]))
                self.assertFalse(os.path.exists(self.out))

    def test_cli_writes_a_checked_cfg(self) -> None:
        rc = card_image.main(["cfg", BOARDS["rk3566"], "--family", "rk3566", "--release",
                              RELEASE, "--device", DEVICE, "-o", self.out])
        self.assertEqual(rc, 0)
        rep = gpt_check.check_genimage(self.out, family="rk3566", release=RELEASE,
                                       device=DEVICE)
        self.assertEqual(rep.errors, [])
        other = gpt_check.check_genimage(self.out, family="rk3566", release="1.2.1",
                                         device=DEVICE)
        self.assertFalse(other.ok)
        self.assertTrue(any("(OA-9)" in e for e in other.errors), other.errors)
        board = gpt_check.check_genimage(self.out, family="rk3566")
        self.assertTrue(any("set by hand" in e for e in board.errors), board.errors)
        self.assertFalse(os.path.exists(self.out + ".tmp"))

    def test_same_arguments_same_text(self) -> None:
        a = card_image.pin_cfg(self.board(), RELEASE, DEVICE)
        self.assertEqual(a, card_image.pin_cfg(self.board(), RELEASE, DEVICE))
        self.assertNotEqual(a, card_image.pin_cfg(self.board(), "1.2.1", DEVICE))
        self.assertNotEqual(a, card_image.pin_cfg(self.board(), RELEASE, "anbernic-rg-arc-s"))

    def test_refuses_a_guid_already_set(self) -> None:
        g = "6C1B8C68-6E51-4F6B-8B4F-0C3D2A1E9F00"
        for old, new in (('partition-table-type = "gpt"',
                          'partition-table-type = "gpt"\n\t\tdisk-uuid = "%s"' % g),
                         ('image = "data.ext4"',
                          'image = "data.ext4"\n\t\tpartition-uuid = "%s"' % g)):
            with self.subTest(new=new):
                with self.assertRaises(card_image.Refused):
                    card_image.pin_cfg(self.board().replace(old, new, 1), RELEASE, DEVICE)
        path = os.path.join(self.tmp, "hand.cfg")
        with open(path, "w", encoding="utf-8") as f:
            f.write(self.board().replace('partition-table-type = "gpt"',
                                         'partition-table-type = "gpt"\n\t\tdisk-uuid = "%s"'
                                         % g, 1))
        err = io.StringIO()
        with redirect_stderr(err):
            rc = card_image.main(["cfg", path, "--family", "rk3566", "--release", RELEASE,
                                  "--device", DEVICE, "-o", self.out])
        self.assertEqual(rc, 1)
        self.assertIn("by hand", err.getvalue())
        self.assertFalse(os.path.exists(self.out))

    def test_refuses_a_bad_release(self) -> None:
        for bad in ("1.0 beta", "1:0", ""):
            with self.subTest(release=bad):
                with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as cm:
                    card_image.main(["cfg", BOARDS["rk3566"], "--family", "rk3566",
                                     "--release", bad, "--device", DEVICE, "-o", self.out])
                self.assertEqual(cm.exception.code, 2)


if __name__ == "__main__":
    if sys.argv[1:] == ["--write-fwpack"]:
        write_fwpack()
    else:
        unittest.main()
