# SPDX-License-Identifier: MIT
"""linux/tools/program_pack.py: the programs leave a card's root, one file each (linux/docs/programs.md 1 to 3).

The roots are small and made here, their ELF files have a dynamic section and nothing else, and post_image_fake_tool.py's
mkfs.erofs and fsck.erofs pack them, in this process. Where a real mkfs.erofs is on PATH one test packs with it.

    py -3.12 -m unittest tests.test_program_pack   (from linux/)
"""
from __future__ import annotations

import contextlib
import hashlib
import io
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple, Union
from unittest import mock

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(LINUX / "tools"))

import elf_deps  # noqa: E402
import gpt_check  # noqa: E402
import post_image_fake_tool as fake  # noqa: E402
import program_pack as pp  # noqa: E402

MIB = 1 << 20


def elf(*needed: str, runpath: str = "", defines: str = "") -> bytes:
    """A small ELF64 with a dynamic section: DT_NEEDED, DT_RUNPATH and one version it defines."""
    words = b"\0"
    tags: List[Tuple[int, int]] = []

    def word(text: str) -> int:
        nonlocal words
        words += text.encode() + b"\0"
        return len(words) - len(text.encode()) - 1

    tags += [(1, word(n)) for n in needed]
    if runpath:
        tags.append((29, word(runpath)))
    version = struct.pack("<HHHHIIIII", 1, 0, 1, 1, 0, 20, 0, word(defines), 0) if defines else b""
    at = 64 + 2 * 56
    version_at = (at + len(words) + 7) & ~7
    dyn_at = (version_at + len(version) + 7) & ~7
    if defines:
        tags += [(0x6FFFFFFC, version_at), (0x6FFFFFFD, 1)]
    dyn = b"".join(struct.pack("<qQ", *t) for t in tags + [(5, at), (0, 0)])
    total = dyn_at + len(dyn)
    out = struct.pack("<16sHHIQQQIHHHHHH", b"\x7fELF\x02\x01\x01" + b"\0" * 9, 3, 183, 1, 0, 64, 0, 0, 64, 56, 2, 0, 0, 0)
    out += struct.pack("<IIQQQQQQ", 1, 5, 0, 0, 0, total, total, 0x1000)
    out += struct.pack("<IIQQQQQQ", 2, 6, dyn_at, dyn_at, dyn_at, len(dyn), len(dyn), 8)
    return ((out + words).ljust(version_at, b"\0") + version).ljust(dyn_at, b"\0") + dyn


LIBC = elf(defines="GLIBC_2.41")


class Link(str):
    """A link's target in a tree's description."""


Files = Dict[str, Union[bytes, str, Link]]


def can_link() -> bool:
    with tempfile.TemporaryDirectory() as d:
        try:
            os.symlink("x", os.path.join(d, "y"))
        except OSError:
            return False
    return True


needs_links = unittest.skipUnless(can_link(), "this user may not make links here")

# Nano needs libbase; the emulator "emu" libemu, which needs libdeep, and libbase; "two" libdeep as well.
ROOT: Files = {
    "usr/lib/libc.so.6": LIBC, "usr/lib/libbase.so.1": elf("libc.so.6"),
    "usr/bin/nano": elf("libbase.so.1", "libc.so.6"), "usr/bin/sh": elf("libc.so.6"),
    "usr/bin/emu": elf("libemu.so.1", "libbase.so.1", "libc.so.6"), "usr/share/emu/a.dat": "a\n",
    "usr/lib/libemu.so.1": elf("libdeep.so.2", "libc.so.6"), "usr/lib/libdeep.so.2": elf("libc.so.6"),
    "usr/bin/two": elf("libdeep.so.2"),
    "usr/share/thimsy/emulators/emu.json": json.dumps(
        {"id": "emu", "launch": {"linux": [{"id": "emu", "argv": ["/usr/bin/emu", "{rom}"]}]}}),
}


def entry(ident: str, *paths: str, **more: Any) -> Dict[str, Any]:
    return dict({"id": ident, "kind": "program", "group": ident, "name": ident.title(), "folder": ident,
                 "paths": list(paths)}, **more)


EMU, TWO = entry("emu", "usr/bin/emu", "usr/share/emu"), entry("two", "usr/bin/two")


class Rig(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="program-pack-"))
        self.addCleanup(shutil.rmtree, str(self.tmp), True)
        self.root, self.out, self.cache = self.tmp / "root", self.tmp / "out", self.tmp / "cache"
        self.tools: List[List[str]] = []
        self.real_tools = False
        patch = mock.patch.object(pp.subprocess, "run", self.tool)
        patch.start()
        self.addCleanup(patch.stop)

    def tool(self, cmd: Sequence[str], check: bool, stdout: Any, **env: Dict[str, str]) -> None:
        self.assertTrue(check)
        self.tools.append(list(cmd))
        code = {"mkfs.erofs": fake.mkfs_erofs, "fsck.erofs": fake.fsck_erofs}[cmd[0]](list(cmd[1:]), **env)
        if code:
            raise subprocess.CalledProcessError(code, cmd)

    def tree(self, where: Path, files: Files) -> Path:
        for rel, what in files.items():
            p = where / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            if isinstance(what, Link):
                os.symlink(str(what), str(p))
                continue
            p.write_bytes(what if isinstance(what, bytes) else what.encode())
            os.chmod(str(p), 0o755 if "bin/" in rel else 0o644)
        return where

    def split(self, programs: Sequence[Dict[str, Any]], files: Optional[Files] = None, *, more: Optional[Files] = None,
              also: Sequence[Files] = (), **table: Any) -> Tuple[int, str]:
        """main's exit code and all it said, on a fresh root of FILES (ROOT) and MORE."""
        shutil.rmtree(str(self.root), ignore_errors=True)
        self.tree(self.root, dict(ROOT if files is None else files, **(more or {})))
        (self.root / "usr/share/thimsy/emulators").mkdir(parents=True, exist_ok=True)
        (self.tmp / "table.json").write_text(json.dumps(dict(table, programs=list(programs))), encoding="utf-8")
        args = ["split", "--root", str(self.root), "--table", str(self.tmp / "table.json"), "--definitions",
                str(self.root / "usr/share/thimsy/emulators"), "--cache", str(self.cache), "--out", str(self.out)]
        for i, extra in enumerate(also):
            args += ["--also", str(self.tree(self.tmp / ("also%d" % i), extra))]
        return self.main(*args)

    def main(self, *args: str) -> Tuple[int, str]:
        said = io.StringIO()
        with contextlib.redirect_stdout(said), contextlib.redirect_stderr(said):
            code = pp.main(list(args))
        return code, said.getvalue()

    def good(self, *args: Any, **more: Any) -> str:
        code, said = self.split(*args, **more)
        self.assertEqual(code, 0, said)
        return said

    def refused(self, what: str, *args: Any, **more: Any) -> None:
        """The build stops and says WHAT; nothing is packed."""
        self.tools.clear()
        code, said = self.split(*args, **more)
        self.assertEqual(code, 1, said)
        self.assertIn(what, said)
        self.assertEqual(self.tools, [])

    def listed(self) -> Dict[str, Dict[str, Any]]:
        return {p["id"]: p for p in json.loads((self.out / "programs.json").read_text(encoding="utf-8"))["programs"]}

    def packed(self, ident: str) -> Dict[str, Any]:
        """What the program's file holds."""
        p = self.listed()[ident]
        path = self.out / "opt" / p["folder"] / p["file"]
        content = fake.read_fake_erofs(str(path))
        self.assertEqual(sorted({f.split("/")[0] for f in content["modes"] if f}), ["usr"])
        return content

    def files(self, ident: str) -> List[str]:
        p = self.packed(ident)
        return sorted(list(p["files"]) + list(p["links"]))

    def left(self) -> List[str]:
        return sorted(p.relative_to(self.root).as_posix() for p in self.root.rglob("*") if p.is_symlink() or p.is_file())


