"""Each board's genimage.cfg and genimage-test1g.cfg (CU-ONE-COPY), read statically against E.6 (D.4 test_layout).

Names, type GUIDs, order, explicit 1 MiB-aligned offsets and sizes, the
regions tiled from LBA 16384 with their spares, the raw idbloader ending
before the first partition, and one entry of a type vold mounts: info, a
FAT (OA-2; the games entry is made at first boot, I39) of the board's
card.conf CARD_INFO_MIB (DEVICE-CATALOG.md 6.1: 64 MiB on RK3566, the
catalog's info_mib; 1 MiB on QEMU). No GPT GUID is set in a board's file:
30-genimage.sh pins them per release and device (OA-9, tools/card_image.py
cfg).
"""
from __future__ import annotations

import os
import re
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
LINUX_DIR = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(LINUX_DIR, "tools"))

import gpt_check  # noqa: E402
import json  # noqa: E402
from pathlib import Path  # noqa: E402

LINUX = Path(LINUX_DIR)

MIB = 1024 * 1024
BOARDS = {
    "rk3566": os.path.join(LINUX_DIR, "board", "rk3566", "genimage.cfg"),
    "qemu-aarch64-virt": os.path.join(LINUX_DIR, "board", "qemu-aarch64-virt", "genimage.cfg"),
}
# The layouts for test cards whose system still has the programs in it: the same with a root of 1 GiB.
TEST1G = {fam: path.replace("genimage.cfg", "genimage-test1g.cfg") for fam, path in BOARDS.items()}
# E.6's table: name, type GUID, offset, size; info's size is the board's.
E6 = [
    ("uboot", "8DA63339-0007-60C0-C436-083AC8230908", 8 * MIB, 8 * MIB),
    ("boot", "8DA63339-0007-60C0-C436-083AC8230908", 24 * MIB, 40 * MIB),
    ("root", "B921B045-1DF0-41C3-AF44-4C6F280D3FAE", 104 * MIB, 512 * MIB),
    ("data", "933AC7E1-2EB4-4F13-B844-0E14E2AEF915", 616 * MIB, 128 * MIB),
]
INFO_TYPE = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"
INFO_OFFSET = 744 * MIB
# DEVICE-CATALOG.md 6.1: info's size per board, and where games starts behind it.
INFO_MIB = {"rk3566": 64, "qemu-aarch64-virt": 1}
GAMES_MIB = {"rk3566": 810, "qemu-aarch64-virt": 747}
IMAGE_MIB = {"rk3566": 809, "qemu-aarch64-virt": 746}
# The catalog's name of each board's family (catalog/families.json).
CATALOG_FAMILY = {"rk3566": "RK3566"}
VOLD_TYPES = {"EBD0A0A2-B9E5-4433-87C0-68B6B72699C7", "0FC63DAF-8483-4772-8E79-3D69D8477DE4"}
SOME_GUID = "6C1B8C68-6E51-4F6B-8B4F-0C3D2A1E9F00"


def card_info_mib(family):
    """CARD_INFO_MIB from board/<family>/card.conf."""
    text = (LINUX / "board" / family / "card.conf").read_text(encoding="utf-8")
    m = re.findall(r"^CARD_INFO_MIB=(\d+)$", text, re.M)
    assert len(m) == 1, "%s/card.conf: CARD_INFO_MIB %r" % (family, m)
    return int(m[0])


def load(family):
    with open(BOARDS[family], encoding="utf-8") as f:
        text = f.read()
    images, problems = gpt_check.genimage_layout(text)
    return text, images, problems


