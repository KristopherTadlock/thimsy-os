# SPDX-License-Identifier: MIT
"""The read-ahead list a card's root gets (board/common/post-image.d/lib/readahead_list.py and readahead.src;
BOOT-1500, step 4), made here from small ELF files and fonts written by the test. thimsy-readahead, which reads
the list on the device, has its own tests (libthimsy/tests/thimsy_readahead_test.cpp)."""
from __future__ import annotations

import contextlib
import io
import os
import re
import shutil
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Dict, List, Tuple

LINUX = Path(__file__).resolve().parent.parent
LIB = LINUX / "board/common/post-image.d/lib"
sys.path.insert(0, str(LIB))

import readahead_list as ral  # noqa: E402

needs_links = unittest.skipIf(os.name == "nt", "links need rights on Windows")


def elf(needed: List[str], text: int = 0, data: int = 0) -> bytes:
    """A library: one read-only segment (headers, the dynamic section, the strings, a relocation table of 0x3000
    bytes, then `text` bytes of code), and one of `data` writable bytes."""
    strings = b"\0" + b"".join(n.encode() + b"\0" for n in needed)
    names, at = [], 1
    for n in needed:
        names.append(at)
        at += len(n) + 1
    dyn_at, str_at, rela_at = 0x200, 0x800, 0x1000
    dyn = [(ral.DT_NEEDED, n) for n in names] + [(ral.DT_STRTAB, str_at), (ral.DT_STRSZ, len(strings)),
                                                (ral.DT_RELA, rela_at), (ral.DT_RELASZ, 0x3000), (0, 0)]
    dyn_bytes = b"".join(struct.pack("<qQ", t, v) for t, v in dyn)
    ro = 0x4000 + text
    ph = struct.pack("<IIQQQQQQ", 1, 5, 0, 0, 0, ro, ro, 0x1000)
    ph += struct.pack("<IIQQQQQQ", 1, 6, ro, ro + 0x10000, 0, data, data, 0x1000)
    ph += struct.pack("<IIQQQQQQ", 2, 4, dyn_at, dyn_at, 0, len(dyn_bytes), len(dyn_bytes), 8)
    out = bytearray(ro + data)
    out[:16] = b"\x7fELF\x02\x01\x01" + b"\0" * 9
    struct.pack_into("<Q", out, 0x20, 0x40)
    struct.pack_into("<HH", out, 0x36, 56, 3)
    out[0x40:0x40 + len(ph)] = ph
    out[dyn_at:dyn_at + len(dyn_bytes)] = dyn_bytes
    out[str_at:str_at + len(strings)] = strings
    return bytes(out)


def font(tables: Dict[bytes, Tuple[int, int]], at: int = 0, kind: bytes = b"\0\1\0\0") -> bytes:
    """A font's table directory, as it is at offset `at` of its file."""
    head = kind + struct.pack(">HHHH", len(tables), 0, 0, 0)
    return head + b"".join(struct.pack(">4sIII", t, 0, o, n) for t, (o, n) in tables.items())


class ReadAheadListTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="readahead-"))
        self.addCleanup(shutil.rmtree, str(self.tmp), True)
        self.root = self.tmp / "root"
        self.root.mkdir()

    def write(self, rel: str, data: bytes) -> None:
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def make(self, source: str) -> Tuple[List[str], str]:
        """The list's lines without its head, and what was said on standard error."""
        src = self.tmp / "src"
        src.write_text(source, encoding="utf-8")
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = ral.main([str(self.root), str(src)])
        self.assertEqual(code, 0, err.getvalue())
        lines = (self.root / ral.LIST).read_text(encoding="utf-8").splitlines()
        self.assertTrue(lines[0].startswith("# "))
        return lines[1:], err.getvalue()

    def test_whole_files_in_the_sources_order(self) -> None:
        for name in ("usr/bin/nano", "usr/share/b.json", "usr/share/a.json", "usr/share/c.txt"):
            self.write(name, b"x" * 5000)
        self.write("usr/share/empty.json", b"")
        lines, said = self.make("# a remark\n\nfull usr/bin/nano\nfull usr/share/*.json\nas-is wait /run/done\n"
                                "full usr/bin/*\n")
        self.assertEqual(lines, ["0 0 /usr/bin/nano", "0 0 /usr/share/a.json", "0 0 /usr/share/b.json",
                                 "wait /run/done"])   # once each, sorted within a pattern
        self.assertEqual(said, "")

    def test_what_is_not_there_is_said_and_left_out(self) -> None:
        # A tier without one of the files, a program that is no ELF file: the card is made all the same.
        self.write("usr/bin/nano", b"text")
        lines, said = self.make("full usr/bin/gone\nfont usr/share/*.ttc\nlibs usr/bin/nano\nmodule panfrost\n"
                                "full usr/bin/nano\n")
        self.assertEqual(lines, ["0 0 /usr/bin/nano"])
        for what in ("nothing is named usr/bin/gone", "nothing is named usr/share/*.ttc",
                     "libs usr/bin/nano: not a 64-bit ELF file", "no driver is named panfrost"):
            self.assertIn(what, said)

    @needs_links
    def test_a_programs_libraries_are_listed_by_what_the_linker_reads(self) -> None:
        self.write("usr/bin/nano", elf(["liba.so.1", "libgone.so"]))
        self.write("usr/lib/liba.so.1.2", elf(["libicudata.so.78", "liba.so.1"], text=0x8000, data=0x1800))
        os.symlink("liba.so.1.2", str(self.root / "usr/lib/liba.so.1"))
        self.write("usr/lib/libicudata.so.78", elf([], text=8 << 20))
        lines, said = self.make("libs usr/bin/nano\n")
        self.assertEqual(lines, ["0 16384 /usr/lib/liba.so.1.2",          # headers to the relocations' end
                                 "49152 6144 /usr/lib/liba.so.1.2",       # the data, no further than the file
                                 "0 16384 /usr/lib/libicudata.so.78"])    # not its 8 MiB
        self.assertIn("usr/bin/nano needs libgone.so, which is not in the root", said)

    @needs_links
    def test_a_library_link_does_not_leave_the_root(self) -> None:
        (self.tmp / "outside.so").write_bytes(elf([]))
        self.write("usr/bin/nano", elf(["libout.so"]))
        (self.root / "usr/lib").mkdir(parents=True)
        os.symlink("../../../outside.so", str(self.root / "usr/lib/libout.so"))
        lines, said = self.make("libs usr/bin/nano\n")
        self.assertEqual(lines, [])
        self.assertIn("needs libout.so", said)

    def test_a_library_listed_whole_is_not_listed_again(self) -> None:
        self.write("usr/bin/nano", elf(["liba.so"]))
        self.write("usr/lib/liba.so", elf([], data=100))
        lines, _ = self.make("full usr/lib/liba.so\nlibs usr/bin/nano\n")
        self.assertEqual(lines, ["0 0 /usr/lib/liba.so"])

    def test_a_fonts_glyphs_are_not_read(self) -> None:
        tables = {b"cmap": (0x1000, 0x800), b"glyf": (0x10000, 0x200000), b"head": (0x300, 54),
                  b"loca": (0x5000, 0x1000)}
        self.write("f.ttf", font(tables).ljust(0x210000, b"\0"))
        lines, _ = self.make("font f.ttf\n")
        self.assertEqual(lines, ["0 8192 /f.ttf", "20480 4096 /f.ttf"])

    def test_a_collection_of_cff_fonts(self) -> None:
        # As NotoSansCJK-Regular.ttc: several fonts that share their big tables.
        heads = [0x100, 0x200]
        data = bytearray(0x400000)
        data[:20] = b"ttcf\0\2\0\0" + struct.pack(">III", 2, *heads)
        shared = {b"CFF ": (0x100000, 0x200000), b"cmap": (0x4000, 0x1000)}
        for at in heads:
            f = font(shared, at, b"OTTO")
            data[at:at + len(f)] = f
        self.write("f.ttc", bytes(data))
        lines, _ = self.make("font f.ttc\n")
        self.assertEqual(lines, ["0 4096 /f.ttc", "16384 4096 /f.ttc", "1048576 65536 /f.ttc"])

    def test_a_driver_comes_after_what_it_needs(self) -> None:
        base = "usr/lib/modules/7.3.5/"
        for ko in ("gpu/panfrost.ko", "sched/gpu-sched.ko", "drm_shmem_helper.ko"):
            self.write(base + ko, b"x" * 100)
        self.write(base + "modules.dep", b"sched/gpu-sched.ko:\n"
                   b"gpu/panfrost.ko: drm_shmem_helper.ko sched/gpu-sched.ko\n")
        lines, _ = self.make("module panfrost\nmodule gpu_sched\n")   # a module's name has "_" for "-"
        self.assertEqual(lines, ["0 0 /%s%s" % (base, ko)
                                 for ko in ("sched/gpu-sched.ko", "drm_shmem_helper.ko", "gpu/panfrost.ko")])

    def test_the_list_has_a_limit(self) -> None:
        self.write("big", b"")
        with (self.root / "big").open("r+b") as f:
            f.truncate(ral.LIMIT)
        self.write("small", b"x")
        lines, said = self.make("full small\nfull big\n")
        self.assertEqual(lines, ["0 0 /small"])
        self.assertIn("big is left out: the list would be over 64 MiB", said)

    def test_a_wrong_source_is_an_error(self) -> None:
        src = self.tmp / "src"
        for text in ("whole usr/bin/nano\n", "full\n"):
            src.write_text(text, encoding="utf-8")
            with self.subTest(text=text), contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(ral.main([str(self.root), str(src)]), 2)
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(ral.main([]), 2)
            self.assertEqual(ral.main([str(self.root), str(self.tmp / "none")]), 2)

    def test_the_images_own_source(self) -> None:
        source = (LIB / "readahead.src").read_text(encoding="utf-8")
        lines, _ = self.make(source)   # an empty root: only what is as it is, and no exception
        self.assertEqual([x for x in lines if x.startswith("wait ")], ["wait /run/thimsy/boot/s00-done"])
        # Everything on /storage comes after it is mounted; the folders are the session's and Nano's.
        for x in lines[:lines.index("wait /run/thimsy/boot/s00-done")]:
            self.assertNotIn("/storage", x)
        views = (LINUX / "src/thimsy-session/src/core/LaunchViews.h").read_text(encoding="utf-8")
        cache = re.search(r'kNanoCacheFolder = "([^"]+)"', views).group(1)
        self.assertIn("dir 8388608 %s/mesa_shader_cache" % cache, lines)
        render = (LINUX.parent / "nano/NanoMenuRender.cpp").read_text(encoding="utf-8")
        for name in ("nano_systems.json", "nano_xmb_cache"):
            self.assertIn("/data/system/" + name, render)
            self.assertTrue(any(x.endswith("/data/system/" + name) for x in lines), name)
        # The path both sides name.
        base = (LINUX / "board/common/rootfs-overlay/etc/init.d/S00base").read_text(encoding="utf-8")
        self.assertIn("/" + ral.LIST, base)
        self.assertIn("lib/readahead_list.py", (LIB.parent / "10-erofs.sh").read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
