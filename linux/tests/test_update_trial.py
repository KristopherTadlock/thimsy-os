#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""An update's trial as U-Boot sees it (linux/docs/update.md; DECISIONS.md CU-UPDATER-1 and -2): the
real board/rk3566/uboot/boot.cmd, run line by line on a small card, with the record's sector from
src/thimsy-update/tests/fixtures/trial.txt. updater_test.cpp holds thimsy-update to the same file,
so the two programs that share the sector cannot come apart unseen.

UBoot below knows only the commands and forms the script uses and fails on any other. What U-Boot
itself does with them (numbers in hexadecimal without "0x", setexpr.l reading a u32) is as boot.cmd's
"Guesses" say, and still to be checked on a device."""

from __future__ import annotations

import operator
import re
import struct
import sys
import unittest
from pathlib import Path
from typing import Dict, List, Optional, Tuple

LINUX = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(LINUX / "tools"))

import fit  # noqa: E402

BOOT_CMD = LINUX / "board/rk3566/uboot/boot.cmd"
TRIAL = LINUX / "src/thimsy-update/tests/fixtures/trial.txt"
SECTOR = 512
OPS = {"+": operator.add, "-": operator.sub, "^": operator.xor, "/": operator.floordiv, "%": operator.mod}
TOKEN = re.compile(r'"[^"]*"|;|&&|[^\s;"]+')


class Stop(Exception):
    """The script ended: exit, poweroff or bootm."""


class UBoot:
    """The commands of boot.cmd on a card: sectors by number, partitions as number: (name, start,
    PARTUUID)."""

    def __init__(self, sectors: Dict[int, bytes], parts: Dict[int, Tuple[str, int, str]],
                 env: Dict[str, str], writable: bool = True) -> None:
        self.sectors = sectors
        self.parts = parts
        self.env = dict(env)
        self.writable = writable
        self.mem: Dict[int, bytes] = {}      # by address, a sector each
        self.reads: List[int] = []
        self.ended = ""

    def run(self, lines: List[str]) -> "UBoot":
        try:
            for line in lines:
                words = TOKEN.findall(line)
                self.block(words, True)
                if words:
                    raise AssertionError("left over in %r: %r" % (line, words))
        except Stop as e:
            self.ended = str(e)
        return self

    # -- the shell: lists, "&&" and "if"

    def block(self, words: List[str], live: bool) -> bool:
        ok = True
        while words and words[0] not in ("then", "else", "fi"):
            if words[0] == ";":
                words.pop(0)
                continue
            ok = self.chain(words, live)
        return ok

    def chain(self, words: List[str], live: bool) -> bool:
        ok = self.one(words, live)
        while words and words[0] == "&&":
            words.pop(0)
            ok = self.one(words, live and ok) and ok
        return ok

    def one(self, words: List[str], live: bool) -> bool:
        if words[0] == "if":
            words.pop(0)
            cond = self.block(words, live)
            self.take(words, "then")
            ok = self.block(words, live and cond)
            if words and words[0] == "else":
                words.pop(0)
                other = self.block(words, live and not cond)
                ok = ok if cond else other
            self.take(words, "fi")
            return ok
        cmd = []
        while words and words[0] not in (";", "&&"):
            cmd.append(words.pop(0))
        return self.command(self.expand(cmd)) if live else False

    @staticmethod
    def take(words: List[str], word: str) -> None:
        if not words or words.pop(0) != word:
            raise AssertionError("no %s" % word)

    def expand(self, cmd: List[str]) -> List[str]:
        out = []
        for w in cmd:
            quoted = w.startswith('"')
            w = re.sub(r"\$\{(\w+)\}", lambda m: self.env.get(m.group(1), ""), w.strip('"'))
            if quoted or w:      # an empty word without quotes is no word
                out.append(w)
        return out

    # -- the commands

    def u32(self, addr: int) -> int:
        for base, data in self.mem.items():
            if base <= addr <= base + len(data) - 4:
                return struct.unpack_from("<I", data, addr - base)[0]
        raise AssertionError("nothing was read to 0x%x" % addr)

    def value(self, word: str, long: bool) -> int:
        if word.startswith("*"):
            if not long:
                raise AssertionError("a word is read without .l")
            return self.u32(int(word[1:], 16))
        return int(word, 16)

    def part(self, name: str) -> Optional[Tuple[str, int, str]]:
        return next((p for _n, p in sorted(self.parts.items()) if p[0] == name), None)

    def command(self, c: List[str]) -> bool:
        name, a = c[0], c[1:]
        if name in ("exit", "poweroff", "bootm"):
            raise Stop(name)
        if name == "echo":
            return True
        if name == "setenv":
            self.env[a[0]] = " ".join(a[1:])
            return True
        if name in ("setexpr", "setexpr.l"):
            long = name.endswith(".l")
            v = self.value(a[1], long)
            if len(a) == 4:
                w = self.value(a[3], long)
                v = OPS[a[2]](v, w)
            elif len(a) != 2:
                raise AssertionError("setexpr %r" % a)
            self.env[a[0]] = "%x" % v
            return True
        if name == "test":
            if len(a) == 2 and a[0] == "-n":
                return a[1] != ""
            if len(a) == 3 and a[1] in ("=", "!="):
                return (a[0] == a[2]) == (a[1] == "=")
        if name == "mw.l" and len(a) == 2:
            at, v = int(a[0], 16), int(a[1], 16)
            self.u32(at)
            for base, data in self.mem.items():
                if base <= at < base + len(data):
                    self.mem[base] = data[:at - base] + struct.pack("<I", v) + data[at - base + 4:]
            return True
        if name == "mmc" and a == ["dev", "1"]:
            return True
        if name == "mmc" and a[0] == "read" and len(a) == 4:
            at, first, count = (int(x, 16) for x in a[1:])
            self.reads.append(first)
            self.mem[at] = b"".join(self.sectors.get(first + i, bytes(SECTOR)) for i in range(count))
            return True
        if name == "mmc" and a[0] == "write" and len(a) == 4 and a[3] == "1":
            if self.writable:
                self.sectors[int(a[2], 16)] = self.mem[int(a[1], 16)][:SECTOR]
            return self.writable
        if name == "part" and a[:3] == ["start", "mmc", "1"] and len(a) == 5:
            p = self.part(a[3])
            if p:
                self.env[a[4]] = "%x" % p[1]
            return p is not None
        if name == "part" and a[:2] == ["uuid", "mmc"] and len(a) == 4:
            dev, number = a[2].split(":")
            p = self.parts.get(int(number, 16)) if dev == "1" else None
            if p:
                self.env[a[3]] = p[2]
            return p is not None
        if name == "blkcache" and a == ["configure", "32", "32"]:
            return True
        if name == "fdt" and a[0] == "addr":
            return True
        if name == "fdt" and a[:2] == ["get", "value"] and len(a) == 5:
            v = {("/configurations", "default"): "conf",
                 ("/configurations/conf", "bootargs"): "init=/init gpt"}.get((a[3], a[4]))
            if v is not None:
                self.env[a[2]] = v
            return v is not None
        raise AssertionError("boot.cmd uses a command this test does not know: %r" % c)


class UpdateTrial(unittest.TestCase):
    BOOT, BOOT_NEXT = 0xc000, 0x20000
    ROOT_UUID, ROOT_NEXT_UUID = "00000000-aaaa", "00000000-bbbb"

    def setUp(self) -> None:
        self.lines = [x.strip() for x in BOOT_CMD.read_text(encoding="utf-8").split("\n")
                      if x.strip() and not x.strip().startswith("#")]
        self.records: List[bytes] = []
        self.parts = {2: ("boot", self.BOOT, "00000000-cccc"), 3: ("root", 0x34000, self.ROOT_UUID)}
        starts = {"boot_next": (self.BOOT_NEXT, "00000000-dddd"), "root_next": (0x234000, self.ROOT_NEXT_UUID)}
        for line in TRIAL.read_text(encoding="utf-8").split("\n"):
            word, _, rest = line.partition(" ")
            if word == "sector":
                self.sector = int(rest)
            elif word == "entry":
                number, name = rest.split()
                self.parts[int(number)] = (name,) + starts[name]
            elif word == "arg":
                self.arg = rest
            elif word == "record":
                self.records.append(bytes.fromhex(rest.split()[2]).ljust(SECTOR, b"\0"))
            elif word not in ("", "#"):
                self.fail("trial.txt: %r" % line)
        self.assertEqual(len(self.records), 5)
        header = fit.make_header(1500, fit.FAMILIES["rk3566"]["magic"])
        self.card = {self.sector: self.records[0], self.BOOT: header, self.BOOT_NEXT: header}

    def boot(self, env: Optional[Dict[str, str]] = None, writable: bool = True) -> UBoot:
        u = UBoot(self.card, self.parts, env or {}, writable).run(self.lines)
        self.assertEqual(u.ended, "bootm")
        return u

    def assertBoots(self, u: UBoot, new: bool) -> None:
        """The boot image and the root are both the new system's, or both the old one's."""
        self.assertIn(self.BOOT_NEXT if new else self.BOOT, u.reads)
        self.assertNotIn(self.BOOT if new else self.BOOT_NEXT, u.reads)
        args = u.env["bootargs"].split()
        self.assertIn("root=PARTUUID=" + (self.ROOT_NEXT_UUID if new else self.ROOT_UUID), args)
        self.assertEqual(self.arg in args, new)
        self.assertEqual("panic=5" in args, new)

    def test_three_boots_of_the_new_system_then_the_old_one(self) -> None:
        for left in (1, 2, 3):
            with self.subTest(boot=left):
                self.assertBoots(self.boot(), new=True)
                self.assertEqual(self.card[self.sector].hex(), self.records[left].hex())
        for again in range(2):       # given up, and it stays so
            self.assertBoots(self.boot(), new=False)
            self.assertEqual(self.card[self.sector].hex(), self.records[4].hex())

    def test_a_charger_power_on_boots_the_new_system_and_takes_no_try(self) -> None:
        self.assertBoots(self.boot({"boot_mode_raw": "0", "pmic_on_source": "40"}), new=True)
        self.assertEqual(self.card[self.sector], self.records[0])

    def test_a_count_that_cannot_be_written_is_not_tried(self) -> None:
        self.assertBoots(self.boot(writable=False), new=False)

    def test_a_record_without_its_entries_boots_the_cards_system(self) -> None:
        """A power cut after commit saved the table and before it cleared the record, or a card
        written again over an old one."""
        del self.parts[8], self.parts[9]
        self.assertBoots(self.boot(), new=False)
        self.assertEqual(self.card[self.sector], self.records[0])

    def test_a_sector_that_is_no_record_is_left_alone(self) -> None:
        wrong_check = bytearray(self.records[0])
        wrong_check[24] ^= 1
        for name, data in (("empty", bytes(SECTOR)), ("check word", bytes(wrong_check))):
            with self.subTest(name):
                self.card[self.sector] = data
                self.assertBoots(self.boot(), new=False)
                self.assertEqual(self.card[self.sector], data)


if __name__ == "__main__":
    unittest.main()