class SplitTest(Rig):
    def test_a_program_takes_its_files_and_the_libraries_only_programs_need(self) -> None:
        said = self.good([EMU, TWO])
        self.assertEqual(self.files("emu"), ["usr/bin/emu", "usr/lib/libdeep.so.2", "usr/lib/libemu.so.1",
                                             "usr/share/emu/a.dat"])
        self.assertEqual(self.files("two"), ["usr/bin/two", "usr/lib/libdeep.so.2"])   # its own copy
        self.assertEqual(self.left(), ["usr/bin/nano", "usr/bin/sh", "usr/lib/libbase.so.1", "usr/lib/libc.so.6",
                                       "usr/share/thimsy/emulators/emu.json", "usr/share/thimsy/programs.json",
                                       "usr/share/thimsy/programs.sha256"])
        self.assertFalse((self.root / "usr/share/emu").exists())
        self.assertIn("/usr/lib/libdeep.so.2 goes with emu, two\n", said)
        self.assertIn("2 libraries go, 1 of them into more than one program", said)
        self.assertEqual(self.listed()["emu"]["provides"], ["/usr/bin/emu"])
        self.assertEqual(self.listed()["two"]["provides"], [])

    @unittest.skipIf(os.name == "nt", "Windows has no such modes")
    def test_modes(self) -> None:
        self.good([EMU])
        modes = self.packed("emu")["modes"]
        self.assertEqual({k: modes[k] for k in ("", "usr", "usr/bin", "usr/bin/emu", "usr/share/emu/a.dat")},
                         {"": "755", "usr": "755", "usr/bin": "755", "usr/bin/emu": "755", "usr/share/emu/a.dat": "644"})

    def test_a_library_nothing_needs_stays_and_is_named(self) -> None:
        said = self.good([EMU], more={"usr/lib/libalone.so.1": elf("libdeep.so.2")})
        self.assertIn("nothing needs /usr/lib/libalone.so.1, which stays", said)
        self.assertIn("usr/lib/libdeep.so.2", self.left())      # what it needs stays with it
        self.assertNotIn("usr/lib/libdeep.so.2", self.files("emu"))

    def test_keep_holds_a_library_opened_by_name(self) -> None:
        self.good([EMU], keep=["libemu.so*"])
        self.assertEqual(self.files("emu"), ["usr/bin/emu", "usr/share/emu/a.dat"])
        self.assertIn("usr/lib/libemu.so.1", self.left())
        self.assertIn("usr/lib/libdeep.so.2", self.left())

    def test_libraries_a_program_opens_by_name_go_with_it(self) -> None:
        """What a port of PortMaster's may need is in no program's DT_NEEDED."""
        self.good([EMU, dict(TWO, libraries=["libemu.so*"])])
        self.assertEqual(self.files("two"), ["usr/bin/two", "usr/lib/libdeep.so.2", "usr/lib/libemu.so.1"])
        self.good([EMU, dict(TWO, libraries=["libbase.so*"])])     # Nano needs it: the system's own is found
        self.assertNotIn("usr/lib/libbase.so.1", self.files("two"))

    def test_a_library_the_bluetooth_pack_needs_stays(self) -> None:
        self.good([EMU, TWO], also=[{"usr/libexec/bluetooth/bluetoothd": elf("libdeep.so.2")}])
        self.assertIn("usr/lib/libdeep.so.2", self.left())
        self.assertEqual(self.files("two"), ["usr/bin/two"])

    @needs_links
    def test_a_librarys_links_go_with_it(self) -> None:
        self.good([EMU], more={"usr/lib/libemu.so.1": Link("libemu.so.1.2"), "usr/lib/libemu.so.1.2": elf("libc.so.6"),
                               "usr/lib/libemu.so": Link("libemu.so.1")})
        self.assertEqual(self.packed("emu")["links"], {"usr/lib/libemu.so.1": "libemu.so.1.2",
                                                       "usr/lib/libemu.so": "libemu.so.1"})
        self.assertEqual([f for f in self.left() if "libemu" in f], [])
        self.good([EMU], keep=["libemu.so"], more={"usr/lib/libemu.so.1": Link("libemu.so.1.2"),
                                                   "usr/lib/libemu.so.1.2": elf("libc.so.6"),
                                                   "usr/lib/libemu.so": Link("libemu.so.1")})
        self.assertEqual([f for f in self.left() if "libemu" in f],
                         ["usr/lib/libemu.so", "usr/lib/libemu.so.1", "usr/lib/libemu.so.1.2"])

    def test_drop_and_the_empty_folders_that_stay(self) -> None:
        self.good([dict(EMU, paths=EMU["paths"] + ["!usr/share/emu/kept"])], drop=["usr/bin/two"],
                  folders=["usr/share/emu/shaders"], more={"usr/share/emu/kept": "k\n"})
        self.assertIn("usr/share/emu/kept", self.left())
        self.assertNotIn("usr/share/emu/kept", self.files("emu"))
        self.assertNotIn("usr/bin/two", self.left())
        self.assertEqual(os.listdir(str(self.root / "usr/share/emu/shaders")), [])

    def test_the_list(self) -> None:
        build = self.tmp / "build"
        for n in ("emu-1.2.3", "emu-extra-9.9", "two-" + "0123456789" * 4):
            (build / n).mkdir(parents=True)
        self.good([])     # makes the root's folders for the definitions
        self.tree(self.root, ROOT)
        programs = [dict(TWO, package="two", folder="two/parts"), dict(EMU, package="emu", **{"with": ["two"]})]
        (self.tmp / "table.json").write_text(json.dumps({"programs": programs}), encoding="utf-8")
        code, said = self.main("split", "--root", str(self.root), "--table", str(self.tmp / "table.json"),
                               "--definitions", str(self.root / "usr/share/thimsy/emulators"), "--tier-build",
                               str(build), "--cache", str(self.cache), "--out", str(self.out))
        self.assertEqual(code, 0, said)
        text = (self.out / "programs.json").read_bytes()
        both = json.loads(text)
        self.assertEqual(text, (json.dumps(both, indent=2, sort_keys=True, ensure_ascii=False) + "\n").encode())
        self.assertEqual(text, (self.root / "usr/share/thimsy/programs.json").read_bytes())
        self.assertEqual(both["format"], 1)
        self.assertEqual([p["id"] for p in both["programs"]], ["emu", "two"])
        emu, two = both["programs"]
        self.assertEqual((emu["version"], two["version"], emu["with"]), ("1.2.3", "0123456789", ["two"]))
        self.assertEqual(sorted(emu), sorted(["id", "kind", "group", "name", "version", "folder", "file", "size",
                                              "sha256", "data_blocks", "root", "provides", "with"]))
        for p in (emu, two):
            data = (self.out / "opt" / p["folder"] / p["file"]).read_bytes()
            self.assertEqual((len(data), hashlib.sha256(data).hexdigest()), (p["size"], p["sha256"]))
            self.assertEqual(p["file"], "%s-%s.img" % (p["id"], p["sha256"][:12]))
        sums = (self.out / "programs.sha256").read_bytes()
        self.assertEqual(sums, ("".join("%s  %s/%s\n" % (p["sha256"], p["folder"], p["file"])
                                        for p in (emu, two))).encode())
        self.assertEqual(sums, (self.root / "usr/share/thimsy/programs.sha256").read_bytes())


