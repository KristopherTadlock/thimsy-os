#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""An update as U-Boot sees it (linux/docs/update.md; DECISIONS.md CU-ONE-COPY): the real
board/rk3566/uboot/boot.cmd, run line by line on a small card, with the record's sectors from
src/thimsy-update/tests/fixtures/trial.txt. updater_test.cpp holds thimsy-update to the same file,
so the programs that share the record cannot come apart unseen.

UBoot below knows only the commands and forms the script uses and fails on any other. What U-Boot
itself does with them (numbers in hexadecimal without "0x", setexpr.l reading a u32) is as boot.cmd's
"Guesses" say, and still to be checked on a device."""

from __future__ import annotations

import operator
import re
import struct
import sys
import unittest
import zlib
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
                 env: Dict[str, str], refuse: Tuple[int, ...] = (), big: bool = True) -> None:
        self.sectors = sectors
        self.parts = parts
        self.env = dict(env)
        self.refuse = refuse     # the sectors that cannot be written
        self.big = big           # crc32 stores its result high byte first
        self.mem: Dict[int, bytes] = {}      # by address, a sector each
        self.reads: List[int] = []
        self.writes: List[int] = []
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
            n = int(a[2], 16)
            self.writes.append(n)
            if n in self.refuse:
                return False
            self.sectors[n] = self.mem[int(a[1], 16)][:SECTOR]
            return True
        if name == "crc32" and len(a) == 3:
            at, size, to = (int(x, 16) for x in a)
            self.mem[to] = zlib.crc32(self.mem[at][:size]).to_bytes(4, "big" if self.big else "little")
            return True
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


class Record:
    """What test and script read of a record's sector."""

    def __init__(self, sector: bytes) -> None:
        self.words = struct.unpack_from("<6I", sector)
        self.crc = zlib.crc32(sector[:504])
        self.good = struct.unpack_from("<I", sector, 504)[0] in self.either or \
            struct.unpack_from("<I", sector, 508)[0] in self.either
        self.body = sector[:12] + sector[16:504]     # all but the tries and the CRC

    @property
    def either(self) -> Tuple[int, int]:
        return self.crc, int.from_bytes(self.crc.to_bytes(4, "big"), "little")

    @property
    def tries(self) -> int:
        return self.words[3]


