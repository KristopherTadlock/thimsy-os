# SPDX-License-Identifier: MIT
"""The read-ahead list a card's root gets (board/common/post-image.d/lib/readahead_list.py and readahead.src;
BOOT-1500, step 4), made here from small ELF files and fonts written by the test, and the recording of a start
it can follow (rootfs-overlay-dev/usr/bin/thimsy-record-start; BOOT-1S, step 1.7). thimsy-readahead, which reads
the list on the device, has its own tests (libthimsy/tests/thimsy_readahead_test.cpp)."""
from __future__ import annotations

import contextlib
import importlib.machinery
import importlib.util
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
from unittest import mock

LINUX = Path(__file__).resolve().parent.parent
LIB = LINUX / "board/common/post-image.d/lib"
sys.path.insert(0, str(LIB))

import readahead_list as ral  # noqa: E402

RECORDER = LINUX / "board/common/rootfs-overlay-dev/usr/bin/thimsy-record-start"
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
        views = (LINUX.parent / "rust/crates/thimsy-session/src/core/launch_views.rs").read_text(encoding="utf-8")
        cache = re.search(r'NANO_CACHE_FOLDER: &str = "([^"]+)"', views).group(1)
        self.assertIn("dir 8388608 %s/mesa_shader_cache" % cache, lines)
        render = (LINUX.parent / "nano/NanoMenuRender.cpp").read_text(encoding="utf-8")
        for name in ("nano_systems.json", "nano_xmb_cache"):
            self.assertIn("/data/system/" + name, render)
            self.assertTrue(any(x.endswith("/data/system/" + name) for x in lines), name)
        # Of the fonts only what every start draws with: a language's letters are read when a text needs them.
        self.assertNotRegex(source, r"Noto|dsvecnum|nano-fonts\.pack")
        header = (LINUX.parent / "nano/NanoFontIndex.h").read_text(encoding="utf-8")
        folder = re.search(r'kPackFolder = "([^"]+)"', header).group(1)
        index = re.search(r'kIndexName = "([^"]+)"', header).group(1)
        self.assertIn("full usr/share/thimsy/system/etc/%s/%s\n" % (folder, index), source)
        # The path both sides name.
        base = (LINUX / "board/common/rootfs-overlay/etc/init.d/S00base").read_text(encoding="utf-8")
        self.assertIn("/" + ral.LIST, base)
        self.assertIn("lib/readahead_list.py", (LIB.parent / "10-erofs.sh").read_text(encoding="utf-8"))

        self.assertIn("lib/readahead.src\" \"$BOARD/readahead.rec\"",
                      (LIB.parent / "10-erofs.sh").read_text(encoding="utf-8"))