class CoreTest(Rig):
    CORES = entry("core-*", "usr/lib/libretro/*", kind="core", group="retroarch", folder="retroarch/cores",
                  package="libretro-*")
    FRONT = entry("retroarch", "usr/bin/retroarch")
    MORE: Files = {"usr/bin/retroarch": elf("libfront.so.1"), "usr/lib/libfront.so.1": elf("libc.so.6"),
                   "usr/lib/libretro/mgba_libretro.so": elf("libfront.so.1"),
                   "usr/lib/libretro/pcsx_rearmed_libretro.so": elf("libc.so.6"),
                   "usr/share/libretro/info/mgba_libretro.info": 'display_name = "x"\ncorename = "mGBA"\n'}

    def test_each_core_is_a_program(self) -> None:
        self.good([self.CORES, self.FRONT], more=self.MORE)
        got = self.listed()
        self.assertEqual(sorted(got), ["core-mgba", "core-pcsx_rearmed", "retroarch"])
        self.assertEqual([got["core-mgba"][k] for k in ("name", "kind", "group", "folder", "provides")],
                         ["mGBA", "core", "retroarch", "retroarch/cores", ["/usr/lib/libretro/mgba_libretro.so"]])
        self.assertEqual(got["core-pcsx_rearmed"]["name"], "pcsx_rearmed")      # it has no info file
        self.assertIn("usr/share/libretro/info/mgba_libretro.info", self.left())
        # RetroArch's file is mounted with a core's, but another program may need the library without it.
        self.assertIn("usr/lib/libfront.so.1", self.files("core-mgba"))

    def test_a_core_is_held_against_retroarchs_file(self) -> None:
        """RetroArch's own library in its own folder: right for a core, missing for any other program."""
        front = dict(self.FRONT, paths=["usr/bin/retroarch", "usr/lib/front"])
        more = dict(self.MORE, **{"usr/lib/front/libonly.so": elf("libc.so.6"),
                                  "usr/lib/libretro/mgba_libretro.so": elf("libonly.so")})
        self.good([self.CORES, front], more=more)
        self.refused("two: usr/bin/two needs libonly.so, which is neither in the tree nor in the target",
                     [self.CORES, front, TWO], more=dict(more, **{"usr/bin/two": elf("libonly.so")}))

    @needs_links
    @unittest.skipIf(os.name == "nt", "names that differ in case alone")
    def test_names_that_differ_in_case_alone_are_one_core(self) -> None:
        self.good([self.CORES, self.FRONT], more=dict(self.MORE, **{
            "usr/lib/libretro/DoubleCherryGB_libretro.so": elf("libc.so.6"),
            "usr/lib/libretro/doublecherrygb_libretro.so": Link("DoubleCherryGB_libretro.so")}))
        self.assertEqual(self.listed()["core-doublecherrygb"]["provides"], [
            "/usr/lib/libretro/DoubleCherryGB_libretro.so", "/usr/lib/libretro/doublecherrygb_libretro.so"])

    def test_another_file_in_the_cores_folder(self) -> None:
        self.refused("usr/lib/libretro/README is not a core's file", [self.CORES, self.FRONT],
                     more=dict(self.MORE, **{"usr/lib/libretro/README": "x\n"}))


