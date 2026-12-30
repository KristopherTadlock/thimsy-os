# SPDX-License-Identifier: MIT
"""Joey64's first start on Linux (DECISIONS.md CU-JOEY64-LINUX-4): linux/package/joey64/first-run.sh with
mods/joey64/seed.sh (the writers Android's setup hook uses), run under a POSIX shell on a temporary root
(THIMSY_ROOT, as the init scripts' tests): a fresh profile gets Android's controls bytes and a DataStore with
the games drive's plain paths under Android's key names; a used profile, a link or a FIFO gets nothing; no
games drive gives internal storage's ROMs folder and no data folder; a second run changes nothing; every file
is the caller's own with Android's modes; and root never seeds. JoeyRun runs joey64-run itself, under its own
`set -u`, with a stand-in for Joey64 at the end, and holds Joey64's turn to all four corners of real panels.

Standard library only; runs the scripts with the shell check_rcs.find_shells() finds (skipped without one).

    python3 -B -I -m unittest discover -s tests -t . -p test_joey64_first_run.py   (from linux/)
"""
from __future__ import annotations

import json
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
REPO = LINUX.parent
sys.path.insert(0, str(LINUX / "tools"))

import check_rcs  # noqa: E402

SEED = REPO / "mods" / "joey64" / "seed.sh"
FIRST_RUN = LINUX / "package" / "joey64" / "first-run.sh"
RUN = LINUX / "package" / "joey64" / "joey64-run"
HOOK = REPO / "mods" / "joey64-first-run.hook"
SHELLS = check_rcs.find_shells()
SH = SHELLS[0] if SHELLS else None
PANELS = LINUX / "src/libthimsy-plane/tests/fixtures/panel_rotation.txt"
HOME = "/storage/.local/share/joey64"
DRIVE = "/storage/9602-C755"


def padd_identity():
    """thimsy-padd's players' bus, vendor and product (PadSpec.h), as the kernel shows them."""
    spec = (LINUX / "src/thimsy-padd/src/core/PadSpec.h").read_text(encoding="utf-8")
    return [int(re.search(r"\b%s\s*=\s*(0x[0-9a-fA-F]+)" % k, spec).group(1), 16)
            for k in ("kBusVirtual", "kVendor", "kPadProduct")]


def padd_name(player):
    return "Thimsy Gamepad" if player == 1 else "Thimsy Player %d" % player


def joey64_descriptor(player):
    """Joey64's descriptor of padd's player N: its Linux build's Identity.base (Evdev.kt at the pinned release),
    SDL's GUID with a zero CRC as the device has a vendor and product; padd's version is the player's number."""
    bus, vendor, product = padd_identity()
    return "sdl:" + struct.pack("<8H", bus, 0, vendor, 0, product, 0, player, 0).hex()


def decode_preferences(data: bytes) -> dict:
    """An androidx DataStore Preferences file: {key: bool | str | set of str} (as tests/unit/test_joey64.py)."""
    def varint(buf, i):
        n = shift = 0
        while True:
            b = buf[i]
            i += 1
            n |= (b & 127) << shift
            shift += 7
            if not b & 128:
                return n, i

    def fields(buf):
        i = 0
        while i < len(buf):
            tag, i = varint(buf, i)
            if tag & 7 == 0:
                value, i = varint(buf, i)
            elif tag & 7 == 2:
                n, i = varint(buf, i)
                value = buf[i:i + n]
                i += n
            else:
                raise AssertionError("wire type %d" % (tag & 7))
            yield tag >> 3, value

    out = {}
    for field, entry in fields(data):
        assert field == 1
        parts = dict(fields(entry))
        key = parts[1].decode()
        (vfield, v), = list(fields(parts[2]))
        if vfield == 1:
            out[key] = bool(v)
        elif vfield == 5:
            out[key] = v.decode()
        elif vfield == 6:
            out[key] = {s.decode() for f, s in fields(v) if f == 1}
        else:
            raise AssertionError("value field %d" % vfield)
    return out


