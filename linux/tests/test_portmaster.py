# SPDX-License-Identifier: MIT
"""W40-D10's PortMaster scripts (docs/linux/DECISIONS.md CU-W40-D10-3, -4), package
thimsy-portmaster: portmaster-prepare, start and run-port, run with bash against a scratch
folder in place of /usr/share/thimsy/portmaster, /usr/lib/thimsy/portmaster and /roms/ports:

  * the image's PortMaster is copied to the control folder the first time, and again only when
    the image's release (.thimsy-pin) changes; what the ports added there stays;
  * a copy that was cut is made again at the next start, though the pin (one of the files copied)
    is already there: .thimsy-copying marks it, and goes only after the sync;
  * a file that PortMaster (start) or a port (run-port) cannot do without, gone or empty, is put
    back alone, so that a card with no room never costs a port that is whole;
  * gptokeyb, gptokeyb2, libinterpose and 7-Zip are links to the image's own builds, made at every
    start, and left out when the image lacks one; PortMaster itself runs without them, or its
    own update would write through them;
  * its Python code that is gone, or cut by its own update, comes from the image again;
  * mod_Thimsy.txt, Thimsy's platform file (CFW_NAME is Thimsy from /etc/os-release, research
    3.3), is copied into the control folder at every start, over whatever a PortMaster
    self-update or an older copy left there, and only logged when the image lacks it; sourced,
    it sets PM_CAN_MOUNT=N, the Godot options from the panel size, and pm_platform_helper;
  * a /roms/ports that is a link to a folder not made yet gets the folder;
  * the package brings what thimsy-session makes, checks and grows the ports' image file with, and
    the kernels have the loop device it is mounted through;
  * start sets harbourmaster's folders and runs PortMaster.sh in the control folder; --prepare
    stops after preparing;
  * run-port runs the port's script with bash in its own folder, and refuses anything but one file;
  * PortMaster has the same HOME as the ports, and moves nothing from it to the card (CU-PM-HOME);
  * start merges each port's gameinfo.xml into the ports' gamelist.xml before and after the
    GUI (gamelist-merge.py), keeping the user's edits and the GUI's own result, and the
    after-merge still runs when the app is closed with SIGTERM to its process group;
  * utils/pmsplash.txt is the image's own at every start (no program holds the screen while
    PortMaster opens it); mod_Thimsy.txt also adds thimsy-padd's SDL mapping to what get_controls
    makes, and gives each user its own pipe to PortMaster's messages;
  * PortMaster is ready at its first start (CU-PM-READY-1): seed.py puts the image's settings and
    lists of ports in its config folder, adds only what is missing and changes no choice of the
    user's; start works without a seed, and PortMaster starts even when seed.py fails;
  * the release's own code reads that seed with every list full and without asking the network
    (with THIMSY_PORTMASTER_ZIP naming the release's zip; skipped without it);
  * the image's PortMaster has its Python code unpacked and compiled in the read-only system, with links to it
    in the control folder; an older folder's code goes, and PortMaster's own update still works;
  * the game that comes with it is installed once, whole, only where there is room, and never
    over the user's own or after the user removed it (CU-PM-READY-3);
  * a copy has the execute bits before anything of it runs, start ends with 1 when PortMaster
    ended with an error it caught itself, and BusyBox has the commands PortMaster calls.

    py -3.12 -I -m unittest discover -s linux/tests -t linux -p test_portmaster.py
"""
from __future__ import annotations

import contextlib
import hashlib
import importlib.util
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
PKG = HERE.parent / "package" / "thimsy-portmaster"
BASH = shutil.which("bash")
SCRIPTS = ("portmaster-prepare", "start", "run-port", "gamelist-merge.py", "ports-files.py", "7zzs")