class StopTest(Rig):
    """linux/docs/programs.md 3.2: each reason the build stops, by name."""

    def test_a_glob_that_finds_nothing(self) -> None:
        self.refused("emu: nothing is named usr/bin/emulator", [dict(EMU, paths=["usr/bin/emulator"])])
        self.refused("emu: nothing is named !usr/share/emu/old", [dict(EMU, paths=EMU["paths"] + ["!usr/share/emu/old"])])
        self.refused("drop: nothing is named usr/bin/old*", [EMU], drop=["usr/bin/old*"])
        self.assertIn("usr/bin/emu", self.left())      # the root is as it was

    def test_a_glob_outside_usr(self) -> None:
        for path in ("etc/emu.conf", "/usr/bin/emu", "usr/../etc/x", "!etc/x"):
            self.refused("%s is not under usr/" % path, [dict(EMU, paths=[path])])

    def test_two_entries_with_one_file(self) -> None:
        self.refused("usr/bin/emu is in emu and in two", [EMU, dict(TWO, paths=["usr/bin/emu"])])
        self.refused("usr/bin/emu is in emu and in drop", [EMU], drop=["usr/bin/emu"])

    def test_a_table_that_is_not_right(self) -> None:
        self.refused("emu is there twice", [EMU, EMU])
        self.refused("emu goes with shaders, which is not in the table", [dict(EMU, **{"with": ["shaders"]})])
        self.refused("emu: its group games is no program", [dict(EMU, group="games")])
        self.refused("emu: its kind or folder is not allowed", [dict(EMU, folder="../emu")])
        self.refused("emu: its kind or folder is not allowed", [dict(EMU, kind="game")])
        self.refused("emu has no paths", [dict(EMU, paths=[])])
        self.refused("Emu: not an id, or no name", [dict(EMU, id="Emu")])

    def test_a_program_of_the_system_that_needs_what_left(self) -> None:
        own = dict(EMU, paths=EMU["paths"] + ["usr/lib/libemu.so.1"])
        self.refused("/usr/bin/tool needs libemu.so.1, which left with emu", [own],
                     more={"usr/bin/tool": elf("libemu.so.1")})
        self.refused("/usr/bin/btd needs libemu.so.1, which left with emu", [own],
                     also=[{"usr/bin/btd": elf("libemu.so.1")}])

    def test_a_script_of_the_system_whose_program_left(self) -> None:
        for line in ("#!/usr/bin/emu -x", "#! /usr/bin/env -S LANG=C emu", "#!/bin/emu"):
            self.refused("/usr/libexec/list is run by /usr/bin/emu, which left with emu", [EMU],
                         more={"usr/libexec/list": line + "\nx\n"})
        self.good([EMU], more={"usr/libexec/list": "#!/bin/sh\nx\n"})

    @needs_links
    def test_a_link_of_the_system_to_what_left(self) -> None:
        self.refused("/usr/bin/other is a link to /usr/bin/emu, which left", [EMU], more={"usr/bin/other": Link("emu")})
        self.refused("/etc/emu is a link to /usr/share/emu, which left", [EMU], more={"etc/emu": Link("../usr/share/emu")})
        # One that leads nowhere on the computer that builds is not the split's.
        self.good([EMU], more={"etc/localtime": Link("/storage/.config/thimsy/localtime")})

    def test_a_program_that_needs_a_library_that_is_nowhere(self) -> None:
        self.refused("emu: usr/bin/emu needs libgone.so.3, which is neither in the tree nor in the target", [EMU],
                     more={"usr/bin/emu": elf("libgone.so.3")})

    @unittest.skipIf(os.name == "nt", "Windows has no such modes")
    def test_a_definitions_program_that_may_not_be_run(self) -> None:
        self.refused("emu starts /usr/lib/emu/start, which may not be run",
                     [dict(EMU, paths=["usr/lib/emu", "usr/bin/emu"])],
                     more={"usr/lib/emu/start": elf("libc.so.6"), "usr/share/thimsy/emulators/emu.json": json.dumps(
                         {"launch": {"linux": [{"argv": ["/usr/lib/emu/start"]}]}})})

    def test_a_file_that_differs_when_read_back(self) -> None:
        def unpack(cmd: Sequence[str], check: bool, stdout: Any) -> None:
            self.tool(cmd, check, stdout)
            if cmd[0] == "fsck.erofs":
                (Path(cmd[1].split("=", 1)[1]) / "usr/bin/emu").write_bytes(b"other")

        with mock.patch.object(pp.subprocess, "run", unpack):
            code, said = self.split([EMU])
        self.assertEqual(code, 1)
        self.assertIn("emu: read back, the packed file differs from what went in", said)
        self.assertFalse((self.root / "usr/share/thimsy/programs.json").exists())

    def test_a_tool_that_fails(self) -> None:
        with mock.patch.object(fake, "mkfs_erofs", lambda args: 1):
            code, said = self.split([EMU])
        self.assertEqual(code, 1, said)
        self.assertIn("mkfs.erofs", said)

    def test_usage_and_a_table_that_cannot_be_read(self) -> None:
        self.assertEqual(self.main()[0], 2)
        self.assertEqual(self.main("split", "--root", str(self.tmp), "--table", str(self.tmp / "none"), "--definitions",
                                   str(self.tmp), "--cache", str(self.cache), "--out", str(self.out))[0], 2)


