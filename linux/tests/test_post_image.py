# SPDX-License-Identifier: MIT
"""The card assembly, post-image.d, run against fake tools (IMPLEMENTATION
D.4, E.6; step G8). Nothing here runs Buildroot or genimage.

board/common/post-image.sh runs its parts as Buildroot would, in a temporary
BINARIES_DIR, TARGET_DIR and tier tree, with fake mkfs.erofs, fsck.erofs,
mkfs.ext4 and genimage first on PATH and stand-ins for tools/fit.py and
tools/gpt_check.py (post_image_fake_tool.py); tools/card_image.py and
tools/program_pack.py are the real ones, logged, the second with the fake
mkfs.erofs and a small table of programs. The tests check the commands, their order, the per-device
outputs (info.vfat, OA-2; the cfg with the pinned GPT GUIDs, OA-9) and how
gpt_check is called; one runs the real gpt_check.py on GPT images the fake
genimage writes. The boot script (board/rk3566/uboot/boot.cmd) is checked
statically against fit.py.

The scripts run with BusyBox sh when it is installed, else /bin/sh; on
Windows with Git for Windows' sh.exe. THIMSY_SH overrides the shell.

    py -3.12 -I -m unittest discover -s tests -t . -p test_post_image.py   (from linux/)
"""
from __future__ import annotations

import hashlib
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
import uuid
from pathlib import Path
from typing import Any, Dict, List, Optional

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(LINUX / "tools"))
sys.path.insert(0, str(LINUX / "src/thimsy-update/tools"))

import card_image  # noqa: E402
import check_rcs  # noqa: E402
import fit  # noqa: E402
import gpt_check  # noqa: E402
import mkupdate  # noqa: E402
import post_image_fake_tool as fake  # noqa: E402
import test_card_image  # noqa: E402
import test_program_pack  # noqa: E402

SHELLS = check_rcs.find_shells()
SH: Optional[List[str]] = SHELLS[0] if SHELLS else None
needs_sh = unittest.skipIf(SH is None, "no POSIX shell found")
# A fake core utility (cp) first on PATH: Git for Windows' sh puts its own /usr/bin ahead of the
# caller's PATH, so the fake is never run there.
fake_coreutils = unittest.skipIf(os.name == "nt", "Git for Windows' sh runs its own /usr/bin first")

RUNNER = LINUX / "board" / "common" / "post-image.sh"
ARC = ["anbernic-rg-arc-d", "anbernic-rg-arc-s"]
EPOCH = "1700000000"
RELEASE = "1.2.0-test"
PAD = 16320 * 512  # u-boot.itb's offset in u-boot-rockchip.bin
IDB = 12223 * 512  # the loader's room before the first copy of the update record (22-uboot.sh)
# The Bluetooth pack is unpacked on its own before any root is made (checked against the family's
# overlay), and the ARC-S (no Bluetooth) is made before it is copied in for the ARC-D (OA-15);
# card_image.py: info per device (28-info.sh), then cfg before each genimage (30-genimage.sh).
# 25-boot-img.sh packs each device's start system (card_image.py start, mkfs.erofs) for its boot image,
# and 30-genimage.sh writes the blank update record (card_image.py blank) before the block map.
# program_pack.py splits the root and makes the bundle before any root is made.
TOOLS_ORDER_RK3566 = (["fsck.erofs", "fsck.erofs", "fsck.erofs", "program_pack.py", "program_pack.py"]
                      + ["mkfs.erofs", "mkfs.erofs", "mkfs.ext4", "mkfs.ext4"]
                      + 2 * ["card_image.py", "mkfs.erofs", "fit.py"] + ["card_image.py", "card_image.py"]
                      + 2 * ["card_image.py", "genimage", "card_image.py", "bmaptool"]
                      + ["gpt_check.py", "gpt_check.py"])
LAYOUT = "rk3566-1"   # board/rk3566/card.conf's
TEST_LAYOUT = {"CARD_LAYOUT=" + LAYOUT: "CARD_LAYOUT=rk3566-test1g"}   # the programs stay in the system
# The rig's tools/programs.json and what of the tier's root it names (linux/docs/programs.md).
PROGRAMS_TABLE = {"programs": [
    {"id": "ppsspp", "kind": "program", "group": "ppsspp", "name": "PPSSPP", "folder": "ppsspp", "package": "ppsspp",
     "paths": ["usr/bin/ppsspp"]},
    {"id": "retroarch", "kind": "program", "group": "retroarch", "name": "RetroArch", "folder": "retroarch",
     "with": ["retroarch-shaders"], "paths": ["usr/bin/retroarch"]},
    {"id": "retroarch-shaders", "kind": "data", "group": "retroarch", "name": "RetroArch shaders",
     "folder": "retroarch", "paths": ["usr/share/retroarch/shaders"]},
    {"id": "core-*", "kind": "core", "group": "retroarch", "folder": "retroarch/cores",
     "paths": ["usr/lib/libretro/*"]}],
    "folders": ["usr/share/retroarch/shaders"]}
PROGRAM_FILES = {
    "usr/bin/ppsspp": "ppsspp\n", "usr/bin/retroarch": "retroarch\n",
    "usr/share/retroarch/shaders/crt.slangp": "shaders = 1\n", "usr/lib/libretro/mgba_libretro.so": "mgba\n"}
PACKINS = {"usr/share/thimsy/pack-ins/ROMs/gb/free.gb": "game\n",
           "usr/share/thimsy/pack-ins/ES-DE/gamelists/gb/gamelist.xml": "<gameList/>\n"}
TIER_FILES = dict(PROGRAM_FILES, **PACKINS, **{
    "usr/lib/libc.so.6": test_program_pack.LIBC.decode("utf-8", "surrogateescape"),
    "usr/share/thimsy/pack-ins/nano-index.json": "{}\n",
    "usr/share/thimsy/emulators/ppsspp.json": json.dumps(
        {"id": "ppsspp", "launch": {"linux": [{"id": "ppsspp", "argv": ["/usr/bin/ppsspp"]}]}}),
    "usr/share/thimsy/emulators/retroarch.json": json.dumps(
        {"id": "retroarch", "cores": {"dir": "/usr/lib/libretro"},
         "launch": {"linux": [{"id": "mgba", "argv": ["/usr/bin/retroarch"], "core": "mgba"}]}})})
BT_FILES = {"usr/libexec/bluetooth/bluetoothd": "btd\n", "usr/bin/dbus-daemon": "bus\n",
            "etc/init.d/deferred/D35bluetooth": "d35\n",
            "usr/share/thimsy/bluetooth.json": "{}\n"}
# The files lib/gpu_check.py asks for (CU-GPU-LINUX-3), as Mesa 26.3 installs them for the v8_0
# tier (the ICD file is named after the compiler's CPU); the loader is in the tier root (D25).
PANVK_ICD = "usr/share/vulkan/icd.d/panfrost_icd.cortex-a53.json"
PANFROST_PACK = {
    "usr/lib/dri/panfrost_dri.so": "panfrost\n",
    "usr/lib/libgallium-26.3.3.so": "gallium PAN_MESA_DEBUG\n",
    "usr/lib/libEGL.so.1": "egl\n", "usr/lib/libGLESv2.so.2": "gles\n",
    "usr/lib/libgbm.so.1": "gbm\n", "usr/lib/gbm/dri_gbm.so": "gbm backend\n",
    "usr/lib/libvulkan_panfrost.so": "panvk\n",
    PANVK_ICD: json.dumps({"ICD": {"api_version": "1.4.335", "library_arch": "64",
                                   "library_path": "/usr/lib/libvulkan_panfrost.so"},
                           "file_format_version": "1.0.1"})}
VULKAN_LOADER = "usr/lib/libvulkan.so.1"


def posix(p: Path) -> str:
    return p.as_posix()


def same(a: str, b: Path) -> bool:
    return os.path.normcase(os.path.abspath(fake.native(a))) == os.path.normcase(str(b))