class LayoutTest(unittest.TestCase):
    def test_boards_exist(self):
        for fam, path in BOARDS.items():
            self.assertTrue(os.path.isfile(path), path)
            self.assertIn(fam, gpt_check.FAMILIES)

    def test_e6_table(self):
        for fam in BOARDS:
            with self.subTest(family=fam):
                _, images, problems = load(fam)
                self.assertEqual(problems, [])
                self.assertEqual(len(images), 1)
                im = images[0]
                self.assertEqual(im["hdimage"].get("partition-table-type"), "gpt")
                table = [p for p in im["partitions"] if p["in_table"]]
                got = [(p["name"], p["type"], p["offset"], p["size"]) for p in table]
                self.assertEqual(got, E6 + [("info", INFO_TYPE, INFO_OFFSET,
                                             INFO_MIB[fam] * MIB)])

    def test_the_test_layout_is_the_release_with_a_larger_root(self):
        """512 MiB more for root, everything behind it moved by as much, and nothing else."""
        more = 512 * MIB
        for fam in BOARDS:
            with self.subTest(family=fam):
                _, images, _ = load(fam)
                with open(TEST1G[fam], encoding="utf-8") as f:
                    test, problems = gpt_check.genimage_layout(f.read())
                self.assertEqual(problems, [])
                want = []
                for p in images[0]["partitions"]:
                    moved = more if p["name"] in ("data", "info") else 0
                    want.append((p["name"], p["type"], p["image"], p["offset"] + moved,
                                 p["size"] + (more if p["name"] == "root" else 0)))
                self.assertEqual([(p["name"], p["type"], p["image"], p["offset"], p["size"])
                                  for p in test[0]["partitions"]], want)
                self.assertEqual(test[0]["size"], images[0]["size"] + more)
                for layout, path in zip(sorted(n for n, v in gpt_check.CARD_LAYOUTS.items() if v[0] == fam),
                                        (BOARDS[fam], TEST1G[fam])):
                    rep = gpt_check.check_genimage(path, family=fam, info_mib=card_info_mib(fam), card_layout=layout)
                    self.assertEqual(rep.errors, [], layout)

    def test_the_boards_layout_has_its_programs_on_the_games_drive(self):
        """linux/docs/programs.md 3.1: both boards make the "-1" layout; "-test1g" is the way back."""
        for fam, layout in (("rk3566", "rk3566-1"), ("qemu-aarch64-virt", "qemu-1")):
            text = (LINUX / "board" / fam / "card.conf").read_text(encoding="utf-8")
            self.assertEqual(re.findall(r"(?m)^CARD_LAYOUT=(.*)$", text), [layout])
            self.assertEqual(gpt_check.CARD_LAYOUTS[layout], (fam, 512))

    def test_info_size_is_card_conf_and_the_catalog(self):
        """DEVICE-CATALOG.md 6.1: one info size per family, in card.conf (which 28-info.sh and
        40-gpt-check.sh use) and in catalog/families.json's info_mib (OA-63); QEMU keeps
        1 MiB, with no firmware pack."""
        families = json.loads((LINUX / "catalog/families.json").read_text(encoding="utf-8"))
        for fam in BOARDS:
            with self.subTest(family=fam):
                mib = card_info_mib(fam)
                self.assertEqual(mib, INFO_MIB[fam])
                self.assertTrue(gpt_check.info_mib_allowed(mib))
                if fam in CATALOG_FAMILY:
                    entry = families["families"][CATALOG_FAMILY[fam]]
                    self.assertEqual(entry["info_mib"], mib)
                    self.assertEqual(entry["layout"], "board/%s/genimage.cfg" % fam)

    def test_alignment_and_spares(self):
        for fam in BOARDS:
            _, images, _ = load(fam)
            table = [p for p in images[0]["partitions"] if p["in_table"]]
            for p in table:
                self.assertEqual(p["offset"] % MIB, 0, p["name"])
                self.assertEqual(p["size"] % MIB, 0, p["name"])
            self.assertEqual(table[0]["offset"], 16384 * 512)
            for i, (a, b) in enumerate(zip(table, table[1:])):
                spare = 2 if i < 2 else 1   # uboot and boot; one root (CU-ONE-COPY), data and info (OA-2)
                self.assertEqual(b["offset"], a["offset"] + spare * a["size"],
                                 "%s must follow %s" % (b["name"], a["name"]))

    def test_info_is_the_only_vold_type(self):
        """OA-2: the written image has one entry vold mounts, info (entry 5), so Android
        does not offer to set up the card before Linux's first boot; it is never games."""
        for fam in BOARDS:
            with self.subTest(family=fam):
                _, images, _ = load(fam)
                table = [p for p in images[0]["partitions"] if p["in_table"]]
                public = [(i, p["name"]) for i, p in enumerate(table, 1)
                          if p["type"] in VOLD_TYPES]
                self.assertEqual(public, [(gpt_check.INFO_INDEX, "info")])
                self.assertEqual(table[4]["image"], "info.vfat")
                self.assertEqual(table[4]["size"], card_info_mib(fam) * MIB)
                self.assertNotIn("games", [p["name"] for p in images[0]["partitions"]])

    def test_no_guid_set_by_hand(self):
        """OA-9: the GUIDs belong to a release and a device, never to a board's file."""
        for fam in BOARDS:
            with self.subTest(family=fam):
                text, _, _ = load(fam)
                body = "\n".join(ln for ln in text.splitlines()
                                 if not ln.lstrip().startswith("#"))
                self.assertNotIn("disk-uuid", body)
                self.assertNotIn("partition-uuid", body)

    def test_rk3566_idbloader(self):
        _, images, _ = load("rk3566")
        raw = [p for p in images[0]["partitions"] if not p["in_table"]]
        self.assertEqual([p["name"] for p in raw], ["idbloader"])
        idb = raw[0]
        self.assertEqual(idb["offset"], 64 * 512)
        self.assertEqual(idb["image"], "idbloader.img")
        first = min(p["offset"] for p in images[0]["partitions"] if p["in_table"])
        # genimage refuses an idbloader.img larger than its size, so the
        # declared size bounds it: it must end before the first partition.
        self.assertLessEqual(idb["offset"] + idb["size"], first)
        # and it must start after the primary GPT (128 entries end at LBA 33).
        self.assertGreater(idb["offset"], 33 * 512)

    def test_qemu_has_no_raw_region(self):
        _, images, _ = load("qemu-aarch64-virt")
        self.assertEqual([p for p in images[0]["partitions"] if not p["in_table"]], [])

    def test_images_named(self):
        _, images, _ = load("rk3566")
        table = {p["name"]: p["image"] for p in images[0]["partitions"]}
        self.assertEqual(table, {"idbloader": "idbloader.img", "uboot": "u-boot.itb",
                                 "boot": "boot.img", "root": "rootfs.erofs",
                                 "data": "data.ext4", "info": "info.vfat"})

    def test_gpt_check_passes_each_board(self):
        for fam, path in BOARDS.items():
            with self.subTest(family=fam):
                rep = gpt_check.check_genimage(path, family=fam)
                self.assertEqual(rep.errors, [])
                rep = gpt_check.check_genimage(path, family=fam, info_mib=card_info_mib(fam))
                self.assertEqual(rep.errors, [])
                self.assertEqual(gpt_check.family_from_path(path), fam)

    # -- the checker refuses broken files

    def mutated(self, family, old, new, **kw):
        text, _, _ = load(family)
        self.assertIn(old, text)
        d = tempfile.mkdtemp(prefix="layout")
        path = os.path.join(d, "genimage.cfg")
        with open(path, "w", encoding="utf-8") as f:
            f.write(text.replace(old, new, 1))
        try:
            return gpt_check.check_genimage(path, family=family, **kw)
        finally:
            os.unlink(path)
            os.rmdir(d)

    def test_refuses_games_entry(self):
        games = ('\tpartition games {\n'
                 '\t\tpartition-type-uuid = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"\n'
                 '\t\toffset = 810M\n\t\tsize = 64M\n\t}\n}\n')
        text, _, _ = load("rk3566")
        end = text.rindex("}")
        rep = self.mutated("rk3566", text, text[:end] + games)
        self.assertFalse(rep.ok)
        self.assertTrue(any("vold mounts" in e for e in rep.errors), rep.errors)

    def test_refuses_a_guid_set_by_hand(self):
        rep = self.mutated("rk3566", 'partition-table-type = "gpt"',
                           'partition-table-type = "gpt"\n\t\tdisk-uuid = "%s"' % SOME_GUID)
        self.assertTrue(any("disk-uuid is set by hand" in e for e in rep.errors), rep.errors)
        rep = self.mutated("qemu-aarch64-virt", 'image = "data.ext4"',
                           'image = "data.ext4"\n\t\tpartition-uuid = "%s"' % SOME_GUID)
        self.assertTrue(any("partition 'data': partition-uuid is set by hand" in e
                            for e in rep.errors), rep.errors)

    def test_refuses_info_without_image_or_misplaced(self):
        rep = self.mutated("rk3566", '\t\timage = "info.vfat"\n', "")
        self.assertTrue(any("names no image" in e for e in rep.errors), rep.errors)
        rep = self.mutated("qemu-aarch64-virt", "offset = 744M", "offset = 745M")
        self.assertTrue(any("right behind data" in e for e in rep.errors), rep.errors)
        reserved = "8DA63339-0007-60C0-C436-083AC8230908"
        rep = self.mutated("rk3566",
                           'partition info {\n\t\tpartition-type-uuid = '
                           '"EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"',
                           'partition info {\n\t\tpartition-type-uuid = "%s"' % reserved)
        self.assertTrue(any("no entry 5 'info'" in e for e in rep.errors), rep.errors)

    def test_refuses_an_info_size_off_the_rule(self):
        """DEVICE-CATALOG.md 6.5: 1 MiB or whole 32 MiB steps up to 256 MiB; with --info-mib,
        exactly the board's size."""
        info64 = "offset = 744M\n\t\tsize = 64M"
        for size, image in ((48, 793), (2, 747), (288, 1033)):
            with self.subTest(size=size):
                text, _, _ = load("rk3566")
                d = tempfile.mkdtemp(prefix="layout")
                path = os.path.join(d, "genimage.cfg")
                with open(path, "w", encoding="utf-8") as f:
                    f.write(text.replace(info64, "offset = 744M\n\t\tsize = %dM" % size, 1)
                            .replace("size = 809M", "size = %dM" % image, 1))
                try:
                    rep = gpt_check.check_genimage(path, family="rk3566")
                finally:
                    os.unlink(path)
                    os.rmdir(d)
                self.assertTrue(any("it must be 1 MiB (no firmware pack, QEMU) or a multiple of "
                                    "32 MiB up to 256 MiB" in e for e in rep.errors), rep.errors)
                self.assertFalse(any("device-safety-2" in e for e in rep.errors), rep.errors)
        rep = self.mutated("rk3566", "size = 64M", "size = 64M", info_mib=1)
        self.assertTrue(any("the layout's is 1 MiB" in e for e in rep.errors), rep.errors)
        rep = self.mutated("qemu-aarch64-virt", "size = 1M", "size = 1M", info_mib=64)
        self.assertTrue(any("the layout's is 64 MiB" in e for e in rep.errors), rep.errors)
        rep = self.mutated("rk3566", "size = 64M", "size = 64M", info_mib=48)
        self.assertTrue(any("--info-mib 48 is not an info size" in e for e in rep.errors),
                        rep.errors)

    def test_image_ends_a_mib_after_info(self):
        """device-safety-2: the image's backup GPT (its last 33 sectors) ends 1 MiB before
        the games start D60firstboot computes, so a re-written image leaves the old
        library's boot region (its first 24 sectors) intact."""
        d60 = (LINUX.parent / "rust/crates/thimsy-init/src/first_boot.rs").read_text(encoding="utf-8")
        m = re.search(r"^const GAP_MIB: i64 = (\d+);$", d60, re.M)
        self.assertIsNotNone(m, "first-boot has no GAP_MIB")
        gap = int(m.group(1))
        self.assertEqual(gap, gpt_check.GAMES_GAP_MIB)
        for name, want in (("INFO_ENTRY", gpt_check.INFO_INDEX), ("GAMES_ENTRY", gpt_check.GAMES_INDEX)):
            m = re.search(r"^const %s: u32 = (\d+);$" % name, d60, re.M)
            self.assertIsNotNone(m, "first-boot has no %s" % name)
            self.assertEqual(int(m.group(1)), want, name)
        for fam in BOARDS:
            with self.subTest(family=fam):
                _, images, _ = load(fam)
                im = images[0]
                end = max(p["offset"] + p["size"] for p in im["partitions"] if p["in_table"])
                end = (end + MIB - 1) // MIB * MIB
                self.assertEqual(im["size"], end + gpt_check.IMAGE_TAIL_MIB * MIB)
                self.assertEqual(im["size"], IMAGE_MIB[fam] * MIB)
                games = end + gap * MIB
                self.assertLessEqual(im["size"] + MIB, games)
                self.assertEqual(games, GAMES_MIB[fam] * MIB)   # E.6, init.md

    def test_refuses_missing_or_short_image_size(self):
        for old, new in (("\tsize = 809M\n", ""), ("size = 809M", "size = 808M"),
                         ("size = 809M", "size = 810M")):
            with self.subTest(new=new):
                rep = self.mutated("rk3566", old, new)
                self.assertTrue(any("device-safety-2" in e for e in rep.errors), rep.errors)

    def test_refuses_linux_filesystem_type(self):
        rep = self.mutated("qemu-aarch64-virt", "933AC7E1-2EB4-4F13-B844-0E14E2AEF915",
                           "0FC63DAF-8483-4772-8E79-3D69D8477DE4")
        self.assertTrue(any("vold mounts" in e for e in rep.errors), rep.errors)

    def test_refuses_idbloader_overrun(self):
        rep = self.mutated("rk3566", "size = 8160K", "size = 8161K")
        self.assertTrue(any("runs into entry 1" in e for e in rep.errors), rep.errors)

    def test_refuses_what_genimage_reads_otherwise(self):
        """Options that change the card but that gpt_check does not read, and values and
        sections genimage itself stops at."""
        table = 'partition-table-type = "gpt"'
        cases = [
            ('image = "info.vfat"', 'image = "info.vfat"\n\t\thidden = "true"',
             "partition 'info': gpt_check does not know the option 'hidden'"),
            (table, table + '\n\t\tgpt-no-backup = "true"',
             "hdimage: gpt_check does not know the option 'gpt-no-backup'"),
            ("\thdimage {", '\thdimage {\n\t\tpartition-table-type = "mbr"\n\t}\n\thdimage {',
             "2 hdimage sections"),
            ("\thdimage {", "\tvfat {\n\t}\n\thdimage {", "does not know the option 'vfat'"),
            ('in-partition-table = "false"', 'in-partition-table = "0"', "not true or false: '0'"),
            ("size = 512M", "size = 1T", "not a size: '1T'"),
            (table, table + '\n\t\tgpt-location = "banana"', "not a size: 'banana'"),
            (table, table + "\n\t\tgpt-location = 2K", "gpt-location moved from LBA 2"),
        ]
        for old, new, needle in cases:
            with self.subTest(new=new):
                rep = self.mutated("rk3566", old, new)
                self.assertTrue(any(needle in e for e in rep.errors), rep.errors)

    def test_refuses_implicit_offset(self):
        rep = self.mutated("rk3566", "offset = 104M\n", "")
        self.assertTrue(any("no explicit offset" in e for e in rep.errors), rep.errors)

    def test_refuses_misalignment(self):
        rep = self.mutated("qemu-aarch64-virt", "offset = 616M", "offset = 630786K")
        self.assertTrue(any("1 MiB boundary" in e for e in rep.errors), rep.errors)

    def test_refuses_reorder(self):
        rep = self.mutated("qemu-aarch64-virt", "partition uboot", "partition loader")
        self.assertTrue(any("named 'loader'" in e for e in rep.errors), rep.errors)

    def test_parser(self):
        items = gpt_check.parse_genimage(
            '# c\nimage a.img { /* b */ hdimage { x = "y z" } // d\n'
            ' partition p { size = 1M; offset = 0x100000 } }\n')
        self.assertEqual(items[0][0:2], ("image", "a.img"))
        body = items[0][2]
        self.assertEqual(body[0], ("hdimage", None, [("x", None, "y z")]))
        self.assertEqual(gpt_check.parse_size("0x100000"), 1024 * 1024)
        self.assertEqual(gpt_check.parse_size("8160K"), 8160 * 1024)
        self.assertEqual(gpt_check.parse_size("1G"), 1024 * MIB)
        with self.assertRaises(ValueError):
            gpt_check.parse_genimage("image a { x = }")


if __name__ == "__main__":
    unittest.main()