class SameBytesTest(Rig):
    """An unchanged program keeps its name, or every update carries all of them."""

    def names(self) -> List[str]:
        return [p["file"] for p in self.listed().values()]

    def test_the_same_tree_on_another_day(self) -> None:
        self.good([EMU, TWO])
        first = {p.name: p.read_bytes() for p in self.out.rglob("*") if p.is_file()}
        options = [a for c in self.tools if c[0] == "mkfs.erofs" for a in c[1:-2]]
        shutil.rmtree(str(self.cache))
        self.out = self.tmp / "elsewhere"

        def dated(where: Path, files: Files) -> Path:
            for p in Rig.tree(self, where, files).rglob("*"):
                if not p.is_symlink():
                    os.utime(str(p), (1, 1))
            return where

        # Not another SOURCE_DATE_EPOCH: mkfs.erofs puts it in the file (Buildroot's version has one, TODO.md).
        with mock.patch.object(self, "tree", dated), mock.patch.dict(os.environ, {"THIMSY_COMMIT": "abc"}):
            self.good([TWO, EMU], more={"usr/share/thimsy/build.props": "ro.thimsy.commit=abc\n"})
        self.assertEqual({p.name: p.read_bytes() for p in self.out.rglob("*") if p.is_file()}, first)
        again = [a for c in self.tools if c[0] == "mkfs.erofs" for a in c[1:-2]][len(options):]
        self.assertEqual(sorted(again), sorted(options))
        self.assertIn("-T1767225600", options)

    def test_another_content_mode_or_library_is_another_file(self) -> None:
        self.good([EMU])
        seen = self.names()
        for change in ({"usr/share/emu/a.dat": "b\n"}, {"usr/share/emu/b.dat": "a\n"},
                       {"usr/lib/libemu.so.1": elf("libdeep.so.2", "libbase.so.1")}):
            self.good([EMU], more=change)
            seen += self.names()
        self.assertEqual(len(set(seen)), 4)

    def test_the_cache(self) -> None:
        self.good([EMU, TWO])
        first = self.names()
        self.tools.clear()
        self.good([EMU, TWO])
        self.assertEqual((self.names(), self.tools), (first, []))      # nothing is packed again
        self.good([EMU, TWO], more={"usr/share/emu/a.dat": "b\n"})
        self.assertEqual([c[0] for c in self.tools], ["mkfs.erofs", "fsck.erofs"])
        self.assertEqual(self.names()[1], first[1])
        self.assertEqual(len(list(self.cache.iterdir())), 4)           # two files, two facts: the old emu went

    def test_a_damaged_file_in_the_cache_is_made_again(self) -> None:
        self.good([EMU])
        first = self.names()
        image = next(self.cache.glob("*.img"))
        for at in (100, os.path.getsize(str(image)) - 1):
            data = bytearray(image.read_bytes())
            data[at] ^= 1
            image.unlink()      # the last run's OUT may be a second name of it
            image.write_bytes(bytes(data))
            self.good([EMU])
            self.assertEqual(self.names(), first)
        (self.cache / "0123.img.new").write_bytes(b"cut")               # a build that was stopped
        next(self.cache.glob("*.json")).write_text("{", encoding="utf-8")
        self.good([EMU])
        self.assertEqual((self.names(), len(list(self.cache.iterdir()))), (first, 2))

    @needs_links
    @unittest.skipUnless(shutil.which("mkfs.erofs") and shutil.which("fsck.erofs"), "no erofs-utils on PATH")
    def test_with_the_real_tools(self) -> None:
        with mock.patch.object(pp.subprocess, "run", REAL_RUN):
            files = dict(ROOT, **{"usr/share/emu/big": os.urandom(1000) * 3000, "usr/share/emu/link": Link("big"),
                                  "usr/share/emu/none/x": "x"})
            self.good([EMU, TWO], files=files)
            first = {p.name: p.read_bytes() for p in (self.out / "opt").rglob("*.img")}
            shutil.rmtree(str(self.cache))
            self.good([EMU, TWO], files=files)
            self.assertEqual({p.name: p.read_bytes() for p in (self.out / "opt").rglob("*.img")}, first)


REAL_RUN = subprocess.run


def java_21() -> bool:
    if os.name == "nt" or not all(shutil.which(t) for t in ("java", "javac", "jar", "jlink", "mkfs.erofs", "fsck.erofs")):
        return False
    said = REAL_RUN(["java", "-version"], stderr=subprocess.PIPE, universal_newlines=True).stderr
    return re.search(r'version "21\b', said) is not None


