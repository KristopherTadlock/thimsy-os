# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""A whole update in QEMU (linux/docs/update.md; DECISIONS.md CU-ONE-COPY): the real start system
(thimsy-start), the real thimsy-update and the real boot.cmd on a small card.

The card has the layout of every card in small, two boot halves with the start system in them and one
system of 32 MiB. The systems are EROFS images with thimsy-update and update_guest.cpp as /init, which
does what a real system does about an update. Each has three programs, files on the games drive
(linux/docs/programs.md): one is in all of them, one changes and one is another. Each start is a QEMU of its own that ends at a restart;
between two of them boot.cmd itself runs, line by line (test_update_trial.UBoot), on the card's file and
decides what is started, as U-Boot does. What this does not show: U-Boot's own commands, the card's
driver, and writes that were on their way in the card when the power went (powercut_test.cpp loses
those; a QEMU that is killed keeps what the guest had written).

It runs only when THIMSY_QEMU_UPDATE=1, on Linux, and then needs:
  THIMSY_QEMU_KERNEL     an arm64 kernel Image with virtio, EROFS and exFAT built in
  THIMSY_CROSS_CXX       a compiler for arm64 that can link statically
  qemu-system-aarch64, and mkfs.erofs or its path in THIMSY_MKFS_EROFS
  THIMSY_START_PACK      nano-bootpack --start's 640x480.pack; without it the texts are not shown
  THIMSY_QEMU_ARTIFACTS  the folder for the console's log and the pictures
  THIMSY_QEMU_CUTS       how often the power is cut in test_4 (20)