class UpdateTrial(unittest.TestCase):
    BOOT, BOOT_NEXT = 0xc000, 0x20000
    ROOT_UUID, BOOT_UUID = "00000000-aaaa", "00000000-cccc"
    FIT = 8192                       # the FIT's first sector in the boot half

    def setUp(self) -> None:
        self.lines = [x.strip() for x in BOOT_CMD.read_text(encoding="utf-8").split("\n")
                      if x.strip() and not x.strip().startswith("#")]
        self.records: Dict[str, bytes] = {}
        self.args: Dict[str, str] = {}
        self.parts = {2: ("boot", self.BOOT, self.BOOT_UUID), 3: ("root", 0x34000, self.ROOT_UUID)}
        for line in TRIAL.read_text(encoding="utf-8").split("\n"):
            word, _, rest = line.partition(" ")
            if word == "copies":
                self.a, self.b = map(int, rest.split())
            elif word == "entry":
                self.parts[int(rest.split()[0])] = (rest.split()[1], self.BOOT_NEXT, "00000000-dddd")
            elif word == "arg":
                self.args[rest.split()[0]] = rest.split()[1]
            elif word == "record":
                name, _go, _tries, _otherwise, body, crc = rest.split()
                self.records[name] = bytes.fromhex(body).ljust(504, b"\0") + bytes.fromhex(crc)
            elif word not in ("", "#"):
                self.fail("trial.txt: %r" % line)
        self.assertEqual(list(self.records), ["idle", "ready", "writing", "trial", "restoring"])
        header = fit.make_header(1500, fit.FAMILIES["rk3566"]["magic"], self.FIT, 100000)
        self.card = {self.BOOT: header, self.BOOT_NEXT: header}
        self.big = True

    def record(self, name: str) -> None:
        self.card[self.a] = self.card[self.b] = self.records[name]

    def tries(self) -> List[Optional[int]]:
        """Each copy's tries, None for one that is not good."""
        out = []
        for n in (self.a, self.b):
            r = Record(self.card.get(n, bytes(SECTOR)))
            out.append(r.tries if r.good else None)
        return out

    def boot(self, env: Optional[Dict[str, str]] = None, refuse: Tuple[int, ...] = ()) -> UBoot:
        u = UBoot(self.card, self.parts, env or {}, refuse, self.big).run(self.lines)
        self.assertEqual(u.ended, "bootm")
        return u

    def assertStarts(self, u: UBoot, what: str) -> None:
        """what: "normal", "trial" (the new kernel, the card's system) or "start"."""
        half = self.BOOT_NEXT if what == "trial" else self.BOOT
        self.assertEqual(u.reads[-2:], [half, half + self.FIT])
        args = u.env["bootargs"].split()
        roots = [a for a in args if a.startswith("root=")]
        self.assertEqual(roots, ["root=PARTUUID=" + (self.BOOT_UUID if what == "start" else self.ROOT_UUID)])
        self.assertIn("thimsy.loader=1", args)
        for kind, arg in self.args.items():
            self.assertEqual(arg in args, kind == what, args)
        self.assertEqual("panic=5" in args, what != "normal")

    CHARGER = {"boot_mode_raw": "0", "pmic_on_source": "40"}

    def test_a_normal_start_reads_one_sector_for_the_update_and_writes_none(self) -> None:
        self.record("idle")
        before = dict(self.card)
        u = self.boot()
        self.assertStarts(u, "normal")
        self.assertEqual(u.reads, [self.a, self.BOOT, self.BOOT + self.FIT])
        self.assertEqual(self.card, before)

    def test_three_starts_on_trial_then_the_start_system(self) -> None:
        for self.big in (True, False):     # crc32 stores its result in the one or the other byte order
            self.record("trial")
            for left in (2, 1, 0):
                with self.subTest(big=self.big, left=left):
                    self.assertStarts(self.boot(), "trial")
                    self.assertEqual(self.tries(), [left, left])
                    self.assertEqual(self.card[self.a], self.card[self.b])
                    self.assertEqual(Record(self.card[self.a]).body, Record(self.records["trial"]).body)
            for _again in range(2):
                before = dict(self.card)
                self.assertStarts(self.boot(), "start")
                self.assertEqual(self.card, before)

    def test_a_start_system_that_never_comes_up_leaves_the_card_as_it_was(self) -> None:
        self.record("ready")
        for _ in range(3):
            self.assertStarts(self.boot(), "start")
        self.assertStarts(self.boot(), "normal")

    def test_an_unfinished_system_is_never_started(self) -> None:
        for name in ("writing", "restoring"):
            self.record(name)
            before = dict(self.card)
            for _ in range(5):
                self.assertStarts(self.boot(), "start")
            self.assertEqual(self.card, before)

    def test_a_charger_power_on_takes_no_try(self) -> None:
        for name, what in (("trial", "trial"), ("ready", "start")):
            self.record(name)
            before = dict(self.card)
            self.assertStarts(self.boot(self.CHARGER), what)
            self.assertEqual(self.card, before)

    def test_tries_that_cannot_be_written_are_not_used(self) -> None:
        for refuse in ((self.a, self.b), (self.a,), (self.b,)):
            for name, what in (("trial", "start"), ("ready", "normal")):
                with self.subTest(refuse=refuse, record=name):
                    self.record(name)
                    self.assertStarts(self.boot(refuse=refuse), what)

    def test_one_good_copy_is_enough_and_the_other_is_written_first(self) -> None:
        torn = bytes(b ^ 0xFF for b in self.records["trial"][:256]) + self.records["trial"][256:]
        for bad, good in ((self.a, self.b), (self.b, self.a)):
            for junk in (bytes(SECTOR), torn, self.records["trial"][:-9] + bytes(9)):
                self.record("trial")
                self.card[bad] = junk
                u = self.boot()
                self.assertStarts(u, "trial")
                self.assertEqual(u.writes, [bad, good])
                self.assertEqual(self.tries(), [2, 2])

    def test_a_power_cut_in_the_count_leaves_a_good_copy(self) -> None:
        """Both writes of a try, each torn: the start after it reads the old count or the new one."""
        for at in range(2):
            for spare in ((), (self.a,), (self.b,)):    # both copies good, or one of them
                with self.subTest(at=at, spare=spare):
                    self.record("trial")
                    for n in spare:
                        self.card[n] = bytes(SECTOR)
                    u = UBoot(dict(self.card), self.parts, {}, (), True).run(self.lines)
                    for n in u.writes[:at]:
                        self.card[n] = u.sectors[n]
                    self.card[u.writes[at]] = u.sectors[u.writes[at]][:200] + b"\xee" * 312
                    left = [t for t in self.tries() if t is not None]
                    self.assertTrue(left)
                    self.assertStarts(self.boot(), "trial")
                    self.assertEqual(len(set(self.tries())), 1)

    def test_no_record_is_a_normal_start(self) -> None:
        for junk in (bytes(SECTOR), b"\xff" * SECTOR, self.records["trial"][:4] + b"UPDT" + self.records["trial"][8:]):
            self.card[self.a] = self.card[self.b] = junk
            u = self.boot()
            self.assertStarts(u, "normal")
            self.assertEqual(u.writes, [])

    def test_an_update_that_was_kept_is_not_on_trial_any_more(self) -> None:
        """A power cut after commit saved the table and before it cleared the record, at any try."""
        del self.parts[8]
        self.record("trial")
        self.assertStarts(self.boot(), "normal")
        self.assertEqual(self.tries(), [3, 3])
        none_left = bytearray(self.records["trial"][:504])
        none_left[12] = 0
        self.card[self.a] = bytes(none_left) + struct.pack("<II", 0, zlib.crc32(none_left))
        self.assertStarts(self.boot(), "normal")


if __name__ == "__main__":
    unittest.main()