def write_lf(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(str(path), "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def fake_erofs(path: Path, files: Dict[str, str], links: Optional[Dict[str, str]] = None,
               modes: Optional[Dict[str, str]] = None) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    fake.write_fake_erofs(str(path), files, links, modes)


def tier_root(rig: "Rig", files: Dict[str, str], links: Optional[Dict[str, str]] = None,
              modes: Optional[Dict[str, str]] = None) -> None:
    """The tier's root: FILES and the programs."""
    fake_erofs(rig.tier / "images" / "rootfs.erofs", dict(TIER_FILES, **files), links,
               dict({"usr/bin/ppsspp": "755", "usr/bin/retroarch": "755"}, **(modes or {})))


class Rig:
    """A hardware pack's output tree beside its tier's, and the fakes."""

    def __init__(self, family: str = "rk3566", tier: str = "thimsy_v8_0",
                 hw: str = "thimsy_rk3566_hw_dev") -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="post-image-"))
        self.family = family
        self.base = self.tmp / ("output-" + hw)
        self.bin = self.base / "images"
        self.target = self.base / "target"
        self.tier = self.tmp / ("output-" + tier)
        self.log = self.tmp / "tools.log"
        self.fakebin = self.tmp / "fakebin"
        self.tools = self.tmp / "faketools"
        for d in (self.bin, self.target, self.fakebin, self.tools):
            d.mkdir(parents=True)
        py = posix(Path(sys.executable))
        tool = posix(HERE / "post_image_fake_tool.py")
        # bmaptool too: the image's build has it (hw-common.fragment), a computer may or may not.
        for name in ("mkfs.erofs", "fsck.erofs", "mkfs.ext4", "genimage", "bmaptool"):
            p = self.fakebin / name
            write_lf(p, '#!/bin/sh\nexec "%s" "%s" %s "$@"\n' % (py, tool, name))
            os.chmod(str(p), 0o755)
        stub = ("import sys\nsys.path.insert(0, %r)\nimport post_image_fake_tool as t\n"
                "sys.exit(t.main([%%r] + sys.argv[1:]))\n" % str(HERE))
        write_lf(self.tools / "fit.py", stub % "fit.py")
        write_lf(self.tools / "gpt_check.py", stub % "gpt_check.py")
        # The real card_image.py, logged; it imports the real gpt_check.py beside it.
        write_lf(self.tools / "card_image.py",
                 "import runpy, sys\nsys.path.insert(0, %r)\n"
                 "import post_image_fake_tool as t\nt.log('card_image.py', sys.argv[1:])\n"
                 "sys.argv[0] = %r\nrunpy.run_path(sys.argv[0], run_name='__main__')\n"
                 % (str(HERE), str(LINUX / "tools" / "card_image.py")))
        write_lf(self.tools / "program_pack.py",
                 "import os, sys\nsys.dont_write_bytecode = True\nsys.path[:0] = [%r, %r]\n"
                 "import post_image_fake_tool as t\nt.log('program_pack.py', sys.argv[1:])\n"
                 "if os.environ.pop('FAKE_FAIL', '') == 'program_pack.py':\n    sys.exit(1)\n"
                 "os.environ.pop('FAKE_LOG', None)\nimport program_pack as p\n"
                 "p.MKFS, p.FSCK = ([sys.executable, %r, n] for n in ('mkfs.erofs', 'fsck.erofs'))\n"
                 "sys.exit(p.main(sys.argv[1:]))\n"
                 % (str(HERE), str(LINUX / "tools"), str(HERE / "post_image_fake_tool.py")))
        write_lf(self.tools / "programs.json", json.dumps(PROGRAMS_TABLE))
        (self.tier / "build" / "ppsspp-1.20.3").mkdir(parents=True)
        # The tier: its root and its GPU packs.
        tier_root(self, {
            "etc/os-release": "NAME=Thimsy\n", "usr/bin/thimsy-nano": "nano\n",
            "usr/share/thimsy/build.props": "ro.thimsy.build.type=dev\nro.thimsy.release=test 48\n"
                                            "ro.thimsy.commit=4bf96ed-dirty\n",
            VULKAN_LOADER: "loader\n"})
        fake_erofs(self.tier / "images" / "gpu-panfrost.erofs", dict(PANFROST_PACK))
        fake_erofs(self.tier / "images" / "bluetooth.erofs", BT_FILES)
        # The start system's program and its texts (thimsy-update.mk, thimsy-nano.mk).
        write_lf(self.tier / "images" / "start" / "init", "thimsy-start\n")
        write_lf(self.tier / "images" / "start" / "640x480.pack", "texts\n")
        # The hardware pack's target: modules and firmware.
        write_lf(self.target / "usr/lib/modules/6.12.0/kernel/x.ko", "ko\n")
        write_lf(self.target / "usr/lib/firmware/rtw88/fw.bin", "fw\n")
        write_lf(self.target / "usr/bin/busybox", "not taken\n")
        self.config = self.tmp / ".config"
        write_lf(self.config, 'BR2_TARGET_ROOTFS_EROFS_LZ4HC_LEVEL=9\n'
                              'BR2_TARGET_ROOTFS_EROFS_PCLUSTERSIZE=65536\n')
        self.env = dict(os.environ)
        self.env.update({
            "BR2_EXTERNAL_THIMSY_PATH": posix(LINUX),
            "BR2_CONFIG": posix(self.config),
            "BINARIES_DIR": posix(self.bin),
            "TARGET_DIR": posix(self.target),
            "BASE_DIR": posix(self.base),
            "SOURCE_DATE_EPOCH": EPOCH,
            "THIMSY_VERSION": RELEASE,
            # The hardware pack's own run: the root it carries was built by another (above).
            "THIMSY_RELEASE": "test 49",
            "THIMSY_COMMIT": "0123456",
            "THIMSY_GIT_SHA": "0123456789" * 4,
            "THIMSY_PYTHON": py,
            "THIMSY_TOOLS_DIR": posix(self.tools),
            "FAKE_LOG": str(self.log),
            "PATH": str(self.fakebin) + os.pathsep + os.environ.get("PATH", ""),
        })
        for k in ("THIMSY_TIER_DIR", "THIMSY_DEVICES", "THIMSY_BUILD_TARGET", "FAKE_FAIL",
                  "FAKE_GPT_BAD", "FAKE_EROFS_BYTES", "FAKE_GENIMAGE_GPT"):
            self.env.pop(k, None)

    def kernel_and_dtbs(self, devices: List[str]) -> None:
        write_lf(self.bin / "Image", "kernel\n")
        for d in devices:
            write_lf(self.bin / ("rk3566-%s.dtb" % d), "dtb of %s\n" % d)

    def uboot_combined(self) -> bytes:
        idb = b"RKNS" + b"\x01" * 4000
        itb = b"\xd0\x0d\xfe\xed" + b"\x02" * 70000
        blob = idb.ljust(PAD, b"\0") + itb
        (self.bin / "u-boot-rockchip.bin").write_bytes(blob)
        return blob

    def run(self, *args: str, **env: str) -> "subprocess.CompletedProcess[str]":
        e = dict(self.env)
        e.update(env)
        assert SH is not None
        return subprocess.run(SH + [posix(RUNNER), posix(self.bin)] + list(args), env=e,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              universal_newlines=True, timeout=600)

    def board(self, change: Dict[str, str]) -> Path:
        """A copy of linux/ with other words in board/rk3566/card.conf."""
        board = self.tmp / "linux"
        shutil.rmtree(str(board), ignore_errors=True)
        board_copy(board)
        conf = board / "board/rk3566/card.conf"
        text = conf.read_text(encoding="utf-8")
        for old, new in change.items():
            assert text.count("\n" + old + "\n") == 1, old
            text = text.replace("\n" + old + "\n", "\n" + new + "\n")
        write_lf(conf, text)
        return board

    def calls(self) -> List[Dict[str, Any]]:
        if not self.log.exists():
            return []
        with open(str(self.log), encoding="utf-8") as f:
            return [json.loads(line) for line in f if line.strip()]

    def close(self) -> None:
        shutil.rmtree(str(self.tmp), ignore_errors=True)


def card_tree(path: Path) -> Dict[str, Dict[str, str]]:
    """What a fake rootfs.erofs or data.ext4 holds: its files, links and modes."""
    data = path.read_bytes()
    if data[1024:1028] == fake.EROFS_MAGIC:
        data = data[1028:]
    return json.loads(data.split(b"\0", 1)[0].decode())


def card_files(path: Path) -> Dict[str, str]:
    return card_tree(path)["files"]


def board_copy(to: Path) -> Path:
    """A copy of what the card scripts read under linux/, for a test that changes it."""
    for d in ("board", "configs", "tools", "src/thimsy-update/tools"):
        shutil.copytree(str(LINUX / d), str(to / d))
    return to


