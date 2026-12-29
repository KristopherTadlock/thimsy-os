#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""tools/mkupdate.py: the update file it writes is the one docs/update.md describes, a step makes the
new system from the old one, and a rebuild gives the same bytes. updater_test.cpp installs a file it
wrote."""

from __future__ import annotations

import hashlib
import io
import os
import random
import sys
import tempfile
import unittest
from pathlib import Path
from typing import List

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))

import mkupdate  # noqa: E402

B = mkupdate.BLOCK


def octal(field: bytes) -> int:
    return int(field.split(b"\0", 1)[0].strip(), 8)


class MkUpdateTest(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        rnd = random.Random(7)
        self.blocks = [bytes(rnd.getrandbits(8) for _ in range(64)) * (B // 64) for _ in range(60)]

    def file(self, name: str, data: bytes) -> str:
        (self.dir / name).write_bytes(data)
        return str(self.dir / name)

    def whole(self, version: str, blocks: List[bytes], boot: bytes = b"boot" * 900, extra: List[str] = []) -> str:
        out = str(self.dir / (version + ".update.tar"))
        self.assertEqual(0, mkupdate.main(
            ["whole", "--device", "anbernic-rg-arc-d", "--family", "rk3566", "--layout", "rk3566-1", "--version", version,
             "--release", "test 49", "--commit", "abcdef1", "--boot", self.file("boot", boot),
             "--root", self.file("root", b"".join(blocks)), "-o", out] + extra))
        return out

    def step(self, old: str, new: str) -> str:
        out = str(self.dir / "step.update.tar")
        self.assertEqual(0, mkupdate.main(["step", "--from", old, "--to", new, "-o", out]))
        return out

    def test_layout_the_reader_relies_on(self) -> None:
        boot = b"boot" * 900
        data = Path(self.whole("0.2.0", self.blocks, boot)).read_bytes()
        off = 0
        members = []
        while data[off:off + 512] != bytes(512):
            h = data[off:off + 512]
            self.assertEqual(b"ustar", h[257:262])
            self.assertEqual(octal(h[148:156]), sum(h[:148]) + 8 * 32 + sum(h[156:]))
            self.assertIn(h[156:157], (b"0", b"\0"))
            size = octal(h[124:136])
            members.append((h[:100].split(b"\0", 1)[0].decode(), data[off + 512:off + 512 + size]))
            off += 512 + (size + 511) // 512 * 512
        self.assertEqual(list(mkupdate.MEMBERS), [n for n, _ in members])
        kv = mkupdate.parse_manifest(members[0][1].decode())
        root = b"".join(self.blocks)
        self.assertEqual({"format": "2", "kind": "whole", "layout": "rk3566-1", "signature": "none", "release": "test 49",
                          "root.size": str(len(root)), "boot.size": str(len(boot))},
                         {k: kv.get(k) for k in ("format", "kind", "layout", "signature", "release", "root.size", "boot.size")})
        self.assertEqual((boot, root), (members[2][1], members[3][1]))
        self.assertEqual(bytes([0, 0, 0, 0, 60, 0, 0, 0x80]), members[1][1])
        for key, body in (("root", root), ("boot", boot), ("root.map", members[1][1]), ("root.blocks", root)):
            self.assertEqual(hashlib.sha256(body).hexdigest(), kv[key + ".sha256"])

    def test_a_step_holds_only_what_is_new_and_makes_the_new_system(self) -> None:
        old = self.blocks[:50]
        new = self.blocks[50:53] + old[:20] + [self.blocks[51]] + old[30:] + old[5:8]     # moved, repeated, dropped
        a, b = self.whole("0.1.0", old), self.whole("0.2.0", new)
        step = self.step(a, b)
        kv, problems = mkupdate.read(step)
        self.assertEqual([], problems)
        self.assertEqual("thimsy-linux-0.1.0-to-0.2.0-anbernic-rg-arc-d.update.tar", mkupdate.file_name(kv))
        tar, _kv, members = mkupdate._open(step, False)
        tar.close()
        self.assertEqual(3 * B, members["root.blocks"].size)
        self.assertNotIn("boot.img", members)      # it did not change
        out = io.BytesIO()
        self.assertEqual(kv["root.sha256"], mkupdate.rebuild(step, self.file("old", b"".join(old)), out))
        self.assertEqual(b"".join(new), out.getvalue())

    def test_a_changed_boot_half_goes_with_the_step(self) -> None:
        step = self.step(self.whole("0.1.0", self.blocks), self.whole("0.2.0", self.blocks, b"other" * 700))
        tar, _kv, members = mkupdate._open(step, False)
        with tar:
            self.assertEqual(b"other" * 700, tar.extractfile(members["boot.img"]).read())
            self.assertEqual(0, members["root.blocks"].size)

    def test_rebuild_is_byte_identical_and_read_finds_a_changed_byte(self) -> None:
        old = self.blocks[:50]
        os.environ["SOURCE_DATE_EPOCH"] = "1764547200"
        self.addCleanup(os.environ.pop, "SOURCE_DATE_EPOCH")
        first = {}
        for _ in range(2):
            a, b = self.whole("0.1.0", old), self.whole("0.2.0", self.blocks)
            for name, path in (("whole", a), ("step", self.step(a, b))):
                self.assertEqual(first.setdefault(name, Path(path).read_bytes()), Path(path).read_bytes())
        for name, data in first.items():
            damaged = bytearray(data)
            damaged[bytes(data).rfind(b"root.blocks\0") + 512 + 10] ^= 0xFF
            _, problems = mkupdate.read(self.file("damaged", bytes(damaged)))
            self.assertTrue(any("root.blocks" in p for p in problems), (name, problems))

    def test_refusals(self) -> None:
        good = ["whole", "--device", "x", "--family", "rk3566", "--layout", "rk3566-1", "--version", "1",
                "--boot", self.file("boot", b"boot"), "--root", self.file("root", self.blocks[0]), "-o", str(self.dir / "c.tar")]
        for change in (["--max-boot", "3"], ["--max-root", "4095"], ["--device", "Bad Id"], ["--layout", ""],
                       ["--root", self.file("odd", b"no block")], ["--release", "two\nlines"], ["--boot", self.file("empty", b"")]):
            with self.subTest(change):
                self.assertEqual(1, mkupdate.main(good + change))
                self.assertFalse((self.dir / "c.tar").exists())
        self.assertEqual(0, mkupdate.main(good))
        other = str(self.dir / "d.tar")
        self.assertEqual(0, mkupdate.main(good[:-1] + [other, "--layout", "rk3566-test1g"]))
        self.assertEqual(1, mkupdate.main(["step", "--from", str(self.dir / "c.tar"), "--to", other, "-o", str(self.dir / "e.tar")]))


if __name__ == "__main__":
    unittest.main()