class FirstRunRoot(unittest.TestCase):
    """A temporary root (THIMSY_ROOT) with no Joey64 profile yet."""

    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="thimsy-joey64-"))
        self.addCleanup(shutil.rmtree, str(self.root), True)
        (self.root / "run/thimsy").mkdir(parents=True)
        (self.root / "proc").mkdir()
        (self.root / "storage/emulated/0").mkdir(parents=True)
        (self.root / "storage/.config").mkdir(parents=True)
        (self.root / "proc/mounts").write_text("/dev/root / erofs ro 0 0\n", encoding="utf-8", newline="\n")
        self.home = self.root / HOME.lstrip("/")
        self.files = self.home / "files"
        self.ds = self.files / "datastore/launcher_settings.preferences_pb"

    def boot_card(self, drive=DRIVE, disk="mmcblk1", part="mmcblk1p6", opts="rw,nosuid,nodev"):
        (self.root / "run/thimsy/bootdisk").write_text(
            "BOOT_DISK=%s\nROOT_PART=%sp3\nDATA_PART=%sp4\nBOOT_HOW=sd\nBOOT_EMMC=0\n" % (disk, disk, disk),
            encoding="utf-8", newline="\n")
        (self.root / drive.lstrip("/")).mkdir(parents=True, exist_ok=True)
        with open(self.root / "proc/mounts", "a", encoding="utf-8", newline="\n") as f:
            f.write("/dev/%s %s exfat %s 0 0\n" % (part, drive, opts))

    card_files = None   # what the launch says in THIMSY_CARD_FILES

    def env(self):
        env = dict(os.environ, THIMSY_ROOT=str(self.root), JOEY64_HOME=HOME)
        env.pop("THIMSY_CARD_FILES", None)
        if self.card_files is not None:
            env["THIMSY_CARD_FILES"] = self.card_files
        if os.name == "nt":   # the shell's own tools (sort, head) before Windows' namesakes
            env["PATH"] = str(Path(SH[0]).parent.parent / "usr" / "bin") + os.pathsep + env.get("PATH", "")
        return env

    def tree(self):
        out = {}
        for top, dirs, names in os.walk(self.root):
            for n in dirs + names:
                p = Path(top) / n
                st = os.lstat(p)
                out[str(p.relative_to(self.root))] = (st.st_mode, p.read_bytes() if stat.S_ISREG(st.st_mode) else b"")
        return out

    def settings(self):
        return decode_preferences(self.ds.read_bytes())