class ClassArchiveTest(Rig):
    """hakuX's Java class archives (CU-HAKUX-LINUX-9): its file has their time, and only one Java takes is made."""
    APP = "usr/lib/hakux"
    WHEN = 1766000000
    HAKUX = entry("hakux", "usr/lib/hakux", classes="usr/lib/hakux/lib/classes")
    JARS = {"a.jar": b"a" * 901, "b.jar": b"b" * 593}
    MODULES = b"m" * 4000

    def archive(self, when: int = WHEN, **sizes: int) -> bytes:
        """What of a dynamic archive counts: each file's time and size as Java's SharedClassPathEntry has them, its name."""
        out = b"\0" * 24 + struct.pack("<qq", 0, len(self.MODULES)) + b"/usr/lib/hakux/runtime/lib/modules\0"
        for name, data in self.JARS.items():
            out += struct.pack("<Qqq", 1, when, sizes.get(name[0], len(data)))
            out += b"/%s/lib/app/%s\0" % (self.APP.encode(), name.encode())
        return out

    def release(self, **more: Union[bytes, str]) -> Files:
        """hakuX's files; MORE replaces lib/classes' (made_for, library, prepare)."""
        files: Files = {"%s/lib/app/%s" % (self.APP, n): d for n, d in self.JARS.items()}
        files[self.APP + "/runtime/lib/modules"] = self.MODULES
        files[self.APP + "/lib/classes/made-for"] = more.get("made_for", "%d /usr/lib/hakux\n" % self.WHEN)
        for mode in ("library", "prepare"):
            files["%s/lib/classes/%s.jsa" % (self.APP, mode)] = more.get(mode, self.archive())
        return files

    def times(self) -> Dict[str, str]:
        """The -T option each program was packed with, by its -U."""
        return {c[-3]: next(a for a in c if a.startswith("-T")) for c in self.tools if c[0] == "mkfs.erofs"}

    def not_packed(self, what: str, more: Files) -> None:
        shutil.rmtree(str(self.cache), ignore_errors=True)
        code, said = self.split([EMU, self.HAKUX], more=more)
        self.assertEqual(code, 1, said)
        self.assertIn(what, said)
        self.assertFalse((self.root / "usr/share/thimsy/programs.json").exists())
        self.assertEqual([p for p in self.cache.glob("*.json")
                          if (self.cache / (p.stem + ".img")).stat().st_size and b"hakux" in
                          (self.cache / (p.stem + ".img")).read_bytes()], [])      # nor taken by the next run

    def test_a_release_without_archives_is_packed_as_before(self) -> None:
        """hakuX 1.3.0: the same options, so the same bytes and no update."""
        more: Files = {self.APP + "/lib/app/a.jar": b"a"}
        said = self.good([EMU, self.HAKUX], more=more)
        self.assertIn("hakux: no class archives in its release", said)
        self.assertEqual(set(self.times().values()), {"-T1767225600"})
        first = self.listed()["hakux"]["sha256"]
        shutil.rmtree(str(self.cache))
        self.good([EMU, {k: v for k, v in self.HAKUX.items() if k != "classes"}], more=more)
        self.assertEqual(self.listed()["hakux"]["sha256"], first)

    def test_the_archives_time_for_hakux_alone(self) -> None:
        """Buildroot's SOURCE_DATE_EPOCH, which mkfs.erofs takes over its -T, is kept from hakuX's; the others are as
        they were."""
        with mock.patch.dict(os.environ, {"SOURCE_DATE_EPOCH": "1794940300"}):
            said = self.good([EMU, self.HAKUX], more=self.release())
        self.assertIn("hakux: class archives for the time 1766000000", said)
        self.assertEqual(sorted(self.times().values()), ["-T1766000000", "-T1767225600"])
        self.assertEqual(self.packed("hakux")["time"], self.WHEN)
        self.assertEqual(self.packed("emu")["time"], 1794940300)

    def test_the_same_release_is_the_same_file(self) -> None:
        self.good([self.HAKUX], more=self.release())
        first = self.listed()["hakux"]
        shutil.rmtree(str(self.cache))
        with mock.patch.dict(os.environ, {"SOURCE_DATE_EPOCH": "1"}):
            self.good([self.HAKUX], more=self.release())
        self.assertEqual(self.listed()["hakux"], first)
        self.tools.clear()
        self.good([self.HAKUX], more=self.release())
        self.assertEqual(self.tools, [])         # from the cache
        self.good([self.HAKUX], more=self.release(made_for="1766000001 /usr/lib/hakux\n", library=self.archive(1766000001),
                                                  prepare=self.archive(1766000001)))
        self.assertNotEqual(self.listed()["hakux"]["file"], first["file"])

    def test_a_made_for_that_is_not_right(self) -> None:
        for said in ("1766000000 /opt/hakux\n", "1766000000\n", "soon /usr/lib/hakux\n", "1766000000 /usr/lib/hakux",
                     "-5 /usr/lib/hakux\n", ""):
            self.not_packed("lib/classes/made-for says %r" % said, self.release(made_for=said))

    def test_archives_made_with_another_time(self) -> None:
        self.not_packed("prepare.jsa was not made with a usr/lib/hakux/lib/app/a.jar of 901 bytes and the time 1766000000",
                        self.release(prepare=self.archive(1766000060)))

    def test_a_file_of_another_size(self) -> None:
        self.not_packed("library.jsa was not made with a usr/lib/hakux/lib/app/b.jar of 593 bytes",
                        self.release(library=self.archive(b=594)))
        self.not_packed("library.jsa was not made with a usr/lib/hakux/runtime/lib/modules of 9 bytes",
                        dict(self.release(), **{self.APP + "/runtime/lib/modules": b"repacked!"}))

    def test_a_jar_more_or_less(self) -> None:
        self.not_packed("library.jsa was not made with a usr/lib/hakux/lib/app/aa.jar",
                        dict(self.release(), **{self.APP + "/lib/app/aa.jar": b"new"}))
        less = self.release()
        del less[self.APP + "/lib/app/b.jar"]
        self.not_packed("library.jsa wants b.jar, which is not there", less)

    def test_a_folder_without_an_archive(self) -> None:
        files = {k: v for k, v in self.release().items() if not k.endswith(".jsa")}
        self.not_packed("usr/lib/hakux/lib/classes has no archive", files)

    def test_times_that_were_lost_in_the_packing(self) -> None:
        """As with a mkfs.erofs that takes another time over -T."""
        real = fake.mkfs_erofs
        with mock.patch.object(fake, "mkfs_erofs",
                               lambda args, env: real(args, dict(env, SOURCE_DATE_EPOCH="1767225600"))):
            self.not_packed("usr/lib/hakux/lib/app/a.jar has the time 1767225600, the class archives want 1766000000",
                            self.release())

    @unittest.skipUnless(java_21(), "no Java 21 (JDK) and erofs-utils on PATH")
    def test_java_takes_what_is_packed(self) -> None:
        """A real archive through the real tools: Java starts from it (-Xshare:on ends when it is refused) with its own
        time, and does not with the other programs'. That the check finds the real one's facts is in it too."""
        def run(*cmd: str) -> str:
            p = REAL_RUN(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True, timeout=120)
            return "%d\n%s" % (p.returncode, p.stdout)

        tree = self.tmp / "tree"
        app = tree / self.APP
        for d in ("lib/app", "lib/classes"):
            (app / d).mkdir(parents=True)
        for name, body in (("A", "public static void main(String[] a) { System.out.println(new B()); }"), ("B", "")):
            (self.tmp / (name + ".java")).write_text("public class %s { %s }\n" % (name, body))
        for cmd in (["javac", "-d", str(self.tmp), str(self.tmp / "A.java"), str(self.tmp / "B.java")],
                    ["jar", "cf", str(app / "lib/app/a.jar"), "-C", str(self.tmp), "A.class"],
                    ["jar", "cf", str(app / "lib/app/b.jar"), "-C", str(self.tmp), "B.class"],
                    ["jlink", "--add-modules", "java.base", "--strip-debug", "--generate-cds-archive", "--output",
                     str(app / "runtime")]):
            self.assertEqual(run(*cmd)[:2], "0\n", cmd)

        def java(where: Path, *options: str) -> str:
            jars = ":".join(str(where / self.APP / "lib/app" / n) for n in ("a.jar", "b.jar"))
            return run(str(where / self.APP / "runtime/bin/java"), *(list(options) + ["-cp", jars, "A"]))

        for jar in (app / "lib/app").iterdir():
            os.utime(str(jar), (self.WHEN, self.WHEN))
        made = java(tree, "-XX:ArchiveClassesAtExit=%s" % (app / "lib/classes/library.jsa"))
        self.assertTrue((app / "lib/classes/library.jsa").is_file(), made)
        (app / "lib/classes/made-for").write_text("%d /usr/lib/hakux\n" % self.WHEN)
        for classes, taken in ((self.HAKUX["classes"], True), ("", False)):
            with mock.patch.object(pp.subprocess, "run", REAL_RUN), contextlib.redirect_stdout(io.StringIO()), \
                    mock.patch.dict(os.environ, {"SOURCE_DATE_EPOCH": "1794940300"} if taken else {}):
                self.cache.mkdir(exist_ok=True)
                image = pp.pack("hakux", str(tree), str(self.cache), classes).path
                back = self.tmp / "back"
                back.mkdir()
                REAL_RUN(["fsck.erofs", "--extract=%s" % back, "--overwrite", "--preserve-perms", image], check=True,
                         stdout=subprocess.DEVNULL)
            shutil.rmtree(str(tree))        # Java looks where the jars were when the archive was made
            back.rename(tree)
            said = java(tree, "-Xshare:on", "-Xlog:class+load",
                        "-XX:SharedArchiveFile=%s" % (app / "lib/classes/library.jsa"))
            self.assertEqual("B source: shared objects file (top)" in said, taken, said[-2000:])
            self.assertEqual(said[:2] == "0\n", taken, said[-2000:])