"""
from __future__ import annotations

import hashlib
import json
import os
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import uuid
import zlib
from pathlib import Path
from typing import IO, Callable, Dict, List, Optional, Tuple

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent.parent
REPO = LINUX.parent
for p in (LINUX / "tools", LINUX / "tests", LINUX / "src/thimsy-update/tools", HERE):
    sys.path.insert(0, str(p))

import fit  # noqa: E402
import mkupdate  # noqa: E402
import test_gpt_check as gpt  # noqa: E402
from test_update_trial import BOOT_CMD, UBoot  # noqa: E402

MIB = 1 << 20
SS = 512
HALF, HALF_A, ROOT, ROOT_MIB, GAMES, GAMES_MIB = 6, 10, 22, 32, 56, 150    # MiB
LAYOUT, DEVICE, FAMILY = "qemu-1", "qemu-virt", "qemu-aarch64-virt"
MAGIC = fit.FAMILIES["rk3566"]["magic"]
BASE_ARGS = "ro rootfstype=erofs rootwait console=ttyAMA0 loglevel=6 vt.global_cursor_default=0"


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def format_exfat(f: IO[bytes], at: int, size: int) -> None:
    """An empty exFAT of 32 KiB clusters: the boot region twice, a FAT, and a cluster each for the
    allocation bitmap, the root folder and the table of capital letters (a to z alone)."""
    sectors, fat, fat_sectors, heap, shift = size // SS, 128, 128, 2048, 6
    clusters = (sectors - heap) >> shift
    boot = bytearray(b"\xeb\x76\x90EXFAT   ".ljust(SS, b"\0"))
    struct.pack_into("<QQIIIIIIHHBBBBB", boot, 64, at // SS, sectors, fat, fat_sectors, heap, clusters, 3, 0x20261229,
                     0x100, 0, 9, shift, 1, 0x80, 0xff)
    boot[510:] = b"\x55\xaa"

    def checksum(data: bytes, skip: Tuple[int, ...] = ()) -> int:
        total = 0
        for i, b in enumerate(data):
            if i not in skip:
                total = ((total << 31 | total >> 1) + b) & 0xFFFFFFFF
        return total

    region = bytes(boot) + (bytes(508) + b"\0\0\x55\xaa") * 8 + bytes(2 * SS)
    region += struct.pack("<I", checksum(region, (106, 107, 112))) * (SS // 4)
    capitals = struct.pack("<30H", 0xFFFF, 0x61, *range(0x41, 0x5B), 0xFFFF, 0x10000 - 0x7B)
    root = b"\x81".ljust(20, b"\0") + struct.pack("<IQ", 2, (clusters + 7) // 8)
    root += struct.pack("<II", 0x82, checksum(capitals)).ljust(20, b"\0") + struct.pack("<IQ", 4, len(capitals))
    for where, data in ((0, region * 2), (fat * SS, struct.pack("<5I", 0xFFFFFFF8, *[0xFFFFFFFF] * 4)),
                        (heap * SS, b"\7"), ((heap + (1 << shift)) * SS, root), ((heap + (2 << shift)) * SS, capitals)):
        f.seek(at + where)
        f.write(data)


class CardSectors(dict):  # type: ignore[type-arg]
    """The card's file as UBoot's sectors."""

    def __init__(self, path: Path) -> None:
        super().__init__()
        self.path = path

    def get(self, n: int, default: bytes = b"") -> bytes:  # type: ignore[override]
        with open(self.path, "rb") as f:
            f.seek(n * SS)
            return f.read(SS)

    def __setitem__(self, n: int, data: bytes) -> None:
        with open(self.path, "r+b") as f:
            f.seek(n * SS)
            f.write(data)


def table(path: Path) -> Dict[int, Tuple[str, int, str]]:
    """The entries, from the first table or, when a cut left it broken, the second, as U-Boot takes them."""
    with open(path, "rb") as f:
        last = os.path.getsize(path) // SS - 1
        for at in (1, last):
            f.seek(at * SS)
            h = f.read(SS)
            size = struct.unpack_from("<I", h, 12)[0]
            if h[:8] != b"EFI PART" or size > SS:
                continue
            if zlib.crc32(h[:16] + b"\0" * 4 + h[20:size]) != struct.unpack_from("<I", h, 16)[0]:
                continue
            first, count, length, crc = struct.unpack_from("<QIII", h, 72)
            f.seek(first * SS)
            raw = f.read(count * length)
            if zlib.crc32(raw) != crc:
                continue
            out = {}
            for i in range(count):
                e = raw[i * length:(i + 1) * length]
                if any(e[:16]):
                    out[i + 1] = (e[56:128].decode("utf-16-le").rstrip("\0"), struct.unpack_from("<Q", e, 32)[0],
                                  str(uuid.UUID(bytes_le=e[16:32])))
            return out
    raise AssertionError("neither table of the card is good")


class Run:
    """One start: QEMU until it ends by itself, or until the power is cut."""

    def __init__(self, test: "UpdateTest", args: str, drives: List[Path]) -> None:
        self.lines: List[str] = []
        self.sock = str(test.work / "qmp")
        if os.path.exists(self.sock):
            os.unlink(self.sock)
        cmd = ["qemu-system-aarch64", "-M", "virt", "-cpu", "cortex-a57", "-smp", "2", "-m", "512", "-display", "none",
               "-nic", "none", "-no-reboot", "-serial", "stdio", "-qmp", "unix:%s,server,nowait" % self.sock,
               "-device", "virtio-gpu-pci,xres=640,yres=480", "-kernel", str(test.kernel), "-append", args]
        for i, d in enumerate(drives):   # the last one given is the first one found
            cmd += ["-drive", "file=%s,format=raw,if=none,id=d%d,cache=writeback" % (d, i),
                    "-device", "virtio-blk-pci,drive=d%d,addr=0x%x" % (i, 8 + i)]
        self.proc = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.log = open(test.out / "console.log", "a", encoding="utf-8")
        self.log.write("\n===== %s\n" % args)
        self.seen = threading.Condition()
        self.pump = threading.Thread(target=self._pump, daemon=True)
        self.pump.start()

    def _pump(self) -> None:
        assert self.proc.stdout is not None
        for raw in self.proc.stdout:
            # A program's own output may stand before the kernel's line.
            line = re.sub(r"^.*?\[ *\d+\.\d+\] ", "", raw.decode("utf-8", "replace").rstrip())
            with self.seen:
                self.lines.append(line)
                self.seen.notify_all()
            self.log.write(line + "\n")

    def wait(self, needle: str, timeout: float = 120) -> bool:
        """Until a line has needle; False when QEMU ended first."""
        end = time.monotonic() + timeout
        with self.seen:
            while not any(needle in x for x in self.lines):
                if self.proc.poll() is not None and not self.pump.is_alive():
                    return False
                if time.monotonic() > end:
                    raise AssertionError("no %r in %g s:\n%s" % (needle, timeout, "\n".join(self.lines[-30:])))
                self.seen.wait(0.2)
        return True

    def cut(self) -> List[str]:
        """The power goes. A start that was over already stays what it was."""
        self.proc.kill()
        return self.end()

    def end(self, timeout: float = 300) -> List[str]:
        try:
            self.proc.wait(timeout)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            raise AssertionError("it never ended:\n" + "\n".join(self.lines[-30:]))
        self.pump.join(10)
        assert self.proc.stdout is not None
        self.proc.stdout.close()
        self.log.close()
        return self.lines


@unittest.skipIf(os.environ.get("THIMSY_QEMU_UPDATE") != "1", "THIMSY_QEMU_UPDATE=1 is not set")
class UpdateTest(unittest.TestCase):
    work: Path
    out: Path
    kernel: Path

    @classmethod
    def setUpClass(cls) -> None:
        cls.work = Path(tempfile.mkdtemp(prefix="thimsy-qemu-update-"))
        cls.addClassCleanup(shutil.rmtree, str(cls.work), True)
        cls.out = Path(os.environ.get("THIMSY_QEMU_ARTIFACTS") or tempfile.mkdtemp(prefix="thimsy-qemu-update-out-"))
        cls.out.mkdir(parents=True, exist_ok=True)
        print("the console and the pictures: %s" % cls.out)
        (cls.out / "console.log").write_text("", encoding="utf-8")
        cls.kernel = Path(os.environ["THIMSY_QEMU_KERNEL"])
        cls.mkfs = os.environ.get("THIMSY_MKFS_EROFS") or "mkfs.erofs"
        cxx = os.environ["THIMSY_CROSS_CXX"]
        src = LINUX / "src/thimsy-update/src"
        nano = REPO / "nano"
        core = [str(src / (n + ".cpp")) for n in ("Hash", "Disk", "Gpt", "Record", "BlockMap", "UpdateFile", "Text",
                                                  "Power", "Folder", "Card")]
        lib = REPO / "libthimsy"
        jobs = {
            "start": core + [str(src / "Starter.cpp"), str(src / "start_main.cpp"),
                             str(nano / "platform/linux/splash/NanoBootPack.cpp"),
                             str(nano / "platform/linux/splash/StartScreen.cpp")],
            "updater": core + [str(src / "Programs.cpp"), str(src / "Updater.cpp"), str(src / "main.cpp")]
            + [str(lib / "src" / (n + ".cpp")) for n in ("atomic_file", "config", "json", "uevent", "watch")],
            "guest": [str(HERE / "update_guest.cpp")],
        }
        for name, files in jobs.items():
            subprocess.run([cxx, "-std=c++17", "-O1", "-static", "-s", "-I", str(src), "-I", str(lib / "include"), "-I",
                            str(nano), "-I", str(nano / "platform/linux"), *files, "-pthread", "-o",
                            str(cls.work / name)], check=True)
        rnd = random.Random(1)
        cls.filler = [bytes(rnd.getrandbits(8) for _ in range(MIB)) for _ in range(6)]
        cls.old = cls.make_version("0.1.0", True, 0)
        cls.new = cls.make_version("0.2.0", True, 1)
        cls.bad = cls.make_version("0.3.0", False, 2)
        cls.step = str(cls.work / "step.update.tar")
        mkupdate.write_step(cls.step, cls.old["file"], cls.new["file"])
        cls.bad_step = str(cls.work / "bad-step.update.tar")
        mkupdate.write_step(cls.bad_step, cls.old["file"], cls.bad["file"])
        cls.blank_card = cls.make_card()
        cls.filled = False

    @classmethod
    def erofs(cls, tree: Path, out: Path) -> bytes:
        subprocess.run([cls.mkfs, "-T0", "--all-root", str(out), str(tree)], check=True, stdout=subprocess.DEVNULL)
        shutil.rmtree(str(tree))
        return out.read_bytes()

    @classmethod
    def make_version(cls, version: str, works: bool, n: int) -> Dict[str, object]:
        """A system, its boot half and its whole update file. Two versions share 4 of their 5 MiB of filling."""
        tree = cls.work / "tree"
        for d in ("dev", "proc", "sys", "run", "games", "usr/share/thimsy"):
            (tree / d).mkdir(parents=True)
        shutil.copy(str(cls.work / "guest"), str(tree / "init"))
        shutil.copy(str(cls.work / "updater"), str(tree / "updater"))
        (tree / "version").write_text(version)
        (tree / "device").write_text(DEVICE)
        (tree / "usr/share/thimsy/card-layout").write_text("layout=%s\nkernel=%s\n" % (LAYOUT, version))
        if works:
            (tree / "works").write_text("")
        for i in range(5):
            (tree / ("filler%d" % i)).write_bytes(cls.filler[5 if i == n and n else i])
        programs = cls.work / ("programs-" + version)
        (tree / "usr/share/thimsy/programs.json").write_bytes(cls.make_programs(programs, n))
        root = cls.erofs(tree, cls.work / ("root-" + version))
        for d in ("dev", "proc", "sys", "games", "pictures"):
            (tree / d).mkdir(parents=True)
        shutil.copy(str(cls.work / "start"), str(tree / "init"))
        (tree / "start.conf").write_text("device=%s\nlayout=%s\nrotation=0\n" % (DEVICE, LAYOUT))
        if os.environ.get("THIMSY_START_PACK"):
            shutil.copy(os.environ["THIMSY_START_PACK"], str(tree / "pictures/640x480.pack"))
        start = cls.erofs(tree, cls.work / ("start-" + version))
        boot = fit.wrap(("kernel=%s\n" % version).encode().ljust(8192, b"\0"), MAGIC, start)
        boot_path = cls.work / ("boot-" + version)
        boot_path.write_bytes(boot)
        path = str(cls.work / ("thimsy-linux-%s-full-%s.update.tar" % (version, DEVICE)))
        mkupdate.write_whole(path, {"device": DEVICE, "family": FAMILY, "layout": LAYOUT, "version": version},
                             str(boot_path), str(cls.work / ("root-" + version)), programs=str(programs))
        files = {f.relative_to(programs / "opt").as_posix(): f for f in (programs / "opt").rglob("*.img")}
        return {"version": version, "root": root, "boot": boot, "file": path, "programs": files}

    @classmethod
    def make_programs(cls, out: Path, n: int) -> bytes:
        entries = []
        for pid, folder, at in (("changes", "box/one", n + 1), ("only%d" % n, "only%d" % n, 100), ("same", "same", 0)):
            data = cls.filler[at % 6][at:at + 300000]
            digest = sha(data)
            name = "%s-%s.img" % (pid, digest[:12])
            (out / "opt" / folder).mkdir(parents=True)
            (out / "opt" / folder / name).write_bytes(data)
            entries.append({"id": pid, "group": pid, "folder": folder, "file": name, "size": len(data), "sha256": digest})
        listed = json.dumps({"format": 1, "programs": entries}).encode()
        (out / "programs.json").write_bytes(listed)
        return listed

    @classmethod
    def make_card(cls) -> Path:
        def at(mib: int) -> int:
            return mib * MIB // SS

        parts = [("uboot", gpt.RESERVED, at(8), at(1)), ("boot", gpt.RESERVED, at(HALF_A), at(HALF)),
                 ("root", gpt.ROOT, at(ROOT), at(ROOT_MIB)), ("data", gpt.HOME, at(54), at(1)),
                 ("info", gpt.RESERVED, at(55), at(1)), ("games", gpt.BASIC, at(GAMES), at(GAMES_MIB))]
        card = cls.work / "card.img"
        gpt.write_image(str(card), parts, at(GAMES + GAMES_MIB + 1), idbloader=b"",
                        fs={at(HALF_A): cls.old["boot"], at(ROOT): cls.old["root"]})
        with open(card, "r+b") as f:
            format_exfat(f, GAMES * MIB, GAMES_MIB * MIB)
        return card

    def setUp(self) -> None:
        self.card = self.work / "this-card.img"
        shutil.copyfile(str(self.blank_card), str(self.card))
        self.wiped = False
        self.lines = [x.strip() for x in BOOT_CMD.read_text(encoding="utf-8").split("\n")
                      if x.strip() and not x.strip().startswith("#")]
        if not self.filled:     # as a new card's first start leaves it
            for name, path in self.old["programs"].items():   # type: ignore[attr-defined]
                self.put(str(path), "Linux/opt/" + name)
            shutil.copyfile(str(self.card), str(self.blank_card))
            type(self).filled = True

    # -- the steps

    def bench(self, do: str, extra: Optional[Path] = None) -> None:
        """Something done to the games drive from a system on another disk, as a computer would."""
        root = self.work / "root-0.1.0"
        r = Run(self, "%s init=/init root=/dev/vdb test.do=%s" % (BASE_ARGS, do), [self.card, root] + ([extra] if extra else []))
        self.assertIn("GUEST %s ok" % do.split(":")[0], r.end())

    def put(self, path: str, name: str) -> None:
        self.bench("put:%s:%d" % (name, os.path.getsize(path)), Path(path))

    def start(self, do: str = "") -> Tuple[str, Run]:
        """boot.cmd on the card, and the system it picks: "normal", "trial" or "start"."""
        u = UBoot(CardSectors(self.card), table(self.card), {"fdtfile": ""}, big=False).run(self.lines)
        self.assertEqual(u.ended, "bootm")
        kernel = re.search(rb"kernel=([\d.]+)", u.mem[0x0a000000])
        assert kernel is not None
        args = u.env["bootargs"]
        kind = "start" if "thimsy.start=" in args else "trial" if "thimsy.slot=next" in args else "normal"
        more = " test.do=" + do if do and kind == "normal" else ""
        return kind, Run(self, "%s %s test.kernel=%s%s" % (BASE_ARGS, args, kernel.group(1).decode(), more), [self.card])

    def follow(self, cut: Optional[Callable[[Run, str], bool]] = None) -> Tuple[List[str], str]:
        """Starts until a normal one has settled and switched off. The kinds of the starts, and the version."""
        kinds = []
        for _ in range(40):
            kind, run = self.start()
            if cut and cut(run, kind):
                kinds.append(kind + "*")
                run.cut()
                continue
            kinds.append(kind)
            lines = run.end()
            if kind == "normal":
                self.assertIn("GUEST settle 0", lines)
                self.assertIn("GUEST left nothing", lines)
                version = next(x for x in lines if x.startswith("GUEST version ")).split()
                self.assertEqual(version[2], version[4])
                v = next(x for x in (self.old, self.new, self.bad) if x["version"] == version[2])
                self.assertEqual([x.split()[2] for x in lines if x.startswith("GUEST program ")],
                                 [] if self.wiped else sorted(v["programs"]))   # type: ignore[call-overload]
                return kinds, version[2]
        self.fail("it never stands still: %s" % kinds)

    def assertRuns(self, v: Dict[str, object]) -> None:
        """The card has this version's system and boot half, byte for byte, and nothing of an update."""
        parts = table(self.card)
        self.assertNotIn(8, parts)
        with open(self.card, "rb") as f:
            for name, key in ((3, "root"), (2, "boot")):
                want = v[key]
                assert isinstance(want, bytes)
                f.seek(parts[name][1] * SS)
                self.assertEqual(sha(f.read(len(want))), sha(want), key)

    def picture(self, run: Run, name: str) -> None:
        from test_qemu_boot import Picture, Qmp
        q = Qmp(run.sock)
        try:
            path = str(self.work / "screen.ppm")
            q.cmd("screendump", filename=path)
            pic = Picture(Path(path).read_bytes())
            (self.out / (name + ".png")).write_bytes(pic.png())
            if os.environ.get("THIMSY_START_PACK"):
                self.assertFalse(pic.flat(), "%s: nothing is on the screen" % name)
        finally:
            q.close()

    # -- the tests

    def test_1_an_update_that_works(self) -> None:
        self.put(self.step, "step.update.tar")
        began = time.monotonic()
        kind, run = self.start("apply:step.update.tar")
        self.assertIn("GUEST apply 0", run.end())
        self.assertEqual(kind, "normal")
        kind, run = self.start()
        self.assertEqual(kind, "start")
        self.assertTrue(run.wait("thimsy-start: install"))
        self.picture(run, "installing")
        run.end()
        self.assertEqual(self.follow(), (["trial", "normal"], "0.2.0"))
        print("the whole update: %.0f s in QEMU" % (time.monotonic() - began))
        self.assertRuns(self.new)
        # The next one, from the other boot half, by a whole file and without a way back.
        self.put(self.old["file"], "older.update.tar")   # type: ignore[arg-type]
        _, run = self.start("apply:older.update.tar:nobackup")
        self.assertIn("GUEST apply 0", run.end())
        self.assertEqual(self.follow(), (["start", "trial", "normal"], "0.1.0"))
        self.assertRuns(self.old)

    def test_2_the_way_back(self) -> None:
        """A new system that panics at each of its three starts: the old one is put back."""
        self.put(self.bad_step, "bad.update.tar")
        _, run = self.start("apply:bad.update.tar")
        self.assertIn("GUEST apply 0", run.end())
        kinds, version = self.follow()
        self.assertEqual((kinds, version), (["start", "trial", "trial", "trial", "start", "normal"], "0.1.0"))
        self.assertRuns(self.old)

    def test_3_the_repair(self) -> None:
        """The power goes while the system is written, and then the update's files are deleted: the start
        system asks for the whole file and, once it is on the card, installs from it."""
        self.put(self.step, "step.update.tar")
        _, run = self.start("apply:step.update.tar")
        run.end()
        kind, run = self.start()
        self.assertTrue(run.wait("thimsy-start: install"))
        run.cut()
        self.bench("wipe")
        self.wiped = True       # and none of them comes back by itself
        kind, run = self.start()
        self.assertEqual(kind, "start")
        self.assertTrue(run.wait("thimsy-start: file/"))
        want = "thimsy-linux-0.2.0-full-%s.update.tar" % DEVICE
        self.assertTrue(any(want in x for x in run.lines), run.lines[-5:])
        time.sleep(1)
        self.picture(run, "asks-for-the-file")
        run.cut()
        self.put(self.new["file"], want)   # type: ignore[arg-type]
        self.assertEqual(self.follow(), (["start", "trial", "normal"], "0.2.0"))
        self.assertRuns(self.new)

    def test_4_the_power_cut_again_and_again(self) -> None:
        rnd = random.Random(20261229)
        self.put(self.step, "step.update.tar")
        self.put(self.bad_step, "bad.update.tar")
        fresh = self.work / "with-files.img"
        shutil.copyfile(str(self.card), str(fresh))
        left = int(os.environ.get("THIMSY_QEMU_CUTS", "20"))
        while left > 0:
            works = rnd.random() < 0.5
            shutil.copyfile(str(fresh), str(self.card))
            _, run = self.start("apply:%s.update.tar" % ("step" if works else "bad"))
            run.end()

            def cut(run: Run, kind: str) -> bool:
                nonlocal left
                if left <= 0 or rnd.random() < 0.25:
                    return False
                left -= 1
                if kind == "start" and rnd.random() < 0.6:
                    run.wait("thimsy-start: step ")      # it works on the card from here on
                    time.sleep(rnd.uniform(0, 1.5))
                else:
                    time.sleep(rnd.uniform(0.3, 9))
                return True

            kinds, version = self.follow(cut)
            print("%s: %s -> %s" % ("a good step" if works else "a bad step", " ".join(kinds), version))
            # A trial that is cut costs a try, so a good update may end with the old system too.
            self.assertIn(version, ("0.2.0", "0.1.0") if works else ("0.1.0",))
            self.assertRuns(self.new if version == "0.2.0" else self.old)


if __name__ == "__main__":
    unittest.main()