@unittest.skipUnless(BASH, "needs bash")
class PortMasterScripts(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)
        self.share = self.root / "share"
        self.tools = self.root / "tools"
        self.storage = self.root / "storage"
        self.ports = self.root / "roms-ports"
        (self.share / "PortMaster").mkdir(parents=True)
        for s in SCRIPTS:
            shutil.copy(PKG / s, self.share / s)
            os.chmod(self.share / s, 0o755)
        # As thimsy-portmaster.mk installs it: beside the scripts, not in the
        # release's own tree.
        shutil.copy(PKG / "mod_Thimsy.txt", self.share / "mod_Thimsy.txt")
        shutil.copy(PKG / "pmsplash.txt", self.share / "pmsplash.txt")
        self.tools.mkdir()
        for t in ("gptokeyb", "gptokeyb2", "libinterpose.so"):
            (self.tools / t).write_text(t)
        # sync: not the machine's (slow, and nothing here needs it). The fake records whether the
        # copy's mark was still there when it ran.
        self.sync = self.root / "sync"
        self.sync_log = self.root / "sync.log"
        self.sync.write_text("#!/bin/sh\n"
                             "if [ -e \"%s/ports/PortMaster/.thimsy-copying\" ]; then echo marked; else echo bare; fi"
                             " >> \"%s\"\n" % (self.storage, self.sync_log))
        os.chmod(self.sync, 0o755)
        # /roms/ports as the image has it: a link to a folder on the card that is not there yet.
        os.symlink(str(self.storage / "ports"), str(self.ports))
        self.release("2026.06.23-0015", control="echo control 1\n")

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def release(self, pin: str, control: str) -> None:
        pm = self.share / "PortMaster"
        (pm / ".thimsy-pin").write_text(pin + "\n")
        (pm / "control.txt").write_text(control)
        (pm / "PortMaster.sh").write_text(
            "echo \"pwd=$PWD\"\necho \"tools=$HM_TOOLS_DIR ports=$HM_PORTS_DIR scripts=$HM_SCRIPTS_DIR\"\n")

    def env(self) -> dict:
        e = {k: v for k, v in os.environ.items() if not k.startswith(("THIMSY_", "HM_"))}
        e.update(THIMSY_PORTMASTER_SHARE=str(self.share), THIMSY_PORTMASTER_TOOLS=str(self.tools),
                 THIMSY_PORTS_DIR=str(self.ports), THIMSY_SYNC=str(self.sync),
                 HOME=str(self.storage))     # as both launches set it
        return e

    def run_script(self, name: str, *args: str, path: str = "") -> subprocess.CompletedProcess:
        env = self.env()
        if path:
            env["PATH"] = path + os.pathsep + env.get("PATH", "")
        return subprocess.run([BASH, str(self.share / name), *args], env=env, cwd=str(self.root),
                              capture_output=True, text=True, timeout=30)

    def syncs(self) -> list:
        return self.sync_log.read_text().split() if self.sync_log.exists() else []

    @property
    def control(self) -> Path:
        return self.storage / "ports" / "PortMaster"

    def has_tool(self, name: str = "gptokeyb") -> None:
        """The image's build, as a file: the games card holds no links (CU-PORTS-FOLDERS-4)."""
        file, source = self.control / name, self.tools / name.replace(".aarch64", "")
        self.assertFalse(file.is_symlink(), name)
        self.assertEqual(file.read_text(), source.read_text(), name)
        self.assertTrue(os.access(str(file), os.X_OK), name)

    def test_prepare_copies_and_links_nothing(self) -> None:
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout, "")
        self.assertEqual((self.control / ".thimsy-pin").read_text().strip(), "2026.06.23-0015")
        self.assertEqual((self.control / "control.txt").read_text(), "echo control 1\n")
        for name in ("gptokeyb", "gptokeyb2", "libinterpose.aarch64.so"):
            self.has_tool(name)
        self.assertEqual((self.control / "7zzs.aarch64").read_text(), (PKG / "7zzs").read_text())
        self.assertIn('exec /usr/bin/7za "$@"', (self.control / "7zzs.aarch64").read_text())
        self.assertEqual([p for p in (self.storage / "ports").rglob("*") if p.is_symlink()], [])
        # Where a port looks for it: mod_${CFW_NAME}.txt in the control folder.
        self.assertEqual((self.control / "mod_Thimsy.txt").read_text(),
                         (PKG / "mod_Thimsy.txt").read_text())
        self.assertFalse((self.control / "mod_Thimsy.txt").is_symlink())

    def test_the_copy_waits_for_a_new_release(self) -> None:
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        (self.control / "libs").mkdir()
        (self.control / "libs" / "a-port.squashfs").write_text("runtime")
        (self.control / "control.txt").write_text("updated from PortMaster's own menu\n")
        # Same release in the image: what is there stays as it is.
        self.release("2026.06.23-0015", control="echo control 1\n")
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        self.assertEqual((self.control / "control.txt").read_text(), "updated from PortMaster's own menu\n")
        # A new release: copied over it, and the ports' own files stay.
        self.release("2026.12.01-0001", control="echo control 2\n")
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual((self.control / "control.txt").read_text(), "echo control 2\n")
        self.assertEqual((self.control / ".thimsy-pin").read_text().strip(), "2026.12.01-0001")
        self.assertEqual((self.control / "libs" / "a-port.squashfs").read_text(), "runtime")
        self.has_tool()

    def test_the_images_tools_take_the_place_of_an_updates(self) -> None:
        """The release PortMaster updates itself to brings its own builds. An older folder had links there."""
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        (self.control / "gptokeyb").write_text("the update's")
        (self.control / "7zzs.aarch64").write_text("the update's")
        (self.control / "gptokeyb2").unlink()
        os.symlink(str(self.tools / "gptokeyb2"), str(self.control / "gptokeyb2"))
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        self.has_tool()
        self.has_tool("gptokeyb2")
        self.assertEqual((self.control / "7zzs.aarch64").read_text(), (PKG / "7zzs").read_text())
        self.assertEqual((self.tools / "gptokeyb2").read_text(), "gptokeyb2")   # not written through

    def test_the_copys_mark_goes_after_the_sync(self) -> None:
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        self.assertEqual(self.syncs(), ["marked"])      # synced once, the mark still there
        self.assertFalse((self.control / ".thimsy-copying").exists())
        # Nothing to copy: no sync, no mark.
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        self.assertEqual(self.syncs(), ["marked"])
        self.assertFalse((self.control / ".thimsy-copying").exists())

    def test_a_failed_sync_keeps_the_mark(self) -> None:
        good = self.sync.read_text()
        self.sync.write_text("#!/bin/sh\nexit 1\n")
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("sync failed", r.stderr)
        self.assertTrue((self.control / ".thimsy-copying").exists())
        self.has_tool()
        self.sync.write_text(good)
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        self.assertEqual(self.syncs(), ["marked"])
        self.assertFalse((self.control / ".thimsy-copying").exists())

    def test_a_cut_copy_is_made_again(self) -> None:
        """Review C9: the pin is copied with the rest, so a copy cut after it looked complete and
        was never finished. Here the reading tar takes the pin and then fails."""
        real = shutil.which("tar")
        fake = self.root / "fakebin"
        fake.mkdir()
        (fake / "tar").write_text("#!/bin/sh\n"
                                  "[ \"$1\" = xf ] || exec \"%s\" \"$@\"\n"
                                  "\"%s\" xf - ./.thimsy-pin\nexit 1\n" % (real, real))
        os.chmod(fake / "tar", 0o755)
        r = self.run_script("start", "--prepare", path=str(fake))
        self.assertEqual(r.returncode, 1)
        self.assertIn("the copy failed", r.stderr)
        self.assertEqual((self.control / ".thimsy-pin").read_text().strip(), "2026.06.23-0015")
        self.assertFalse((self.control / "control.txt").exists())
        self.assertTrue((self.control / ".thimsy-copying").exists())
        self.assertEqual(self.syncs(), [])
        # The next start, with the machine's tar: the same release, copied again and whole.
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("did not end", r.stderr)
        self.assertEqual((self.control / "control.txt").read_text(), "echo control 1\n")
        self.assertEqual((self.control / "PortMaster.sh").read_text(),
                         (self.share / "PortMaster" / "PortMaster.sh").read_text())
        self.assertFalse((self.control / ".thimsy-copying").exists())
        self.has_tool()
        self.assertEqual(self.syncs(), ["marked"])

    def test_a_missing_or_empty_program_is_put_back(self) -> None:
        # The release is right and a file nothing starts without is not: deleted by hand, or
        # PortMaster's own update cut by a power cut.
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        (self.control / "libs").mkdir()
        (self.control / "libs" / "a-port.squashfs").write_text("runtime")
        for name, breaks in (("PortMaster.sh", Path.unlink),
                             ("control.txt", lambda p: p.write_text(""))):
            with self.subTest(name):
                breaks(self.control / name)
                r = self.run_script("start", "--prepare")
                self.assertEqual(r.returncode, 0, r.stderr)
                self.assertEqual((self.control / name).read_text(),
                                 (self.share / "PortMaster" / name).read_text())
                self.assertFalse((self.control / ".thimsy-copying").exists())
        self.assertEqual((self.control / "libs" / "a-port.squashfs").read_text(), "runtime")

    def test_mending_puts_back_only_what_is_missing(self) -> None:
        # An update cut by a power cut empties more than one file; what is there, updated from
        # PortMaster's own menu, stays.
        (self.share / "PortMaster" / "utils").mkdir()
        (self.share / "PortMaster" / "utils" / "pm_launch.txt").write_text("launch\n")
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        (self.control / "control.txt").write_text("updated\n")
        (self.control / "PortMaster.sh").write_text("")
        shutil.rmtree(self.control / "utils")
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual((self.control / "PortMaster.sh").read_text(),
                         (self.share / "PortMaster" / "PortMaster.sh").read_text())
        self.assertEqual((self.control / "utils" / "pm_launch.txt").read_text(), "launch\n")
        # as a whole copy leaves it: the zip's LÖVE runtime has no execute bit (CU-ARCD-APPS-PM-1)
        self.assertTrue(os.access(str(self.control / "utils" / "pm_launch.txt"), os.X_OK))
        self.assertEqual((self.control / "control.txt").read_text(), "updated\n")
        self.assertEqual(list(self.control.glob(".thimsy-mend*")), [])

    def no_room(self) -> str:
        """A folder for PATH whose cp and extracting tar find no room, each leaving a cut file."""
        fake = self.root / "noroom"
        fake.mkdir()
        (fake / "cp").write_text("#!/bin/sh\nfor to; do :; done\n: > \"$to\"\n"
                                 "echo 'cp: No space left on device' >&2\nexit 1\n")
        (fake / "tar").write_text("#!/bin/sh\n[ \"$1\" = xf ] || exec \"%s\" \"$@\"\n"
                                  ": > control.txt\ncat > /dev/null\n"
                                  "echo 'tar: No space left on device' >&2\nexit 1\n" % shutil.which("tar"))
        for n in ("cp", "tar"):
            os.chmod(fake / n, 0o755)
        return str(fake)

    def test_a_port_starts_without_portmasters_program(self) -> None:
        # PortMaster's own update ran out of room: PortMaster.sh is empty, control.txt is good. A
        # port never runs PortMaster.sh, so it starts, also after PortMaster itself could not.
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        port = self.storage / "ports" / "Game.sh"
        port.write_text("echo the port runs\n")
        (self.control / "PortMaster.sh").write_text("")
        full = self.no_room()
        r = self.run_script("run-port", str(port), path=full)
        self.assertEqual((r.returncode, r.stdout), (0, "the port runs\n"), r.stderr)
        r = self.run_script("start", path=full)
        self.assertEqual((r.returncode, r.stdout), (1, ""), r.stderr)
        self.assertIn("cannot put", r.stderr)
        self.assertEqual((self.control / "control.txt").read_text(), "echo control 1\n")
        self.assertEqual(list(self.control.glob(".thimsy-mend*")), [])
        r = self.run_script("run-port", str(port), path=full)
        self.assertEqual((r.returncode, r.stdout), (0, "the port runs\n"), r.stderr)
        # Room again: PortMaster mends itself.
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertGreater((self.control / "PortMaster.sh").stat().st_size, 0)

    def test_a_port_needs_control_txt(self) -> None:
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        port = self.storage / "ports" / "Game.sh"
        port.write_text("echo the port runs\n")
        (self.control / "control.txt").unlink()
        r = self.run_script("run-port", str(port), path=self.no_room())
        self.assertEqual((r.returncode, r.stdout), (1, ""), r.stderr)
        r = self.run_script("run-port", str(port))
        self.assertEqual((r.returncode, r.stdout), (0, "the port runs\n"), r.stderr)
        self.assertEqual((self.control / "control.txt").read_text(), "echo control 1\n")

    def test_a_full_card_still_starts_what_is_ready(self) -> None:
        # Nothing has to be written when the folder is ready, so a cp that finds no room is not
        # a reason to refuse every port.
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        fake = self.root / "fakebin"
        fake.mkdir()
        (fake / "cp").write_text("#!/bin/sh\necho 'cp: No space left on device' >&2\nexit 1\n")
        os.chmod(fake / "cp", 0o755)
        r = self.run_script("start", "--prepare", path=str(fake))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual((self.control / "mod_Thimsy.txt").read_text(),
                         (PKG / "mod_Thimsy.txt").read_text())

    def test_a_failed_writer_fails_the_copy(self) -> None:
        # The archive's writer fails and its reader sees only an end: the copy does not count.
        real = shutil.which("tar")
        fake = self.root / "fakebin"
        fake.mkdir()
        (fake / "tar").write_text("#!/bin/sh\n[ \"$1\" = cf ] || exec \"%s\" \"$@\"\n"
                                  "\"%s\" cf - ./.thimsy-pin\nexit 2\n" % (real, real))
        os.chmod(fake / "tar", 0o755)
        r = self.run_script("start", "--prepare", path=str(fake))
        self.assertEqual(r.returncode, 1)
        self.assertIn("the copy failed", r.stderr)
        self.assertTrue((self.control / ".thimsy-copying").exists())
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        self.assertEqual((self.control / "control.txt").read_text(), "echo control 1\n")

    def test_a_tool_the_image_lacks_is_left_out(self) -> None:
        (self.tools / "gptokeyb2").unlink()
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse(os.path.lexists(str(self.control / "gptokeyb2")))
        self.assertIn("gptokeyb2 is not in the image", r.stderr)
        self.has_tool()
        # A folder under a tool's name: the file would go inside it.
        (self.control / "gptokeyb").unlink()
        (self.control / "gptokeyb").mkdir()
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.has_tool()
        # Removing a real folder is said, not silent: it may be the user's.
        self.assertIn("removing the folder at", r.stderr)

    def test_mod_thimsy_is_copied_at_every_start(self) -> None:
        """Research 3.3/A64: the zip has no mod_Thimsy.txt, so the pin-gated copy alone would
        leave a control folder made before Thimsy shipped one (or one a self-update rewrote)
        without it for good. Every start puts the image's copy back, same release or not."""
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        (self.control / "mod_Thimsy.txt").write_text("stale, from a self-update\n")
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual((self.control / "mod_Thimsy.txt").read_text(),
                         (PKG / "mod_Thimsy.txt").read_text())
        self.assertEqual(list(self.control.glob(".mod_Thimsy.txt.tmp*")), [])
        # A link planted under the name is replaced, not written through.
        elsewhere = self.root / "elsewhere.txt"
        elsewhere.write_text("not the platform file\n")
        (self.control / "mod_Thimsy.txt").unlink()
        os.symlink(str(elsewhere), str(self.control / "mod_Thimsy.txt"))
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        self.assertFalse((self.control / "mod_Thimsy.txt").is_symlink())
        self.assertEqual(elsewhere.read_text(), "not the platform file\n")
        # A folder under the name: the rename must not put the file inside it.
        (self.control / "mod_Thimsy.txt").unlink()
        (self.control / "mod_Thimsy.txt").mkdir()
        (self.control / "mod_Thimsy.txt" / "junk").write_text("junk\n")
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("removing the folder at", r.stderr)
        self.assertEqual((self.control / "mod_Thimsy.txt").read_text(),
                         (PKG / "mod_Thimsy.txt").read_text())
        # A link to a folder under the name: mv would put the file inside that
        # folder and leave the link, so no port would source it (review).
        elsewhere_dir = self.root / "elsewhere-dir"
        elsewhere_dir.mkdir()
        (self.control / "mod_Thimsy.txt").unlink()
        os.symlink(str(elsewhere_dir), str(self.control / "mod_Thimsy.txt"))
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        self.assertFalse((self.control / "mod_Thimsy.txt").is_symlink())
        self.assertEqual((self.control / "mod_Thimsy.txt").read_text(),
                         (PKG / "mod_Thimsy.txt").read_text())
        self.assertEqual(list(elsewhere_dir.iterdir()), [])

    def test_an_image_without_mod_thimsy_only_logs(self) -> None:
        # Ports then run with funcs.txt's defaults, as before the file existed:
        # prepare must not refuse to start them over a missing override.
        (self.share / "mod_Thimsy.txt").unlink()
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("no Thimsy platform file", r.stderr)
        self.assertFalse((self.control / "mod_Thimsy.txt").exists())

    def test_mod_thimsy_sourced(self) -> None:
        """As a port sources it: after control.txt, which has sourced device_info.txt
        (DISPLAY_*) and funcs.txt (PM_CAN_MOUNT defaulted to Y, pm_message_close)."""
        script = (
            'PM_CAN_MOUNT=Y; DISPLAY_WIDTH=640; DISPLAY_HEIGHT=480; PM_RESOURCE_DIR=/upstream; THIMSY_PM_RESOURCES="$3"\n'
            'pm_message_close() { echo closed; }\n'
            'PortMasterDialogExit() { echo dialog-exit; }\n'
            'PM_PIPE="$1"\n'
            '. "$2"\n'
            'echo "mount=$PM_CAN_MOUNT 32bit=$PORT_32BIT"\n'
            'echo "godot=$GODOT_OPTS"\n'
            'echo "godot2=$GODOT2_OPTS"\n'
            'echo "res=$PM_RESOURCE_DIR"\n'
            'pm_platform_helper /roms/ports/game/game\n')
        pipe = self.root / "pipe"
        pipe.write_text("")
        r = subprocess.run([BASH, "-c", script, "bash", str(pipe), str(PKG / "mod_Thimsy.txt"), str(self.root)],
                           capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(),
                         ["mount=N 32bit=N",
                          "godot=--resolution 640x480 -f",
                          "godot2=-r 640x480 -f",
                          "res=" + str(self.root),      # the fonts, which are not on the card
                          "closed", "dialog-exit"])
        # No panel size known, no message functions, no pipe: still sources, and
        # the helper is a no-op rather than an error under a port's set -e.
        script = ('set -eu\n. "$1"\n'
                  'echo "godot=${GODOT_OPTS-unset} mount=$PM_CAN_MOUNT"\n'
                  'pm_platform_helper game; echo helper-ok\n')
        env = {k: v for k, v in os.environ.items()
               if k not in ("DISPLAY_WIDTH", "DISPLAY_HEIGHT", "PM_PIPE", "PORT_32BIT")}
        r = subprocess.run([BASH, "-c", script, "bash", str(PKG / "mod_Thimsy.txt")], env=env,
                           capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), ["godot=unset mount=N", "helper-ok"])
        # A size that is not a size names no Godot options either: the options
        # are expanded unquoted by a port, so nothing but digits may reach them.
        script = ('DISPLAY_WIDTH="640 -f --evil"; DISPLAY_HEIGHT=480\n'
                  '. "$1"\necho "godot=${GODOT_OPTS-unset}"\n')
        r = subprocess.run([BASH, "-c", script, "bash", str(PKG / "mod_Thimsy.txt")],
                           capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), ["godot=unset"])

    def test_mod_thimsy_says_how_many_sticks_the_handheld_has(self) -> None:
        """device_info.txt says 2 for a handheld PortMaster does not list; device.json's count, which
        the launch gives as THIMSY_PAD_STICKS, replaces it. Not known, or not a count: its own stands."""
        script = 'set -eu\nexport ANALOG_STICKS=2\n. "$1"\nenv | grep "^ANALOG_STICKS="\n'
        for given, sticks in (("0", "0"), ("1", "1"), ("2", "2"), (None, "2"), ("", "2"), ("3", "2"), ("0 x", "2")):
            env = {k: v for k, v in os.environ.items() if k not in ("THIMSY_PAD_STICKS", "PM_PIPE")}
            if given is not None:
                env["THIMSY_PAD_STICKS"] = given
            r = subprocess.run([BASH, "-c", script, "bash", str(PKG / "mod_Thimsy.txt")], env=env,
                               capture_output=True, text=True, timeout=30)
            self.assertEqual((r.returncode, r.stdout), (0, "ANALOG_STICKS=%s\n" % sticks), (given, r.stderr))

    def test_the_package_ships_mod_thimsy_beside_the_scripts(self) -> None:
        mk = (PKG / "thimsy-portmaster.mk").read_text()
        self.assertIn("for f in mod_Thimsy.txt pmsplash.txt; do", mk)
        self.assertIn("$(INSTALL) -D -m 0644 $(THIMSY_PORTMASTER_PKGDIR)/$$f", mk)

    def test_no_splash_holds_the_screen(self) -> None:
        """CU-ARCD-APPS-PM-3: upstream's splash is a KMS program of its own, the DRM master while
        pugwash opens the screen. The image's file, which starts nothing, takes its place at every
        start: after the first copy, and over the one a self-update brings back."""
        ours = (PKG / "pmsplash.txt").read_text()
        code = [ln for ln in ours.splitlines() if ln and not ln.startswith("#")]
        self.assertEqual(code, [":"])
        upstream = 'source $controlfolder/runtimes/love/love.txt\n$LOVE_RUN "$controlfolder/utils/pmsplash" &\n'
        splash = self.control / "utils" / "pmsplash.txt"
        utils = self.share / "PortMaster" / "utils"
        utils.mkdir()
        (utils / "pmsplash.txt").write_text(upstream)
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        self.assertEqual(splash.read_text(), ours)
        splash.write_text(upstream)
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        self.assertEqual(splash.read_text(), ours)
        self.assertEqual([p.name for p in splash.parent.iterdir()], ["pmsplash.txt"])
        # An image without the file only logs; PortMaster's own stays.
        (self.share / "pmsplash.txt").unlink()
        splash.write_text(upstream)
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("PortMaster's own splash stays", r.stderr)
        self.assertEqual(splash.read_text(), upstream)

    def source_mod(self, script: str, **env: str) -> list:
        """SCRIPT in bash with upstream's get_controls (control.txt) and $MOD, this file's path."""
        control = ('control() { SDL_GAMECONTROLLERCONFIG_FILE="$controlfolder/gamecontrollerdb.txt"\n'
                   'get_controls() { SDL_GAMECONTROLLERCONFIG_FILE="$DB"; echo "${1-}" > "$DB"\n'
                   'sdl_controllerconfig="$(< "$DB")"; }; }\ncontrol\n')
        folder = self.root / "cf"
        folder.mkdir(exist_ok=True)
        (folder / "gamecontrollerdb.txt").write_text("upstream list\n")
        e = dict(os.environ, MOD=str(PKG / "mod_Thimsy.txt"), DB=str(self.root / "db.txt"),
                 controlfolder=str(folder), THIMSY_SDL_MAPPINGS=str(self.root / "pads.txt"),
                 THIMSY_PM_PIPES=str(self.root / "pipes"), **env)
        for name in ("sdl_controllerconfig", "SDL_GAMECONTROLLERCONFIG_FILE"):
            e.pop(name, None)
        r = subprocess.run([BASH, "-c", control + script], env=e, capture_output=True, text=True, timeout=30)
        self.assertEqual((r.returncode, r.stderr), (0, ""))
        self.assertEqual((folder / "gamecontrollerdb.txt").read_text(), "upstream list\n")
        return r.stdout.splitlines()

    def test_the_pads_mapping_reaches_ports(self) -> None:
        """CU-ARCD-APPS-PM-4: get_controls leaves a list without Thimsy's pads."""
        (self.root / "pads.txt").write_text("guid1,Thimsy Gamepad,a:b0,\nguid2,Thimsy Player 2,a:b0,\n")
        pads = ["guid1,Thimsy Gamepad,a:b0,", "guid2,Thimsy Player 2,a:b0,"]
        show = 'echo "$sdl_controllerconfig"; cmp "$DB" <(echo "$sdl_controllerconfig") && echo same\n'
        # The usual order; what upstream found stays.
        self.assertEqual(self.source_mod('. "$MOD"; get_controls found; ' + show), ["found"] + pads + ["same"])
        # This file twice, then control.txt and this file again: no recursion, each line once.
        self.assertEqual(self.source_mod('. "$MOD"; . "$MOD"; get_controls found; ' + show),
                         ["found"] + pads + ["same"])
        self.assertEqual(self.source_mod('. "$MOD"; get_controls x; control; . "$MOD"; get_controls found; ' + show),
                         ["found"] + pads + ["same"])
        # An older port: get_controls first.
        self.assertEqual(self.source_mod('get_controls found; . "$MOD"; ' + show), ["found"] + pads + ["same"])
        # No mapping file: upstream's result as it was.
        (self.root / "pads.txt").unlink()
        self.assertEqual(self.source_mod('. "$MOD"; get_controls found; ' + show), ["found", "same"])

    def test_each_user_has_its_own_message_pipe(self) -> None:
        """CU-ARCD-APPS-PM-5: /dev/shm/portmaster belongs to the user that made it first."""
        pipes = self.root / "pipes"
        pipes.mkdir()
        (pipes / "pm_done").write_text("OKAY")   # a dialog that was killed
        show = 'echo "$PM_PIPE $PM_DONE"\n'
        ours = "%s/pm_input %s/pm_done" % (pipes, pipes)
        start = 'PM_PIPE=/dev/shm/portmaster/pm_input; PM_DONE=/dev/shm/portmaster/pm_done; . "$MOD"; '
        self.assertEqual(self.source_mod(start + show), [ours])
        self.assertEqual(list(pipes.iterdir()), [])
        # Sourced again while a dialog is up: its pipe stays.
        self.assertEqual(self.source_mod(start + 'echo WAIT > "$PM_DONE"; . "$MOD"; cat "$PM_DONE"; ' + show),
                         ["WAIT", ours])
        # Names PortMaster chose itself are kept.
        self.assertEqual(self.source_mod('PM_PIPE=/else/in; PM_DONE=/else/done; . "$MOD"; ' + show),
                         ["/else/in /else/done"])

    def test_a_slow_server_does_not_end_portmaster(self) -> None:
        """CU-ARCD-APPS-PM-6: the build changes the one line, and refuses a text it does not know. The same for
        CU-PM-READY-5's, by which Options > Update Ports loads Featured Ports whatever the date, and for the log's line
        for each missing picture (CU-W40-D10-8)."""
        member, other, third = ("pylibs/harbourmaster/%s.py" % n for n in ("util", "harbour", "source"))
        late = "        if TIME_SINCE_CHECK < self.INFO_CHECK_INTERVAL%s:\n            return\n"
        util = "    except requests.exceptions.%s as err:\n        return None\n"
        loop = ("        for port_name in (all_ports - seen_ports):\n"
                "            logger.warning(f\"Port image {port_name}: missing.\")\n")
        one = ("        if all_ports - seen_ports:\n"
               "            logger.warning(f\"Port images: {len(all_ports - seen_ports)} missing.\")\n")
        pylibs = self.root / "pylibs.zip"

        def make(text: str, info: str = late % "", source: str = loop + "\n" + loop) -> None:
            with zipfile.ZipFile(pylibs, "w") as z:
                z.writestr("pylibs/a.txt", "kept", zipfile.ZIP_DEFLATED)
                z.writestr(member, text)
                z.writestr(other, info)
                z.writestr(third, source)

        def run() -> int:
            return subprocess.run([sys.executable, str(PKG / "read-timeout.py"), str(pylibs)],
                                  capture_output=True, timeout=30).returncode

        make(util % "ConnectionError")
        for _ in range(2):   # an install that runs again changes nothing more
            self.assertEqual(run(), 0)
            with zipfile.ZipFile(pylibs) as z:
                self.assertEqual(z.namelist(), ["pylibs/a.txt", member, other, third])
                self.assertEqual(z.read(member).decode(), util % "RequestException")
                self.assertEqual(z.read(other).decode(), late % " and not force_load")
                self.assertEqual(z.read(third).decode(), one + "\n" + one)
                self.assertEqual(z.read("pylibs/a.txt"), b"kept")
                self.assertEqual(z.getinfo("pylibs/a.txt").compress_type, zipfile.ZIP_DEFLATED)
        for texts in ((util % "SomethingElse",), (util % "ConnectionError", "        return\n"),
                      (util % "ConnectionError", late % "", loop)):
            make(*texts)
            self.assertEqual(run(), 1)
        self.assertFalse(Path(str(pylibs) + ".new").exists())
        mk = (PKG / "thimsy-portmaster.mk").read_text()
        self.assertIn("$(HOST_DIR)/bin/python3 $(THIMSY_PORTMASTER_PKGDIR)/read-timeout.py", mk)
        # A device with the release's own copy gets the changed one: the pin differs.
        self.assertIn('echo "$(THIMSY_PORTMASTER_VERSION)$(THIMSY_PORTMASTER_CHANGES)" >', mk)
        self.assertRegex(mk, r"(?m)^THIMSY_PORTMASTER_CHANGES = -thimsy\d+$")

    def image_code(self) -> None:
        """The image's release as unpack-code.py leaves it: programs that start the ones in code/."""
        (self.share / "code" / "pylibs").mkdir(parents=True)
        for name in ("pugwash", "harbourmaster"):
            (self.share / "PortMaster" / name).write_text("starts code/%s" % name)

    def updated(self, exlibs: bool = True) -> None:
        """PortMaster updated itself, and its program has unpacked the code."""
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        for name in ("pugwash", "harbourmaster"):
            (self.control / name).write_text("newer: pylibs" + (" exlibs" if exlibs else ""))
        for folder, name in (("pylibs", "harbourmaster"), ("exlibs", "requests"))[:2 if exlibs else 1]:
            (self.control / folder / name).mkdir(parents=True, exist_ok=True)
            (self.control / folder / name / "v.py").write_text("newer")

    def test_an_older_folders_python_code_goes(self) -> None:
        """CU-W40-D10-9: a folder an older image made (with links), or one PortMaster updated itself: none of its code
        stays beside the image's programs."""
        self.image_code()
        old = self.control
        for f in ("pylibs/harbourmaster/v.py", "exlibs/gone/v.py", "pylibs.zip", "pylibs.zip.md5",
                  "libs/a-port.squashfs", "themes/mine/theme.json"):
            (old / f).parent.mkdir(parents=True, exist_ok=True)
            (old / f).write_text("old")
        os.symlink(str(self.share / "code" / "pylibs"), str(old / "pylibs" / "link"))
        (old / ".thimsy-pin").write_text("2026.06.23-0015-thimsy2\n")
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        for name in ("pylibs", "exlibs", "pylibs.zip", "pylibs.zip.md5"):
            self.assertFalse(os.path.lexists(str(old / name)), name)
        self.assertTrue((self.share / "code" / "pylibs").is_dir())
        self.assertEqual((old / "pugwash").read_text(), "starts code/pugwash")
        self.assertEqual((old / "libs" / "a-port.squashfs").read_text(), "old")
        self.assertEqual((old / "themes" / "mine" / "theme.json").read_text(), "old")
        syncs = self.syncs()                        # whole, without any code there: not copied again
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        self.assertEqual(self.syncs(), syncs)

    def test_the_code_of_portmasters_own_update_stays(self) -> None:
        self.image_code()
        self.updated()
        # Also when something else is mended.
        (self.control / "PortMaster.sh").unlink()
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual((self.control / "pylibs" / "harbourmaster" / "v.py").read_text(), "newer")
        self.assertIn("newer", (self.control / "pugwash").read_text())

    def test_code_that_is_gone_is_put_back(self) -> None:
        """Everything in the folder deleted but the hidden files, as a file manager does it, a program, or the code of
        an update: PortMaster, and a port (its runtimes come through this code), get it back."""
        self.image_code()
        port = self.storage / "ports" / "Game.sh"

        def all_but_hidden() -> None:
            for p in self.control.iterdir():
                if not p.name.startswith("."):
                    shutil.rmtree(p) if p.is_dir() else p.unlink()

        def program() -> None:
            (self.control / "harbourmaster").unlink()

        def emptied() -> None:
            self.updated()
            shutil.rmtree(self.control / "pylibs")
            (self.control / "pylibs").mkdir()

        def half() -> None:
            self.updated()
            shutil.rmtree(self.control / "exlibs")
        for breaks in (all_but_hidden, program, emptied, half):
            for args in (("start", "--prepare"), ("run-port", str(port))):
                with self.subTest(breaks.__name__, script=args[0]):
                    self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
                    port.write_text("echo the port runs\n")
                    breaks()
                    r = self.run_script(*args)
                    self.assertEqual(r.returncode, 0, r.stderr)
                    for name in ("pugwash", "harbourmaster"):
                        self.assertEqual((self.control / name).read_text(), "starts code/" + name)
                    self.assertFalse((self.control / "pylibs").exists())
                    self.assertTrue((self.control / "PortMaster.sh").is_file())

    def test_a_folder_a_later_portmaster_does_without_is_not_missing(self) -> None:
        # Or every start would put the image's release over the one PortMaster updated itself to.
        self.image_code()
        self.updated(exlibs=False)
        r = self.run_script("start", "--prepare")
        self.assertEqual((r.returncode, r.stderr), (0, ""))
        self.assertFalse((self.control / "exlibs").exists())

    def cut_update(self, data: bytes) -> None:
        self.updated()
        (self.control / "control.txt").write_text("newer\n")
        (self.control / "pylibs.zip").write_bytes(data)

    @staticmethod
    def whole_zip() -> bytes:
        whole = io.BytesIO()
        with zipfile.ZipFile(whole, "w") as z:
            z.writestr("pylibs/a.py", "x = 1\n" * 100)
        return whole.getvalue()

    def test_an_update_cut_in_the_code_is_undone(self) -> None:
        """PortMaster would remove its code, find that it cannot read the new one, and never start again."""
        self.image_code()
        whole = self.whole_zip()
        # Empty (a power cut), cut (no room), and whole in size with a block that never reached the card.
        for data in (b"", whole[:200], whole[:100] + bytes(100) + whole[200:]):
            with self.subTest(len(data)):
                self.cut_update(data)
                (self.control / "PortMaster.sh").write_text("")
                r = self.run_script("start", "--prepare")
                self.assertEqual(r.returncode, 0, r.stderr)
                self.assertIn("update did not end", r.stderr)
                for name in ("pylibs.zip", "pylibs"):
                    self.assertFalse((self.control / name).exists())
                for name in ("control.txt", "PortMaster.sh", "pugwash"):       # one release, not some of each
                    self.assertEqual((self.control / name).read_text(),
                                     (self.share / "PortMaster" / name).read_text())
        # One that is whole is PortMaster's to unpack.
        self.cut_update(whole)
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        self.assertEqual((self.control / "pylibs.zip").read_bytes(), whole)
        self.assertEqual((self.control / "control.txt").read_text(), "newer\n")

    def test_an_update_cut_after_the_code_is_undone(self) -> None:
        """Its pylibs.zip is whole, but the program that unpacks it is still the image's."""
        self.image_code()
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        (self.control / "pylibs.zip").write_bytes(self.whole_zip())
        (self.control / "control.txt").write_text("newer\n")
        self.assertEqual(self.run_script("start", "--prepare").returncode, 0)
        self.assertFalse((self.control / "pylibs.zip").exists())
        self.assertEqual((self.control / "control.txt").read_text(), "echo control 1\n")

    def test_a_cut_update_on_a_full_card_costs_no_port(self) -> None:
        self.image_code()
        self.cut_update(b"cut")
        port = self.storage / "ports" / "Game.sh"
        port.write_text("echo the port runs\n")
        r = self.run_script("run-port", str(port), path=self.no_room())
        self.assertEqual((r.returncode, r.stdout), (0, "the port runs\n"), r.stderr)

    def test_portmasters_update_writes_no_file_of_the_system(self) -> None:
        """CU-W40-D10-10: it writes each file under its name, through a link too. A port then has the image's."""
        (self.share / "PortMaster" / "PortMaster.sh").write_text(
            "for t in gptokeyb gptokeyb2 libinterpose.aarch64.so 7zzs.aarch64; do echo new > $t; done\n")
        port = self.storage / "ports" / "Game.sh"
        for _ in range(2):
            self.assertEqual(self.run_script("start").returncode, 0)
            self.assertEqual((self.control / "gptokeyb").read_text(), "new\n")
            self.assertEqual((self.tools / "gptokeyb").read_text(), "gptokeyb")
        port.write_text("cat PortMaster/gptokeyb PortMaster/gptokeyb2 PortMaster/libinterpose.aarch64.so\n")
        r = self.run_script("run-port", str(port))
        self.assertEqual((r.returncode, r.stdout), (0, "gptokeybgptokeyb2libinterpose.so"), r.stderr)

    def test_no_portmaster_in_the_image(self) -> None:
        (self.share / "PortMaster" / ".thimsy-pin").unlink()
        r = self.run_script("start")
        self.assertEqual(r.returncode, 1)
        self.assertIn("has no PortMaster", r.stderr)
        self.assertFalse(self.control.exists())

    def test_start_runs_portmaster_in_its_folder(self) -> None:
        r = self.run_script("start")
        self.assertEqual(r.returncode, 0, r.stderr)
        lines = r.stdout.splitlines()
        self.assertEqual(lines[0], "pwd=" + str(self.ports / "PortMaster"))
        p = str(self.ports)
        self.assertEqual(lines[1], "tools=%s ports=%s scripts=%s" % (p, p, p))

    def test_start_puts_the_images_settings_before_portmaster(self) -> None:
        # The fake seed.py writes what it was asked; a failure does not hold PortMaster up.
        (self.share / "seed" / "config").mkdir(parents=True)
        (self.share / "seed.py").write_text("import sys\nprint('seed', *sys.argv[1:])\nsys.exit(1)\n")
        r = self.run_script("start", "--prepare")
        self.assertNotIn("seed", r.stdout)
        r = self.run_script("start")
        self.assertEqual(r.returncode, 0, r.stderr)
        lines = r.stdout.splitlines()
        self.assertEqual(lines[0], "seed config %s %s" % (self.share / "seed" / "config",
                                                          self.ports / "PortMaster"))
        self.assertTrue(lines[1].startswith("pwd="), r.stdout)
        self.assertIn("could not all be prepared", r.stderr)

    def test_portmaster_waits_for_its_lists(self) -> None:
        # Slower than the merge of the game list beside it: PortMaster still finds them.
        (self.share / "seed" / "config").mkdir(parents=True)
        (self.share / "seed.py").write_text("import sys, time\ntime.sleep(2)\n"
                                            "open(sys.argv[3] + '/seeded', 'w').close()\n")
        (self.share / "PortMaster" / "PortMaster.sh").write_text("[ -e seeded ] && echo seeded\n")
        r = self.run_script("start")
        self.assertEqual((r.returncode, r.stdout, r.stderr.count("could not")), (0, "seeded\n", 0), r.stderr)

    def test_the_copy_can_run_before_portmaster_ever_did(self) -> None:
        # The zip has the LÖVE runtime 0644; PortMaster.sh's splash runs before its own chmod.
        love = self.share / "PortMaster" / "runtimes" / "love_11.5" / "love.aarch64"
        love.parent.mkdir(parents=True)
        love.write_text("#!/bin/sh\n")
        os.chmod(str(love), 0o644)
        (self.share / "PortMaster" / "PortMaster.sh").write_text("runtimes/love_11.5/love.aarch64 && echo splash\n")
        r = self.run_script("start")
        self.assertEqual((r.returncode, r.stdout), (0, "splash\n"), r.stderr)

    def test_an_error_portmaster_caught_itself_is_the_starts_error(self) -> None:
        # What the owner's RG ARC-D gave (2026-12-26): the program logs it and ends with 0, and so does
        # PortMaster.sh, whose output goes to log.txt too.
        gui = self.share / "PortMaster" / "PortMaster.sh"
        caught = ("2026-12-26 21:03:11.499 | ERROR    | __main__:<module>:2116 - An error has been caught\n"
                  "Traceback (most recent call last):\n"
                  "FileNotFoundError: [Errno 2] No such file or directory: 'pgrep'\n")
        gui.write_text("cat > log.txt <<'EOF'\n%sEOF\n" % caught)
        r = self.run_script("start")
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertIn("PortMaster ended with an error", r.stderr)
        # The next start, which goes well and writes no log, is not judged by the old one.
        (self.control / "PortMaster.sh").write_text(":\n")
        self.assertEqual(self.run_script("start").returncode, 0)
        # Errors it goes on after (no network) are not its end.
        (self.control / "PortMaster.sh").write_text("echo \"ERROR | Failed to download 'x'\" > log.txt\n")
        self.assertEqual(self.run_script("start").returncode, 0)
        # Its own status stays.
        (self.control / "PortMaster.sh").write_text("exit 7\n")
        self.assertEqual(self.run_script("start").returncode, 7)

    def test_busybox_has_what_portmaster_calls(self) -> None:
        bb = (HERE.parent / "board" / "common" / "busybox.fragment").read_text(encoding="utf-8").splitlines()
        self.assertIn("CONFIG_PGREP=y", bb)
        self.assertIn("CONFIG_PKILL=y", bb)
        for name in ("CMP", "FIND", "HEAD"):   # portmaster-prepare and run-port
            self.assertIn("CONFIG_%s=y" % name, bb)

    def test_start_merges_the_gamelist_and_keeps_the_guis_result(self) -> None:
        # A port already there is merged before the GUI (the GUI sees it in
        # the list), one installed while the GUI was up is merged after it,
        # and a GUI that fails still reports its own failure.
        ports = self.storage / "ports"
        (ports / "celeste").mkdir(parents=True)
        (ports / "Celeste.sh").write_text("#!/bin/bash\n")
        (ports / "celeste" / "gameinfo.xml").write_text(
            "<game><name>Celeste</name></game>")
        (self.share / "PortMaster" / "PortMaster.sh").write_text(
            'grep -q "<name>Celeste</name>" "$HM_PORTS_DIR/gamelist.xml" '
            '&& echo listed-before-gui\n'
            'mkdir -p "$HM_PORTS_DIR/bare"\n'
            'printf "#!/bin/bash\\n" > "$HM_PORTS_DIR/Bare.sh"\n'
            "exit 3\n")
        r = self.run_script("start")
        self.assertEqual(r.returncode, 3, r.stderr)
        self.assertIn("listed-before-gui", r.stdout)
        gamelist = (ports / "gamelist.xml").read_text()
        self.assertIn("<name>Celeste</name>", gamelist)
        self.assertIn("<name>Bare</name>", gamelist)

    def test_start_merges_when_closed_with_sigterm_to_the_group(self) -> None:
        # Closing the app sends SIGTERM to the whole process group
        # (thimsy-stage): start must not die on it before the after-merge,
        # or ports installed in that session stay unlisted.
        import signal
        import time
        ports = self.storage / "ports"
        (ports / "celeste").mkdir(parents=True)
        (ports / "Celeste.sh").write_text("#!/bin/bash\n")
        (ports / "celeste" / "gameinfo.xml").write_text(
            "<game><name>Celeste</name></game>")
        ready = self.root / "gui-ready"
        (self.share / "PortMaster" / "PortMaster.sh").write_text(
            "trap 'exit 0' TERM\n"
            # Installed in this session, after the before-merge.
            'mkdir -p "$HM_PORTS_DIR/bare"\n'
            'printf "#!/bin/bash\\n" > "$HM_PORTS_DIR/Bare.sh"\n'
            'touch "%s"\n'
            "while :; do sleep 1; done\n" % ready)
        # The after-GUI merge is slow, and a second group TERM lands during
        # it (the stage's, 3 s after the first on a hotkey/session close):
        # python in the foreground must not be killed by it.
        fakebin = self.root / "fakebin"
        fakebin.mkdir()
        merging = self.root / "merging"
        (fakebin / "python3").write_text(
            "#!/bin/sh\n"
            "n=$(cat \"%s/count\" 2>/dev/null || echo 0)\n"
            "n=$((n + 1)); echo $n > \"%s/count\"\n"
            "if [ $n -ge 2 ]; then touch \"%s\"; sleep 2; fi\n"
            "exec \"%s\" \"$@\"\n" % (self.root, self.root, merging, sys.executable))
        os.chmod(fakebin / "python3", 0o755)
        env = self.env()
        env["PATH"] = str(fakebin) + os.pathsep + env.get("PATH", "")
        proc = subprocess.Popen([BASH, str(self.share / "start")], env=env,
                                cwd=str(self.root), stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, text=True,
                                start_new_session=True)
        try:
            for _ in range(200):
                if ready.exists():
                    break
                time.sleep(0.05)
            self.assertTrue(ready.exists(), "the GUI never came up")
            os.killpg(proc.pid, signal.SIGTERM)
            for _ in range(200):
                if merging.exists():
                    break
                time.sleep(0.05)
            self.assertTrue(merging.exists(), "the after-GUI merge never started")
            os.killpg(proc.pid, signal.SIGTERM)
            out, err = proc.communicate(timeout=30)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.communicate()
        gamelist = (ports / "gamelist.xml").read_text()
        self.assertIn("<name>Celeste</name>", gamelist)
        self.assertIn("<name>Bare</name>", gamelist)

    def test_start_closed_during_the_before_gui_merge_never_launches_the_gui(self) -> None:
        # A close while the before-GUI merge runs is not swallowed: the
        # merge does not ignore TERM (only the after-GUI one does), the
        # trap notes the close, and PortMaster is never started for the
        # stage to kill seconds later. Both ways the close can arrive:
        # to the whole group (python dies with it; the list is the old
        # one or the new one, the write being a rename) and to the shell
        # alone (python finishes, the merge stands, the GUI still does
        # not start). The shell dies by the TERM either way.
        import signal
        import time
        ports = self.storage / "ports"
        (ports / "celeste").mkdir(parents=True)
        (ports / "Celeste.sh").write_text("#!/bin/bash\n")
        (ports / "celeste" / "gameinfo.xml").write_text(
            "<game><name>Celeste</name></game>")
        launched = self.root / "gui-launched"
        (self.share / "PortMaster" / "PortMaster.sh").write_text(
            'touch "%s"\n' % launched)
        merging = self.root / "merging"
        fakebin = self.root / "fakebin"
        fakebin.mkdir()
        (fakebin / "python3").write_text(
            "#!/bin/sh\n"
            'touch "%s"\n'
            "sleep 2\n"
            'exec "%s" "$@"\n' % (merging, sys.executable))
        os.chmod(fakebin / "python3", 0o755)
        env = self.env()
        env["PATH"] = str(fakebin) + os.pathsep + env.get("PATH", "")
        for group in (True, False):
            for f in (merging, launched):
                if f.exists():
                    f.unlink()
            proc = subprocess.Popen([BASH, str(self.share / "start")], env=env,
                                    cwd=str(self.root), stdout=subprocess.PIPE,
                                    stderr=subprocess.PIPE, text=True,
                                    start_new_session=True)
            try:
                for _ in range(200):
                    if merging.exists():
                        break
                    time.sleep(0.05)
                self.assertTrue(merging.exists(), "the before-GUI merge never started")
                if group:
                    os.killpg(proc.pid, signal.SIGTERM)
                else:
                    proc.send_signal(signal.SIGTERM)
                proc.communicate(timeout=30)
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.communicate()
            self.assertEqual(proc.returncode, -signal.SIGTERM, "group=%r" % group)
            self.assertFalse(launched.exists(), "the GUI launched after a close (group=%r)" % group)
        # The shell-alone close let the merge finish, so Celeste is listed.
        self.assertIn("<name>Celeste</name>", (ports / "gamelist.xml").read_text())

    def test_run_port_runs_the_script_in_its_folder(self) -> None:
        game = self.storage / "ports" / "Cave Story"
        game.mkdir(parents=True)
        script = self.storage / "ports" / "Cave Story.sh"
        script.write_text("echo \"pwd=$PWD arg0=$0\"\n[ -f \"PortMaster/control.txt\" ] && echo control\n")
        r = self.run_script("run-port", str(script))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), ["pwd=%s arg0=%s" % (self.storage / "ports", script), "control"])

    @property
    def home(self) -> Path:
        return self.storage / ".local/ports-home"

    @property
    def saves(self) -> Path:
        return self.storage / "ports/.home"

    def port(self, text: str = "echo \"$HOME\"\n", path: str = "", rc: int = 0) -> str:
        """Runs a port, with HOME as the launch sets it: /storage."""
        script = self.storage / "ports" / "Home.sh"
        script.parent.mkdir(parents=True, exist_ok=True)
        script.write_text(text)
        env = dict(self.env(), HOME=str(self.storage))
        if path:
            env["PATH"] = path + os.pathsep + env.get("PATH", "")
        r = subprocess.run([BASH, str(self.share / "run-port"), str(script)], env=env, capture_output=True, text=True,
                           timeout=30, start_new_session=True)
        self.assertEqual(r.returncode, rc, r.stderr)
        return r.stdout.strip()

    def test_portmaster_has_the_ports_home(self) -> None:
        """CU-PM-HOME-1, -2: PortMaster's user can make no file in /storage, the launch's HOME. It gets the ports' home,
        and what it writes there stays until a port's start moves it (CU-PORTS-FOLDERS-5)."""
        pm = self.share / "PortMaster" / "PortMaster.sh"
        pm.write_text('echo "$HOME"; echo "$THIMSY_PORTS_SAVES"; cat ~/.seen 2>/dev/null; echo log > ~/pm_dialog.txt\n')
        r = self.run_script("start")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), [str(self.home), str(self.saves)])
        self.assertFalse((self.storage / "pm_dialog.txt").exists())
        self.assertFalse((self.home / "pm_dialog.txt").is_symlink())
        self.assertFalse((self.saves / "pm_dialog.txt").exists())
        # A port has the same HOME, and takes the file to the card.
        self.assertEqual(self.port('echo "$HOME"; cat ~/pm_dialog.txt; echo port > ~/.seen\n'), "%s\nlog" % self.home)
        self.assertEqual(os.readlink(str(self.home / "pm_dialog.txt")), str(self.saves / "pm_dialog.txt"))
        # PortMaster reads what the ports saved, and writes through the link.
        r = self.run_script("start")
        self.assertEqual(r.stdout.splitlines()[2:], ["port"], r.stderr)
        self.assertEqual((self.saves / "pm_dialog.txt").read_text(), "log\n")

    def test_what_a_port_saves_goes_to_the_card(self) -> None:
        """CU-PORTS-FOLDERS-5: HOME is on the device, as ports make links in it; its files are on the card."""
        self.assertEqual(self.port('echo "$HOME"; mkdir -p ~/.config/game; echo one > ~/.config/game/s; echo x > ~/.rc\n'),
                         str(self.home))
        self.assertEqual((self.saves / ".config/game/s").read_text(), "one\n")
        self.assertEqual((self.saves / ".rc").read_text(), "x\n")
        self.assertEqual(os.readlink(str(self.home / ".config/game")), str(self.saves / ".config/game"))
        self.assertEqual([p for p in self.saves.rglob("*") if p.is_symlink() or p.name.startswith(".thimsy")], [])
        # The next port reads and writes it on the card.
        self.assertEqual(self.port("cat ~/.config/game/s; echo two > ~/.config/game/s\n"), "one")
        self.assertEqual((self.saves / ".config/game/s").read_text(), "two\n")
        # A file written new and renamed takes the link's place: it goes over, and the one before is kept.
        self.port("echo y > ~/.new; mv ~/.new ~/.rc\n")
        self.assertEqual((self.saves / ".rc").read_text(), "y\n")
        self.assertEqual((self.saves / ".previous/.rc").read_text(), "x\n")
        self.assertTrue((self.home / ".rc").is_symlink())
        # What is kept for the user is not in a port's way.
        self.port(":\n")
        self.assertFalse(os.path.lexists(str(self.home / ".previous")))

    def test_a_ports_own_links_stay(self) -> None:
        """funcs.txt's bind_directories: rm -f, ln -sfv to the port's folder, at each of its starts."""
        text = ("d=\"$PWD/game/conf\"; mkdir -p \"$d\" ~/.config; rm -f ~/.config/game; ln -sfv \"$d\" ~/.config/game >&2\n"
                "echo save >> ~/.config/game/s; cat ~/.config/game/s\n")
        self.assertEqual(self.port(text), "save")
        self.assertEqual(self.port(text), "save\nsave")
        self.assertEqual((self.storage / "ports/game/conf/s").read_text(), "save\nsave\n")
        self.assertFalse((self.saves / ".config/game").exists())

    def test_another_card_has_its_own_files(self) -> None:
        self.port("mkdir ~/.first; echo 1 > ~/.first/s; mkdir -p ~/.local/share/both; echo 1 > ~/.local/share/both/s\n")
        (self.storage / "ports").rename(self.storage / "card1")
        self.port("mkdir -p ~/.local/share/both; echo 2 > ~/.local/share/both/s\n")
        self.assertFalse(os.path.lexists(str(self.home / ".first")))
        self.assertEqual((self.saves / ".local/share/both/s").read_text(), "2\n")
        (self.storage / "ports").rename(self.storage / "card2")
        (self.storage / "card1").rename(self.storage / "ports")
        self.assertEqual(self.port("cat ~/.first/s ~/.local/share/both/s\n"), "1\n1")

    def test_a_port_killed_before_its_files_went_over(self) -> None:
        """The next start takes them, and the newer of two wins; the other one is kept."""
        self.port("mkdir ~/.game; echo card > ~/.game/s\n")
        (self.home / ".game").unlink()
        (self.home / ".game").mkdir()
        (self.home / ".game/s").write_text("left\n")
        os.utime(str(self.saves / ".game/s"), (1000, 1000))
        self.assertEqual(self.port("cat ~/.game/s\n"), "left")
        self.assertEqual((self.saves / ".game/s").read_text(), "left\n")
        self.assertEqual([p.read_text() for p in (self.saves / "older-saves").rglob("s")], ["card\n"])

    def test_a_ports_end_and_its_answer(self) -> None:
        """Its own code, and a close by the stage (TERM to the group) after which its files still go over."""
        self.port("exit 7\n", rc=7)
        import signal
        script = self.storage / "ports" / "Close.sh"
        script.write_text("mkdir ~/.closed; echo s > ~/.closed/s; echo up; exec sleep 20\n")
        proc = subprocess.Popen([BASH, str(self.share / "run-port"), str(script)], stdout=subprocess.PIPE, text=True,
                                env=dict(self.env(), HOME=str(self.storage)), start_new_session=True)
        self.addCleanup(proc.stdout.close)
        self.assertEqual(proc.stdout.readline(), "up\n")
        os.killpg(proc.pid, signal.SIGTERM)
        self.assertEqual(proc.wait(timeout=20), -signal.SIGTERM)
        self.assertEqual((self.saves / ".closed/s").read_text(), "s\n")

    def like_exfat(self) -> str:
        """A folder for PATH with an ln that makes no link on the card."""
        tools = self.root / "exfat"
        tools.mkdir(exist_ok=True)
        (tools / "ln").write_text('#!/bin/bash\nto="${@: -1}"; [ -d "$to" ] || to="$(dirname "$to")"\n'
                                  'case "$(readlink -f "$to")/" in "%s"/*) echo "ln: $to: Operation not permitted" >&2; exit 1 ;; esac\n'
                                  'exec "%s" "$@"\n' % ((self.storage / "ports").resolve(), shutil.which("ln")))
        os.chmod(tools / "ln", 0o755)
        return str(tools)

    BIND = ('. "$PWD/PortMaster/mod_Thimsy.txt"; mkdir -p "$PWD/game/roms"; echo rom > "$PWD/game/roms/r"\n'
            'bind_directories "%s" "$PWD/game/roms" >&2\n')

    def test_a_ports_link_below_a_new_folder(self) -> None:
        """xroar's ~/.xroar/roms: the folder above it is not there, and the program saves beside the link."""
        text = self.BIND % "$HOME/.xroar/roms" + "echo c >> ~/.xroar/conf; cat ~/.xroar/roms/r ~/.xroar/conf\n"
        for start in (1, 2, 3):
            self.assertEqual(self.port(text, path=self.like_exfat()), "rom\n" + "c\n" * (start - 1) + "c", start)
        self.assertEqual((self.saves / ".xroar/conf").read_text(), "c\nc\nc\n")
        self.assertFalse((self.saves / ".xroar/roms").exists())

    def test_a_ports_link_in_a_folder_that_is_on_the_card(self) -> None:
        """~/.local/share/Tribute Games of two ports; and a HOME that is new, with the card's files there."""
        one = 'mkdir -p ~/".local/share/Tribute Games/one"; echo 1 > ~/".local/share/Tribute Games/one/s"; echo f > ~/".local/share/Tribute Games/f"\n'
        two = self.BIND % "$HOME/.local/share/Tribute Games/two" + 'cd ~/".local/share/Tribute Games"; cat two/r one/s f; echo n > new\n'
        path = self.like_exfat()
        self.port(one, path=path)
        shared = self.home / ".local/share/Tribute Games"
        self.assertTrue(shared.is_symlink())
        for start in ("shared", "again", "new home"):
            if start == "new home":
                shutil.rmtree(str(self.home))
            self.assertEqual(self.port(two, path=path), "rom\n1\nf", start)
            self.assertFalse(shared.is_symlink())
            self.assertEqual(os.readlink(str(shared / "one")), str(self.saves / ".local/share/Tribute Games/one"))
        self.assertEqual(sorted(os.listdir(str(self.saves / ".local/share/Tribute Games"))), ["f", "new", "one"])

    def test_a_ports_link_to_a_file(self) -> None:
        text = ('. "$PWD/PortMaster/mod_Thimsy.txt"; mkdir -p "$PWD/game"; echo conf > "$PWD/game/conf"\n'
                'bind_files ~/.deep/er/conf "$PWD/game/conf" >&2; cat ~/.deep/er/conf\n')
        for _ in range(2):
            self.assertEqual(self.port(text, path=self.like_exfat()), "conf")

    def test_what_a_power_cut_left_waits_for_its_own_card(self) -> None:
        tools = self.root / "cards"
        tools.mkdir()
        (tools / "stat").write_text('#!/bin/sh\ncase "$3" in */ports/.home) echo card ;; *) echo device ;; esac\n')
        os.chmod(tools / "stat", 0o755)
        path, ports = str(tools), self.storage / "ports"
        self.port(":\n", path=path)
        (self.home / ".config/g").mkdir()                       # the battery died
        (self.home / ".config/g/save").write_text("a\n")
        ports.rename(self.storage / "a")
        (self.saves / ".config/g").mkdir(parents=True)
        (self.saves / ".config/g/save").write_text("b\n")
        os.utime(str(self.saves / ".config/g/save"), (1000, 1000))
        for _ in range(2):
            self.assertEqual(self.port("cat ~/.config/g/save\n", path=path), "b")
        self.assertFalse((self.saves / "older-saves").exists())
        ports.rename(self.storage / "b")
        (self.storage / "a").rename(ports)
        self.assertEqual(self.port("cat ~/.config/g/save\n", path=path), "a")
        self.assertEqual((self.saves / ".config/g/save").read_text(), "a\n")
        self.assertEqual([p.name for p in self.home.parent.iterdir() if p.name.startswith("ports-home")], ["ports-home"])

    def test_what_a_power_cut_left_without_a_card_goes_to_the_next(self) -> None:
        """As the device's ports do."""
        self.port(":\n")
        (self.home / ".left").write_text("s")
        tools = self.root / "cards"
        tools.mkdir()
        (tools / "stat").write_text('#!/bin/sh\ncase "$3" in */ports/.home) echo card ;; *) echo device ;; esac\n')
        os.chmod(tools / "stat", 0o755)
        self.port(":\n", path=str(tools))
        self.assertEqual((self.saves / ".left").read_text(), "s")

    def test_what_older_systems_kept_in_storage(self) -> None:
        """Taken over once, and left there; the emulators' folders and the browser's are no port's."""
        old = self.storage / ".local/share"
        (old / "love/game").mkdir(parents=True)
        (old / "love/game/save.txt").write_text("save")
        for other in ("joey64", "hakux", "cog", "PortMaster"):
            (old / other).mkdir()
        os.symlink(str(self.root / "card"), str(old / "flycast"))
        self.assertEqual(self.port(), str(self.home))
        self.assertEqual((self.saves / ".local/share/love/game/save.txt").read_text(), "save")
        self.assertEqual((old / "love/game/save.txt").read_text(), "save")
        self.assertEqual(sorted(p.name for p in (self.saves / ".local/share").iterdir()), ["love"])
        # Once: a later start does not bring back what is there, nor write through a sync.
        (self.saves / ".local/share/love/game/save.txt").write_text("newer")
        (old / "later").mkdir()
        before = self.syncs()
        self.port()
        self.assertEqual((self.saves / ".local/share/love/game/save.txt").read_text(), "newer")
        self.assertEqual((old / "love/game/save.txt").read_text(), "save")
        self.assertFalse((self.saves / ".local/share/later").exists())
        self.assertEqual(self.syncs(), before)

    def test_old_files_are_copied_not_linked(self) -> None:
        """CU-PM-HOME-4: in a launch, .local/share is a mount of its own, and no hard link crosses one."""
        old = self.storage / ".local/share"
        (old / "love").mkdir(parents=True)
        (old / "love/s").write_text("save")
        r = self.run_script("start")      # which moves nothing to the card: the copy can be looked at
        self.assertEqual(r.returncode, 0, r.stderr)
        copy = self.home / ".local/share/love/s"
        self.assertEqual(copy.read_text(), "save")
        self.assertFalse(os.path.samefile(str(copy), str(old / "love/s")))

    def test_old_files_without_room_for_all_of_them(self) -> None:
        """CU-PM-HOME-4: nothing of the try stays, the old HOME is used, and it is tried again."""
        old = self.storage / ".local/share"
        for name in ("a", "b"):
            (old / name).mkdir(parents=True)
            (old / name / "s").write_text(name)
        tools = self.root / "nospace"
        tools.mkdir()
        # Room for the first, none for the second.
        (tools / "df").write_text('#!/bin/sh\necho Filesystem\n'
                                  'if [ -e "%s/.local/share/a" ]; then echo "x 1 1 100"; else echo "x 1 1 999999"; fi\n'
                                  % self.home)
        os.chmod(tools / "df", 0o755)
        self.assertEqual(self.port(path=str(tools)), str(self.storage))
        self.assertEqual(os.listdir(str(self.home / ".local/share")), [])
        self.assertFalse((self.home / ".thimsy-copied").exists())
        self.assertEqual((old / "b/s").read_text(), "b")
        self.assertEqual(self.port("cat ~/.local/share/a/s ~/.local/share/b/s\n"), "ab")

    def test_a_card_that_has_them_already(self) -> None:
        """An older system copied them into its image, and ports saved there since."""
        (self.storage / ".local/share/love").mkdir(parents=True)
        (self.storage / ".local/share/love/s").write_text("old")
        self.saves.mkdir(parents=True)
        (self.saves / ".thimsy-copied").write_text("")
        self.port()
        self.assertFalse((self.saves / ".local/share/love").exists())

    def test_a_home_that_cannot_be_made_is_not_used(self) -> None:
        (self.storage / ".local/share/love").mkdir(parents=True)
        (self.storage / ".local/share/love/s").write_text("save")
        self.run_script("start", "--prepare")
        tools = self.root / "full"
        tools.mkdir()
        (tools / "cp").write_text("#!/bin/sh\nexit 1\n")
        os.chmod(tools / "cp", 0o755)
        self.assertEqual(self.port(path=str(tools)), str(self.storage))
        self.assertEqual(self.port("echo \"$HOME\"; cat ~/.local/share/love/s\n"), str(self.home) + "\nsave")

    def prepare_ahead(self, path: str = "") -> subprocess.CompletedProcess:
        env = dict(self.env(), HOME=str(self.storage))
        if path:
            env["PATH"] = path + os.pathsep + env.get("PATH", "")
        return subprocess.run([BASH, str(self.share / "run-port"), "--prepare"], env=env, capture_output=True,
                              text=True, timeout=30)

    def tree(self) -> dict:
        top = self.storage / "ports"
        return {str(p.relative_to(top)): (oct(p.lstat().st_mode), os.readlink(str(p)) if p.is_symlink() else
                                          p.read_bytes() if p.is_file() else None)
                for p in sorted(top.rglob("*")) if p.name != "Home.sh"}

    def test_prepared_ahead_a_port_has_nothing_left_to_do(self) -> None:
        """CU-PM-READY-8: the first port after --prepare copies nothing."""
        old = self.storage / ".local/share"
        (old / "love").mkdir(parents=True)
        (old / "love/save.txt").write_text("save")
        r = self.prepare_ahead()
        self.assertEqual((r.returncode, r.stdout), (0, ""), r.stderr)
        ahead, syncs = self.tree(), self.syncs()
        for name in ("PortMaster/control.txt", "PortMaster/.thimsy-ready", "PortMaster/gptokeyb", "autoinstall",
                     ".home/.local/share/love/save.txt", ".home/.cache"):
            self.assertIn(name, ahead)
        self.assertEqual(self.port(), str(self.home))
        self.assertEqual(self.tree(), ahead)
        self.assertEqual(self.syncs(), syncs)
        self.assertEqual(self.prepare_ahead().returncode, 0)   # again: nothing new either
        self.assertEqual(self.tree(), ahead)
        # Another release: ahead again.
        self.release("2027.01.01-0001", control="echo control 2\n")
        self.assertEqual(self.prepare_ahead().returncode, 0)
        self.assertEqual((self.control / "control.txt").read_text(), "echo control 2\n")

    def test_portmasters_lists_are_there_ahead(self) -> None:
        """Not its settings, which start with the time of its own first start. A failure does not count."""
        (self.share / "seed/config").mkdir(parents=True)
        (self.share / "seed.py").write_text("import sys\nprint('seed', *sys.argv[1:])\nsys.exit(1)\n")
        r = self.prepare_ahead()
        self.assertEqual((r.returncode, r.stdout),
                         (0, "seed lists %s %s\n" % (self.share / "seed/config", self.ports / "PortMaster")), r.stderr)
        script = self.storage / "ports/Game.sh"
        script.write_text("echo ran\n")
        self.assertEqual(self.run_script("run-port", str(script)).stdout, "ran\n")   # a port's own start does not

    def test_what_was_cut_ahead_is_not_ready(self) -> None:
        good = self.sync.read_text()
        self.sync.write_text("#!/bin/sh\nexit 1\n")
        self.assertNotEqual(self.prepare_ahead().returncode, 0)
        self.assertFalse((self.control / ".thimsy-ready").exists())
        self.sync.write_text(good)
        real, fake = shutil.which("tar"), self.root / "cut"
        fake.mkdir()
        # Killed in the middle of the copy, as an eject or a power-off does it.
        (fake / "tar").write_text("#!/bin/sh\n[ \"$1\" = xf ] || exec \"%s\" \"$@\"\n"
                                  "\"%s\" xf - ./.thimsy-pin\nkill -KILL $PPID; exit 1\n" % (real, real))
        os.chmod(fake / "tar", 0o755)
        shutil.rmtree(str(self.storage / "ports"))
        self.assertNotEqual(self.prepare_ahead(path=str(fake)).returncode, 0)
        self.assertTrue((self.control / ".thimsy-copying").exists())
        self.assertFalse((self.control / "control.txt").exists())
        self.assertEqual(self.port(), str(self.home))   # the port copies it itself
        self.assertTrue((self.control / "control.txt").exists())
        self.assertFalse((self.control / ".thimsy-copying").exists())

    def test_run_port_moves_ports_from_another_place(self) -> None:
        """What thimsy-session runs for the image of an older system: exit code, and all that is in it."""
        image = self.root / "image"
        (image / "game").mkdir(parents=True)
        (image / "game/data").write_text("data")
        (image / "Game.sh").write_text("echo\n")
        (self.storage / "ports").mkdir(parents=True)
        r = self.run_script("run-port", "--move", str(image), "image", "1:2")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual((self.storage / "ports/game/data").read_text(), "data")
        self.assertFalse(self.control.exists())

    def test_no_emulators_folder_is_taken_for_a_ports(self) -> None:
        text = (PKG / "portmaster-prepare").read_text(encoding="utf-8")
        names = set(re.search(r"\n\t+(cog [^)]*)\)", text).group(1).split(" | "))
        want = {"cog"}
        for f in sorted((PKG.parents[2] / "mods/emulators").glob("*.json")):
            d = json.loads(f.read_text(encoding="utf-8"))
            home = d.get("config", {}).get("home", "")
            for part in (".config/", ".local/share/"):
                if home.startswith("/storage/" + part):
                    want.add(home[len("/storage/" + part):].split("/")[0])
            if "card_folder" in d.get("storage", {}):
                want.add(d["storage"]["card_folder"])
        self.assertEqual(want - names, set())

    def test_run_port_refuses_anything_but_one_file(self) -> None:
        for args in ((), (str(self.root / "missing.sh"),), ("a.sh", "b.sh"), ("--move", "x"), ("--prepare", "x")):
            r = self.run_script("run-port", *args)
            self.assertEqual(r.returncode, 2, args)
            self.assertIn("usage: run-port", r.stderr)
        self.assertFalse(self.control.exists())


