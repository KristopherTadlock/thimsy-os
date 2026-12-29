# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""linux/src/thimsy-update/tools/mkupdate.py: the update file thimsy-update reads (linux/docs/update.md).

Checks the archive at the byte level its readers rely on (rust/crates/thimsy-update/src/update_file.rs: ustar magic,
the header checksum, octal sizes, data on 512-byte boundaries, "manifest" first), the manifest's
keys, a rebuild giving the same bytes, the size limits from genimage.cfg, and --read finding a
damaged image. tests/run.sh linux runs it.
"""
from __future__ import annotations

import hashlib
import os
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "src/thimsy-update/tools"))

import mkupdate  # noqa: E402


def octal(field: bytes) -> int:
    digits = field.split(b"\0", 1)[0].strip()
    return int(digits, 8)


class MkUpdateTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        self.files = {}
        for name, size in (("uboot", 3000), ("boot", 70000), ("root", 200001)):
            p = self.dir / (name + ".bin")
            p.write_bytes(bytes((i * 7 + len(name)) & 0xFF for i in range(size)))
            self.files[name] = str(p)

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def make(self, out: str, **kw) -> int:
        args = ["--device", "anbernic-rg-arc-d", "--family", "rk3566", "--version", "0.2.0",
                "--release", "test 49", "--commit", "abcdef1",
                "--boot", self.files["boot"], "--root", self.files["root"], "-o", out]
        if kw.get("uboot", True):
            args += ["--uboot", self.files["uboot"]]
        args += kw.get("extra", [])
        return mkupdate.main(args)

    def test_layout_the_reader_relies_on(self) -> None:
        out = str(self.dir / "u.update.tar")
        self.assertEqual(0, self.make(out))
        data = Path(out).read_bytes()
        off = 0
        names = []
        while True:
            h = data[off:off + 512]
            if h == bytes(512):
                break
            self.assertEqual(b"ustar", h[257:262])
            want = octal(h[148:156])
            self.assertEqual(want, sum(h[:148]) + 8 * 32 + sum(h[156:]))
            self.assertIn(h[156:157], (b"0", b"\0"))
            size = octal(h[124:136])
            name = h[:100].split(b"\0", 1)[0].decode()
            names.append((name, off + 512, size))
            off += 512 + (size + 511) // 512 * 512
        self.assertEqual(["manifest", "uboot.itb", "boot.img", "root.erofs"], [n for n, _, _ in names])
        manifest = data[names[0][1]:names[0][1] + names[0][2]].decode()
        kv = mkupdate.parse_manifest(manifest)
        self.assertEqual("1", kv["format"])
        self.assertEqual("anbernic-rg-arc-d", kv["device"])
        self.assertEqual("rk3566", kv["family"])
        self.assertEqual("none", kv["signature"])
        self.assertEqual("test 49", kv["release"])
        for (name, member), (mname, start, size) in zip(mkupdate.IMAGES, names[1:]):
            self.assertEqual(member, mname)
            self.assertEqual(0, start % 512)
            body = data[start:start + size]
            self.assertEqual(str(size), kv["image.%s.size" % name])
            self.assertEqual(hashlib.sha256(body).hexdigest(), kv["image.%s.sha256" % name])
            self.assertEqual(Path(self.files[name]).read_bytes(), body)

    def test_rebuild_is_byte_identical_and_read_checks_it(self) -> None:
        a, b = str(self.dir / "a.tar"), str(self.dir / "b.tar")
        os.environ["SOURCE_DATE_EPOCH"] = "1764547200"
        try:
            self.assertEqual(0, self.make(a, uboot=False))
            self.assertEqual(0, self.make(b, uboot=False))
        finally:
            del os.environ["SOURCE_DATE_EPOCH"]
        self.assertEqual(Path(a).read_bytes(), Path(b).read_bytes())
        kv, problems = mkupdate.read(a)
        self.assertEqual([], problems)
        self.assertNotIn("image.uboot.file", kv)
        # One byte of root changed: --read finds it.
        data = bytearray(Path(a).read_bytes())
        idx = bytes(data).rfind(b"root.erofs")
        self.assertGreater(idx, 0)
        root_start = idx + 512
        data[root_start + 10] ^= 0xFF
        Path(a).write_bytes(bytes(data))
        _, problems = mkupdate.read(a)
        self.assertTrue(any("root.erofs" in p for p in problems), problems)

    def test_refusals(self) -> None:
        out = str(self.dir / "c.tar")
        self.assertEqual(1, self.make(out, extra=["--max-boot", "1024"]))
        self.assertFalse(os.path.exists(out))
        self.assertEqual(1, mkupdate.main(["--device", "x", "--family", "rk3566", "--version", "1",
                                           "--root", self.files["root"], "-o", out]))
        self.assertEqual(1, mkupdate.main(["--device", "Bad Id", "--family", "rk3566", "--version", "1",
                                           "--boot", self.files["boot"], "--root", self.files["root"], "-o", out]))


if __name__ == "__main__":
    unittest.main()