class RecordedListTest(ReadAheadListTest):
    """The list by a recording. The tests above run again too, beside a recording that is refused."""

    def make(self, source: str, recording: str = "") -> Tuple[List[str], str]:
        src, rec = self.tmp / "src", self.tmp / "rec"
        src.write_text(source, encoding="utf-8")
        rec.write_text(recording, encoding="utf-8")
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = ral.main([str(self.root), str(src), str(rec)])
        self.assertEqual(code, 0, err.getvalue())
        lines = (self.root / ral.LIST).read_text(encoding="utf-8").splitlines()
        said = err.getvalue()
        if not recording:
            self.assertIn("is refused: not a recording this knows", said)
            said = "".join(x for x in said.splitlines(True) if "is refused" not in x)
        return lines[1:], said

    def recording(self, files: List[str], runs: List[Tuple[int, int, int]]) -> str:
        """A recording made with the files as they are now."""
        lines = [ral.RECORDING_HEAD, "# an image"]
        for rel in files:
            path = self.root / rel
            lines.append("file %d %s /%s" % (path.stat().st_size, ral.mark(path), rel))
        return "\n".join(lines + ["%d %d %d" % r for r in runs]) + "\n"

    def test_the_pages_a_start_used_in_their_order(self) -> None:
        self.write("usr/bin/nano", b"n" * (400 * 4096))
        self.write("usr/lib/libb.so", b"b" * (100 * 4096 + 5))
        self.write("usr/lib/never.so", b"x" * 4096)
        rec = self.recording(["usr/bin/nano", "usr/lib/libb.so"],
                             [(0, 300, 2), (0, 5, 1), (1, 100, 1), (0, 14, 1), (0, 24, 1)])
        lines, said = self.make("full usr/bin/nano\nfull usr/lib/*.so\nas-is wait /run/done\n", rec)
        # Within one window: a file's pages by their place, 5 and 14 (32 KiB between) in one part, 24 on its own.
        self.assertEqual(lines, ["20480 40960 /usr/bin/nano", "98304 4096 /usr/bin/nano",
                                 "1228800 8192 /usr/bin/nano", "409600 5 /usr/lib/libb.so", "wait /run/done"])
        self.assertEqual(said, "")

    def test_a_window_is_a_mebibyte(self) -> None:
        # What is used later stays later, though it lies before the first.
        self.write("a", b"a" * (1024 * 4096))
        self.write("b", b"b" * 4096)
        lines, _ = self.make("full a\n", self.recording(["a", "b"], [(0, 600, 256), (1, 0, 1), (0, 0, 300)]))
        self.assertEqual(lines, ["%d 1048576 /a" % (600 * 4096), "0 0 /b", "0 1044480 /a", "%d 184320 /a" % (255 * 4096)])

    def test_a_page_between_two_others_is_not_listed_again(self) -> None:
        self.write("a", b"a" * (1024 * 4096))
        rec = self.recording(["a"], [(0, 0, 254), (0, 400, 1), (0, 402, 1), (0, 401, 1), (0, 700, 1)])
        lines, _ = self.make("full a\n", rec)
        self.assertEqual(lines, ["0 %d /a" % (254 * 4096), "%d 12288 /a" % (400 * 4096), "%d 4096 /a" % (700 * 4096)])

    def test_a_file_that_changed_is_listed_as_without_a_recording(self) -> None:
        self.write("nano", b"n" * 40960)
        self.write("same", b"s" * 409600)
        self.write("small", b"1")
        self.write("big", b"1" * (ral.SMALL + 1))
        self.write("gone", b"1")
        rec = self.recording(["same", "nano", "small", "big", "gone"],
                             [(0, 0, 50), (1, 3, 1), (2, 0, 1), (1, 7, 1), (3, 0, 1), (4, 0, 1), (0, 90, 1)])
        self.write("nano", b"N" * 40960)      # the same size
        self.write("small", b"22")
        self.write("big", b"2" * (ral.SMALL + 1))
        (self.root / "gone").unlink()
        lines, said = self.make("full nano\nfull same\n", rec)
        self.assertEqual(lines, ["0 204800 /same", "0 0 /nano", "0 0 /small", "368640 4096 /same"])
        for what in ("nano is not the recorded one: listed as", "small is not the recorded one: listed whole",
                     "big is not the recorded one, and is left out", "gone is recorded, but not in this image"):
            self.assertIn(what, said)

    def test_another_images_recording_is_refused(self) -> None:
        self.write("nano", b"n" * 409600)
        self.write("same", b"s" * 40960)
        rec = self.recording(["nano", "same"], [(0, 0, 11), (1, 0, 10)])
        self.write("nano", b"N" * 409600)
        lines, said = self.make("full nano\n", rec)
        self.assertEqual(lines, ["0 0 /nano"])
        self.assertIn("is refused: only 40 of its 84 KiB are of files this image has", said)

    def test_a_damaged_recording_is_refused(self) -> None:
        self.write("nano", b"n" * 40960)
        good = self.recording(["nano"], [(0, 0, 10)])
        self.assertEqual(self.make("full nano\n", good)[1], "")
        for bad in (good + "0 9 2\n", good + "0 -1 1\n", good + "1 0 1\n", good + "-1 0 1\n", good + "0 0 0\n",
                    good + "0 1\n", good + "0 x 1\n", good.replace("/nano", "nano"), good.replace("/nano", "/../nano"),
                    good.replace("pages 1", "pages 2"), good.replace("\n0 0 10", "")):
            with self.subTest(bad=bad):
                lines, said = self.make("full nano\n", bad)
                self.assertEqual(lines, ["0 0 /nano"])
                self.assertIn("is refused: ", said)

    def test_the_words_for_a_recording(self) -> None:
        for name in ("prop", "nano", "usr/lib/modules/7/kernel/drivers/net/wireless/a/b.ko"):
            self.write(name, b"x" * 8192)
        rec = self.recording(["usr/lib/modules/7/kernel/drivers/net/wireless/a/b.ko", "nano"], [(0, 0, 2), (1, 1, 1)])
        lines, said = self.make("early prop\nfull nano\nnot usr/lib/modules/*/kernel/drivers/net/*\n", rec)
        self.assertEqual(lines, ["0 0 /prop", "4096 4096 /nano"])
        self.assertEqual(said, "")

    def test_a_program_with_only_another_version_text_is_the_same(self) -> None:
        self.write("a", elf(["liba.so"], text=5000))
        was = ral.mark(self.root / "a")
        data = bytearray(elf(["liba.so"], text=5000))
        data[0x5000:0x5007] = b"v2-test"
        self.write("a", bytes(data))
        self.assertEqual(ral.mark(self.root / "a"), was)
        self.write("a", elf(["liba.so"], text=5001))
        self.assertNotEqual(ral.mark(self.root / "a"), was)

    def test_without_a_recording_the_list_is_the_usual_one(self) -> None:
        self.write("nano", b"n")
        src = self.tmp / "src"
        src.write_text("full nano\n", encoding="utf-8")
        with contextlib.redirect_stdout(io.StringIO()) as out, contextlib.redirect_stderr(io.StringIO()) as err:
            self.assertEqual(ral.main([str(self.root), str(src), str(self.tmp / "none.rec")]), 0)
        self.assertEqual(err.getvalue(), "")
        self.assertIn("; no recording", out.getvalue())

    def test_the_files_get_a_second_name_in_the_lists_order(self) -> None:
        self.write("z", b"z" * 40960)
        self.write("icu", b"i" * 409600)
        self.write("a", b"a" * 4096)
        self.write("other", b"o")
        self.write(ral.LINKS + "/0009", b"an earlier device's")
        self.make("full z\n", self.recording(["z", "icu", "a"], [(0, 0, 6), (1, 0, 5), (2, 0, 1)]))
        folder = self.root / ral.LINKS
        self.assertEqual(sorted(p.name for p in folder.iterdir()), ["0000", "0001", "0002"])
        for name, rel in (("0000", "z"), ("0001", "a"), ("0002", "icu")):    # icu: a start reads little of it
            self.assertTrue(os.path.samefile(str(folder / name), str(self.root / rel)), name)

    def test_no_links_is_no_error(self) -> None:
        self.write("a", b"a")
        with mock.patch.object(ral.os, "link", side_effect=OSError("no links here")):
            lines, said = self.make("full a\n", self.recording(["a"], [(0, 0, 1)]))
        self.assertEqual(lines, ["0 0 /a"])
        self.assertIn("are not put next to each other", said)
        self.assertFalse((self.root / ral.LINKS).exists())