def load(name: str):
    spec = importlib.util.spec_from_file_location("thimsy_" + name.replace("-", "_"), PKG / (name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def ports_list(newest: str, *names: str, **more) -> dict:
    return dict({"thimsy-list": newest, "prefix": "pm", "version": 4, "last_checked": "2099-01-01T00:00:00",
                 "data": {"ports": list(names), "utils": [], "data": {}, "info": {}}}, **more)


class SeedConfig(unittest.TestCase):
    LIST = "020_portmaster.source.json"

    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.seed = Path(self._tmp.name) / "seed"
        self.control = Path(self._tmp.name) / "PortMaster"
        self.config = self.control / "config"
        self.seed.mkdir()
        self.config.mkdir(parents=True)
        self.put(self.seed / "config.json", load("make-seed").CONFIG)
        self.put(self.seed / self.LIST, ports_list("2026-12-19", "a.zip", "b.zip"))
        self.put(self.seed / "runtimes.json", {"r.squashfs": {"name": "R", "remote": {"aarch64": {"md5": "new"}}}})
        self.tool = load("seed")

    @staticmethod
    def put(path: Path, data) -> None:
        path.write_text(json.dumps(data, separators=(",", ":")), encoding="utf-8")

    def get(self, name: str):
        return json.loads((self.config / name).read_text(encoding="utf-8"))

    def run_config(self) -> int:
        return self.tool.config(self.seed, self.control)

    def test_the_first_start_has_everything(self) -> None:
        shutil.rmtree(self.config)
        self.assertEqual(self.run_config(), 0)
        c = self.get("config.json")
        self.assertIs(c["disclaimer"], True)
        self.assertIs(c["first-run"], False)
        self.assertEqual(c["last-info-check"], "2099-01-01T00:00:00")
        self.assertIn("update_checked", c)      # PortMaster's own update offer waits for the next start
        self.assertEqual(self.get(self.LIST)["data"]["ports"], ["a.zip", "b.zip"])
        self.assertIn("r.squashfs", self.get("runtimes.json"))
        self.assertEqual(sorted(p.name for p in self.config.iterdir()),
                         [self.LIST, "config.json", "runtimes.json"])    # no temporary file stays

    def test_the_lists_alone_leave_the_settings_to_the_first_start(self) -> None:
        self.assertEqual(self.tool.main(["lists", str(self.seed), str(self.control)]), 0)
        self.assertEqual(sorted(p.name for p in self.config.iterdir()), [self.LIST, "runtimes.json"])
        before = (self.config / self.LIST).stat().st_mtime_ns
        self.assertEqual(self.tool.main(["config", str(self.seed), str(self.control)]), 0)
        self.assertEqual((self.config / self.LIST).stat().st_mtime_ns, before)
        self.assertIn("update_checked", self.get("config.json"))

    def test_the_users_settings_stay(self) -> None:
        self.put(self.config / "config.json", {"theme": "mine", "language": "de_DE", "first-run": True,
                                               "update_checked": "2026-01-01T00:00:00", "version": 2})
        self.assertEqual(self.run_config(), 0)
        c = self.get("config.json")
        self.assertEqual((c["theme"], c["language"], c["update_checked"]), ("mine", "de_DE", "2026-01-01T00:00:00"))
        self.assertIs(c["disclaimer"], True)
        self.assertIs(c["first-run"], False)

    def test_a_settings_file_that_cannot_be_read_stays_and_the_rest_is_done(self) -> None:
        (self.config / "config.json").write_text("{broken", encoding="utf-8")
        self.assertEqual(self.run_config(), 1)
        self.assertEqual((self.config / "config.json").read_text(encoding="utf-8"), "{broken")
        self.assertEqual(len(self.get(self.LIST)["data"]["ports"]), 2)

    def test_an_empty_list_is_filled(self) -> None:
        # What a first start without a network left there.
        for data in ({}, {"ports": [], "utils": [], "data": {}, "info": {}}):
            with self.subTest(data=data):
                self.put(self.config / self.LIST, ports_list("", last_checked="2026-12-28T10:00:00", data=data))
                self.run_config()
                self.assertEqual(self.get(self.LIST)["data"]["ports"], ["a.zip", "b.zip"])

    def test_a_cut_list_is_replaced(self) -> None:
        (self.config / self.LIST).write_text('{"data": {"po', encoding="utf-8")
        self.assertEqual(self.run_config(), 0)
        self.assertEqual(len(self.get(self.LIST)["data"]["ports"]), 2)

    def test_a_newer_list_the_user_loaded_stays(self) -> None:
        mine = ports_list("", "a.zip", "b.zip", "c.zip", last_checked="2027-01-05T10:00:00")
        del mine["thimsy-list"]
        self.put(self.config / self.LIST, mine)
        self.run_config()
        now = self.get(self.LIST)
        self.assertEqual(now["data"]["ports"], ["a.zip", "b.zip", "c.zip"])
        self.assertEqual(now["last_checked"], "2099-01-01T00:00:00")     # nothing to wait for
        self.assertEqual(now["thimsy-list"], "2027-01-05")
        # Not read again at the next start: only its first bytes are.
        self.tool.read_json, real = lambda p: self.fail(p) if p.name == self.LIST else real(p), self.tool.read_json
        self.assertEqual(self.run_config(), 0)

    def test_a_list_loaded_again_by_portmaster_is_dated_again(self) -> None:
        # PortMaster writes its list with the key it found there, in its own form.
        mine = ports_list("2027-01-05", "a.zip", "b.zip", "c.zip", last_checked="2027-03-01T10:00:00")
        (self.config / self.LIST).write_text(json.dumps(mine, indent=4), encoding="utf-8")
        self.assertEqual(self.run_config(), 0)
        now = self.get(self.LIST)
        self.assertEqual((now["thimsy-list"], now["last_checked"]), ("2027-03-01", "2099-01-01T00:00:00"))
        self.assertEqual(len(now["data"]["ports"]), 3)

    def test_a_later_image_brings_its_newer_list(self) -> None:
        self.put(self.config / self.LIST, ports_list("2026-06-01", "a.zip"))
        self.put(self.config / "runtimes.json", {
            "r.squashfs": {"name": "R", "remote": {"aarch64": {"md5": "old"}}, "local": {"status": "Verified"}},
            "mine.squashfs": {"name": "M", "remote": {}}})
        self.run_config()
        self.assertEqual(self.get(self.LIST)["data"]["ports"], ["a.zip", "b.zip"])
        r = self.get("runtimes.json")
        self.assertEqual(r["r.squashfs"]["remote"]["aarch64"]["md5"], "new")
        self.assertEqual(r["r.squashfs"]["local"], {"status": "Verified"})
        self.assertIn("mine.squashfs", r)

    def test_a_list_in_a_form_of_a_newer_portmaster_does_not_stop_the_rest(self) -> None:
        self.put(self.config / self.LIST, {"version": 9, "data": ["a.zip"]})
        self.assertEqual(self.run_config(), 1)
        self.assertEqual(self.get(self.LIST), {"version": 9, "data": ["a.zip"]})
        self.assertIn("r.squashfs", self.get("runtimes.json"))

    def test_the_users_own_source_is_not_touched(self) -> None:
        self.put(self.config / "050_mine.source.json", {"mine": 1})
        self.run_config()
        self.assertEqual(self.get("050_mine.source.json"), {"mine": 1})

    def test_the_second_start_writes_nothing(self) -> None:
        self.run_config()
        before = {p.name: p.stat().st_mtime_ns for p in self.config.iterdir()}
        self.assertEqual(self.run_config(), 0)
        self.assertEqual({p.name: p.stat().st_mtime_ns for p in self.config.iterdir()}, before)


@unittest.skipUnless(hasattr(os, "geteuid"), "needs POSIX")
class SeedGame(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        root = Path(self._tmp.name)
        self.seed, self.ports, self.esde = root / "seed", root / "ports", root / "ES-DE"
        (self.seed / "game").mkdir(parents=True)
        self.ports.mkdir()
        (self.esde / "downloaded_media").mkdir(parents=True)
        (self.seed / "Game.sh").write_text("#!/bin/bash\n")
        os.chmod(self.seed / "Game.sh", 0o755)
        (self.seed / "game" / "cover.png").write_text("png")
        (self.seed / "game" / "gameinfo.xml").write_text(
            "<gameList><game><path>./Game.sh</path><name>The Game</name><desc>Text</desc></game></gameList>")

    def run_game(self, code: str = "", esde: str = "") -> subprocess.CompletedProcess:
        # As another user than root, seed.py keeps the user it has.
        text = "import importlib.util, os, shutil, sys; from pathlib import Path\n" \
               "s = importlib.util.spec_from_file_location('seed', sys.argv[1]); m = importlib.util.module_from_spec(s)\n" \
               "s.loader.exec_module(m); os.geteuid = lambda: 1000\n" + code + \
               "\nsys.exit(m.main(['game', *sys.argv[2:]]))\n"
        return subprocess.run([sys.executable, "-I", "-c", text, str(PKG / "seed.py"), str(self.seed),
                               str(self.ports), esde or str(self.esde)], capture_output=True, text=True, timeout=60)

    def names(self) -> list:
        return sorted(p.name for p in self.ports.iterdir())

    def test_the_game_is_installed_with_its_title_and_cover(self) -> None:
        r = self.run_game()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(self.names(), [".thimsy-game", "Game.sh", "game", "gamelist.xml"])
        self.assertTrue(os.access(self.ports / "Game.sh", os.X_OK))
        self.assertIn("<name>The Game</name>", (self.ports / "gamelist.xml").read_text(encoding="utf-8"))
        self.assertEqual((self.esde / "downloaded_media/ports/covers/Game.png").read_text(), "png")

    def test_a_removed_game_stays_away(self) -> None:
        self.assertEqual(self.run_game().returncode, 0)
        shutil.rmtree(self.ports / "game")
        (self.ports / "Game.sh").unlink()
        self.assertEqual(self.run_game().returncode, 0)
        self.assertNotIn("Game.sh", self.names())
        self.assertNotIn("game", self.names())

    def test_the_users_own_copy_stays(self) -> None:
        for name in ("Game.sh", "game"):
            with self.subTest(name=name):
                shutil.rmtree(self.ports)
                self.ports.mkdir()
                (self.ports / name).write_text("mine")
                self.assertEqual(self.run_game().returncode, 0)
                self.assertEqual((self.ports / name).read_text(), "mine")
                self.assertEqual(self.names(), sorted([".thimsy-game", name]))

    def test_a_cut_copy_is_made_again(self) -> None:
        (self.ports / ".thimsy-game.part" / "game").mkdir(parents=True)
        (self.ports / ".thimsy-game.part" / "game" / "half").write_text("x")
        self.assertEqual(self.run_game().returncode, 0)
        self.assertEqual(sorted(p.name for p in (self.ports / "game").iterdir()), ["cover.png", "gameinfo.xml"])
        self.assertNotIn(".thimsy-game.part", self.names())

    def test_a_cut_between_the_renames_is_finished(self) -> None:
        part = self.ports / ".thimsy-game.part"
        shutil.copytree(self.seed, part)
        (part / ".whole").touch()
        os.rename(part / "game", self.ports / "game")
        self.assertEqual(self.run_game().returncode, 0)
        self.assertEqual(self.names(), [".thimsy-game", "Game.sh", "game", "gamelist.xml"])

    def test_too_little_room_waits_for_a_later_boot(self) -> None:
        r = self.run_game("os.statvfs = lambda p: type('S', (), {'f_bavail': 64 << 10, 'f_frsize': 1024})()")
        self.assertEqual(r.returncode, 3)
        self.assertEqual(self.names(), [])
        self.assertEqual(self.run_game().returncode, 0)
        self.assertIn("Game.sh", self.names())

    def test_a_card_that_fills_up_leaves_nothing_behind(self) -> None:
        r = self.run_game("def full(a, b):\n Path(b).mkdir(); raise OSError(28, 'No space left')\n"
                          "shutil.copytree = full")
        self.assertNotEqual(r.returncode, 0)
        self.assertEqual(self.names(), [])

    def test_a_folder_that_moved_during_the_copy_is_not_marked(self) -> None:
        # PortMaster opened meanwhile: thimsy-session moved the folder into the card's image.
        r = self.run_game("m.os.sync = lambda: (os.rename(sys.argv[3], sys.argv[3] + '-moved'), os.mkdir(sys.argv[3]),"
                          " os.mkdir(sys.argv[3] + '/.thimsy-game.part'))")
        self.assertEqual(r.returncode, 3, r.stderr)
        self.assertNotIn(".thimsy-game", self.names())

    def test_no_pictures_folder_is_no_fault(self) -> None:
        for esde in ("/nonexistent/ES-DE", str(self.seed)):
            with self.subTest(esde=esde):
                shutil.rmtree(self.ports)
                self.ports.mkdir()
                self.assertEqual(self.run_game(esde=esde).returncode, 0)
                self.assertFalse((Path(esde) / "downloaded_media").exists())

    def test_the_users_cover_stays(self) -> None:
        covers = self.esde / "downloaded_media/ports/covers"
        covers.mkdir(parents=True)
        (covers / "Game.jpg").write_text("mine")
        self.assertEqual(self.run_game().returncode, 0)
        self.assertEqual([p.name for p in covers.iterdir()], ["Game.jpg"])


class SeedPackage(unittest.TestCase):
    def test_every_download_and_licence_has_its_hash(self) -> None:
        mk = (PKG / "thimsy-portmaster.mk").read_text(encoding="utf-8")
        hashes = {line.split()[2] for line in (PKG / "thimsy-portmaster.hash").read_text(encoding="utf-8").splitlines()
                  if line and not line.startswith("#")}
        for var in ("PORTS", "MULTIVERSE", "GAME"):
            name = re.search(r"^THIMSY_PORTMASTER_%s = (\S+)$" % var, mk, re.M).group(1)
            self.assertIn(name, hashes)
            self.assertIn("/$(THIMSY_PORTMASTER_%s)" % var, mk)
        for name in re.findall(r"^\t((?:licenses|mrrescue/licenses)/\S+)", mk, re.M):
            self.assertIn(name, hashes)

    def test_portmasters_own_licences_are_the_published_ones(self) -> None:
        text = (PKG / "thimsy-portmaster.hash").read_text(encoding="utf-8")
        for name in ("LICENSE-PortMaster-GUI.txt", "LICENSE-PortMaster-New.txt"):
            data = (PKG / "licenses" / name).read_bytes().replace(b"\r\n", b"\n")
            self.assertIn("%s  licenses/%s" % (hashlib.sha256(data).hexdigest(), name), text)

    def test_the_disclaimer_stays_readable(self) -> None:
        text = (PKG / "licenses" / "DISCLAIMER.txt").read_text(encoding="utf-8")
        gui = json.loads((HERE.parents[1] / "mods/emulators/portmaster-gui.json").read_text(encoding="utf-8"))
        notes = json.dumps(gui)
        for part in ("PortMaster does not endorse or support any form of piracy.",
                     "game files for ports that are not ready-to-run must be obtained legally"):
            self.assertIn(part, text)
            self.assertIn(part, notes)

    def test_no_button_of_the_game_comes_twice(self) -> None:
        # The game reads the pad itself; gptokeyb has a default for each name a file leaves out.
        keys = {}
        for line in (PKG / "mrrescue.gptk").read_text(encoding="utf-8").splitlines():
            if not line.startswith("#"):
                name, value = line.split(" = ")
                keys[name] = value
        self.assertEqual({k: v for k, v in keys.items() if v != '\\"'}, {"back": "esc"})
        sticks = ["%s_analog_%s" % (s, d) for s in ("left", "right") for d in ("up", "down", "left", "right")]
        self.assertEqual(sorted(keys), sorted(["back", "start", "guide", "a", "b", "x", "y", "l1", "l2", "l3", "r1",
                                               "r2", "r3", "up", "down", "left", "right"] + sticks))

    def game_zip(self, root: Path, leave_out: str = "", extra: str = "") -> Path:
        tool = load("make-seed")
        path = root / "mrrescue.zip"
        port = json.dumps({"version": 4, "name": "mrrescue.zip", "items": [tool.GAME_SCRIPT, "mrrescue"],
                           "items_opt": None, "attr": {"title": "Mr. Rescue", "rtr": True}})
        with zipfile.ZipFile(path, "w") as z:
            for name in [tool.GAME_SCRIPT] + ["mrrescue/" + n for n in tool.GAME_NEEDS]:
                if name != leave_out:
                    z.writestr(name, port if name.endswith("port.json") else "x")
            if extra:
                z.writestr(extra, "x")
        return path

    def test_the_game_is_laid_out_as_portmaster_installs_it(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            z = self.game_zip(Path(tmp))
            load("make-seed").make_game(z, PKG / "mrrescue.gptk", Path(tmp) / "out")
            port = json.loads((Path(tmp) / "out/mrrescue/port.json").read_text(encoding="utf-8"))
            self.assertEqual(port["status"], {"source": "PortMaster", "status": "Installed",
                                              "md5": hashlib.md5(z.read_bytes()).hexdigest()})
            self.assertEqual((Path(tmp) / "out/mrrescue/mrrescue.gptk").read_bytes(),
                             (PKG / "mrrescue.gptk").read_bytes())

    def test_a_game_archive_laid_out_otherwise_stops_the_build(self) -> None:
        for more in ({"leave_out": "mrrescue/mrrescue.love"}, {"extra": "other/file"}, {"extra": "mrrescue/../x"}):
            with self.subTest(more=more), tempfile.TemporaryDirectory() as tmp:
                z = self.game_zip(Path(tmp), **more)
                with self.assertRaises(SystemExit):
                    load("make-seed").make_game(z, PKG / "mrrescue.gptk", Path(tmp) / "out")


@unittest.skipUnless(os.name == "posix" and shutil.which("xzcat"), "needs links and xzcat")
class UnpackCode(unittest.TestCase):
    """unpack-code.py: the Python code goes to the read-only system, compiled (CU-W40-D10-9)."""

    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name).resolve()
        self.tool = load("unpack-code")
        self.pm = self.root / "PortMaster"
        self.code = self.root / "code"
        self.make()

    def make(self, extra: str = "", fonts: tuple = ("NotoSansJP-Regular.ttf", "NotoSansTC-Regular.ttf")) -> None:
        shutil.rmtree(self.pm, ignore_errors=True)
        shutil.rmtree(self.code, ignore_errors=True)
        (self.pm / "resources").mkdir(parents=True)
        (self.pm / "resources" / "do_init").touch()
        (self.pm / "resources" / "error.ini").touch()
        for name, lines in self.tool.KNOWN.items():
            (self.pm / name).write_text("".join(lines))
        packed = io.BytesIO()
        with tarfile.open(fileobj=packed, mode="w:xz") as tar:
            for font in fonts:
                info = tarfile.TarInfo(font)
                info.size, info.mode = 4, 0o600
                tar.addfile(info, io.BytesIO(b"font"))
        with zipfile.ZipFile(self.pm / "pylibs.zip", "w") as z:
            z.writestr("pylibs/pug.py", "import mod.part\nX = 1\n")
            z.writestr("exlibs/mod/__init__.py", "")
            z.writestr("exlibs/mod/part.py", "Y = 2\n")
            z.writestr("pylibs/resources/DejaVuSans.ttf", "font")
            z.writestr(self.tool.FONTS, packed.getvalue())
            for tests in self.tool.LEAVE_OUT:
                z.writestr(tests + "/a_test.py", "")
            if extra:
                z.writestr(extra, "def (")

    def unpack(self) -> None:
        self.tool.main(self.pm, self.code, str(self.code))

    def test_the_release_gets_two_programs_and_nothing_to_unpack(self) -> None:
        self.unpack()
        self.assertEqual(sorted(os.listdir(self.pm)), ["harbourmaster", "pugwash", "resources"])
        self.assertEqual(sorted(os.listdir(self.pm / "resources")), ["error.ini"])      # no do_init: nothing to copy
        self.assertEqual([p for p in self.pm.rglob("*") if p.is_symlink()], [])         # the card holds none
        fonts = ["DejaVuSans.ttf", "NotoSansJP-Regular.ttf", "NotoSansTC-Regular.ttf"]
        self.assertEqual(sorted(os.listdir(self.code / "pylibs/resources")), fonts)
        self.assertEqual(sorted(os.listdir(self.code / "resources")), sorted([*fonts, "error.ini"]))
        self.assertEqual((self.code / "resources" / fonts[2]).read_text(), "font")
        self.assertFalse(any((self.code / t).exists() for t in self.tool.LEAVE_OUT))
        self.assertEqual({p.stat().st_mode & 0o777 for p in self.code.rglob("*") if p.is_file()}, {0o644})

    def test_the_programs_start_the_ones_in_the_system(self) -> None:
        """./pugwash, as PortMaster.sh does it, and python3 harbourmaster; with their arguments and their answer."""
        for name in self.tool.KNOWN:
            lines = "".join(self.tool.KNOWN[name])      # what unpack-code.py looks for
            (self.pm / name).write_text("import sys\n'''\n%s'''\nprint(__file__, sys.argv[1:])\nsys.exit(3)\n"
                                        % lines.replace("'''", ""))
        self.unpack()
        for name in self.tool.KNOWN:
            for how in ([str(self.pm / name)], [sys.executable, str(self.pm / name)]):
                r = subprocess.run([*how, "a b", "--c"], capture_output=True, text=True, timeout=30)
                self.assertEqual((r.returncode, r.stdout), (3, "%s ['a b', '--c']\n" % (self.code / name)), r.stderr)

    def test_python_uses_the_compiled_code_whatever_the_times(self) -> None:
        self.unpack()
        compiled = sorted(self.code.rglob("*.pyc"))
        self.assertEqual(len(compiled), 3)
        for p in compiled:
            self.assertEqual(p.read_bytes()[4:8], b"\1\0\0\0", p)      # by hash, never compared (PEP 552)
        before = {p: p.read_bytes() for p in compiled}
        for p in self.code.rglob("*.py"):
            os.utime(p, (0, 0))
        script = ("import sys; sys.path[:0] = [%r, %r]; import pug, mod.part; print(pug.__cached__, pug.X.__add__(1))"
                  % (str(self.code / "exlibs"), str(self.code / "pylibs")))
        r = subprocess.run([sys.executable, "-v", "-c", script], capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        for name in ("pug", "mod/__pycache__/part"):
            self.assertRegex(r.stderr, r"code object from '?\S*%s\S*\.pyc" % name)
        self.assertNotIn("wrote '%s" % self.root, r.stderr)
        self.assertEqual({p: p.read_bytes() for p in self.code.rglob("*.pyc")}, before)

    def test_a_release_laid_out_otherwise_stops_the_build(self) -> None:
        for more in ({"extra": "newlibs/a.py"}, {"extra": "pylibs/../a.py"}, {"extra": "pylibs/broken.py"},
                     {"fonts": ("NotoSansJP-Regular.ttf",)}, {"fonts": ("sub/NotoSansTC-Regular.ttf",)}):
            with self.subTest(more):
                self.make(**more)
                with contextlib.redirect_stdout(io.StringIO()), self.assertRaises(SystemExit):
                    self.unpack()
        self.make()
        (self.pm / "pugwash").write_text("something else\n")
        with self.assertRaises(SystemExit):
            self.unpack()

    def test_the_package_unpacks_the_changed_code_for_the_right_place(self) -> None:
        mk = (PKG / "thimsy-portmaster.mk").read_text(encoding="utf-8")
        install = mk[mk.index("define THIMSY_PORTMASTER_INSTALL_TARGET_CMDS"):]
        self.assertLess(install.index("/read-timeout.py"), install.index("/unpack-code.py"))
        self.assertIn("\t\t/usr/share/thimsy/portmaster/code \"$(XZCAT)\"\n", install)
        # What an earlier build installed goes: unpacking over it would keep old files.
        self.assertRegex(install, r"rm -rf [^\n]*/thimsy/portmaster/code\n")


RELEASE_ZIP = os.environ.get("THIMSY_PORTMASTER_ZIP", "")


@unittest.skipUnless(RELEASE_ZIP and os.name == "posix", "THIMSY_PORTMASTER_ZIP (the pinned release's PortMaster.zip) is not set")
class SeedWithTheRelease(unittest.TestCase):
    """make-seed.py and seed.py with the pinned release's own code."""
    CHECK = """
import json, os, sys, types
work, control = sys.argv[1:3]
calls = []
offline = types.ModuleType("requests")
offline.exceptions = types.SimpleNamespace(RequestException=OSError, ConnectionError=OSError)
def get(url, *a, **k):
    calls.append(url); raise OSError("no network")
offline.get = get
sys.modules["requests"] = offline
sys.path[:0] = [work + "/code/exlibs", work + "/code/pylibs"]
from loguru import logger
logger.remove()
import harbourmaster
from pathlib import Path
tools = Path(control).parent
hm = harbourmaster.HarbourMaster({"quiet": True}, tools_dir=tools, ports_dir=tools, scripts_dir=tools,
                                 temp_dir=Path(work) / "tmp")
before = list(calls)
hm.load_info(force_load=True)       # Options > Update Ports
print(json.dumps({"calls": before, "asked": calls, "lists": {k: len(s.ports) for k, s in hm.sources.items()},
                  "runtimes": len(hm.runtimes_info),
                  "status": {k: v.get("status") for k, v in hm.installed_ports.items()}}))
"""

    def test_the_first_start_asks_the_network_for_nothing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            with zipfile.ZipFile(RELEASE_ZIP) as z:
                (root / "pylibs.zip").write_bytes(z.read("PortMaster/pylibs.zip"))
            subprocess.run([sys.executable, str(PKG / "read-timeout.py"), str(root / "pylibs.zip")], check=True)
            game = SeedPackage.game_zip(self, root)

            def remote(name: str) -> dict:
                return {"date_added": "2026-01-01", "date_updated": "2026-12-19", "md5": "0" * 32, "size": 1,
                        "release_id": "1", "url": "https://example.org/" + name}
            ports = {n: {"version": 4, "name": n, "items": [n[:-4] + ".sh", n[:-4]], "items_opt": None,
                         "attr": {"title": n, "porter": ["p"], "desc": "d", "genres": ["other"], "rtr": True,
                                  "runtime": [], "reqs": [], "arch": ["aarch64"]}, "source": remote(n)}
                     for n in ("mrrescue.zip", "other.zip")}
            utils = {"r.squashfs": dict(remote("r.squashfs"), name="R", runtime_name="r.squashfs",
                                        runtime_arch="aarch64")}
            (root / "pm.json").write_text(json.dumps({"ports": ports, "utils": utils}))
            (root / "mv.json").write_text(json.dumps({"ports": {"other.zip": ports["other.zip"]}, "utils": {}}))
            subprocess.run([sys.executable, "-B", "-I", str(PKG / "make-seed.py"), str(root / "pylibs.zip"),
                            str(root / "pm.json"), str(root / "mv.json"), str(game), str(PKG / "mrrescue.gptk"),
                            str(root / "seed")], check=True, timeout=120, capture_output=True)
            control = root / "ports" / "PortMaster"
            control.mkdir(parents=True)
            shutil.copytree(root / "seed" / "ports", root / "ports", dirs_exist_ok=True)
            subprocess.run([sys.executable, "-I", str(PKG / "seed.py"), "config", str(root / "seed" / "config"),
                            str(control)], check=True, timeout=60)
            work = root / "work"
            (work / "tmp").mkdir(parents=True)
            with zipfile.ZipFile(root / "pylibs.zip") as z:
                z.extractall(work / "code")
            env = dict(os.environ, HOME=str(work), XDG_DATA_HOME=str(work), HM_TOOLS_DIR=str(root / "ports"),
                       HM_PORTS_DIR=str(root / "ports"), HM_SCRIPTS_DIR=str(root / "ports"))
            r = subprocess.run([sys.executable, "-B", "-W", "ignore", "-I", "-c", self.CHECK, str(work), str(control)],
                               env=env, cwd=str(work / "tmp"), capture_output=True, text=True, timeout=120)
            self.assertEqual(r.returncode, 0, r.stderr)
            got = json.loads(r.stdout.splitlines()[-1])
            self.assertEqual(got["calls"], [])
            self.assertEqual(len(got["asked"]), 1)      # PortMaster-Info, for Featured Ports
            self.assertEqual(got["lists"], {"pm": 2, "pmmv": 1})
            self.assertEqual(got["runtimes"], 1)
            self.assertEqual(got["status"]["mrrescue.zip"]["status"], "Installed")


@unittest.skipUnless(RELEASE_ZIP and os.name == "posix", "THIMSY_PORTMASTER_ZIP (the pinned release's PortMaster.zip) is not set")
class CodeOfTheRelease(unittest.TestCase):
    """unpack-code.py and read-timeout.py with the pinned release: its own start, and its own update."""
    UPDATE = """
import sys, types
from pathlib import Path
control, new, code = map(Path, sys.argv[1:4])
code = control if (control / "pylibs").is_dir() else code
offline = types.ModuleType("requests")
offline.exceptions = types.SimpleNamespace(RequestException=OSError, ConnectionError=OSError)
sys.modules["requests"] = offline
sys.path[:0] = [str(code / "exlibs"), str(code / "pylibs")]
import harbourmaster
hm = harbourmaster.HarbourMaster({"quiet": True, "offline": True}, tools_dir=control.parent, ports_dir=control.parent,
                                 scripts_dir=control.parent, temp_dir=control.parent)
hm.sources = {}
sys.exit(hm._install_portmaster(new))
"""

    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name).resolve()
        with zipfile.ZipFile(RELEASE_ZIP) as z:
            z.extractall(self.root / "image")
        self.image = self.root / "image" / "PortMaster"
        self.code = self.root / "image" / "code"
        subprocess.run([sys.executable, str(PKG / "read-timeout.py"), str(self.image / "pylibs.zip")], check=True)
        subprocess.run([sys.executable, "-B", "-I", str(PKG / "unpack-code.py"), str(self.image), str(self.code),
                        str(self.code)], check=True, timeout=120)
        self.control = self.root / "ports" / "PortMaster"
        shutil.copytree(self.image, self.control, symlinks=True)

    def head(self) -> subprocess.CompletedProcess:
        """pugwash up to where it has its modules' folders."""
        folder = self.control if (self.control / "pylibs.zip").exists() else self.code
        text = (folder / "pugwash").read_text(encoding="utf-8")
        head = folder / "head"
        head.write_text(text[:text.index("## Now load the stuff we include")])
        self.addCleanup(lambda: head.unlink(missing_ok=True))
        return subprocess.run([sys.executable, "-B", str(head)], capture_output=True, text=True, timeout=60)

    def files(self) -> dict:
        return {p: p.stat().st_mtime_ns for p in self.code.rglob("*") if p.is_file()}

    def test_the_first_start_unpacks_nothing(self) -> None:
        r = self.head()
        self.assertEqual((r.returncode, r.stdout), (0, ""), r.stderr)
        self.assertFalse((self.control / "pylibs").exists())
        self.assertFalse((self.control / "pylibs.zip").exists())
        self.assertEqual([p for p in self.control.rglob("*") if p.is_symlink()], [])
        for name in ("pugwash", "harbourmaster"):
            self.assertIn(str(self.code / name), (self.control / name).read_text())

    def test_a_start_compiles_nothing(self) -> None:
        """What pugwash imports before it draws, less sdl2, which needs SDL itself: all from the image's .pyc files."""
        for path in [self.code, *self.code.rglob("*")]:
            path.chmod(0o555 if path.is_dir() else 0o444)
        self.addCleanup(lambda: [p.chmod(0o755) for p in [self.code, *self.code.rglob("*")] if p.is_dir()])
        r = subprocess.run([sys.executable, "-W", "ignore", "-v", "-c",
                            "import sys; sys.path[:0] = sys.argv[1:]; import utility, harbourmaster, png, requests, loguru",
                            str(self.code / "pylibs"), str(self.code / "exlibs")],
                           env=dict(os.environ, HOME=str(self.root)), cwd=str(self.root), capture_output=True, text=True,
                           timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr[-2000:])
        ours = [n for n in r.stderr.splitlines() if n.startswith(("# code object from", "# wrote")) and
                ("/pylibs/" in n or "/exlibs/" in n)]
        self.assertGreater(len(ours), 50)
        self.assertEqual([n for n in ours if not re.match(r"# code object from '?\S+\.pyc'?$", n)], [])

    def test_portmasters_own_update_replaces_the_code_and_the_tools(self) -> None:
        """Twice, through start: the second time with the code the first one brought, which has none of Thimsy's lines."""
        share, tools = self.root / "image", self.root / "tools"
        for s in SCRIPTS:
            shutil.copy(PKG / s, share / s)
        (self.image / ".thimsy-pin").write_text("a pin\n")
        tools.mkdir()
        for t in ("gptokeyb", "gptokeyb2", "libinterpose.so"):
            (tools / t).write_text("the image's")
            os.chmod(tools / t, 0o444)
        shutil.rmtree(self.control)
        before = self.files()
        (self.root / "update.py").write_text(self.UPDATE)
        env = dict(os.environ, HOME=str(self.root), THIMSY_PORTMASTER_SHARE=str(share),
                   THIMSY_PORTMASTER_TOOLS=str(tools), THIMSY_PORTS_DIR=str(self.root / "ports"),
                   THIMSY_SYNC="true")

        def start(*args: str) -> subprocess.CompletedProcess:
            return subprocess.run([BASH, str(share / "start"), *args], env=env, capture_output=True, text=True, timeout=120)
        for turn in ("first", "second"):
            with self.subTest(turn):
                self.assertEqual(start("--prepare").returncode, 0)
                (self.control / "PortMaster.sh").write_text(
                    "exec \"%s\" -W ignore \"%s\" \"$PWD\" \"%s\" \"%s\"\n" % (sys.executable, self.root / "update.py", RELEASE_ZIP, self.code))
                r = start()
                self.assertEqual(r.returncode, 0, r.stderr[-2000:])
                self.assertFalse((self.control / "gptokeyb").is_symlink())
                self.assertIn("exec > >(tee", (self.control / "PortMaster.sh").read_text())     # the release's
                self.updated(before)
        for t in tools.iterdir():
            self.assertEqual(t.read_text(), "the image's")      # not written through the links

    def updated(self, before: dict) -> None:
        self.assertTrue((self.control / "pylibs.zip").is_file())
        r = self.head()                                         # .pugwash-reboot: it starts again at once
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("extracting new pylibs", r.stdout)
        self.assertFalse((self.control / "pylibs.zip").exists())
        self.assertFalse(any(p.is_symlink() for f in ("pylibs", "exlibs") for p in (self.control / f).rglob("*")))
        self.assertTrue((self.control / "pylibs/resources/NotoSansTC-Regular.ttf").is_file())
        self.assertEqual(self.files(), before)                  # the image's is as it was


class PortsFolder(unittest.TestCase):
    """What thimsy-session needs to move the ports out of an older system's image (its core/PortsFolder.h)."""

    def test_the_package_brings_the_programs(self) -> None:
        config = (PKG / "Config.in").read_text(encoding="utf-8")
        self.assertIn("select BR2_PACKAGE_E2FSPROGS\n", config)              # e2fsck
        self.assertNotIn("RESIZE2FS", config)

    def test_every_kernel_has_the_loop_device_and_ext4(self) -> None:
        board = HERE.parent / "board"
        for name in ("rk3566", "qemu-aarch64-virt"):
            text = "\n".join(p.read_text(encoding="utf-8") for p in sorted((board / name / "linux.d").glob("*.fragment")))
            self.assertIn("\nCONFIG_BLK_DEV_LOOP=y\n", text, name)
        self.assertIn("\nCONFIG_EXT4_FS=y\n", text)

    def test_the_session_and_nano_name_the_same_things(self) -> None:
        root = HERE.parent.parent
        module = (HERE.parent / "src" / "thimsy-session" / "src" / "modules" / "PortsFolder.h").read_text(encoding="utf-8")
        prompt = (root / "nano" / "NanoPrompt.h").read_text(encoding="utf-8")
        for arg in ("ports_room", "ports_damaged"):
            self.assertIn('"%s"' % arg, module)
            self.assertIn('b.arg == "%s"' % arg, prompt)
        d61 = (HERE.parent / "board/common/rootfs-overlay/etc/init.d/deferred/D61ports").read_text(encoding="utf-8")
        views = (HERE.parent / "src/thimsy-session/src/core/LaunchViews.h").read_text(encoding="utf-8")
        self.assertIn('kPortMasterDefinition = "portmaster-gui"', views)
        self.assertIn("run/thimsy/props/sys.thimsy.ports.drive", d61)
        # The program the session prepares ahead with, and D61ports' questions.
        self.assertIn('kRunPort = "/usr/share/thimsy/portmaster/run-port"', module)
        for name in ("sys.thimsy.ports.prepare", "sys.thimsy.ports.prepared"):
            self.assertIn('"%s"' % name, module)
            self.assertIn(name, d61)
        # The setup wizard: whether it is up, the end of D61ports' work, and its line on the page (CU-PM-READY-14).
        self.assertIn('kKeySetup = "sys.gammaos.nano.setup_active"', module)
        lib = (HERE.parent / "board/common/rootfs-overlay/usr/share/thimsy/init/lib.sh").read_text(encoding="utf-8")
        self.assertIn("props/sys.gammaos.nano.setup_active", lib)
        self.assertIn("if thimsy_in_setup; then", d61)
        marks = (root / "libthimsy/include/thimsy/boot_marks.h").read_text(encoding="utf-8")
        self.assertIn('kPortsDone = "ports-done"', marks)
        self.assertEqual(d61.count("thimsy_mark ports-done"), 2)
        wizard = (root / "nano" / "NanoMenuSetupWizard.cpp").read_text(encoding="utf-8")
        self.assertIn('setup_step "Preparing PortMaster."', d61)
        self.assertIn('trDyn("Preparing PortMaster.")', wizard)
        for what in ("move", "files"):
            self.assertIn('= "%s"' % what, module)
            self.assertIn("ask " + what, d61)
        self.assertTrue((root / "mods" / "emulators" / "portmaster-gui.json").is_file())


class GamelistMerge(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.ports = Path(self._tmp.name) / "ports"
        (self.ports / "celeste").mkdir(parents=True)
        (self.ports / "Celeste.sh").write_text("#!/bin/bash\n")
        (self.ports / "celeste" / "gameinfo.xml").write_text(
            "<gameList><game><path>./Celeste.sh</path><name>Celeste</name>"
            "<image>./celeste/cover.png</image><desc>Climb.</desc>"
            "<players>1</players></game></gameList>")
        (self.ports / "Bare.sh").write_text("#!/bin/bash\n")

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def merge(self):
        import subprocess as sp
        return sp.run([sys.executable, str(PKG / "gamelist-merge.py"), str(self.ports)],
                      capture_output=True, text=True, timeout=30)

    def games(self):
        import xml.etree.ElementTree as ET
        root = ET.parse(self.ports / "gamelist.xml").getroot()
        return {g.findtext("path"): g for g in root.findall("game")}

    def test_merges_gameinfo_and_bare_ports(self) -> None:
        self.assertEqual(self.merge().returncode, 0)
        games = self.games()
        self.assertEqual(games["./Celeste.sh"].findtext("name"), "Celeste")
        self.assertEqual(games["./Celeste.sh"].findtext("image"), "./celeste/cover.png")
        self.assertEqual(games["./Bare.sh"].findtext("name"), "Bare")

    def test_user_edits_and_unknown_tags_kept(self) -> None:
        self.merge()
        text = (self.ports / "gamelist.xml").read_text()
        text = text.replace("<players>1</players>",
                            "<players>1</players><favorite>true</favorite>"
                            "<playcount>7</playcount>")
        (self.ports / "gamelist.xml").write_text(text)
        (self.ports / "celeste" / "gameinfo.xml").write_text(
            "<game><name>Celeste Classic</name></game>")
        self.assertEqual(self.merge().returncode, 0)
        game = self.games()["./Celeste.sh"]
        self.assertEqual(game.findtext("name"), "Celeste Classic")
        self.assertEqual(game.findtext("favorite"), "true")
        self.assertEqual(game.findtext("playcount"), "7")

    def test_an_entry_whose_script_is_gone_is_kept(self) -> None:
        # A port taken off for a while: what the player marked is there when it comes back.
        (self.ports / "gamelist.xml").write_text(
            "<gameList><game><path>./Gone.sh</path><name>My Name</name>"
            "<favorite>true</favorite><playcount>7</playcount></game></gameList>")
        self.assertEqual(self.merge().returncode, 0)
        games = self.games()
        self.assertEqual(list(games), ["./Gone.sh", "./Bare.sh", "./Celeste.sh"])
        self.assertEqual({el.tag: el.text for el in games["./Gone.sh"]},
                         {"path": "./Gone.sh", "name": "My Name", "favorite": "true", "playcount": "7"})

    def test_a_port_with_several_scripts_gives_each_its_own_game(self) -> None:
        # The folder has one script's name, and another script's game comes first in its file.
        for script in ("Quake 2.sh", "The Reckoning.sh", "Ground Zero.sh"):
            (self.ports / script).write_text("#!/bin/bash\n")
        (self.ports / "quake2").mkdir()
        (self.ports / "quake2" / "gameinfo.xml").write_text(
            "<gameList>"
            "<game><path>./The Reckoning.sh</path><name>Quake II: The Reckoning</name></game>"
            "<game><path>./Quake 2.sh</path><name>Quake II</name><genre>Shooter</genre></game>"
            "</gameList>")
        self.assertEqual(self.merge().returncode, 0)
        games = self.games()
        self.assertEqual(games["./Quake 2.sh"].findtext("name"), "Quake II")
        self.assertEqual(games["./Quake 2.sh"].findtext("genre"), "Shooter")
        self.assertEqual(games["./The Reckoning.sh"].findtext("name"), "Quake II: The Reckoning")
        self.assertEqual(games["./Ground Zero.sh"].findtext("name"), "Ground Zero")
        # A script the file does not name gets no other script's name, though its folder matches.
        (self.ports / "quake2" / "gameinfo.xml").write_text(
            "<gameList><game><path>./A.sh</path><name>A</name></game>"
            "<game><path>./B.sh</path><name>B</name></game></gameList>")
        (self.ports / "gamelist.xml").unlink()
        self.assertEqual(self.merge().returncode, 0)
        self.assertEqual(self.games()["./Quake 2.sh"].findtext("name"), "Quake 2")

    @unittest.skipUnless(sys.platform == "linux", "needs file names of any bytes")
    def test_a_name_xml_cannot_hold_does_not_spoil_the_list(self) -> None:
        # Latin-1 from an old FTP server, and a control character: written as they are, the list
        # could not be read again and no later port would get into it.
        for name in (b"Pok\xe9mon.sh", b"Bell\x07.sh"):
            with open(os.path.join(os.fsencode(self.ports), name), "wb"):
                pass
        # A folder's name comes into the list with a cover spelled against the folder.
        folder = os.path.join(os.fsencode(self.ports), b"caf\xe9")
        os.mkdir(folder)
        with open(os.path.join(folder, b"cover.png"), "wb"):
            pass
        with open(os.path.join(folder, b"gameinfo.xml"), "wb") as f:
            f.write(b"<game><path>./Bare.sh</path><name>Bare Bones</name><image>./cover.png</image></game>")
        r = self.merge()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stderr.count("left out"), 2, r.stderr)
        self.assertEqual(self.games()["./Bare.sh"].findtext("name"), "Bare Bones")
        self.assertIsNone(self.games()["./Bare.sh"].find("image"))
        self.assertEqual(list(self.games()), ["./Bare.sh", "./Celeste.sh"])
        (self.ports / "Later.sh").write_text("#!/bin/bash\n")
        self.assertEqual(self.merge().returncode, 0)
        self.assertIn("./Later.sh", self.games())

    def test_a_broken_gameinfo_still_lists_its_port(self) -> None:
        (self.ports / "celeste" / "gameinfo.xml").write_text("<game><name>Cel")
        r = self.merge()
        self.assertEqual(r.returncode, 1)
        self.assertIn("listed without it", r.stderr)
        self.assertEqual(self.games()["./Celeste.sh"].findtext("name"), "Celeste")
        self.assertIn("./Bare.sh", self.games())   # the rest still merge

    def port(self, script: str, folder: str, gameinfo) -> None:
        (self.ports / script).write_text("#!/bin/bash\n")
        (self.ports / folder).mkdir()
        data = gameinfo if isinstance(gameinfo, bytes) else gameinfo.encode("utf-8")
        (self.ports / folder / "gameinfo.xml").write_bytes(data)

    def test_an_encoding_the_parser_lacks_spoils_only_its_own_port(self) -> None:
        # A port packed on a Chinese PC. The merge ended there, and no port got into the list.
        for encoding in ("gbk", "shift_jis", "no-such-encoding"):
            with self.subTest(encoding):
                folder = self.ports / "aport"
                if folder.exists():
                    (folder / "gameinfo.xml").unlink()
                    folder.rmdir()
                (self.ports / "gamelist.xml").unlink(missing_ok=True)
                self.port("A Port.sh", "aport",
                          b'<?xml version="1.0" encoding="' + encoding.encode() + b'"?>'
                          b"<game><path>./A Port.sh</path><name>\xd6\xd0</name></game>")
                r = self.merge()
                self.assertEqual(r.returncode, 1)
                self.assertIn("listed without it", r.stderr)
                games = self.games()
                self.assertEqual(games["./A Port.sh"].findtext("name"), "A Port")
                self.assertEqual(games["./Celeste.sh"].findtext("desc"), "Climb.")

    def test_a_port_naming_another_ports_script_keeps_to_its_own(self) -> None:
        # Made from Celeste's files, its <path> forgotten; its folder sorts before Celeste's.
        self.port("Another World.sh", "anotherworld",
                  "<game><path>./Celeste.sh</path><name>Another World HD</name></game>")
        self.assertEqual(self.merge().returncode, 0)
        games = self.games()
        self.assertEqual(games["./Celeste.sh"].findtext("name"), "Celeste")
        self.assertEqual(games["./Another World.sh"].findtext("name"), "Another World HD")

    def test_a_ports_own_folder_goes_before_anothers_claim(self) -> None:
        # The own gameinfo.xml, another folder's <path>, and the name Doom.sh must get.
        own = "<game>%s<name>Own</name></game>"
        cases = {
            "own without a path": (own % "", "./Doom.sh", "Own"),
            "own without a path, the other in capitals": (own % "", "./DOOM.sh", "Own"),
            "own in capitals": (own % "<path>./doom.sh</path>", "./Doom.sh", "Own"),
            "own for another script": (own % "<path>./Quake.sh</path>", "./DOOM.sh", "Own"),
            "own for another script, the other exact":
                (own % "<path>./Quake.sh</path>", "./Doom.sh", "Other"),
            "own without a game": ("<gameList/>", "./Doom.sh", "Other"),
        }
        self.port("Doom.sh", "doom", "")
        (self.ports / "azed").mkdir()   # sorts before doom
        for case, (gameinfo, claim, name) in cases.items():
            with self.subTest(case):
                (self.ports / "gamelist.xml").unlink(missing_ok=True)
                (self.ports / "doom" / "gameinfo.xml").write_text(gameinfo)
                (self.ports / "azed" / "gameinfo.xml").write_text(
                    f"<game><path>{claim}</path><name>Other</name></game>")
                self.assertEqual(self.merge().returncode, 0)
                self.assertEqual(self.games()["./Doom.sh"].findtext("name"), name)

    def test_a_port_with_an_unreadable_gameinfo_gets_no_other_ports_name(self) -> None:
        self.port("Another World.sh", "anotherworld",
                  "<game><path>./Celeste.sh</path><name>Another World HD</name></game>")
        (self.ports / "celeste" / "gameinfo.xml").write_bytes(
            b'<?xml version="1.0" encoding="gbk"?><game><name>\xd6\xd0</name></game>')
        r = self.merge()
        self.assertEqual(r.returncode, 1)
        self.assertIn("Celeste.sh listed without it", r.stderr)
        games = self.games()
        self.assertEqual(games["./Celeste.sh"].findtext("name"), "Celeste")
        self.assertEqual(games["./Another World.sh"].findtext("name"), "Another World HD")

    def test_names_in_another_alphabet_are_not_all_one(self) -> None:
        self.port("\u30b2\u30fc\u30e0.sh", "\u30b2\u30fc\u30e0", "<game><name>One</name></game>")
        self.port("\u30dd\u30fc\u30c8.sh", "\u30dd\u30fc\u30c8", "<game><name>Two</name></game>")
        (self.ports / "\u6e38\u620f.sh").write_text("#!/bin/bash\n")   # no folder of its own
        (self.ports / "!!!.sh").write_text("#!/bin/bash\n")   # nothing to match by
        (self.ports / "---").mkdir()
        (self.ports / "---" / "gameinfo.xml").write_text("<game><name>Dashes</name></game>")
        self.assertEqual(self.merge().returncode, 0)
        games = self.games()
        self.assertEqual(games["./\u30b2\u30fc\u30e0.sh"].findtext("name"), "One")
        self.assertEqual(games["./\u30dd\u30fc\u30c8.sh"].findtext("name"), "Two")
        self.assertEqual(games["./\u6e38\u620f.sh"].findtext("name"), "\u6e38\u620f")
        self.assertEqual(games["./!!!.sh"].findtext("name"), "!!!")

    def test_a_path_in_other_capitals_still_names_its_script(self) -> None:
        # Right on the FAT cards other systems keep their ports on; here capitals count.
        self.port("Shredder's Revenge.sh", "tmntsr",
                  "<gameList><game><path>./Shredder's revenge.sh</path><name>TMNT</name></game>"
                  "<game><path>./Other.sh</path><name>Other</name></game></gameList>")
        self.assertEqual(self.merge().returncode, 0)
        self.assertEqual(self.games()["./Shredder's Revenge.sh"].findtext("name"), "TMNT")

    def test_a_document_type_is_refused(self) -> None:
        (self.ports / "celeste" / "gameinfo.xml").write_text(
            '<!DOCTYPE game [<!ENTITY x "Celeste">]><game><name>&x;</name></game>')
        self.assertEqual(self.merge().returncode, 1)
        self.assertEqual(self.games()["./Celeste.sh"].findtext("name"), "Celeste")
        # In UTF-16 the doctype's bytes match no ASCII pattern, but expat
        # still expands its entities: the refusal is the parser's (review).
        (self.ports / "celeste" / "gameinfo.xml").write_bytes(
            ('<?xml version="1.0" encoding="UTF-16"?>'
             '<!DOCTYPE game [<!ENTITY x "Expanded">]>'
             '<game><name>&x;</name></game>').encode("utf-16"))
        self.assertEqual(self.merge().returncode, 1)
        self.assertNotIn("Expanded", (self.ports / "gamelist.xml").read_text())
        # A comment merely mentioning a doctype is not one.
        (self.ports / "celeste" / "gameinfo.xml").write_text(
            "<!-- no <!DOCTYPE here --><game><name>Celeste</name></game>")
        self.assertEqual(self.merge().returncode, 0)

    def test_spellings_of_one_entry_fold_together(self) -> None:
        (self.ports / "gamelist.xml").write_text(
            "<gameList><!-- mine -->"
            "<game><path>/storage/ports/Celeste.sh</path>"
            "<favorite>true</favorite></game>"
            "<game><path>Celeste.sh</path><playcount>7</playcount></game>"
            "</gameList>")
        self.assertEqual(self.merge().returncode, 0)
        games = self.games()
        self.assertEqual(list(games), ["./Celeste.sh", "./Bare.sh"])
        self.assertEqual(games["./Celeste.sh"].findtext("favorite"), "true")
        self.assertEqual(games["./Celeste.sh"].findtext("playcount"), "7")
        self.assertIn("<!-- mine -->", (self.ports / "gamelist.xml").read_text())

    def test_a_folder_named_for_its_game_and_a_cover_beside_it(self) -> None:
        (self.ports / "Stardew Valley.sh").write_text("#!/bin/bash\n")
        folder = self.ports / "stardewvalley"
        folder.mkdir()
        (folder / "cover.png").write_text("png")
        (folder / "gameinfo.xml").write_text(
            "<game><name>Stardew Valley</name><image>./cover.png</image></game>")
        self.assertEqual(self.merge().returncode, 0)
        game = self.games()["./Stardew Valley.sh"]
        self.assertEqual(game.findtext("image"), "./stardewvalley/cover.png")

    def test_an_outside_cover_and_an_empty_field_clear(self) -> None:
        self.merge()
        (self.ports / "celeste" / "gameinfo.xml").write_text(
            "<game><name>Celeste</name><image>/etc/cover.png</image>"
            "<desc></desc></game>")
        self.assertEqual(self.merge().returncode, 0)
        game = self.games()["./Celeste.sh"]
        self.assertIsNone(game.find("image"))
        self.assertIsNone(game.find("desc"))
        self.assertEqual(game.findtext("players"), "1")   # unmentioned: kept
        # Under the ports folder by prefix but climbing out of it, under
        # either spelling: refused, not made ./../../etc/passwd (review).
        for image in ("/storage/ports/../../etc/passwd",
                       "/roms/ports/celeste/../../etc/passwd",
                       "./celeste/../../etc/passwd"):
            (self.ports / "celeste" / "gameinfo.xml").write_text(
                "<game><name>Celeste</name><image>%s</image></game>" % image)
            self.assertEqual(self.merge().returncode, 0, image)
            self.assertIsNone(self.games()["./Celeste.sh"].find("image"), image)
        # Spelled inside but reached through a link out of the ports folder.
        outside = self.ports.parent / "outside"
        outside.mkdir()
        (outside / "cover.png").write_text("png")
        os.symlink(outside, self.ports / "linked")
        (self.ports / "celeste" / "gameinfo.xml").write_text(
            "<game><name>Celeste</name><image>./linked/cover.png</image></game>")
        self.assertEqual(self.merge().returncode, 0)
        self.assertIsNone(self.games()["./Celeste.sh"].find("image"))

    def test_a_planted_link_at_the_old_tmp_name_is_not_followed(self) -> None:
        victim = self.ports.parent / "victim"
        victim.write_text("important")
        os.symlink(victim, self.ports / ".gamelist.xml.tmp")
        self.assertEqual(self.merge().returncode, 0)
        self.assertEqual(victim.read_text(), "important")

    def test_too_many_arguments_prints_the_usage(self) -> None:
        import subprocess as sp
        r = sp.run([sys.executable, str(PKG / "gamelist-merge.py"), str(self.ports), "extra"],
                   capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 2)
        self.assertIn("Usage: gamelist-merge.py", r.stderr)
        self.assertFalse((self.ports / "gamelist.xml").exists())

    def test_unreadable_gamelist_left_alone(self) -> None:
        (self.ports / "gamelist.xml").write_text("not xml")
        self.assertEqual(self.merge().returncode, 1)
        self.assertEqual((self.ports / "gamelist.xml").read_text(), "not xml")


if __name__ == "__main__":
    unittest.main()
