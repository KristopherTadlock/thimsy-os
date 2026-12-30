#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""boot.cmd in a real U-Boot, one that runs as a program (its "sandbox" board), on a card's file: what it
starts for every state of an update's record, with one copy damaged or half written, by the power button and
by the charger, and with a broken partition table. Each answer, and every byte it writes on the card, is
compared with test_update_trial.py's UBoot, on whose word the other tests rely.

It runs only when THIMSY_UBOOT_SANDBOX names such a U-Boot, built from the version the image has:
  make sandbox_defconfig
  scripts/config -d BINMAN_FDT -d HUSH_MODERN_PARSER -e HUSH_OLD_PARSER   (as the RK3566's)
  make olddefconfig && make NO_SDL=1 u-boot
Needs dtc. What this does not show: the RK3566's own card driver and memory."""
from __future__ import annotations

import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path
from typing import Dict, List, Optional, Tuple

HERE = Path(__file__).resolve().parent
for p in (HERE.parent / "tools", HERE, HERE / "qemu"):
    sys.path.insert(0, str(p))

import fit  # noqa: E402
import test_gpt_check as gpt  # noqa: E402
from test_qemu_update import CardSectors, table  # noqa: E402
from test_update_trial import BOOT_CMD, UBoot  # noqa: E402

SANDBOX = os.environ.get("THIMSY_UBOOT_SANDBOX", "")
MIB, SS = 1 << 20, 512
COPY_A, COPY_B = 16383, 12287
BOOT, BOOT_NEXT, CARD_MIB = 10, 16, 32   # MiB
NONCE = 0x1234ABCD
# step, go, tries, else, its number
STATES = [("idle", 0, 0, 0, 0), ("ready", 2, 3, 0, 1), ("ready", 2, 1, 0, 1), ("ready", 2, 0, 0, 1),
          ("writing", 2, 3, 2, 2), ("writing", 2, 0, 2, 2), ("trial", 1, 3, 2, 3), ("trial", 1, 1, 2, 3),
          ("trial", 1, 0, 2, 3), ("restoring", 2, 0, 2, 4)]
FIT_DTS = """/dts-v1/; / { description = "t"; #address-cells = <1>;
thimsy { fdtfile = "dev.dtb"; model = "A device"; enforced = <0>; };
images { kernel { data = [00 11 22 33]; type = "kernel"; arch = "arm64"; os = "linux"; compression = "none"; }; };
configurations { default = "conf"; conf { kernel = "kernel"; bootargs = "init=/init thimsy.kernel=%s"; }; }; };"""
BOARD_DTS = """/dts-v1/; / { #address-cells = <1>; #size-cells = <1>; model = "sandbox"; compatible = "sandbox";
aliases { mmc1 = &m1; }; chosen { stdout-path = "/serial"; }; serial { compatible = "sandbox,serial"; };
m1: mmc1 { compatible = "sandbox,mmc"; filename = "%s"; non-removable; };
cpus { #address-cells = <1>; #size-cells = <0>; cpu@0 { compatible = "cpu"; device_type = "cpu"; reg = <0>; }; }; };"""


def at(mib: int) -> int:
    return mib * MIB // SS


def record(go: int, tries: int, otherwise: int, step: int) -> bytes:
    b = bytearray(SS)
    struct.pack_into("<7I", b, 0, 0x4D494854, 0x32445055, go, tries, NONCE, otherwise, step)
    b[40:504] = bytes(i * 7 & 255 for i in range(464))
    crc = zlib.crc32(b[:504])
    struct.pack_into(">I", b, 504, crc)
    struct.pack_into("<I", b, 508, crc)
    return bytes(b)


def kind(args: Optional[str]) -> str:
    if not args or "root=PARTUUID=" not in args:
        return "nothing"
    return "start" if "thimsy.start=%x" % NONCE in args else "trial" if "thimsy.slot=next" in args else "normal"


@unittest.skipUnless(SANDBOX, "THIMSY_UBOOT_SANDBOX is not set")
class RealUBoot(unittest.TestCase):
    work: Path
    whole: bytes

    @classmethod
    def dtc(cls, text: str, name: str) -> Path:
        (cls.work / "in.dts").write_text(text, encoding="utf-8")
        subprocess.run(["dtc", "-q", "-I", "dts", "-O", "dtb", "-o", str(cls.work / name), str(cls.work / "in.dts")], check=True)
        return cls.work / name

    @classmethod
    def setUpClass(cls) -> None:
        cls.work = Path(tempfile.mkdtemp(prefix="thimsy-uboot-"))
        cls.addClassCleanup(shutil.rmtree, str(cls.work), True)
        start = bytes(1024) + struct.pack("<I", fit.EROFS_MAGIC) + bytes(5000)
        half = {n: fit.wrap(cls.dtc(FIT_DTS % n, "fit").read_bytes(), fit.FAMILIES["rk3566"]["magic"], start) for n in ("old", "new")}
        parts = [("uboot", gpt.RESERVED, at(8), at(1)), ("boot", gpt.RESERVED, at(BOOT), at(6)), ("root", gpt.ROOT, at(22), at(2)),
                 ("data", gpt.HOME, at(24), at(1)), ("info", gpt.RESERVED, at(25), at(1)), ("games", gpt.BASIC, at(26), at(2)),
                 ("other", gpt.RESERVED, at(28), at(1)), ("boot_next", gpt.RESERVED, at(BOOT_NEXT), at(6))]
        cls.card = cls.work / "card.img"
        gpt.write_image(str(cls.card), parts, at(CARD_MIB), idbloader=b"",
                        fs={at(BOOT): half["old"], at(BOOT_NEXT): half["new"], at(22): b"x"})
        cls.whole = cls.card.read_bytes()
        cls.board = cls.dtc(BOARD_DTS % cls.card, "board.dtb")
        cls.lines = [x.strip() for x in BOOT_CMD.read_text(encoding="utf-8").split("\n")
                     if x.strip() and not x.strip().startswith("#")]

    def real(self, charger: bool) -> Optional[str]:
        """The kernel's arguments the real one ends with, from the script as one line, as it is built in."""
        self.assertEqual(self.lines[-1], "bootm ${thimsy_fit}")
        before = "setenv fdtfile dev.dtb; " + ("setenv boot_mode_raw 0; setenv pmic_on_source 40; " if charger else "")
        script = before + "; ".join(self.lines[:-1]) + '; echo "ARGS=${bootargs}"'
        out = subprocess.run([SANDBOX, "-d", str(self.board), "-c", script], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             stdin=subprocess.DEVNULL, timeout=60, check=False, cwd=str(self.work)).stdout.decode("latin-1")
        found = re.search(r"ARGS=(.*)", out)
        return found.group(1).strip() if found else None

    def model(self, charger: bool) -> str:
        env: Dict[str, str] = {"fdtfile": "dev.dtb"}
        if charger:
            env.update(boot_mode_raw="0", pmic_on_source="40")
        return UBoot(CardSectors(self.card), table(self.card), env).run(self.lines).env["bootargs"]

    def same(self, card: bytes, charger: bool = False) -> str:
        """The two on this card, and again on what the first start left. What the first one starts."""
        first, before = "", card
        for _ in range(2):
            self.card.write_bytes(before)
            want = self.model(charger)
            left = self.card.read_bytes()
            self.card.write_bytes(before)
            got = self.real(charger)
            self.assertIsNotNone(got)
            assert got is not None
            # The model's boot image is a fixed one, so its own arguments differ.
            self.assertEqual(got[got.find("root=PARTUUID="):], want[want.find("root=PARTUUID="):])
            self.assertTrue(self.card.read_bytes() == left, "the card is written differently")
            first, before = first or kind(got), left
        return first

    def with_records(self, a: bytes, b: bytes, card: Optional[bytes] = None) -> bytes:
        out = bytearray(card or self.whole)
        out[COPY_A * SS:(COPY_A + 1) * SS], out[COPY_B * SS:(COPY_B + 1) * SS] = a, b
        return bytes(out)

    def test_every_state_of_the_record(self) -> None:
        junk, idle = bytes(i * 13 + 5 & 255 for i in range(SS)), record(0, 0, 0, 0)
        for step, go, tries, otherwise, number in STATES:
            r = record(go, tries, otherwise, number)
            cases: List[Tuple[str, bytes, bytes, bool]] = [
                ("both", r, r, False), ("both, the charger", r, r, True), ("the second alone", junk, r, False),
                ("the first alone", r, junk, False), ("the first half written", r[:300] + idle[300:], r, False),
                ("the second one older", r, idle, False)]
            for name, a, b, charger in cases:
                with self.subTest(step=step, tries=tries, copies=name):
                    want = {0: "normal", 1: "trial", 2: "start"}[go if tries else otherwise]
                    self.assertEqual(self.same(self.with_records(a, b), charger), want)
        self.assertEqual(self.same(self.with_records(junk, junk)), "normal")

    def test_a_broken_partition_table(self) -> None:
        """A cut while the table is written: the other one is used, for a trial's entry too."""
        last = len(self.whole) // SS - 1
        for name, where in (("header", SS + 16), ("no header", SS), ("entries", 2 * SS + 40), ("second header", last * SS + 16)):
            card = bytearray(self.whole)
            card[where:where + 16] = b"\xff" * 16
            for go, number, want in ((0, 0, "normal"), (1, 3, "trial"), (2, 2, "start")):
                with self.subTest(table=name, go=go):
                    r = record(go, 3 if go else 0, 2 if go else 0, number)
                    self.assertEqual(self.same(self.with_records(r, r, bytes(card))), want)


if __name__ == "__main__":
    unittest.main()