@needs_sh
class Rk3566CardTest(unittest.TestCase):
    """One run for both ARC devices; every test reads its results."""

    rig: Rig
    uboot: bytes
    result: "subprocess.CompletedProcess[str]"

    @classmethod
    def setUpClass(cls) -> None:
        cls.rig = Rig()
        cls.rig.kernel_and_dtbs(ARC)
        cls.uboot = cls.rig.uboot_combined()
        cls.result = cls.rig.run("hw", "--family=rk3566")

    @classmethod
    def tearDownClass(cls) -> None:
        cls.rig.close()

    def setUp(self) -> None:
        self.assertEqual(self.result.returncode, 0, self.result.stdout)

    def test_commands_order_and_outputs(self) -> None:
        out = self.result.stdout
        calls = self.rig.calls()
        self.assertEqual([c["tool"] for c in calls], TOOLS_ORDER_RK3566, out)
        # The runner's order: common 10, 20, the family's 22 and 25, common 28, 30, 40, the
        # family's 50 (the update file, CU-UPDATER).
        steps = re.findall(r">>> thimsy post-image: (\S+)", out)
        self.assertEqual(steps, [
            "common/post-image.d/10-erofs.sh", "common/post-image.d/20-data.sh",
            "rk3566/post-image.d/22-uboot.sh", "rk3566/post-image.d/25-boot-img.sh",
            "common/post-image.d/28-info.sh", "common/post-image.d/30-genimage.sh",
            "common/post-image.d/40-gpt-check.sh", "rk3566/post-image.d/50-update-file.sh"])
        bin_ = self.rig.bin
        cards = bin_ / "cards"
        for dev in ARC:
            card = bin_ / ("thimsy-%s.img" % dev)
            self.assertEqual((bin_ / (card.name + ".bmap")).read_text(encoding="utf-8"),
                             hashlib.sha256(card.read_bytes()).hexdigest())  # this card's own map
            for f in ("rootfs.erofs", "data.ext4", "boot.img", "idbloader.img", "u-boot.itb",
                      "info.vfat", "genimage.cfg"):
                self.assertTrue((cards / dev / f).is_file(), f)
        self.assertFalse((cards / ".root-stage").exists())
        self.assertFalse((cards / ".bt-pack").exists())
        self.assertFalse((cards / ".overlay").exists())
        self.assertFalse((cards / ".syncthing").exists())
        self.assertFalse((cards / ARC[0] / "data-stage").exists())
        self.assertFalse((cards / ARC[0] / "genimage").exists())
        self.assertFalse((cards / ARC[0] / "bundle.img").exists())   # it is in the card

    def test_programs_leave_the_system(self) -> None:
        """linux/docs/programs.md 3: files for the games drive, one list in both places, and nothing of them or
        of the free games in either device's root."""
        out = self.rig.bin / "cards" / ".programs"
        listed = json.loads((out / "programs.json").read_text(encoding="utf-8"))
        self.assertEqual([(p["id"], p["version"], p["provides"]) for p in listed["programs"]], [
            ("core-mgba", "", ["/usr/lib/libretro/mgba_libretro.so"]), ("ppsspp", "1.20.3", ["/usr/bin/ppsspp"]),
            ("retroarch", "", ["/usr/bin/retroarch"]), ("retroarch-shaders", "", [])])
        for p in listed["programs"]:
            data = (out / "opt" / p["folder"] / p["file"]).read_bytes()
            self.assertEqual((len(data), hashlib.sha256(data).hexdigest()), (p["size"], p["sha256"]))
        for dev in ARC:
            root = card_tree(self.rig.bin / "cards" / dev / "rootfs.erofs")
            for f in list(PROGRAM_FILES) + list(PACKINS):
                self.assertNotIn(f, root["files"])
            self.assertIn("usr/share/thimsy/pack-ins/nano-index.json", root["files"])
            self.assertIn("usr/share/retroarch/shaders", root["modes"])   # Nano's shaders are mounted there
            for n in ("programs.json", "programs.sha256"):
                self.assertEqual(root["files"]["usr/share/thimsy/" + n].encode(), (out / n).read_bytes())
        split, bundle = [c["argv"] for c in self.rig.calls() if c["tool"] == "program_pack.py"]
        self.assertTrue(same(split[split.index("--also") + 1], self.rig.bin / "cards" / ".bt-pack"))
        self.assertEqual(bundle[bundle.index("--games-start") + 1], "810")

    def test_bundle_holds_the_programs_and_the_free_games(self) -> None:
        family = self.rig.bin / "cards" / ".family"
        listed = json.loads((self.rig.bin / "cards/.programs/programs.json").read_text(encoding="utf-8"))
        with open(str(family / "bundle.img"), "rb") as f:
            f.seek(1 << 20)
            with tarfile.open(fileobj=f) as tar:
                files = [m.name for m in tar.getmembers() if m.isfile()]
        self.assertEqual(sorted(files), sorted(
            ["Linux/opt/%s/%s" % (p["folder"], p["file"]) for p in listed["programs"]]
            + [f.split("pack-ins/")[1] for f in PACKINS]))
        conf = gpt_check.read_bundle_conf(str(family / "bundle.conf"))
        self.assertEqual((family / "guard.img").read_bytes(), gpt_check.guard_bytes(conf))
        for dev in ARC:
            taken = fake.card_inputs(str(self.rig.bin / ("thimsy-%s.img" % dev)))
            self.assertEqual(taken["bundle.img"]["size"], conf["bundle.size"])

    def test_update_file(self) -> None:
        """The whole update file holds the card's own images (CU-UPDATER, CU-ONE-COPY), and no U-Boot: a
        trial start never runs a new one, so nothing could go back. Its manifest names the card layout it
        is for, and the release and the commit the root in it shows, not those of the run that packed it."""
        for dev in ARC:
            upd = self.rig.bin / ("thimsy-linux-%s-full-%s.update.tar" % (RELEASE, dev))
            images = self.rig.bin / "cards" / dev
            sizes = {f: (images / f).stat().st_size for f in ("boot.img", "rootfs.erofs")}
            man, problems = mkupdate.read(str(upd))
            self.assertEqual(problems, [])
            self.assertEqual({k: man[k] for k in ("format", "kind", "device", "family", "layout", "version",
                                                  "release", "commit", "root.size", "boot.size")},
                             {"format": "2", "kind": "whole", "device": dev, "family": "rk3566", "layout": LAYOUT,
                              "version": RELEASE, "release": "test 48", "commit": "4bf96ed-dirty",
                              "root.size": str(sizes["rootfs.erofs"]), "boot.size": str(sizes["boot.img"])})
            listed = (self.rig.bin / "cards/.programs/programs.json").read_bytes()
            with tarfile.open(str(upd)) as tar:
                self.assertEqual([n for n in tar.getnames() if "uboot" in n], [])
                # The programs too: what a card whose games were kept gets them from (linux/docs/programs.md 6.1).
                self.assertEqual(man["needs"], "programs")
                self.assertEqual(tar.extractfile("programs.json").read(), listed)   # type: ignore[union-attr]
                self.assertEqual({n for n in tar.getnames() if n.endswith(".img") and n.startswith("programs/")},
                                 {"programs/%s/%s" % (e["folder"], e["file"]) for e in json.loads(listed)["programs"]})
            self.assertIn("update file %s" % upd.name, self.result.stdout)

    def test_start_system_per_device(self) -> None:
        """Each boot image has its device's start system: the tier's program and texts, the folders it
        mounts on, and what device and card layout it is for."""
        packs = [c for c in self.rig.calls() if c["tool"] == "mkfs.erofs"][2:]
        self.assertEqual(len(packs), 2)
        for c, dev in zip(packs, ARC):
            self.assertIn("--all-root", c["argv"])
            tree = card_tree(self.rig.bin / "cards" / dev / "fit" / "start.erofs")
            files = tree["files"]
            self.assertEqual(files["init"], "thimsy-start\n")
            self.assertEqual(files["pictures/640x480.pack"], "texts\n")
            self.assertEqual({d for d in tree["modes"] if d and d not in files},
                             {"dev", "proc", "sys", "games", "pictures"})
            panel = json.loads((LINUX / "board/rk3566/devices" / (dev + ".json")).read_text(encoding="utf-8"))["panel"]
            self.assertEqual(files["start.conf"],
                             "device=%s\nlayout=%s\nrotation=%d\n" % (dev, LAYOUT, panel.get("rotation", 0)))
            self.assertFalse((self.rig.bin / "cards" / dev / "start").exists())
        for c, dev in zip([c for c in self.rig.calls() if c["tool"] == "fit.py"], ARC):
            self.assertTrue(same(c["argv"][c["argv"].index("--start") + 1],
                                 self.rig.bin / "cards" / dev / "fit" / "start.erofs"))

    def test_kernel_and_system_carry_one_mark(self) -> None:
        """S00base compares thimsy.kernel= with the root's card-layout: both name this tree's kernel."""
        mark = hashlib.sha256((self.rig.bin / "Image").read_bytes()).hexdigest()[:12]
        for c, dev in zip([c for c in self.rig.calls() if c["tool"] == "fit.py"], ARC):
            self.assertIn("thimsy.kernel=" + mark, c["argv"])
            files = card_files(self.rig.bin / "cards" / dev / "rootfs.erofs")
            self.assertEqual(files["usr/share/thimsy/card-layout"], "layout=%s\nkernel=%s\n" % (LAYOUT, mark)
                             + (self.rig.bin / "cards/.family/bundle.conf").read_text(encoding="utf-8"))

    def test_blank_update_record(self) -> None:
        """Both of its places on each card, before the block map is made: bmaptool leaves out what is empty."""
        for dev in ARC:
            card = (self.rig.bin / ("thimsy-%s.img" % dev)).read_bytes()
            for at in gpt_check.RECORD_OFFSETS:
                self.assertEqual(card[at:at + 512], gpt_check.make_record())

    def test_tier_root_unpacked_with_gpu_pack(self) -> None:
        fsck = [c for c in self.rig.calls() if c["tool"] == "fsck.erofs"]
        stage = self.rig.bin / "cards" / ".root-stage"
        bt_tree = self.rig.bin / "cards" / ".bt-pack"   # on its own, then copied over the stage
        self.assertEqual(len(fsck), 3)
        for c, img, dest in zip(fsck, ("rootfs.erofs", "gpu-panfrost.erofs", "bluetooth.erofs"),
                                (stage, stage, bt_tree)):
            self.assertEqual(len(c["argv"]), 3, c)
            self.assertTrue(c["argv"][0].startswith("--extract="))
            self.assertTrue(same(c["argv"][0].split("=", 1)[1], dest))
            self.assertEqual(c["argv"][1], "--overwrite")
            self.assertTrue(same(c["argv"][2], self.rig.tier / "images" / img))

    def test_root_per_device(self) -> None:
        mk = [c for c in self.rig.calls() if c["tool"] == "mkfs.erofs"]
        for c, dev in zip(mk, list(reversed(ARC))):
            u = str(uuid.uuid5(uuid.NAMESPACE_URL, "thimsy:%s:root:%s" % (dev, EPOCH)))
            self.assertEqual(c["argv"][:5], ["-zlz4hc,9", "-C65536", "-T" + EPOCH, "-U" + u,
                                             "--all-root"])
            self.assertTrue(same(c["argv"][5], self.rig.bin / "cards" / dev / "rootfs.erofs"))
            files = card_files(self.rig.bin / "cards" / dev / "rootfs.erofs")
            self.assertEqual(json.loads(files["usr/share/thimsy/device.json"])["id"], dev)
            self.assertIn("usr/bin/thimsy-nano", files)              # the tier
            self.assertIn("usr/lib/dri/panfrost_dri.so", files)      # the GPU pack
            self.assertIn("usr/lib/modules/6.12.0/kernel/x.ko", files)
            # What its start reads first, from this root (BOOT-1500; tests/test_readahead.py).
            self.assertIn("0 0 /usr/bin/thimsy-nano\n", files["usr/share/thimsy/readahead.list"])
            # Those files' second names, which put them side by side: this root's, for root alone.
            self.assertIn(files["usr/bin/thimsy-nano"], [v for k, v in files.items() if k.startswith(".start/")])
            self.assertIn("usr/lib/firmware/rtw88/fw.bin", files)
            self.assertNotIn("usr/bin/busybox", files)               # only modules and firmware
            self.assertIn("usr/share/thimsy/family/rk3566/hook", files)
            # S04board's identity, from tools/catalog.py build (DEVICE-CATALOG.md 7)
            self.assertIn("BOARD_ID_DEVICE=%s\n" % dev, files["usr/share/thimsy/board-id"])

    def test_bluetooth_only_where_the_device_has_it(self) -> None:
        """OA-15: the ARC-D (bluetooth: true) gets the tier's Bluetooth pack, the ARC-S none."""
        self.assertIn("Bluetooth pack", self.result.stdout)
        with_bt = card_files(self.rig.bin / "cards" / "anbernic-rg-arc-d" / "rootfs.erofs")
        without = card_files(self.rig.bin / "cards" / "anbernic-rg-arc-s" / "rootfs.erofs")
        for f in BT_FILES:
            self.assertIn(f, with_bt)
            self.assertNotIn(f, without)
        self.assertIn("usr/bin/thimsy-nano", without)

    def test_data_partition(self) -> None:
        mk = [c for c in self.rig.calls() if c["tool"] == "mkfs.ext4"]
        for c, dev in zip(mk, ARC):
            a = c["argv"]
            u = str(uuid.uuid5(uuid.NAMESPACE_URL, "thimsy:%s:data:%s" % (dev, EPOCH)))
            self.assertEqual(a[:-3], ["-F", "-q", "-L", "thimsy-data", "-U", u, "-m", "3",
                                      "-E", "root_owner=0:0", "-d"])
            self.assertTrue(same(a[-3], self.rig.bin / "cards" / dev / "data-stage"))
            self.assertTrue(same(a[-2], self.rig.bin / "cards" / dev / "data.ext4"))
            self.assertEqual(a[-1], "131072k")  # genimage.cfg: data is 128M
            self.assertEqual(c["env"].get("E2FSPROGS_FAKE_TIME"), EPOCH)
            files = card_files(self.rig.bin / "cards" / dev / "data.ext4")
            self.assertEqual(sorted(files), ["thimsy/device.json"])
            self.assertEqual(json.loads(files["thimsy/device.json"])["id"], dev)

    def test_boot_img_per_device(self) -> None:
        fits = [c for c in self.rig.calls() if c["tool"] == "fit.py"]
        for c, dev in zip(fits, ARC):
            a = c["argv"]
            self.assertEqual(a[0], "build")
            self.assertEqual(a[a.index("--family") + 1], "rk3566")
            self.assertEqual(a[a.index("--device") + 1], dev)
            dtb = "rk3566-%s.dtb" % dev
            self.assertEqual(a[a.index("--dtb") + 1], dtb)
            # Without it the card starts on any board (CU-W40-D16-3).
            self.assertTrue(same(a[a.index("--board-id") + 1],
                                 LINUX / "board/rk3566/devices" / (dev + ".board-id")))
            self.assertTrue(same(a[a.index("--kernel") + 1], self.rig.bin / "Image"))
            self.assertTrue(same(a[a.index("--dtb-file") + 1], self.rig.bin / dtb))
            self.assertTrue(same(a[a.index("--out-dir") + 1], self.rig.bin / "cards" / dev / "fit"))
            img = (self.rig.bin / "cards" / dev / "boot.img").read_bytes()
            self.assertEqual(img[:8], b"THIMSFIT")

    def test_uboot_cut_and_genimage_inputs(self) -> None:
        gen = [c for c in self.rig.calls() if c["tool"] == "genimage"]
        digests = []
        for c, dev in zip(gen, ARC):
            a = c["argv"]
            # The device's cfg, with its pinned GUIDs (OA-9).
            self.assertTrue(same(a[a.index("--config") + 1],
                                 self.rig.bin / "cards" / dev / "genimage.cfg"))
            self.assertTrue(same(a[a.index("--inputpath") + 1], self.rig.bin / "cards" / dev))
            inputs = fake.card_inputs(str(self.rig.bin / ("thimsy-%s.img" % dev)))
            self.assertEqual(sorted(inputs), sorted(["boot.img", "data.ext4", "idbloader.img",
                                                     "rootfs.erofs", "u-boot.itb",
                                                     "info.vfat", "bundle.img", "guard.img"]))
            self.assertEqual(inputs["idbloader.img"]["size"], IDB)
            self.assertEqual(inputs["idbloader.img"]["sha256"],
                             hashlib.sha256(self.uboot[:IDB]).hexdigest())
            self.assertEqual(inputs["u-boot.itb"]["sha256"],
                             hashlib.sha256(self.uboot[PAD:]).hexdigest())
            digests.append({k: v["sha256"] for k, v in inputs.items()})
        for k in ("boot.img", "rootfs.erofs", "data.ext4", "info.vfat"):
            self.assertNotEqual(digests[0][k], digests[1][k], k)  # per device
        for k in ("idbloader.img", "u-boot.itb"):
            self.assertEqual(digests[0][k], digests[1][k], k)     # per family

    def test_gpt_check_invocation(self) -> None:
        checks = [c for c in self.rig.calls() if c["tool"] == "gpt_check.py"]
        self.assertEqual(len(checks), 2)
        for c, dev in zip(checks, ARC):
            a = c["argv"]
            self.assertTrue(same(a[0], self.rig.bin / ("thimsy-%s.img" % dev)))
            self.assertTrue(same(a[-1], self.rig.bin / "cards" / ".family" / "bundle.conf"))
            self.assertEqual(a[1:-1], ["--mode", "image", "--family", "rk3566", "--layout",
                                     "thimsy", "--info-mib", "64", "--release", RELEASE,
                                     "--device", dev, "--idbloader-size", str(IDB),
                                     "--card-layout", LAYOUT, "--bundle"])

    def test_pinned_cfg_per_device(self) -> None:
        """OA-9: 30-genimage.sh gives genimage the board's cfg with the GUIDs pinned for this
        release and device and the bundle behind the table, and nothing else changed."""
        conf = gpt_check.read_bundle_conf(str(self.rig.bin / "cards/.family/bundle.conf"))
        board = (LINUX / "board" / "rk3566" / "genimage.cfg").read_text(encoding="utf-8")
        pins = [c for c in self.rig.calls()
                if c["tool"] == "card_image.py" and c["argv"][0] == "cfg"]
        self.assertEqual(len(pins), 2)
        disks = set()
        for c, dev in zip(pins, ARC):
            a = c["argv"]
            self.assertEqual(a[a.index("--release") + 1], RELEASE)
            self.assertEqual(a[a.index("--device") + 1], dev)
            self.assertEqual(a[a.index("--family") + 1], "rk3566")
            text = (self.rig.bin / "cards" / dev / "genimage.cfg").read_text(encoding="utf-8")
            self.assertEqual(text, card_image.add_bundle(card_image.pin_cfg(board, RELEASE, dev), conf))
            images, problems = gpt_check.genimage_layout(text)
            self.assertEqual(problems, [])
            disk = images[0]["hdimage"]["disk-uuid"]
            self.assertEqual(disk, gpt_check.pinned_guid(RELEASE, dev, "disk"))
            disks.add(disk)
            for e in images[0]["partitions"]:
                if e["in_table"]:
                    self.assertEqual(e["uuid"],
                                     gpt_check.pinned_guid(RELEASE, dev, "part:" + e["name"]))
        self.assertEqual(len(disks), 2)

    def test_info_fat_per_device(self) -> None:
        """OA-2: each device's info.vfat is the info partition's size (card.conf's
        CARD_INFO_MIB, 64 MiB), FAT16 THIMSY-INFO by docs/linux/info-fat.md, with a README that
        names the device and an empty, hidden firmware folder."""
        infos = [c for c in self.rig.calls()
                 if c["tool"] == "card_image.py" and c["argv"][0] == "info"]
        self.assertEqual(len(infos), 2)
        for c, dev in zip(infos, ARC):
            a = c["argv"]
            self.assertEqual(a[a.index("--epoch") + 1], EPOCH)
            self.assertEqual(a[a.index("--release") + 1], RELEASE)
            model = json.loads((LINUX / "board/rk3566/devices" / (dev + ".json"))
                               .read_text(encoding="utf-8"))["model"]
            self.assertEqual(a[a.index("--model") + 1], model)
            blob = (self.rig.bin / "cards" / dev / "info.vfat").read_bytes()
            self.assertEqual(len(blob), 64 * 1024 * 1024)
            fat = test_card_image.read_fat(blob)
            self.assertEqual((fat["label"], fat["fstype"]), ("THIMSY-INFO", "FAT16   "))
            self.assertEqual(fat["dirs"], {"firmware": 0x16})
            readme = fat["files"]["README.TXT"][1].decode("utf-8")
            self.assertIn("Thimsy OS Linux %s for the %s" % (RELEASE, model), readme)
            self.assertIn("Device id: %s" % dev, readme)