class HashTreeTest(Rig):
    """dm-verity's own layout. (A kernel's dm-verity has read all 40 files of a real system: programs.md 11.)"""

    def verity(self, blocks: List[bytes]) -> Tuple[bytes, str]:
        path = self.tmp / "data"
        path.write_bytes(b"".join(blocks))
        return pp.verity_tree(str(path), len(blocks))

    def test_levels(self) -> None:
        def h(data: bytes) -> bytes:
            return hashlib.sha256(data).digest()

        data = [bytes([i]) * 4096 for i in range(130)]
        self.assertEqual(self.verity(data[:1]), (b"", h(data[0]).hex()))       # one block needs no tree
        two = (h(data[0]) + h(data[1])).ljust(4096, b"\0")
        self.assertEqual(self.verity(data[:2]), (two, h(two).hex()))
        full = b"".join(h(d) for d in data[:128])
        self.assertEqual(self.verity(data[:128]), (full, h(full).hex()))       # 128 digests fill a block
        rest = (h(data[128]) + h(data[129])).ljust(4096, b"\0")
        top = (h(full) + h(rest)).ljust(4096, b"\0")
        self.assertEqual(self.verity(data), (top + full + rest, h(top).hex()))  # the top level first

    def test_a_tree_that_does_not_fit(self) -> None:
        tree, root = self.verity([b"a" * 4096, b"b" * 4096])
        path = self.tmp / "file"
        good = b"a" * 4096 + b"b" * 4096 + tree
        path.write_bytes(good)
        self.assertEqual(pp.check_file(str(path), 2), (str(path), len(good), hashlib.sha256(good).hexdigest(), 2, root))
        for bad in (good[:-1], good + b"\0", b"c" + good[1:], good[:-4096] + b"c" + good[-4095:]):
            path.write_bytes(bad)
            with self.assertRaises(pp.Refused):
                pp.check_file(str(path), 2)


class VersionTest(Rig):
    def test_version_of(self) -> None:
        build = self.tmp / "build"
        for name, when in (("emu-1.0", 10), ("emu-1.1", 30), ("emu-1.2", 20), ("emu-tools-7", 40), ("emu-custom", 50)):
            stamp = build / name / ".stamp_target_installed"
            stamp.parent.mkdir(parents=True)
            stamp.write_text("")
            os.utime(str(stamp), (when, when))
        (build / "emu-9.9").mkdir()                # unpacked, never installed
        self.assertEqual(pp.version_of("emu", str(build)), "1.1")
        self.assertEqual(pp.version_of("other", str(build)), "")
        self.assertEqual(pp.version_of("emu", None), "")
        self.assertEqual(pp.version_of("", str(build)), "")


class BundleTest(Rig):
    def make(self, games_start: int = 810) -> Tuple[int, str]:
        return self.main("bundle", "--opt", str(self.tmp / "opt"), "--packins", str(self.tmp / "packins"),
                         "--games-start", str(games_start), "-o", str(self.tmp / "bundle.img"), "--conf",
                         str(self.tmp / "bundle.conf"), "--guard", str(self.tmp / "guard.img"))

    def setUp(self) -> None:
        super().setUp()
        self.tree(self.tmp / "opt", {"emu/emu-0123.img": b"e" * 200000, "retroarch/cores/core-x-1.img": b"x"})
        self.tree(self.tmp / "packins", {"ROMs/gb/free.gb": b"g" * 131072, "ROMs/nes/x/y.nes": b"",
                                         "ES-DE/gamelists/gb/gamelist.xml": "<gameList/>\n", "other/z": "no\n"})

    def test_what_is_in_it(self) -> None:
        code, said = self.make()
        self.assertEqual(code, 0, said)
        data = (self.tmp / "bundle.img").read_bytes()
        conf = gpt_check.read_bundle_conf(str(self.tmp / "bundle.conf"))
        self.assertEqual((len(data) % MIB, len(data)), (0, conf["bundle.size"]))
        self.assertEqual(hashlib.sha256(data[MIB:]).hexdigest(), conf["bundle.id"])
        self.assertEqual(data[:MIB], b"THIMSYBUNDLE1\nid=%s\n" % conf["bundle.id"].encode() + b"\0" * (MIB - 82))
        with tarfile.open(fileobj=io.BytesIO(data[MIB:])) as tar:
            members = tar.getmembers()
            self.assertEqual(tar.extractfile("ROMs/gb/free.gb").read(), b"g" * 131072)
        names = [m.name for m in members]
        self.assertEqual(names, [
            "Linux", "Linux/opt", "Linux/opt/emu", "Linux/opt/retroarch", "Linux/opt/emu/emu-0123.img",
            "Linux/opt/retroarch/cores", "Linux/opt/retroarch/cores/core-x-1.img",
            "ROMs", "ROMs/gb", "ROMs/nes", "ROMs/gb/free.gb", "ROMs/nes/x", "ROMs/nes/x/y.nes",
            "ES-DE", "ES-DE/gamelists", "ES-DE/gamelists/gb", "ES-DE/gamelists/gb/gamelist.xml"])
        for m in members:
            self.assertEqual((m.uid, m.gid, m.uname, m.gname, m.mtime, m.mode),
                             (0, 0, "", "", 1767225600, 0o755 if m.isdir() else 0o644), m.name)
            if "/" in m.name:
                self.assertLess(names.index(m.name.rsplit("/", 1)[0]), names.index(m.name))

    def test_where_it_starts(self) -> None:
        self.make()
        conf = gpt_check.read_bundle_conf(str(self.tmp / "bundle.conf"))
        # 200000 takes two clusters of 128 KiB, 1 and 131072 and the list of games one each, an empty file none.
        self.assertEqual(conf["bundle.copy"], 5 * 131072)
        self.assertEqual(conf["bundle.start"], 948 * 2048)      # 810 + 72 + 1 + 64, up to whole 4 MiB
        guard = (self.tmp / "guard.img").read_bytes()
        self.assertEqual(guard, gpt_check.guard_bytes(conf))
        text = "THIMSYCARD1\nbundle.start=%d\nbundle.size=%d\nbundle.id=%s\n" % (
            conf["bundle.start"], conf["bundle.size"], conf["bundle.id"])
        self.assertEqual(guard, text.encode().ljust(512, b"\0") + b"THIMSY NEW CARD\n" * 4064)
        self.assertEqual(len(guard), 65536)

    def test_twice_the_same(self) -> None:
        outputs = [self.tmp / n for n in ("bundle.img", "bundle.conf", "guard.img")]
        self.make()
        first = [p.read_bytes() for p in outputs]
        for p in list((self.tmp / "opt").rglob("*")):
            os.utime(str(p), (5, 5))
        self.make()
        self.assertEqual([p.read_bytes() for p in outputs], first)

    @needs_links
    def test_no_links(self) -> None:
        os.symlink("free.gb", str(self.tmp / "packins/ROMs/gb/same.gb"))
        code, said = self.make()
        self.assertEqual(code, 1)
        self.assertIn("same.gb is a link", said)


