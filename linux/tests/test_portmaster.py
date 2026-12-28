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
    start, and left out when the image lacks one;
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
  * start merges each port's gameinfo.xml into the ports' gamelist.xml before and after the
    GUI (gamelist-merge.py), keeping the user's edits and the GUI's own result, and the
    after-merge still runs when the app is closed with SIGTERM to its process group;
  * utils/pmsplash.txt is the image's own at every start (no program holds the screen while
    PortMaster opens it); mod_Thimsy.txt also adds thimsy-padd's SDL mapping to what get_controls
    makes, and gives each user its own pipe to PortMaster's messages;
  * a copy has the execute bits before anything of it runs, start ends with 1 when PortMaster
    ended with an error it caught itself, and BusyBox has the commands PortMaster calls.

    py -3.12 -I -m unittest discover -s linux/tests -t linux -p test_portmaster.py
"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
PKG = HERE.parent / "package" / "thimsy-portmaster"
BASH = shutil.which("bash")
SCRIPTS = ("portmaster-prepare", "start", "run-port", "gamelist-merge.py")


@unittest.skipUnless(BASH, "needs bash")
class PortMasterScripts(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)
        self.share = self.root / "share"
        self.tools = self.root / "tools"
        self.storage = self.root / "storage"
        self.ports = self.root / "roms-ports"
        self.zz = self.root / "7zz"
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
        self.zz.write_text("7zz")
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
                 THIMSY_PORTS_DIR=str(self.ports), THIMSY_7ZZ=str(self.zz), THIMSY_SYNC=str(self.sync))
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

    def test_prepare_copies_and_links(self) -> None:
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout, "")
        self.assertEqual((self.control / ".thimsy-pin").read_text().strip(), "2026.06.23-0015")
        self.assertEqual((self.control / "control.txt").read_text(), "echo control 1\n")
        links = {"gptokeyb": self.tools / "gptokeyb", "gptokeyb2": self.tools / "gptokeyb2",
                 "libinterpose.aarch64.so": self.tools / "libinterpose.so", "7zzs.aarch64": self.zz}
        for name, target in links.items():
            self.assertTrue((self.control / name).is_symlink(), name)
            self.assertEqual(os.readlink(str(self.control / name)), str(target), name)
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
        self.assertTrue((self.control / "gptokeyb").is_symlink())
        # The copy never wrote through the old links into the image's tools.
        self.assertEqual((self.tools / "gptokeyb").read_text(), "gptokeyb")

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
        self.assertTrue((self.control / "gptokeyb").is_symlink())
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
        self.assertTrue((self.control / "gptokeyb").is_symlink())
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
        self.assertIn("gptokeyb2 is left out", r.stderr)
        self.assertTrue((self.control / "gptokeyb").is_symlink())
        # A folder under a tool link's name: ln -sfn would put the link inside
        # it and leave ports a folder where gptokeyb should be; it goes first,
        # whether the tool is in the image or left out.
        (self.control / "gptokeyb").unlink()
        (self.control / "gptokeyb").mkdir()
        (self.control / "gptokeyb2").mkdir()
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertTrue((self.control / "gptokeyb").is_symlink())
        self.assertEqual(os.readlink(str(self.control / "gptokeyb")), str(self.tools / "gptokeyb"))
        self.assertFalse(os.path.lexists(str(self.control / "gptokeyb2")))
        # Removing a real folder is said, not silent: it may be the user's.
        # Each folder's removal is said, gptokeyb's and gptokeyb2's alike.
        self.assertIn("/gptokeyb: gptokeyb must be a link to the image's build", r.stderr)
        self.assertIn("/gptokeyb2: gptokeyb2 must be a link to the image's build", r.stderr)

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
            'PM_CAN_MOUNT=Y; DISPLAY_WIDTH=640; DISPLAY_HEIGHT=480\n'
            'pm_message_close() { echo closed; }\n'
            'PortMasterDialogExit() { echo dialog-exit; }\n'
            'PM_PIPE="$1"\n'
            '. "$2"\n'
            'echo "mount=$PM_CAN_MOUNT 32bit=$PORT_32BIT"\n'
            'echo "godot=$GODOT_OPTS"\n'
            'echo "godot2=$GODOT2_OPTS"\n'
            'pm_platform_helper /roms/ports/game/game\n')
        pipe = self.root / "pipe"
        pipe.write_text("")
        r = subprocess.run([BASH, "-c", script, "bash", str(pipe), str(PKG / "mod_Thimsy.txt")],
                           capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(),
                         ["mount=N 32bit=N",
                          "godot=--resolution 640x480 -f",
                          "godot2=-r 640x480 -f",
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
        """CU-ARCD-APPS-PM-6: the build changes the one line, and refuses a text it does not know."""
        member = "pylibs/harbourmaster/util.py"
        util = "    except requests.exceptions.%s as err:\n        return None\n"
        pylibs = self.root / "pylibs.zip"

        def make(text: str) -> None:
            with zipfile.ZipFile(pylibs, "w") as z:
                z.writestr("pylibs/a.txt", "kept", zipfile.ZIP_DEFLATED)
                z.writestr(member, text)

        def run() -> int:
            return subprocess.run([sys.executable, str(PKG / "read-timeout.py"), str(pylibs)],
                                  capture_output=True, timeout=30).returncode

        make(util % "ConnectionError")
        for _ in range(2):   # an install that runs again changes nothing more
            self.assertEqual(run(), 0)
            with zipfile.ZipFile(pylibs) as z:
                self.assertEqual(z.namelist(), ["pylibs/a.txt", member])
                self.assertEqual(z.read(member).decode(), util % "RequestException")
                self.assertEqual(z.read("pylibs/a.txt"), b"kept")
                self.assertEqual(z.getinfo("pylibs/a.txt").compress_type, zipfile.ZIP_DEFLATED)
        make(util % "SomethingElse")
        self.assertEqual(run(), 1)
        self.assertFalse(Path(str(pylibs) + ".new").exists())
        mk = (PKG / "thimsy-portmaster.mk").read_text()
        self.assertIn("$(HOST_DIR)/bin/python3 $(THIMSY_PORTMASTER_PKGDIR)/read-timeout.py", mk)
        # A device with the release's own copy gets the changed one: the pin differs.
        self.assertIn('echo "$(THIMSY_PORTMASTER_VERSION)$(THIMSY_PORTMASTER_CHANGES)" >', mk)
        self.assertRegex(mk, r"(?m)^THIMSY_PORTMASTER_CHANGES = -thimsy\d+$")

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

    def test_the_copy_can_run_before_portmaster_ever_did(self) -> None:
        # The zip has the LÖVE runtime 0644; PortMaster.sh's splash runs before its own chmod.
        love = self.share / "PortMaster" / "runtimes" / "love_11.5" / "love.aarch64"
        love.parent.mkdir(parents=True)
        love.write_text("#!/bin/sh\n")
        os.chmod(str(love), 0o644)
        (self.share / "PortMaster" / "PortMaster.sh").write_text("runtimes/love_11.5/love.aarch64 && echo splash\n")
        r = self.run_script("start")
        self.assertEqual((r.returncode, r.stdout), (0, "splash\n"), r.stderr)
        # The links made after it name the image's own files, which stay as they are.
        self.assertFalse(os.access(str(self.tools / "gptokeyb"), os.X_OK))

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

    def test_run_port_refuses_anything_but_one_file(self) -> None:
        for args in ((), (str(self.root / "missing.sh"),), ("a.sh", "b.sh")):
            r = self.run_script("run-port", *args)
            self.assertEqual(r.returncode, 2, args)
            self.assertIn("usage: run-port", r.stderr)
        self.assertFalse(self.control.exists())


class PortsImage(unittest.TestCase):
    """The image file thimsy-session mounts at /storage/ports (its core/PortsImage.h) needs these."""

    def test_the_package_brings_the_programs(self) -> None:
        config = (PKG / "Config.in").read_text(encoding="utf-8")
        self.assertIn("select BR2_PACKAGE_E2FSPROGS\n", config)              # mke2fs, e2fsck
        self.assertIn("select BR2_PACKAGE_E2FSPROGS_RESIZE2FS\n", config)    # off by default

    def test_every_kernel_has_the_loop_device_and_ext4(self) -> None:
        board = HERE.parent / "board"
        for name in ("rk3566", "qemu-aarch64-virt"):
            text = "\n".join(p.read_text(encoding="utf-8") for p in sorted((board / name / "linux.d").glob("*.fragment")))
            self.assertIn("\nCONFIG_BLK_DEV_LOOP=y\n", text, name)
        self.assertIn("\nCONFIG_EXT4_FS=y\n", text)

    def test_the_session_and_nano_name_the_same_things(self) -> None:
        root = HERE.parent.parent
        module = (HERE.parent / "src" / "thimsy-session" / "src" / "modules" / "PortsImage.h").read_text(encoding="utf-8")
        prompt = (root / "nano" / "NanoPrompt.h").read_text(encoding="utf-8")
        for arg in ("ports_room", "ports_damaged"):
            self.assertIn('"%s"' % arg, module)
            self.assertIn('b.arg == "%s"' % arg, prompt)
        self.assertIn('kBrowserDefinition = "portmaster-gui"', module)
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