@needs_sh
class RootTimesTest(unittest.TestCase):
    """CU-FONTCACHE: every file of a device's root has the build's own time (build.props' date), so a
    cache on /storage that was made for another build's files is not taken for this one's."""

    def test_the_root_has_the_builds_time(self) -> None:
        rig = Rig()
        self.addCleanup(rig.close)
        rig.kernel_and_dtbs(ARC)
        rig.uboot_combined()
        tier_root(rig, {"etc/os-release": "NAME=Thimsy\n", "usr/bin/thimsy-nano": "nano\n", VULKAN_LOADER: "loader\n",
                        "usr/share/thimsy/build.props": "ro.thimsy.build.date.utc=1800000123\n"})
        r = rig.run("hw", "--family=rk3566", THIMSY_DEVICES="anbernic-rg-arc-d")
        self.assertEqual(r.returncode, 0, r.stdout)
        root = rig.bin / "cards" / "anbernic-rg-arc-d" / "rootfs.erofs"
        self.assertEqual(card_tree(root)["time"], 1800000123)
        # mkfs.erofs takes SOURCE_DATE_EPOCH over -T, so it must not see it.
        mk = [c for c in rig.calls() if c["tool"] == "mkfs.erofs" and c["argv"][-2].endswith("rootfs.erofs")]
        self.assertEqual(len(mk), 1)
        self.assertNotIn("SOURCE_DATE_EPOCH", mk[0]["env"])


@needs_sh
@unittest.skipIf(os.name == "nt", "Windows has neither these modes nor these links")
class RootModesAndLinksTest(unittest.TestCase):
    """A real root is mostly links, and Nano and the games are not root: a link that became a copy
    or a folder only root may enter makes a card that does not start."""

    def test_modes_and_links_reach_the_root(self) -> None:
        rig = Rig()
        self.addCleanup(rig.close)
        rig.kernel_and_dtbs(ARC)
        rig.uboot_combined()
        tier_root(rig,
                  {"usr/bin/busybox": "\x7fELF\udcff", "etc/shadow": "root:*\n", VULKAN_LOADER: "loader\n"},
                  # The last one names a file only the running device has.
                  {"bin": "usr/bin", "usr/bin/sh": "busybox",
                   "etc/localtime": "/storage/.config/thimsy/localtime"},
                  {"": "755", "etc": "755", "usr": "755", "usr/bin": "755", "usr/bin/busybox": "755",
                   "etc/shadow": "600", "root": "700", "tmp": "1777"})
        fake_erofs(rig.tier / "images" / "bluetooth.erofs",
                   dict(BT_FILES, **{"usr/lib/libdbus-1.so.3.38.3": "dbus\n"}),
                   {"usr/lib/libdbus-1.so.3": "libdbus-1.so.3.38.3"},
                   {"": "755", "etc": "755", "usr": "755", "usr/share/thimsy": "755",
                    "etc/init.d/deferred/D35bluetooth": "755"})
        os.symlink("fw.bin", str(rig.target / "usr/lib/firmware/rtw88/other.bin"))
        # A checkout made with umask 077, whose hook also lost its x bit.
        linux = board_copy(rig.tmp / "linux")
        overlay = linux / "board/rk3566/common/rootfs-overlay"
        for p in [overlay] + sorted(overlay.rglob("*")):
            os.chmod(str(p), 0o700 if p.is_dir() else 0o600)
        r = rig.run("hw", "--family=rk3566", THIMSY_DEVICES="anbernic-rg-arc-d",
                    BR2_EXTERNAL_THIMSY_PATH=posix(linux))
        self.assertEqual(r.returncode, 0, r.stdout)

        root = card_tree(rig.bin / "cards/anbernic-rg-arc-d/rootfs.erofs")
        self.assertEqual(root["files"]["usr/bin/busybox"], "\x7fELF\udcff")
        self.assertEqual(root["links"], {
            "bin": "usr/bin", "usr/bin/sh": "busybox",
            "etc/localtime": "/storage/.config/thimsy/localtime",
            "usr/lib/libdbus-1.so.3": "libdbus-1.so.3.38.3",
            "usr/lib/firmware/rtw88/other.bin": "fw.bin"})
        want = {"": "755", "etc": "755", "usr": "755", "root": "700", "tmp": "1777",
                "etc/shadow": "600", "usr/bin/busybox": "755",
                "etc/init.d/deferred/D35bluetooth": "755",
                "etc/modprobe.d": "755", "etc/modprobe.d/rtw88.conf": "644",
                "usr/share/thimsy": "755", "usr/share/thimsy/family/rk3566/hook": "755",
                "usr/share/thimsy/device.json": "644", "usr/share/thimsy/board-id": "644"}
        self.assertEqual({k: root["modes"].get(k) for k in want}, want)
        data = card_tree(rig.bin / "cards/anbernic-rg-arc-d/data.ext4")
        self.assertEqual(data["modes"]["thimsy/device.json"], "644")