@unittest.skipIf(SH is None, "no POSIX shell")
class FirstRun(FirstRunRoot):
    def run_seed(self, uid=None, stubs=""):
        script = "".join([
            "fsync() { :; }\n", stubs,
            # id: the caller's uid (a test stand-in for root), as the shell's own id would answer.
            ("id() { echo %d; }\n" % uid) if uid is not None else "",
            ". '%s'\n. '%s'\n" % (SEED.as_posix(), FIRST_RUN.as_posix()),
            "joey64_linux_first_run\n",
        ])
        return subprocess.run(SH + ["-c", script], capture_output=True, text=True, env=self.env())

    def test_a_fresh_profile_on_a_boot_card(self):
        self.boot_card()
        proc = self.run_seed()
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(self.settings(), {
            "rom_folders": {DRIVE + "/ROMs/n64"},
            "import_asked": True,
            "data_folder": DRIVE + "/emulator_config/joey64",
            "data_asked": True,
        })
        self.assertNotIn("setup_done", self.settings())   # RetroAchievements' sign-in is still offered
        self.assertTrue((self.root / "storage/9602-C755/ROMs/n64").is_dir())
        self.assertTrue((self.root / "storage/9602-C755/emulator_config/joey64").is_dir())
        xml = (self.home / "shared_prefs/data_folder.xml").read_text(encoding="utf-8")
        self.assertEqual(xml, "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
                              '    <string name="tree">%s/emulator_config/joey64</string>\n</map>\n' % DRIVE)

    def test_the_controls_are_androids_bytes(self):
        """The same writer as Android's hook: hotkeys.json and toggleface.done byte for byte, and the players'
        buttons, for all four, and the "new controller" question answered Never. Android's four players are
        gammapad's slot devices, here thimsy-padd's (OA-86): only the devices differ."""
        self.boot_card()
        self.assertEqual(self.run_seed().returncode, 0)
        ref = self.root / "ref"
        ref.mkdir()
        proc = subprocess.run(SH + ["-c", ". '%s'\njoey64_controls '%s' slots\n" % (SEED.as_posix(), ref.as_posix())],
                              capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        for name in ("hotkeys.json", "toggleface.done", "connecting.json"):
            self.assertEqual((self.files / "controls" / name).read_bytes(), (ref / name).read_bytes(), name)
        here = json.loads((self.files / "controls/all.json").read_text(encoding="utf-8"))
        android = json.loads((ref / "all.json").read_text(encoding="utf-8"))
        self.assertEqual([p["device"] for p in here["players"]],
                         [{"kind": "pad", "descriptor": joey64_descriptor(n), "name": padd_name(n)}
                          for n in range(1, 5)])
        self.assertEqual([p["device"]["name"] for p in android["players"]],
                         ["Thimsy Player %d" % n for n in range(1, 5)])
        self.assertEqual(len(here["players"]), 4)
        for a, b in zip(android["players"], here["players"]):
            self.assertEqual({k: v for k, v in a.items() if k != "device"},
                             {k: v for k, v in b.items() if k != "device"})
        self.assertEqual(json.loads((ref / "connecting.json").read_text(encoding="utf-8")), {"ask": "Never"})
        hk = json.loads((self.files / "controls/hotkeys.json").read_text(encoding="utf-8"))
        self.assertEqual((hk["keys"]["Save"], hk["keys"]["Load"], hk["keys"]["FastForward"], hk["keys"]["Quit"]),
                         (132, 134, 136, 138))   # F2, F4, F6, F8: Android key codes on both builds
        self.assertEqual(json.loads((self.files / "controls/all.json").read_text(encoding="utf-8"))
                         ["players"][0]["buttons"]["A"], "k96")   # the bottom button

    def test_the_controls_writer_under_set_u(self):
        """joey64-run runs with `set -u`: the last player has no comma to pass."""
        for players, count in (("padd", 4), ("slots", 4)):
            out = self.root / players
            out.mkdir()
            proc = subprocess.run(SH + ["-uc", ". '%s'\njoey64_controls '%s' %s\n"
                                        % (SEED.as_posix(), out.as_posix(), players)], capture_output=True, text=True)
            self.assertEqual((proc.returncode, proc.stderr), (0, ""), players)
            self.assertEqual(len(json.loads((out / "all.json").read_text(encoding="utf-8"))["players"]), count)

    @unittest.skipIf(os.name == "nt", "modes and owners need a POSIX file system")
    def test_files_are_the_callers_with_androids_modes(self):
        self.boot_card()
        self.assertEqual(self.run_seed().returncode, 0)
        me = (os.getuid(), os.getgid()) if hasattr(os, "getuid") else None
        for f in ("files/controls/all.json", "files/controls/hotkeys.json", "files/controls/toggleface.done",
                  "files/controls/connecting.json", "files/datastore/launcher_settings.preferences_pb", "shared_prefs/data_folder.xml"):
            st = os.stat(self.home / f)
            self.assertEqual(stat.S_IMODE(st.st_mode), 0o660, f)
            if me:
                self.assertEqual((st.st_uid, st.st_gid), me, f)
        for d in ("files", "files/controls", "files/datastore", "shared_prefs"):
            self.assertEqual(stat.S_IMODE(os.stat(self.home / d).st_mode), 0o771, d)
        self.assertEqual(stat.S_IMODE(os.stat(self.home).st_mode), 0o700)   # Joey64's own root rule
        self.assertEqual([p.name for p in self.home.rglob("*.thimsy-seed")], [])   # no temp left

    def test_nanos_video_file_does_not_stop_the_seed(self):
        # The sharp bilinear rule (mods/hotkeys/linux/joey64.json, owner54-6) runs before the first game,
        # so files/video/all.json is there before Joey64's DataStore: still a fresh profile, seeded whole.
        self.boot_card()
        (self.files / "video").mkdir(parents=True)
        (self.files / "video/all.json").write_text('{"shader": "sharp"}\n', encoding="utf-8", newline="\n")
        self.assertEqual(self.run_seed().returncode, 0)
        self.assertEqual((self.files / "video/all.json").read_bytes(), b'{"shader": "sharp"}\n')
        self.assertEqual(self.settings()["rom_folders"], {DRIVE + "/ROMs/n64"})
        self.assertTrue((self.files / "controls/hotkeys.json").is_file())
        if os.name != "nt":
            self.assertEqual(stat.S_IMODE(os.stat(self.home).st_mode), 0o700)
            self.assertEqual(stat.S_IMODE(os.stat(self.files).st_mode), 0o771)

    def test_no_games_drive_gives_internal_roms_and_no_data_folder(self):
        # An eMMC boot: no boot card drive. Joey64 asks for its data folder itself, as Android without a card.
        self.assertEqual(self.run_seed().returncode, 0)
        self.assertEqual(self.settings(), {"rom_folders": {"/storage/emulated/0/ROMs/n64"}, "import_asked": True})
        self.assertTrue((self.root / "storage/emulated/0/ROMs/n64").is_dir())
        self.assertFalse((self.home / "shared_prefs").exists())
        self.assertTrue((self.files / "controls/all.json").is_file())

    def test_the_launchs_own_mounts_are_not_the_games_drive(self):
        # A launch has a mount of its own over each shared folder of the data partition, which is a
        # partition of the boot card too (thimsy-session's core/launch_views.rs, ROOT-ORDERS-2).
        self.boot_card()
        with open(self.root / "proc/mounts", "a", encoding="utf-8", newline="\n") as f:
            for d in ("ports", ".local", ".cache", ".config/retroarch", "emulated/0"):
                (self.root / "storage" / d).mkdir(parents=True, exist_ok=True)
                f.write("/dev/mmcblk1p4 /storage/%s ext4 rw,nosuid,nodev 0 0\n" % d)
        self.assertEqual(self.run_seed().returncode, 0)
        self.assertEqual(self.settings()["data_folder"], DRIVE + "/emulator_config/joey64")
        self.assertFalse((self.root / "storage/ports/ROMs").exists())

    def test_a_drive_that_is_not_the_boot_cards_is_not_the_games_drive(self):
        self.boot_card()
        # A USB stick (sda1) and a read-only second partition of the boot disk are never taken.
        with open(self.root / "proc/mounts", "a", encoding="utf-8", newline="\n") as f:
            f.write("/dev/sda1 /storage/0000-0001 vfat rw 0 0\n/dev/mmcblk1p7 /storage/0000-0000 exfat ro 0 0\n"
                    "/dev/mmcblk10p1 /storage/0000-0002 exfat rw 0 0\n")
        for d in ("0000-0001", "0000-0000", "0000-0002"):
            (self.root / "storage" / d).mkdir()
        self.assertEqual(self.run_seed().returncode, 0)
        self.assertEqual(self.settings()["rom_folders"], {DRIVE + "/ROMs/n64"})
        # With two drives on the boot disk, the first by path (CU-ESDE-STORE-2).
        shutil.rmtree(str(self.home))
        self.boot_card(drive="/storage/1111-2222", part="mmcblk1p8")
        self.assertEqual(self.run_seed().returncode, 0)
        self.assertEqual(self.settings()["data_folder"], "/storage/1111-2222/emulator_config/joey64")

    def test_the_launchs_card_is_the_card(self):
        # CU-CARD-FILES: an install on the internal storage with a card in the slot. The launch names the card.
        (self.root / "storage/AAAA-0002").mkdir()
        self.card_files = "/storage/AAAA-0002/emulator_config/joey64"
        self.assertEqual(self.run_seed().returncode, 0)
        self.assertEqual(self.settings()["rom_folders"], {"/storage/AAAA-0002/ROMs/n64"})
        self.assertEqual(self.settings()["data_folder"], "/storage/AAAA-0002/emulator_config/joey64")

    def test_a_card_that_is_not_there_is_not_taken(self):
        # What names no card that is in, or no card at all: the games drive, as without the variable.
        for value in ("/storage/FFFF-0009/emulator_config/joey64", "/storage/../etc/emulator_config/joey64",
                      "/storage//emulator_config/joey64", "/storage/a/b/emulator_config/joey64",
                      "/storage/emulated/emulator_config/other", "relative/emulator_config/joey64", ""):
            with self.subTest(value=value):
                shutil.rmtree(str(self.home), True)
                (self.root / "proc/mounts").write_text("", encoding="utf-8", newline="\n")
                self.boot_card()
                (self.root / "etc").mkdir(exist_ok=True)
                self.card_files = value
                self.assertEqual(self.run_seed().returncode, 0)
                self.assertEqual(self.settings()["data_folder"], DRIVE + "/emulator_config/joey64")

    def test_a_run_cut_short_leaves_the_profile_unused(self):
        """The settings say the data folder is answered, so they must not be there without it."""
        self.boot_card()
        prefs = self.home / "shared_prefs"
        prefs.parent.mkdir(parents=True)
        prefs.write_text("in the way", encoding="utf-8")
        self.assertNotEqual(self.run_seed().returncode, 0)
        self.assertFalse(self.ds.exists())
        prefs.unlink()
        proc = self.run_seed()
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertTrue(self.ds.is_file())
        self.assertTrue((prefs / "data_folder.xml").is_file())
        self.assertEqual([p.name for p in self.ds.parent.iterdir()], [self.ds.name])

    def test_a_controls_file_that_cannot_be_written_is_made_at_the_next_start(self):
        """A failing card: no half-written file, which would count as the player's own, and the profile stays unused."""
        self.boot_card()
        full = "fsync() { case $1 in */hotkeys.json.thimsy-seed) return 1;; esac; }\n"
        self.assertNotEqual(self.run_seed(stubs=full).returncode, 0)
        self.assertFalse(self.ds.exists())
        self.assertFalse((self.files / "controls/hotkeys.json").exists())
        self.assertEqual([p.name for p in self.home.rglob("*.thimsy-seed")], [])
        self.assertEqual(self.run_seed().returncode, 0)
        self.assertTrue(self.ds.is_file())
        self.assertEqual(json.loads((self.files / "controls/hotkeys.json").read_text(encoding="utf-8"))["version"], 5)

    def test_without_an_fsync_command_everything_is_synced(self):
        """joey64_write asks the shell whether there is an fsync; here it answers no."""
        self.boot_card()
        log = self.root / "synced"
        proc = self.run_seed(stubs="command() { return 1; }\nfsync() { return 127; }\n"
                                   "sync() { echo x >>'%s'; }\n" % log.as_posix())
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertTrue(self.ds.is_file())
        self.assertEqual(len(log.read_text(encoding="utf-8").split()), 6)   # four controls files, settings, data folder

    def test_a_used_profile_is_never_touched(self):
        self.boot_card()
        (self.files / "datastore").mkdir(parents=True)
        self.ds.write_bytes(b"\x0a\x00")
        (self.files / "controls").mkdir()
        (self.files / "controls/hotkeys.json").write_text('{"version": 5}', encoding="utf-8")
        before = self.tree()
        proc = self.run_seed()
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(self.tree(), before)

    def test_used_hotkeys_or_controls_alone_are_kept(self):
        """An existing file is never overwritten, and does not leave the others missing (padmerge56 M6, both
        builds). toggleface.done goes only with an all.json the seed wrote."""
        self.boot_card()
        (self.files / "controls").mkdir(parents=True)
        (self.files / "controls/all.json").write_text("{}", encoding="utf-8")
        self.assertEqual(self.run_seed().returncode, 0)
        self.assertEqual((self.files / "controls/all.json").read_text(encoding="utf-8"), "{}")
        self.assertEqual(json.loads((self.files / "controls/hotkeys.json").read_text(encoding="utf-8"))["version"], 5)
        self.assertFalse((self.files / "controls/toggleface.done").exists())
        self.assertIn("import_asked", self.settings())
        shutil.rmtree(str(self.home))
        (self.files / "controls").mkdir(parents=True)
        (self.files / "controls/hotkeys.json").write_text("{}", encoding="utf-8")
        self.assertEqual(self.run_seed().returncode, 0)
        self.assertEqual((self.files / "controls/hotkeys.json").read_text(encoding="utf-8"), "{}")
        self.assertTrue((self.files / "controls/all.json").is_file())
        self.assertTrue((self.files / "controls/toggleface.done").is_file())

    @unittest.skipIf(os.name == "nt", "links and FIFOs need a POSIX file system")
    def test_a_planted_link_or_fifo_is_never_followed(self):
        names = ["files", "files/controls", "files/controls/all.json", "files/controls/hotkeys.json",
                 "files/controls/toggleface.done", "files/controls/connecting.json", "files/datastore", "shared_prefs", "shared_prefs/data_folder.xml"]
        for kind in ("link", "fifo"):
            for name in names:
                with self.subTest(kind=kind, name=name):
                    shutil.rmtree(str(self.home), True)
                    outside = self.root / "outside"
                    shutil.rmtree(str(outside), True)
                    outside.mkdir()
                    self.boot_card()
                    p = self.home / name
                    p.parent.mkdir(parents=True, exist_ok=True)
                    if kind == "link":
                        os.symlink(str(outside), str(p))
                    else:
                        os.mkfifo(str(p))
                    proc = self.run_seed()
                    self.assertEqual(proc.returncode, 0, proc.stderr)
                    self.assertEqual(os.listdir(str(outside)), [])
                    self.assertFalse(self.ds.exists())
                    self.assertIn("first run is left to it", proc.stderr)

    def test_root_never_seeds(self):
        self.boot_card()
        proc = self.run_seed(uid=0)
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("not seeding as root", proc.stderr)
        self.assertFalse(self.home.exists())

    def test_a_second_run_changes_nothing(self):
        self.boot_card()
        self.assertEqual(self.run_seed().returncode, 0)
        before = self.tree()
        self.assertEqual(self.run_seed().returncode, 0)
        self.assertEqual(self.tree(), before)


@unittest.skipIf(SH is None, "no POSIX shell")
class JoeyRun(FirstRunRoot):
    """joey64-run itself on the temporary root: Thimsy's files where the package installs them, and a stand-in
    /usr/bin/joey64 that says how it was started."""

    def setUp(self):
        super().setUp()
        share = self.root / "usr/share/thimsy/joey64"
        share.mkdir(parents=True)
        for src in (SEED, FIRST_RUN, RUN):
            shutil.copyfile(src, share / src.name)
        fake = self.root / "usr/bin/joey64"
        fake.parent.mkdir(parents=True)
        fake.write_text("#!/bin/sh\necho \"args=$#\"\nfor a in \"$@\"; do echo \"arg=$a\"; done\n"
                        "for v in JOEY64_HOME JOEY64_ROTATION THIMSY_SDL_ROTATE PAN_I_WANT_A_BROKEN_VULKAN_DRIVER; do\n"
                        "\teval \"echo \\\"$v=\\${$v-unset}\\\"\"\ndone\nexit 7\n", encoding="utf-8", newline="\n")
        fake.chmod(0o755)

    def start(self, *args, **env):
        e = self.env()
        for name in ("THIMSY_PANEL_ROTATION", "THIMSY_SDL_ROTATE", "JOEY64_ROTATION", "PAN_I_WANT_A_BROKEN_VULKAN_DRIVER"):
            e.pop(name, None)
        e.update(env)
        proc = subprocess.run(SH + [(self.root / "usr/share/thimsy/joey64/joey64-run").as_posix(), *args],
                              capture_output=True, text=True, env=e)
        self.assertEqual(proc.returncode, 7, proc.stderr)   # Joey64's own exit code comes through
        return proc.stdout.splitlines(), proc.stderr

    def test_the_first_start_writes_every_setting(self):
        """The whole first run under joey64-run's `set -u`: every key, not only those before the first bool
        (seed.sh read a third argument the bools do not pass, which ended the writer there)."""
        self.assertRegex(RUN.read_text(encoding="utf-8"), r"(?m)^set -u$")
        self.boot_card()
        rom = DRIVE + "/ROMs/n64/A Game (USA).z64"
        out, err = self.start(rom)
        self.assertNotIn("not all written", err)
        self.assertNotIn("unbound", err)
        self.assertNotIn("parameter not set", err)
        self.assertEqual(self.settings(), {
            "rom_folders": {DRIVE + "/ROMs/n64"},
            "import_asked": True,
            "data_folder": DRIVE + "/emulator_config/joey64",
            "data_asked": True,
        })
        self.assertIn('<string name="tree">%s/emulator_config/joey64</string>' % DRIVE,
                      (self.home / "shared_prefs/data_folder.xml").read_text(encoding="utf-8"))
        for name in ("all.json", "hotkeys.json", "toggleface.done", "connecting.json"):
            self.assertTrue((self.files / "controls" / name).is_file(), name)
        # What Android's setup leaves to Joey64 is left here too: Continue on Play is asked (CU-JOEY64-LINUX-11).
        self.assertFalse((self.files / "savesettings").exists())
        self.assertEqual(out[:3], ["args=1", "arg=" + rom, "JOEY64_HOME=" + HOME])

    def test_the_second_start_and_the_library_change_nothing(self):
        self.boot_card()
        self.start("/x.z64")
        before = self.tree()
        out, err = self.start()   # Applications: Joey64's library, no arguments
        self.assertEqual(out[0], "args=0")
        self.assertEqual(err, "")
        self.assertEqual(self.tree(), before)

    def test_no_games_drive(self):
        out, err = self.start("/x.z64")
        self.assertNotIn("not all written", err)
        self.assertEqual(self.settings(), {"rom_folders": {"/storage/emulated/0/ROMs/n64"}, "import_asked": True})

    def test_the_panels_turn(self):
        # CU-JOEY64-LINUX-12: Joey64 turns its picture and touch, so Thimsy's SDL must not turn it again.
        for turn in ("0", "90", "180", "270"):
            out, _ = self.start(THIMSY_PANEL_ROTATION=turn)
            self.assertIn("JOEY64_ROTATION=" + turn, out)
            self.assertIn("THIMSY_SDL_ROTATE=0", out)
        # No value from the session, or one that is not a quarter turn: Joey64 reads the panel itself.
        for env in ({}, {"THIMSY_PANEL_ROTATION": ""}, {"THIMSY_PANEL_ROTATION": "45"}):
            out, _ = self.start(**env)
            self.assertIn("JOEY64_ROTATION=unset", out)
            self.assertIn("THIMSY_SDL_ROTATE=unset", out)

    def test_the_turned_picture_is_upright_on_every_panel(self):
        """All four corners, from the session's value through joey64-run to Joey64's own quad and touch.

        A panel line of panel_rotation.txt says where the picture's top-left corner lies on a real panel; the
        first image for the RG ARC-D gave its programs 90 there, and Joey64 was upside down.
        """
        corners = [(0, 0), (1, 0), (0, 1), (1, 1)]
        # Joey64's quad (linuxApp/src/main/cpp/shell_jni.c, draw_quad, y up): the turn of a picture's corner; its
        # game's pass (egl_context.cpp, panel_rotation.h) turns the same way.
        quad = {0: lambda x, y: (x, y), 90: lambda x, y: (-y, x), 180: lambda x, y: (-x, -y), 270: lambda x, y: (y, -x)}
        # Its touch (TouchDecoder.kt, logical): a point of the panel to the picture's. Only for a touchscreen that
        # reports the panel's axes. The RG ARC-D's reports the picture's since kernel patch 0104; the pinned release
        # knows it by its long side and leaves it as it is (CU-ARCD-JOEY64-2).
        touch = {0: lambda u, v: (u, v), 90: lambda u, v: (1 - v, u), 180: lambda u, v: (1 - u, 1 - v),
                 270: lambda u, v: (v, 1 - u)}

        def on_panel(turn, picture):
            x, y = quad[turn](picture[0] * 2 - 1, 1 - picture[1] * 2)
            return (x + 1) // 2, (1 - y) // 2

        # The panel's buffer is the upright picture turned clockwise by the device tree's rotation.
        upright = {0: lambda x, y: (x, y), 90: lambda x, y: (1 - y, x), 180: lambda x, y: (1 - x, 1 - y),
                   270: lambda x, y: (y, 1 - x)}
        panels = [line.split() for line in PANELS.read_text(encoding="utf-8").splitlines() if line.startswith("panel ")]
        self.assertIn("arc-d", [p[1] for p in panels])
        cases = [(int(p[4]), p[6], (min(int(p[7]), 1), min(int(p[8]), 1))) for p in panels]
        cases += [(0, "0", (0, 0)), (180, "180", (1, 1))]   # a landscape panel or a monitor; one upside down
        for device_tree, value, top_left in cases:
            out, _ = self.start(THIMSY_PANEL_ROTATION=value)
            turn = int(next(line for line in out if line.startswith("JOEY64_ROTATION=")).split("=")[1])
            self.assertEqual(on_panel(turn, (0, 0)), top_left, value)
            for corner in corners:
                self.assertEqual(on_panel(turn, corner), upright[device_tree](*corner), (value, corner))
                self.assertEqual(touch[turn](*on_panel(turn, corner)), corner, (value, corner))
        # What the first image did.
        for corner in corners:
            x, y = upright[90](*corner)
            self.assertEqual(on_panel(90, corner), (1 - x, 1 - y))

    def test_panvk_is_turned_on_for_rk3566_alone(self):
        for family, want in (("rk3566", "1"), ("rk3326", "unset"), (None, "unset")):
            f = self.root / "run/thimsy/family"
            f.unlink(missing_ok=True)
            if family:
                f.write_text(family + "\n", encoding="utf-8", newline="\n")
            out, _ = self.start()
            self.assertIn("PAN_I_WANT_A_BROKEN_VULKAN_DRIVER=" + want, out)


class Scripts(unittest.TestCase):
    def test_they_parse(self):
        if SH is None:
            self.skipTest("no POSIX shell")
        for path in (SEED, FIRST_RUN, RUN):
            proc = subprocess.run(SH + ["-n", str(path)], capture_output=True, text=True)
            self.assertEqual(proc.returncode, 0, (path, proc.stderr))

    def test_licences_and_the_shared_writers(self):
        self.assertIn("SPDX-License-Identifier: MIT", FIRST_RUN.read_text(encoding="utf-8"))
        self.assertIn("SPDX-License-Identifier: MIT", RUN.read_text(encoding="utf-8"))
        first = FIRST_RUN.read_text(encoding="utf-8")
        # The Linux side copies no writer: it calls seed.sh's (I5: the MIT files carry none of them).
        for fn in ("joey64_pb_put() {", "joey64_controls() {", "joey64_seed_guard() {", "joey64_byte() {"):
            self.assertNotIn(fn, first)
            self.assertIn(fn, SEED.read_text(encoding="utf-8"))
        for call in ("joey64_seed_guard ", "joey64_controls ", "joey64_pb_put rom_folders set",
                     "joey64_pb_put data_folder str"):
            self.assertIn(call, first)
        run = RUN.read_text(encoding="utf-8")
        self.assertIn('. "$SHARE/seed.sh"', run)
        self.assertIn('. "$SHARE/first-run.sh"', run)
        self.assertLess(run.index("joey64_linux_first_run"), run.index('exec "$ROOT/usr/bin/joey64" "$@"'))
        self.assertIn("JOEY64_ROMS=n64", first)
        self.assertIn("\nJOEY64_ROMS=n64\n", HOOK.read_text(encoding="utf-8"))   # the same system's folder


if __name__ == "__main__":
    unittest.main()