@unittest.skipIf(os.name == "nt", "device numbers and inodes as Linux has them")
class RecorderTest(unittest.TestCase):
    """thimsy-record-start, on a small root and the kernel's text for it."""

    HEAD = "# tracer: nop\n#\n# entries-in-buffer/entries-written: %s   #P:4\n#\n"

    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="recorder-"))
        self.addCleanup(shutil.rmtree, str(self.tmp), True)
        for folder in ("run/thimsy/boot", "storage", "sys/kernel/tracing", "sys/kernel/debug", "usr/bin", ".start"):
            (self.tmp / folder).mkdir(parents=True)
        self.tool = self.load(str(self.tmp))
        (self.tmp / "usr/bin/nano").write_bytes(elf([], text=0x20000))
        (self.tmp / "font").write_bytes(b"f" * 10000)
        os.link(str(self.tmp / "font"), str(self.tmp / ".start/0000"))
        self.nano, self.font = (os.lstat(str(self.tmp / p)) for p in ("usr/bin/nano", "font"))

    @staticmethod
    def load(root: str):
        loader = importlib.machinery.SourceFileLoader("record_start", str(RECORDER))
        module = importlib.util.module_from_spec(importlib.util.spec_from_loader("record_start", loader))
        no_cache, sys.dont_write_bytecode = sys.dont_write_bytecode, True
        try:
            with mock.patch.dict(os.environ, {"THIMSY_ROOT": root}):
                loader.exec_module(module)
        finally:
            sys.dont_write_bytecode = no_cache
        return module

    def event(self, st: os.stat_result, what: str, rest: str, dev: str = "") -> str:
        # As linux-7.3.5's include/trace/events/filemap.h prints them.
        sep = " " if what == "add_to_page_cache" else "="
        return "            nano-1234    [002] .....     1.234567: mm_filemap_%s: dev%s%s ino%s%x %s\n" % (
            what, sep, dev or "%d:%d" % (os.major(st.st_dev), os.minor(st.st_dev)), sep, st.st_ino, rest)

    def run_tool(self, *args: str) -> Tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = self.tool.main(list(args))
        return code, out.getvalue(), err.getvalue()

    def record(self, *events: str, counts: str = "9/9") -> Tuple[int, str]:
        (self.tmp / "sys/kernel/tracing/trace").write_text(self.HEAD % counts + "".join(events), encoding="utf-8")
        code, _, err = self.run_tool("read")
        return code, err

    def test_a_start(self) -> None:
        n, f = self.nano, self.font
        code, err = self.record(
            self.event(n, "get_pages", "ofs=0-4095"),
            self.event(n, "fault", "ofs=4096"),                       # touches the last run: one run
            self.event(f, "get_pages", "ofs=0-1048575"),              # more than the file has
            self.event(n, "add_to_page_cache", "pfn=0x1000 ofs=65536 order=2"),
            self.event(n, "fault", "ofs=73728"),                      # in the folio: all four pages
            self.event(n, "fault", "ofs=4096"),                       # again
            self.event(n, "fault", "ofs=0", dev="0:99"),              # another file system's inode of that number
            "            nano-1234    [002] .....     1.3: sched_switch: x\n")
        self.assertEqual((code, err), (0, ""))
        code, out, _ = self.run_tool("print")
        self.assertEqual(code, 0)
        lines = [x for x in out.splitlines() if not x.startswith("# ")]
        self.assertTrue(out.startswith(ral.RECORDING_HEAD + "\n"))
        self.assertEqual(lines, ["file %d %s /usr/bin/nano" % (n.st_size, ral.mark(self.tmp / "usr/bin/nano")),
                                 "file 10000 %s /font" % ral.mark(self.tmp / "font"),
                                 "0 0 2", "1 0 3", "0 16 4"])
        # And the image's side reads it.
        rec = ral.Recording(out)
        self.assertEqual([r for r, _, _ in rec.files], ["usr/bin/nano", "font"])

    def test_both_sides_have_the_same_mark(self) -> None:
        for path in ("usr/bin/nano", "font"):
            self.assertEqual(self.tool.mark(str(self.tmp / path)), ral.mark(self.tmp / path))
        self.assertTrue(ral.mark(self.tmp / "usr/bin/nano").startswith("elf-"))

    def test_lost_events_and_none_are_errors(self) -> None:
        event = self.event(self.nano, "fault", "ofs=0")
        for args, counts, why in (((event,), "9/12", "had room for 9 of 12"), ((), "0/0", "noted nothing")):
            code, err = self.record(*args, counts=counts)
            self.assertEqual(code, 1)
            self.assertIn(why, err)
            self.assertFalse((self.tmp / "run/thimsy/boot/start-pages.txt").exists())

    def test_the_order_for_the_next_start(self) -> None:
        code, out, _ = self.run_tool()
        self.assertEqual(code, 0)
        self.assertIn("Restart the device", out)
        self.assertTrue((self.tmp / "storage/.record-start").exists())
        code, _, err = self.run_tool("print")                          # before the restart
        self.assertEqual(code, 1)
        self.assertIn("Restart the device first", err)
        self.assertEqual(self.run_tool("what")[0], 64)

    def test_a_release_cards_kernel_cannot(self) -> None:
        (self.tmp / "sys/kernel/tracing").rmdir()
        code, _, err = self.run_tool()
        self.assertEqual(code, 1)
        self.assertIn("CONFIG_FTRACE is off", err)
        self.assertFalse((self.tmp / "storage/.record-start").exists())

    def test_the_script_the_tool_and_the_kernel_agree(self) -> None:
        script = (RECORDER.parents[2] / "etc/init.d/S00devlog").read_text(encoding="utf-8")
        self.assertIn('"$RECORD_START" read', script)
        self.assertIn("$R/storage/.record-start", script)
        self.assertIn("thimsy-readahead"[:15], script)
        self.assertNotIn('"thimsy-readahead"', script)                 # the kernel's names have 15 letters
        dev = (LINUX / "board/rk3566/linux-dev.fragment").read_text(encoding="utf-8")
        for option in ("CONFIG_FTRACE=y", "CONFIG_ENABLE_DEFAULT_TRACERS=y", "CONFIG_DEBUG_FS=y"):
            self.assertIn("\n%s\n" % option, dev)


if __name__ == "__main__":
    unittest.main()