class ShippedTableTest(Rig):
    """linux/tools/programs.json itself. Its globs are held against a real root by each build of a card."""

    def test_the_table(self) -> None:
        table = pp.read_table(str(LINUX / "tools/programs.json"))
        self.assertEqual(set(table), {"programs", "keep", "drop", "drop_dev", "folders"})
        ids = [e["id"] for e in table["programs"]]
        self.assertIn("core-*", ids)
        for e in table["programs"]:
            self.assertIn(e["group"], ids)
        self.assertEqual(table["folders"], ["usr/share/retroarch/shaders"])
        # The place hakuX's launcher looks in, below the folder hakux.mk gives it (CU-HAKUX-LINUX-9).
        self.assertEqual({e["id"]: e["classes"] for e in table["programs"] if "classes" in e},
                         {"hakux": "usr/lib/hakux/lib/classes"})

    def test_a_development_systems_own_files(self) -> None:
        """Those of rootfs-overlay-dev, by the shipped table's drop_dev: Python leaves with PortMaster."""
        dev = LINUX / "board/common/rootfs-overlay-dev"
        files: Files = {p.relative_to(dev).as_posix(): p.read_bytes() for p in dev.rglob("*") if p.is_file()}
        self.assertIn("usr/bin/thimsy-record-start", files)
        files["usr/bin/python3"] = elf("libc.so.6")
        ports = entry("ports", "usr/bin/python*")
        dropped = pp.read_table(str(LINUX / "tools/programs.json"))["drop_dev"]
        self.good([ports], more=files, drop_dev=dropped)
        self.assertNotIn("usr/bin/thimsy-record-start", self.left())
        self.assertIn("etc/init.d/S00devlog", self.left())
        self.good([ports], more={"usr/bin/python3": elf("libc.so.6")}, drop_dev=dropped)      # a release has none

    def test_what_nano_reads_without_a_launch_stays(self) -> None:
        """linux/docs/programs.md 1.4."""
        table = pp.read_table(str(LINUX / "tools/programs.json"))
        for stays in ("usr/share/libretro/info", "usr/share/libretro/thimsy-commits", "usr/share/retroarch/autoconfig",
                      "usr/share/mupen64plus", "usr/share/thimsy/retroarch-system", "usr/share/thimsy/retroarch.cfg",
                      "usr/share/thimsy/app-icons", "usr/share/thimsy/features", "usr/share/thimsy/emulators",
                      "usr/share/thimsy/shaderc", "usr/share/thimsy/pack-ins", "usr/bin/thimsy-shaderc"):
            for e in table["programs"]:
                for path in e["paths"]:
                    pattern = "/".join(re.escape(part).replace(r"\*", "[^/]*") for part in path.split("/"))
                    self.assertIsNone(re.match("(%s)(/|$)" % pattern, stays), (path, stays))
        paths = next(e["paths"] for e in table["programs"] if e["id"] == "seedlessds")
        self.assertIn("!usr/share/seedlessds/prefs-version", paths)


class ElfDepsTest(Rig):
    """What program_pack.py asks of elf_deps.py beyond a package's own check (test_packages.py has that)."""

    def check(self, tree: Files, target: Files, extra: Optional[Files] = None) -> List[str]:
        shutil.rmtree(str(self.tmp / "t"), ignore_errors=True)
        extras = [str(self.tree(self.tmp / "t/extra", extra))] if extra else []
        target_dir = str(self.tree(self.tmp / "t/target", dict({"usr/lib/libc.so.6": LIBC}, **target)))
        return elf_deps.check(str(self.tree(self.tmp / "t/tree", tree)), target_dir,
                              os.path.join(target_dir, "usr", "lib", "libc.so.6"), extras)[0]

    def test_a_tree_laid_over_the_target_with_it(self) -> None:
        tree: Files = {"usr/lib/libretro/x.so": elf("libfront.so.1")}
        self.assertEqual(len(self.check(tree, {})), 1)
        self.assertEqual(self.check(tree, {}, {"usr/lib/libfront.so.1": elf("libc.so.6")}), [])

    def test_a_folder_the_file_names(self) -> None:
        """libSDL3 and RetroArch name /usr/lib/thimsy for the display hook."""
        target: Files = {"usr/lib/thimsy/libplane.so": elf("libc.so.6")}
        self.assertEqual(self.check({"a": elf("libplane.so", runpath="/usr/lib/thimsy")}, target), [])
        self.assertEqual(len(self.check({"a": elf("libplane.so")}, target)), 1)
        self.assertEqual(len(self.check({"a": elf("libplane.so", runpath="$ORIGIN/x:/usr/lib/other")}, target)), 1)


if __name__ == "__main__":
    unittest.main()