@needs_sh
class Rk3566OtherRunsTest(unittest.TestCase):
    """Runs that differ from the common one: one device each, to stay quick."""

    def setUp(self) -> None:
        self.rig = Rig()
        self.rig.kernel_and_dtbs(ARC)
        self.rig.uboot_combined()

    def tearDown(self) -> None:
        self.rig.close()

    def run1(self, *args: str, **env: str) -> "subprocess.CompletedProcess[str]":
        env.setdefault("THIMSY_DEVICES", "anbernic-rg-arc-d")
        return self.rig.run(*args, **env)

    def run_ok(self, *args: str, **env: str) -> str:
        r = self.run1(*args, **env)
        self.assertEqual(r.returncode, 0, r.stdout)
        return r.stdout

    def test_separate_uboot_files(self) -> None:
        (self.rig.bin / "u-boot-rockchip.bin").unlink()
        (self.rig.bin / "idbloader.img").write_bytes(b"RKNS" + b"\x03" * 1000)
        (self.rig.bin / "u-boot.itb").write_bytes(b"itb" * 100)
        self.run_ok("hw", "--family=rk3566")
        checks = [c for c in self.rig.calls() if c["tool"] == "gpt_check.py"]
        self.assertEqual(checks[0]["argv"][-6:-4], ["--idbloader-size", "1004"])

    def test_family_from_hw_word_and_tier_dir_override(self) -> None:
        # "hw rk3566" names the family for the common parts; the runner adds
        # board/rk3566/post-image.d only for --family=, so ask for both.
        other = self.rig.tmp / "elsewhere"
        shutil.copytree(str(self.rig.tier), str(other))
        shutil.rmtree(str(self.rig.tier))
        self.run_ok("hw", "rk3566", "--family=rk3566", "--tier-dir=" + posix(other))
        # One device (the ARC-D): root, GPU and Bluetooth packs unpacked, the split and the bundle, then one call of
        # each other tool, card_image.py four times (start, info, cfg, blank) and mkfs.erofs again for
        # the start system.
        self.assertEqual(len(self.rig.calls()), 16)

    def test_device_filter(self) -> None:
        self.run_ok("hw", "--family=rk3566", THIMSY_DEVICES="anbernic-rg-arc-s")
        self.assertTrue((self.rig.bin / "thimsy-anbernic-rg-arc-s.img").is_file())
        self.assertFalse((self.rig.bin / "thimsy-anbernic-rg-arc-d.img").exists())
        self.assertEqual(len([c for c in self.rig.calls() if c["tool"] == "genimage"]), 1)
        r = self.run1("hw", "--family=rk3566", THIMSY_DEVICES="no-such-device")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("no-such-device", r.stdout)

    def test_no_bluetooth_pack_for_a_device_with_bluetooth(self) -> None:
        (self.rig.tier / "images" / "bluetooth.erofs").unlink()
        r = self.run1("hw", "--family=rk3566")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("anbernic-rg-arc-d has Bluetooth", r.stdout)
        self.assertNotIn("mkfs.erofs", [c["tool"] for c in self.rig.calls()])
        # A device without Bluetooth needs no pack.
        self.run_ok("hw", "--family=rk3566", THIMSY_DEVICES="anbernic-rg-arc-s")

    def test_no_gpu_pack_stops_before_any_root(self) -> None:
        # CU-GPU-LINUX-3: a tier without the family's driver makes no card, and the build says why.
        (self.rig.tier / "images" / "gpu-panfrost.erofs").unlink()
        r = self.run1("hw", "--family=rk3566")
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("no gpu-panfrost.erofs in the tier", r.stdout)
        self.assertIn("gpu_check: missing: Mesa's Gallium library", r.stdout)
        self.assertIn("the root has no working panfrost driver set", r.stdout)
        self.assertNotIn("mkfs.erofs", [c["tool"] for c in self.rig.calls()])

    def test_gpu_pack_without_panvk(self) -> None:
        fake_erofs(self.rig.tier / "images" / "gpu-panfrost.erofs", {
            k: v for k, v in PANFROST_PACK.items() if "vulkan" not in k})
        r = self.run1("hw", "--family=rk3566")
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("gpu_check: missing: PanVK (/usr/lib/libvulkan_panfrost.so)", r.stdout)
        self.assertNotIn("missing: EGL", r.stdout)
        self.assertNotIn("mkfs.erofs", [c["tool"] for c in self.rig.calls()])

    def test_driver_in_the_tier_root_needs_no_pack(self) -> None:
        (self.rig.tier / "images" / "gpu-panfrost.erofs").unlink()
        tier_root(self.rig, dict(PANFROST_PACK, **{VULKAN_LOADER: "loader\n"}))
        self.assertIn("the panfrost driver set is complete", self.run_ok("hw", "--family=rk3566"))

    def test_an_emulator_that_is_not_there_stops_before_any_root(self) -> None:
        # Nano would show no Dreamcast emulator and say nothing.
        flycast = json.dumps({"id": "flycast", "launch": {"linux": [{"id": "flycast", "argv": ["/usr/bin/flycast"]}]}})
        tier_root(self.rig, {
            VULKAN_LOADER: "loader\n", "usr/share/thimsy/emulators/flycast.json": flycast,
            "usr/bin/flycast-sdl": "program\n"})
        r = self.run1("hw", "--family=rk3566")
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("emulators_check: missing: /usr/bin/flycast (flycast.json's program)", r.stdout)
        self.assertIn("the root lacks emulators its definitions start", r.stdout)
        self.assertNotIn("mkfs.erofs", [c["tool"] for c in self.rig.calls()])

    def test_a_program_the_table_does_not_find_stops_before_any_root(self) -> None:
        fake_erofs(self.rig.tier / "images" / "rootfs.erofs",
                   {VULKAN_LOADER: "loader\n", **{k: v for k, v in TIER_FILES.items() if "bin/ppsspp" not in k}})
        r = self.run1("hw", "--family=rk3566")
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("program_pack: ppsspp: nothing is named usr/bin/ppsspp", r.stdout)
        self.assertIn("the programs could not be taken out of the system", r.stdout)
        self.assertNotIn("mkfs.erofs", [c["tool"] for c in self.rig.calls()])

    def test_the_test_layout_keeps_the_programs_in_the_system(self) -> None:
        """The way back (linux/docs/programs.md): the same card as before the programs' move."""
        r = self.run_board(TEST_LAYOUT, THIMSY_DEVICES="anbernic-rg-arc-d")
        self.assertEqual(r.returncode, 0, r.stdout)
        calls = self.rig.calls()
        self.assertEqual([c["tool"] for c in calls], [
            "fsck.erofs", "fsck.erofs", "fsck.erofs", "mkfs.erofs", "mkfs.ext4", "card_image.py", "mkfs.erofs",
            "fit.py", "card_image.py", "card_image.py", "genimage", "card_image.py", "bmaptool", "gpt_check.py"])
        self.assertEqual(calls[-1]["argv"][-2:], ["--card-layout", "rk3566-test1g"])
        cards = self.rig.bin / "cards"
        self.assertFalse((cards / ".programs").exists())
        self.assertFalse((cards / ".family/bundle.img").exists())
        root = card_files(cards / "anbernic-rg-arc-d/rootfs.erofs")
        for f in TIER_FILES:
            self.assertIn(f, root)
        self.assertNotIn("usr/share/thimsy/programs.json", root)
        self.assertRegex(root["usr/share/thimsy/card-layout"], r"\Alayout=rk3566-test1g\nkernel=[0-9a-f]{12}\n\Z")
        self.assertEqual((cards / "anbernic-rg-arc-d/genimage.cfg").read_text(encoding="utf-8"), card_image.pin_cfg(
            (LINUX / "board/rk3566/genimage-test1g.cfg").read_text(encoding="utf-8"), RELEASE, "anbernic-rg-arc-d"))

    def test_programs_do_not_depend_on_the_devices_made(self) -> None:
        """A device without Bluetooth made alone: the pack's libraries stay in the system all the same."""
        listed = self.rig.bin / "cards/.programs/programs.json"
        self.run_ok("hw", "--family=rk3566")
        both = listed.read_bytes()
        self.rig.log.unlink()
        self.run_ok("hw", "--family=rk3566", THIMSY_DEVICES="anbernic-rg-arc-s")
        self.assertEqual(listed.read_bytes(), both)
        split = [c["argv"] for c in self.rig.calls() if c["tool"] == "program_pack.py"][0]
        self.assertTrue(same(split[split.index("--also") + 1], self.rig.bin / "cards/.bt-pack"))
        self.assertNotIn("usr/bin/dbus-daemon", card_files(self.rig.bin / "cards/anbernic-rg-arc-s/rootfs.erofs"))

    def test_syncthing_pack_on_the_data_partition(self) -> None:
        # OQ-SYNCTHING (OA-83, CU-SYNCTHING): a tier that built the Syncthing pack puts it on each
        # card's data partition, beside device.json; the root does not carry it.
        fake_erofs(self.rig.tier / "images" / "syncthing.erofs", {"usr/bin/syncthing": "syncthing\n"})
        self.run_ok("hw", "--family=rk3566")
        files = card_files(self.rig.bin / "cards" / "anbernic-rg-arc-d" / "data.ext4")
        self.assertEqual(sorted(files), ["thimsy/device.json", "thimsy/packs/syncthing.erofs"])
        root = card_files(self.rig.bin / "cards" / "anbernic-rg-arc-d" / "rootfs.erofs")
        self.assertNotIn("usr/bin/syncthing", root)
        # The split sees it, so that no library it needs leaves the system.
        split = [c["argv"] for c in self.rig.calls() if c["tool"] == "program_pack.py"][0]
        self.assertTrue(same(split[len(split) - split[::-1].index("--also")], self.rig.bin / "cards/.syncthing"))

    def test_bluetooth_not_a_boolean(self) -> None:
        board = board_copy(self.rig.tmp / "linux")
        js = board / "board/rk3566/devices/anbernic-rg-arc-d.json"
        d = json.loads(js.read_text(encoding="utf-8"))
        d["bluetooth"] = "yes"
        write_lf(js, json.dumps(d))
        r = subprocess.run(SH + [posix(board / "board/common/post-image.sh"), posix(self.rig.bin),
                                 "hw", "--family=rk3566"],
                           env=dict(self.rig.env, BR2_EXTERNAL_THIMSY_PATH=posix(board),
                                    THIMSY_DEVICES="anbernic-rg-arc-d"),
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           universal_newlines=True, timeout=600)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("bluetooth is not true or false", r.stdout)

    def test_bluetooth_pack_and_family_overlay_share_a_file(self) -> None:
        """A path both the Bluetooth pack and the family's overlay have fails the build before any
        root is made, instead of the pack silently winning; usr/share/thimsy, a directory both have,
        does not count (the common run passes with it)."""
        board = board_copy(self.rig.tmp / "linux")
        write_lf(board / "board/rk3566/common/rootfs-overlay/etc/init.d/deferred/D35bluetooth", "family\n")

        def run(device: str) -> "subprocess.CompletedProcess[str]":
            return subprocess.run(SH + [posix(board / "board/common/post-image.sh"), posix(self.rig.bin),
                                        "hw", "--family=rk3566"],
                                  env=dict(self.rig.env, BR2_EXTERNAL_THIMSY_PATH=posix(board),
                                           THIMSY_DEVICES=device),
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  universal_newlines=True, timeout=600)

        r = run("anbernic-rg-arc-d")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("board/rk3566/common/rootfs-overlay and the Bluetooth pack both have: "
                      "/etc/init.d/deferred/D35bluetooth\n", r.stdout)
        self.assertNotIn("mkfs.erofs", [c["tool"] for c in self.rig.calls()])
        # A device without Bluetooth never takes the pack, so nothing clashes.
        r = run("anbernic-rg-arc-s")
        self.assertEqual(r.returncode, 0, r.stdout)

    def run_board(self, change: Dict[str, str], *args: str, **env: str) -> "subprocess.CompletedProcess[str]":
        """A run with other words in the board's card.conf."""
        board = self.rig.board(change)
        e = dict(self.rig.env, BR2_EXTERNAL_THIMSY_PATH=posix(board), THIMSY_DEVICES="anbernic-rg-arc-s")
        e.update(env)
        return subprocess.run(SH + [posix(board / "board/common/post-image.sh"), posix(self.rig.bin),
                                    "hw", "--family=rk3566"],
                              env=e, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              universal_newlines=True, timeout=600)

    def test_a_release_refuses_the_test_layout(self) -> None:
        """A target that is published is for the layout every card of the release has."""
        shutil.copytree(str(self.rig.tier), str(self.rig.tmp / "output-thimsy_v8_0_release"))
        r = self.run_board(TEST_LAYOUT, THIMSY_BUILD_TARGET="thimsy_rk3566_hw")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("CARD_LAYOUT=rk3566-test1g is for test cards only", r.stdout)
        self.assertEqual(self.rig.calls(), [])
        r = self.run_board({}, THIMSY_BUILD_TARGET="thimsy_rk3566_hw")
        self.assertEqual(r.returncode, 0, r.stdout)
        check = [c for c in self.rig.calls() if c["tool"] == "gpt_check.py"][0]["argv"]
        self.assertEqual(check[-4:-1], ["--card-layout", "rk3566-1", "--bundle"])
        dev = self.rig.bin / "cards/anbernic-rg-arc-s"
        self.assertIn("size = 512M", (dev / "genimage.cfg").read_text(encoding="utf-8"))
        self.assertIn("layout=rk3566-1\n", card_files(dev / "rootfs.erofs")["usr/share/thimsy/card-layout"])

    def test_how_full_the_systems_partition_may_be(self) -> None:
        """From 75 % a warning; above 90 % no release, while a test card may be full."""
        mib = 1024 ** 2
        for layout, slot, percent, ok, warned in (({}, 512, 74, True, False), ({}, 512, 80, True, True),
                                                  ({}, 512, 91, False, True), (TEST_LAYOUT, 1024, 95, True, True)):
            with self.subTest(slot=slot, percent=percent):
                r = self.run_board(layout, FAKE_EROFS_BYTES=str(slot * mib // 100 * percent))
                self.assertEqual("may fill 90 % of its partition" in r.stdout, not ok, r.stdout)
                self.assertEqual("WARNING: the system fills" in r.stdout, warned)

    def test_how_the_system_is_packed(self) -> None:
        def packed(word: str, **env: str) -> "subprocess.CompletedProcess[str]":
            self.rig.log.write_text("", encoding="utf-8")
            return self.run_board({"CARD_ROOT_PACK=lz4hc16": "CARD_ROOT_PACK=" + word}, **env)

        r = packed("lz4hc64")
        self.assertEqual(r.returncode, 0, r.stdout)
        mk = [c for c in self.rig.calls() if c["tool"] == "mkfs.erofs"][0]["argv"]
        self.assertEqual(mk[:2], ["-zlz4hc,9", "-C65536"])
        r = packed("zstd9")
        self.assertIn("needs a kernel with CONFIG_EROFS_FS_ZIP_ZSTD=y", r.stdout)
        write_lf(self.rig.base / "build/linux-7.3.5/.config", "CONFIG_EROFS_FS_ZIP_ZSTD=y\n")
        self.assertEqual(packed("zstd9").returncode, 0)
        mk = [c for c in self.rig.calls() if c["tool"] == "mkfs.erofs"][0]["argv"]
        self.assertEqual(mk[:2], ["-zzstd,9", "-C65536"])
        self.assertIn("is not lz4hc16, lz4hc64 or zstd9", packed("lzma").stdout)

    def test_no_start_system_stops_the_build(self) -> None:
        (self.rig.tier / "images/start/init").unlink()
        r = self.run1("hw", "--family=rk3566")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("build the tier with thimsy-update first", r.stdout)

    def test_a_loader_that_reaches_the_update_record_stops_the_build(self) -> None:
        blob = bytearray(self.rig.uboot_combined())
        blob[IDB:PAD] = b"\xff" * (PAD - IDB)          # binman's own filling is no loader
        (self.rig.bin / "u-boot-rockchip.bin").write_bytes(bytes(blob))
        self.run_ok("hw", "--family=rk3566")
        blob[IDB] = 1
        (self.rig.bin / "u-boot-rockchip.bin").write_bytes(bytes(blob))
        r = self.run1("hw", "--family=rk3566")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("runs into the update record at sector 12287", r.stdout)

    def bootargs_words(self, target: str, **env: str) -> List[str]:
        """What 25-boot-img.sh appends to the family's bootargs for TARGET."""
        self.rig.log.write_text("", encoding="utf-8")
        self.run_ok("hw", "--family=rk3566", THIMSY_DEVICES="anbernic-rg-arc-s", THIMSY_BUILD_TARGET=target,
                    THIMSY_TIER_DIR=posix(self.rig.tier), **env)
        argv = [c for c in self.rig.calls() if c["tool"] == "fit.py"][0]["argv"]
        return " ".join(argv[i + 1] for i, a in enumerate(argv) if a == "--bootargs-append").split()

    def test_the_kernels_text_on_the_panel_is_a_test_cards_switch(self) -> None:
        """THIMSY_PANEL_CONSOLE=1 (linux/build.sh): the way to see why a card stops before init."""
        panel = ["fbcon=nodefer", "console=tty0", "console=ttyS2,1500000n8"]
        plain = self.bootargs_words("thimsy_rk3566_hw_dev")
        self.assertIn("loglevel=7", plain)
        self.assertEqual([w for w in plain if w in panel], [])
        self.assertEqual(self.bootargs_words("thimsy_rk3566_hw_dev", THIMSY_PANEL_CONSOLE="0"), plain)
        self.assertEqual(self.bootargs_words("thimsy_rk3566_hw_dev", THIMSY_PANEL_CONSOLE="1"), plain + panel)
        # A release has only the kernel's mark; the layout of test cards is not for it.
        self.rig.log.write_text("", encoding="utf-8")
        r = self.run_board({}, THIMSY_BUILD_TARGET="thimsy_rk3566_hw", THIMSY_PANEL_CONSOLE="1",
                           THIMSY_TIER_DIR=posix(self.rig.tier))
        self.assertEqual(r.returncode, 0, r.stdout)
        argv = [c for c in self.rig.calls() if c["tool"] == "fit.py"][0]["argv"]
        self.assertRegex(" ".join(argv[i + 1] for i, a in enumerate(argv) if a == "--bootargs-append"),
                         r"^thimsy\.kernel=[0-9a-f]{12}$")

    @fake_coreutils
    def test_bluetooth_pack_copy_failure_fails_the_build(self) -> None:
        """W8-SMALL-11: a cp of the unpacked Bluetooth pack into the stage that fails stops the build
        with the card assembly's own message, before the device with Bluetooth gets a root."""
        # A cp first on PATH that fails only for the pack's tree and is the real cp otherwise.
        cp = self.rig.fakebin / "cp"
        write_lf(cp, '#!/bin/sh\nfor a in "$@"; do\n\tcase $a in\n'
                     '\t*/.bt-pack/.) echo "cp: fake failure" >&2; exit 1 ;;\n\tesac\ndone\n'
                     'exec /bin/cp "$@"\n')
        os.chmod(str(cp), 0o755)
        r = self.run1("hw", "--family=rk3566")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("cp: fake failure\n", r.stdout)
        self.assertIn("10-erofs: could not copy the Bluetooth pack into the stage\n", r.stdout)
        self.assertNotIn("mkfs.erofs", [c["tool"] for c in self.rig.calls()])
        # A device without Bluetooth never copies the pack.
        self.run_ok("hw", "--family=rk3566", THIMSY_DEVICES="anbernic-rg-arc-s")

    def test_gpt_check_failure_fails_the_build(self) -> None:
        """A good card after the bad one does not save the build, and the bad one is not left where
        build.sh's next "card" run, for another device, would copy it from."""
        r = self.run1("hw", "--family=rk3566", FAKE_GPT_BAD=ARC[0], THIMSY_DEVICES=" ".join(ARC))
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("the GPT check failed for: %s\n" % ARC[0], r.stdout)
        self.assertIn("40-gpt-check.sh failed", r.stdout)
        self.assertEqual(sorted(p.name for p in self.rig.bin.glob("thimsy-*.img*")),
                         ["thimsy-%s.img" % ARC[1], "thimsy-%s.img.bmap" % ARC[1]])

    def test_root_larger_than_its_slot(self) -> None:
        r = self.run1("hw", "--family=rk3566", FAKE_EROFS_BYTES=str(1024 ** 3 + 4096))
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("the root partition holds 536870912", r.stdout)
        self.assertNotIn("genimage", [c["tool"] for c in self.rig.calls()])

    def test_tool_failure_stops_the_build(self) -> None:
        for tool in ("fsck.erofs", "program_pack.py", "mkfs.erofs", "mkfs.ext4", "fit.py", "genimage"):
            with self.subTest(tool=tool):
                self.rig.log.unlink(missing_ok=True)
                r = self.run1("hw", "--family=rk3566", FAKE_FAIL=tool)
                self.assertNotEqual(r.returncode, 0)
                self.assertRegex(r.stdout, "the programs could not" if tool == "program_pack.py" else
                                 re.escape(tool) + " (build )?(failed|could not)")
                self.assertEqual(self.rig.calls()[-1]["tool"], tool)  # nothing ran after it
                self.assertEqual(list(self.rig.bin.glob("thimsy-*")), [])

    def test_no_tier(self) -> None:
        shutil.rmtree(str(self.rig.tier))
        r = self.run1("hw", "--family=rk3566")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("build the tier first", r.stdout)
        self.assertEqual(self.rig.calls(), [])

    def test_no_uboot(self) -> None:
        (self.rig.bin / "u-boot-rockchip.bin").unlink()
        r = self.run1("hw", "--family=rk3566")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("no U-Boot", r.stdout)

    def test_missing_dtb(self) -> None:
        (self.rig.bin / "rk3566-anbernic-rg-arc-d.dtb").unlink()
        r = self.run1("hw", "--family=rk3566")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("no rk3566-anbernic-rg-arc-d.dtb", r.stdout)

    def test_rerun_is_clean(self) -> None:
        self.run_ok("hw", "--family=rk3566")
        # The fake card names every input's digest.
        outputs = [self.rig.bin / n for n in (
            "thimsy-anbernic-rg-arc-d.img", "cards/anbernic-rg-arc-d/genimage.cfg",
            "thimsy-linux-%s-full-anbernic-rg-arc-d.update.tar" % RELEASE)]
        first = [p.read_bytes() for p in outputs]
        self.run_ok("hw", "--family=rk3566")
        for p, data in zip(outputs, first):
            self.assertEqual(p.read_bytes(), data, p.name)

    def test_a_rebuilt_part_reaches_the_card(self) -> None:
        """The card folder kept the first build's u-boot.itb, so a rebuilt U-Boot never reached
        the card. (An update file carries none.)"""
        self.run_ok("hw", "--family=rk3566")
        blob = b"RKNS".ljust(PAD, b"\0") + b"\xd0\x0d\xfe\xed" + b"\x07" * 50000
        (self.rig.bin / "u-boot-rockchip.bin").write_bytes(blob)
        self.run_ok("hw", "--family=rk3566")
        inputs = fake.card_inputs(str(self.rig.bin / "thimsy-anbernic-rg-arc-d.img"))
        self.assertEqual(inputs["u-boot.itb"]["sha256"], hashlib.sha256(blob[PAD:]).hexdigest())

    def test_a_failed_build_leaves_no_older_card(self) -> None:
        """Only this build's devices: another one's card stays."""
        self.run_ok("hw", "--family=rk3566", THIMSY_DEVICES="anbernic-rg-arc-s")
        self.run_ok("hw", "--family=rk3566", THIMSY_VERSION="1.1.0")
        r = self.run1("hw", "--family=rk3566", FAKE_EROFS_BYTES=str(1024 ** 3 + 4096))
        self.assertNotEqual(r.returncode, 0)
        left = sorted(p.name for p in self.rig.bin.glob("thimsy-*"))
        self.assertEqual(left, ["thimsy-anbernic-rg-arc-s.img", "thimsy-anbernic-rg-arc-s.img.bmap",
                                "thimsy-linux-%s-full-anbernic-rg-arc-s.update.tar" % RELEASE])

    def test_idbloader_without_its_magic_stops_the_build(self) -> None:
        (self.rig.bin / "u-boot-rockchip.bin").write_bytes(b"\0" * PAD + b"itb" * 100)
        r = self.run1("hw", "--family=rk3566")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("idbloader.img does not start with RKNS", r.stdout)

    def test_unknown_option_stops_the_build(self) -> None:
        r = self.run1("hw", "--family=rk3566", "--teir-dir=/x")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("unknown option '--teir-dir=/x'", r.stdout)

    def test_release_changes_the_guids(self) -> None:
        """OA-9: the GUIDs follow the release; with no THIMSY_VERSION and no build.props,
        card_release's last resort is 0.0.0-dev, as 20-build-props.sh's."""
        cfg = self.rig.bin / "cards/anbernic-rg-arc-d/genimage.cfg"
        self.run_ok("hw", "--family=rk3566", THIMSY_VERSION="9.9.9")
        self.assertIn(gpt_check.pinned_guid("9.9.9", "anbernic-rg-arc-d", "disk"),
                      cfg.read_text(encoding="utf-8"))
        write_lf(self.rig.target / "usr/share/thimsy/build.props",
                 "ro.thimsy.build.version=7.0.0\n")
        self.run_ok("hw", "--family=rk3566", THIMSY_VERSION="")
        self.assertIn(gpt_check.pinned_guid("7.0.0", "anbernic-rg-arc-d", "disk"),
                      cfg.read_text(encoding="utf-8"))
        (self.rig.target / "usr/share/thimsy/build.props").unlink()
        self.run_ok("hw", "--family=rk3566", THIMSY_VERSION="")
        self.assertIn(gpt_check.pinned_guid("0.0.0-dev", "anbernic-rg-arc-d", "disk"),
                      cfg.read_text(encoding="utf-8"))

    def test_bad_release_stops_the_build(self) -> None:
        r = self.run1("hw", "--family=rk3566", THIMSY_VERSION="1.0 beta")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("bad release", r.stdout)
        self.assertNotIn("genimage", [c["tool"] for c in self.rig.calls()])


@needs_sh
class RealGptCheckTest(unittest.TestCase):
    """40-gpt-check.sh's arguments, given to the real gpt_check.py. The fake genimage's root is shrunk to
    1 MiB, so the layouts' sizes for it are too (test_layout.py checks the real ones)."""

    def setUp(self) -> None:
        self.rig = Rig()
        self.rig.kernel_and_dtbs(ARC)
        self.rig.uboot_combined()
        write_lf(self.rig.tools / "gpt_check.py",
                 "import sys\nsys.path.insert(0, %r)\nsys.path.insert(0, %r)\n"
                 "import post_image_fake_tool as t\nt.log('gpt_check.py', sys.argv[1:])\n"
                 "import gpt_check\n"
                 "gpt_check.CARD_LAYOUTS = {k: (v[0], 1) for k, v in gpt_check.CARD_LAYOUTS.items()}\nsys.exit(gpt_check.main(sys.argv[1:]))\n"
                 % (str(HERE), str(LINUX / "tools")))

    def tearDown(self) -> None:
        self.rig.close()

    def test_good_cards_pass(self) -> None:
        """The image carries the cfg's pinned GUIDs, info.vfat's FAT, the guard and the bundle, and
        the real gpt_check.py, given the release, the device and the bundle, passes it."""
        r = self.rig.run("hw", "--family=rk3566", FAKE_GENIMAGE_GPT="good",
                         THIMSY_DEVICES="anbernic-rg-arc-d")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertEqual(r.stdout.count(": ok"), 1, r.stdout)
        rep = gpt_check.check_image(str(self.rig.bin / "thimsy-anbernic-rg-arc-d.img"),
                                    family="rk3566")
        self.assertIn("it must end 1 MiB after its last entry", "\n".join(rep.errors))   # not told of the bundle
        self.assertEqual(rep.info["gpt"]["disk_guid"],
                         gpt_check.pinned_guid(RELEASE, "anbernic-rg-arc-d", "disk"))
        self.assertEqual(rep.info["entries"][4]["filesystem"], "vfat")

    def test_other_release_fails(self) -> None:
        """A cfg pinned for another release than the one 40-gpt-check.sh checks."""
        cfg_tool = self.rig.tools / "card_image.py"
        write_lf(cfg_tool, cfg_tool.read_text().replace(
            "sys.argv[0] = ", "sys.argv = [a if a != %r else '1.1.0' for a in sys.argv]\n"
                              "sys.argv[0] = " % RELEASE, 1))
        r = self.rig.run("hw", "--family=rk3566", FAKE_GENIMAGE_GPT="good",
                         THIMSY_DEVICES="anbernic-rg-arc-d",
                         BR2_EXTERNAL_THIMSY_PATH=posix(self.rig.board(TEST_LAYOUT)))
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("(OA-9)", r.stdout)

    def test_basic_data_entry_fails(self) -> None:
        r = self.rig.run("hw", "--family=rk3566", FAKE_GENIMAGE_GPT="basic",
                         THIMSY_DEVICES="anbernic-rg-arc-d",
                         BR2_EXTERNAL_THIMSY_PATH=posix(self.rig.board(TEST_LAYOUT)))
        self.assertNotEqual(r.returncode, 0, r.stdout)
        self.assertIn("FAIL", r.stdout)


@needs_sh
class QemuCardTest(unittest.TestCase):
    def setUp(self) -> None:
        self.rig = Rig(family="qemu-aarch64-virt", tier="thimsy_v8_0",
                       hw="thimsy_qemu_aarch64_hw")
        write_lf(self.rig.bin / "Image", "kernel\n")

    def tearDown(self) -> None:
        self.rig.close()

    def test_qemu_card(self) -> None:
        r = self.rig.run("hw", "--family=qemu-aarch64-virt")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("no gpu-swrast.erofs in the tier", r.stdout)
        tools = [c["tool"] for c in self.rig.calls()]
        self.assertEqual(tools, ["fsck.erofs", "fsck.erofs", "program_pack.py", "program_pack.py", "mkfs.erofs",
                                 "mkfs.ext4", "card_image.py",
                                 "card_image.py", "genimage", "card_image.py", "bmaptool", "gpt_check.py"])
        card = self.rig.bin / "thimsy-qemu-virt.img"
        self.assertEqual(sorted(fake.card_inputs(str(card))),
                         ["bundle.img", "data.ext4", "guard.img", "info.vfat", "rootfs.erofs"])
        gpt = self.rig.calls()[-1]["argv"]
        self.assertTrue(same(gpt[0], card))
        self.assertEqual(gpt[1:-1], ["--mode", "image", "--family", "qemu-aarch64-virt",
                                   "--layout", "thimsy", "--info-mib", "1", "--release",
                                   RELEASE, "--device", "qemu-virt", "--card-layout", "qemu-1",
                                   "--bundle"])
        root = card_files(self.rig.bin / "cards" / "qemu-virt" / "rootfs.erofs")
        self.assertEqual(json.loads(root["usr/share/thimsy/device.json"])["id"], "qemu-virt")
        for f in BT_FILES:  # the virt machine has no Bluetooth (OA-15)
            self.assertNotIn(f, root)

    def test_explicit_tier_dir(self) -> None:
        moved = self.rig.tmp / "tier-elsewhere"
        shutil.move(str(self.rig.tier), str(moved))
        r = self.rig.run("hw", "--family=qemu-aarch64-virt", THIMSY_TIER_DIR=posix(moved))
        self.assertEqual(r.returncode, 0, r.stdout)


@needs_sh
class TierTreeTest(unittest.TestCase):
    def setUp(self) -> None:
        self.rig = Rig()

    def tearDown(self) -> None:
        self.rig.close()

    def test_tier_checks_its_root_only(self) -> None:
        fake_erofs(self.rig.bin / "rootfs.erofs", {"etc/os-release": "x\n"})
        r = self.rig.run("tier", "v8_0")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("tier v8_0: rootfs.erofs", r.stdout)
        self.assertIn("root slot checked when a card is made", r.stdout)
        self.assertIn("no card in a tier tree; skipped", r.stdout)
        self.assertEqual(self.rig.calls(), [])
        self.assertFalse((self.rig.bin / "cards").exists())

    def test_tier_root_not_erofs(self) -> None:
        write_lf(self.rig.bin / "rootfs.erofs", "not an image\n")
        r = self.rig.run("tier", "v8_0")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("not an EROFS image", r.stdout)

    def test_tier_root_too_large(self) -> None:
        p = self.rig.bin / "rootfs.erofs"
        fake_erofs(p, {})
        with open(str(p), "r+b") as f:
            f.truncate(1024 ** 3 + 512)
        # With the programs still in it no card is made of it as it is.
        self.assertEqual(self.rig.run("tier", "v8_0").returncode, 0)
        r = self.rig.run("tier", "v8_0", BR2_EXTERNAL_THIMSY_PATH=posix(self.rig.board(TEST_LAYOUT)))
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("the smallest root slot is 1073741824", r.stdout)


@needs_sh
class CardLibTest(unittest.TestCase):
    """lib/card.sh's genimage.cfg readers on the boards' real files."""

    def sh(self, script: str) -> str:
        assert SH is not None
        lib = posix(LINUX / "board/common/post-image.d/lib/card.sh")
        r = subprocess.run(SH + ["-c", '. "$1"; ' + script, "sh", lib],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           universal_newlines=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout

    def test_parses(self) -> None:
        assert SH is not None
        r = subprocess.run(SH + ["-n", posix(LINUX / "board/common/post-image.d/lib/card.sh")],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           universal_newlines=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stdout)

    def test_cfg_readers(self) -> None:
        for fam, out, images in (
                ("rk3566", "thimsy-rk3566.img",
                 ["idbloader.img", "u-boot.itb", "boot.img", "rootfs.erofs", "data.ext4",
                  "info.vfat"]),
                ("qemu-aarch64-virt", "thimsy-qemu-aarch64-virt.img",
                 ["rootfs.erofs", "data.ext4", "info.vfat"])):
            cfg = posix(LINUX / "board" / fam / "genimage.cfg")
            got = self.sh('for p in idbloader uboot boot root data info games; do '
                          'printf "%%s=%%s\\n" $p "$(card_part_bytes %s $p)"; done; '
                          'card_cfg_output %s; card_cfg_images %s' % (cfg, cfg, cfg)).split("\n")
            sizes = dict(line.split("=") for line in got[:7])
            if fam == "rk3566":
                self.assertEqual(sizes["idbloader"], str(8160 * 1024))
            self.assertEqual(sizes["uboot"], str(8 * 1024 ** 2))
            self.assertEqual(sizes["boot"], str(40 * 1024 ** 2))
            self.assertEqual(sizes["root"], str(512 * 1024 ** 2))
            self.assertEqual(sizes["data"], str(128 * 1024 ** 2))
            self.assertEqual(sizes["info"], str((64 if fam == "rk3566" else 1) * 1024 ** 2))
            self.assertEqual(sizes["games"], "")
            self.assertEqual(got[7], out)
            self.assertEqual([x for x in got[8:] if x], images)

    def test_layout_names_its_cfg(self) -> None:
        tmp = Path(tempfile.mkdtemp(prefix="card-layout-"))
        self.addCleanup(shutil.rmtree, str(tmp), True)
        for conf, cfg in ((None, "genimage.cfg"), ("CARD_GPU_PACK=x\n", "genimage.cfg"),
                          ("CARD_LAYOUT=rk3566-1\n", "genimage.cfg"),
                          ("CARD_LAYOUT=rk3566-test1g\n", "genimage-test1g.cfg")):
            if conf is not None:
                write_lf(tmp / "card.conf", conf)
            self.assertEqual(self.sh("card_layout_cfg %s" % posix(tmp)), posix(tmp / cfg) + "\n")
        for board, (family, _) in gpt_check.CARD_LAYOUTS.items():
            suffix = board.rsplit("-", 1)[1]
            name = "genimage.cfg" if suffix == "1" else "genimage-%s.cfg" % suffix
            self.assertTrue((LINUX / "board" / family / name).is_file(), board)

    def test_card_release(self) -> None:
        """OA-9's release: THIMSY_VERSION, else TARGET_DIR's build.props, else 0.0.0-dev."""
        tmp = Path(tempfile.mkdtemp(prefix="card-release-"))
        self.addCleanup(shutil.rmtree, str(tmp), True)
        write_lf(tmp / "usr/share/thimsy/build.props",
                 "ro.thimsy.build.type=dev\nro.thimsy.build.version=2.0.0\n")
        t = posix(tmp)
        self.assertEqual(self.sh("THIMSY_VERSION=1.0.0 TARGET_DIR=%s card_release" % t),
                         "1.0.0\n")
        self.assertEqual(self.sh("THIMSY_VERSION= TARGET_DIR=%s card_release" % t), "2.0.0\n")
        self.assertEqual(self.sh("THIMSY_VERSION= TARGET_DIR=%s/none card_release" % t),
                         "0.0.0-dev\n")


class BootCmdTest(unittest.TestCase):
    """board/rk3566/uboot/boot.cmd against fit.py's facts (G2b-5 to G2b-7)."""

    def setUp(self) -> None:
        text = (LINUX / "board/rk3566/uboot/boot.cmd").read_text(encoding="utf-8")
        self.assertNotIn("\r", text)
        self.lines = [x.strip() for x in text.split("\n")
                      if x.strip() and not x.strip().startswith("#")]
        self.code = "\n".join(self.lines)
        self.fam = fit.FAMILIES["rk3566"]

    def test_addresses_and_magic(self) -> None:
        self.assertIn("setenv thimsy_hdr 0x%08x" % self.fam["header_load"], self.lines)
        self.assertIn("setenv thimsy_fit 0x%08x" % self.fam["fit_load"], self.lines)
        w0, w1 = fit.magic_words(self.fam["magic"])
        self.assertIn('test "${thimsy_m0}" = "%s"' % w0, self.code)
        self.assertIn('test "${thimsy_m1}" = "%s"' % w1, self.code)
        # The header: magic words at +0 and +4, the FIT's sector count at +8 and
        # its first sector in the boot half at +12, behind the start system.
        self.assertIn("setexpr.l thimsy_m0 *${thimsy_hdr}", self.lines)
        self.assertIn("setexpr thimsy_a ${thimsy_hdr} + 4", self.lines)
        self.assertIn("setexpr thimsy_a ${thimsy_hdr} + 8", self.lines)
        self.assertIn("setexpr.l thimsy_n *${thimsy_a}", self.lines)
        self.assertIn("setexpr thimsy_a ${thimsy_hdr} + c", self.lines)
        self.assertIn("setexpr.l thimsy_fs *${thimsy_a}", self.lines)
        self.assertIn("setexpr thimsy_fs ${thimsy_bs} + ${thimsy_fs}", self.lines)
        self.assertIn("mmc read ${thimsy_fit} ${thimsy_fs} ${thimsy_n}", self.code)
        # fit.py's header agrees: u32 LE at +8 and +12.
        hdr = fit.make_header(1500, self.fam["magic"], 8192, 70000)
        self.assertEqual(struct.unpack_from("<II", hdr, 8), (3, 8192))

    def test_bootargs_from_the_fit_and_root_partuuid(self) -> None:
        self.assertIn("fdt get value thimsy_conf /configurations default", self.lines)
        self.assertIn("fdt get value thimsy_args /configurations/${thimsy_conf} bootargs",
                      self.lines)
        self.assertIn("part uuid mmc ${thimsy_dev}:3 thimsy_root", self.code)
        self.assertIn('setenv bootargs "${thimsy_args} root=PARTUUID=${thimsy_root} '
                      'thimsy.loader=${thimsy_loader}"', self.lines)
        self.assertEqual(self.lines[-1], "bootm ${thimsy_fit}")
        # The FIT's configuration really carries the bootargs the script reads.
        its = fit.write_its(fit.resolve("rk3566", "anbernic-rg-arc-d",
                                        "rk3566-anbernic-rg-arc-d.dtb", None))
        self.assertIn('default = "conf";', its)
        self.assertIn('bootargs = "%s";' % self.fam["bootargs"], its)
        self.assertNotIn("root=", self.fam["bootargs"])

    def test_partition_by_name_on_one_card(self) -> None:
        self.assertIn("part start mmc ${thimsy_dev} boot thimsy_bs", self.code)
        self.assertNotRegex(self.code, r"mmc\s+(dev|read)\s+0\b")
        self.assertNotRegex(self.code, r"\bmmc 0\b")

    def test_board_check_before_bootm(self) -> None:
        """The board check (CU-W40-D16-3): the FIT's /thimsy node against U-Boot's ${fdtfile}."""
        line = next(x for x in self.lines if "/thimsy fdtfile" in x)
        at = self.lines.index(line)
        self.assertGreater(at, self.lines.index("fdt addr ${thimsy_fit}"))
        self.assertLess(at, self.lines.index("bootm ${thimsy_fit}"))
        self.assertTrue(line.startswith("if fdt get value thimsy_bf /thimsy fdtfile; then "), line)
        self.assertIn("fdt get value thimsy_bm /thimsy model", line)
        self.assertIn("fdt get value thimsy_be /thimsy enforced", line)
        # A mismatch, an empty ${fdtfile} included, prints the model; only an enforced family's
        # card powers off, and never reaches bootm.
        self.assertIn('if test "${fdtfile}" != "${thimsy_bf}"; then echo "thimsy: This card is for ${thimsy_bm}',
                      line)
        self.assertIn('if test "${thimsy_be}" = "1"; then poweroff; exit; fi', line)
        self.assertEqual(self.code.count("poweroff"), 1)

    def test_board_node_names_match_fit_py(self) -> None:
        cfg = fit.with_board(fit.resolve("rk3566", "anbernic-rg-arc-d", "rk3566-anbernic-rg-arc-d.dtb", None),
                             str(LINUX / "board/rk3566/devices/anbernic-rg-arc-d.board-id"))
        its = fit.write_its(cfg)
        for k in ("model", "fdtfile", "enforced"):
            self.assertIn("/thimsy %s" % k, self.code)
            self.assertIn("\t\t%s = " % k, its)

    def test_only_test_cards_show_the_kernels_messages(self) -> None:
        # CU-FIRST-BOOT-17: the words are appended for a *_hw_dev target alone, and fit.py takes them.
        sh = (LINUX / "board/rk3566/post-image.d/25-boot-img.sh").read_text(encoding="utf-8")
        words = re.findall(r'(?m)^DEV_BOOTARGS="(.*)"$', sh)[0]
        self.assertRegex(sh, r'\*_hw_dev\) set -- "\$@" --bootargs-append "\$DEV_BOOTARGS" ;;')
        # Set once and used once; the commented lines are for a card made by hand (CU-BOOT-1S-KERNEL).
        live = "".join(line for line in sh.splitlines(True) if not line.startswith("#"))
        self.assertEqual(live.count("DEV_BOOTARGS"), 2)
        cfg = fit.resolve("rk3566", "anbernic-rg-arc-d", "x.dtb", None, words)
        self.assertTrue(cfg["bootargs"].startswith(self.fam["bootargs"] + " "))
        args = cfg["bootargs"].split()
        self.assertGreater(args.index("loglevel=7"), args.index("loglevel=3"))
        # A panic is found on the serial port and, after the warm restart, in RAM.
        self.assertIn("panic=5", args)   # soon: a person cuts the power of a dark device
        self.assertIn("ramoops.mem_name=oops", args)
        self.assertIn("ramoops.console_size=0x80000", args)

    def test_the_kernel_never_writes_on_the_panel(self) -> None:
        # The RG ARC-D's second run: the kernel's text showed for a moment between Nano and each game, as
        # the panel goes back to the text screen (tty0) when the last program on it ends. A console= other
        # than tty0 keeps the kernel off it, on a release card and a test card alike.
        sh = (LINUX / "board/rk3566/post-image.d/25-boot-img.sh").read_text(encoding="utf-8")
        dev = re.findall(r'(?m)^DEV_BOOTARGS="(.*)"$', sh)[0]
        for family in fit.FAMILIES:
            for append in (None, dev):
                args = fit.resolve(family, "x", "x.dtb", None, append)["bootargs"].split()
                with self.subTest(family=family, dev=append is not None):
                    self.assertEqual([a for a in args if a.startswith("console=")], ["console=ttyS2,1500000n8"])
                    self.assertIn("vt.global_cursor_default=0", args)

    def test_lines_join_into_one_bootcmd(self) -> None:
        for line in self.lines:
            words = re.findall(r"[A-Za-z_]+", line)
            self.assertEqual(words.count("if"), words.count("fi"), line)
            self.assertEqual(words.count("then"), words.count("if"), line)
            self.assertNotIn("#", re.sub(r"\$\{[^}]*\}", "", line), line)
        joined = "; ".join(self.lines)
        self.assertNotIn("\n", joined)
        self.assertLess(len(joined), 8192)   # the environment it goes into holds 126 KiB

    def test_uboot_runs_this_script_as_its_bootcmd(self) -> None:
        """uboot.fragment's CONFIG_BOOTCOMMAND is this script joined (tools/uboot_bootcmd.py)."""
        sys.path.insert(0, str(LINUX / "tools"))
        import uboot_bootcmd
        frag = (LINUX / "board/rk3566/uboot/uboot.fragment").read_text(encoding="utf-8")
        line = [x for x in frag.split("\n") if x.startswith("CONFIG_BOOTCOMMAND=")]
        self.assertEqual(line, [uboot_bootcmd.kconfig_line("; ".join(self.lines))],
                         "run: python3 linux/tools/uboot_bootcmd.py write rk3566")
        self.assertEqual(uboot_bootcmd.main(["check", "rk3566"]), 0)
        self.assertIn("CONFIG_USE_BOOTCOMMAND=y", frag.split("\n"))
        # The commands the script runs, on whatever mainline's defconfig says.
        for opt in ("CMD_MMC", "CMD_PART", "PARTITION_UUIDS", "CMD_SETEXPR", "CMD_FDT", "FIT",
                    "CMD_POWEROFF", "CMD_MEMORY", "MMC_WRITE", "CMD_CRC32", "HUSH_PARSER", "CMD_BLOCK_CACHE"):
            self.assertIn("CONFIG_%s=y" % opt, frag.split("\n"), opt)

    def test_uboot_notes_its_boot_times(self) -> None:
        # linux/tools/boot_times.py reads them from the kernel's device tree; CMD_FDT keeps the tree
        # they go into the kernel's (boot_relocate_fdt sets working_fdt only with it).
        frag = (LINUX / "board/rk3566/uboot/uboot.fragment").read_text(encoding="utf-8").split("\n")
        for opt in ("BOOTSTAGE", "BOOTSTAGE_FDT", "CMD_FDT"):
            self.assertIn("CONFIG_%s=y" % opt, frag, opt)
        # The SPL records nothing: its marks would need the stash, and it has no room to spare.
        self.assertNotIn("CONFIG_SPL_BOOTSTAGE=y", frag)

    def test_the_block_cache_grows_before_the_card_is_looked_at(self) -> None:
        at = self.lines.index("blkcache configure 32 32")   # 32 blocks: a 128-entry partition table
        first = next(i for i, x in enumerate(self.lines) if re.search(r"\b(mmc|part) ", x))
        self.assertLess(at, first)

    def test_bootcmd_quotes_survive_the_kconfig_string(self) -> None:
        sys.path.insert(0, str(LINUX / "tools"))
        import uboot_bootcmd
        line = uboot_bootcmd.kconfig_line('echo "a\\b"; x')
        self.assertEqual(line, 'CONFIG_BOOTCOMMAND="echo \\"a\\\\b\\"; x"')


if __name__ == "__main__":
    unittest.main()
