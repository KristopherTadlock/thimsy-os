# SPDX-License-Identifier: MIT
"""W40-D10's PortMaster scripts (docs/linux/DECISIONS.md CU-W40-D10-3, -4), package
thimsy-portmaster: portmaster-prepare, start and run-port, run with bash against a scratch
folder in place of /usr/share/thimsy/portmaster, /usr/lib/thimsy/portmaster and /roms/ports:

  * the image's PortMaster is copied to the control folder the first time, and again only when
    the image's release (.thimsy-pin) changes; what the ports added there stays;
  * gptokeyb, gptokeyb2, libinterpose and 7-Zip are links to the image's own builds, made at every
    start, and left out when the image lacks one;
  * a /roms/ports that is a link to a folder not made yet gets the folder;
  * start sets harbourmaster's folders and runs PortMaster.sh in the control folder; --prepare
    stops after preparing;
  * run-port runs the port's script with bash in its own folder, and refuses anything but one file.

    py -3.12 -I -m unittest discover -s linux/tests -t linux -p test_portmaster.py
"""
from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
PKG = HERE.parent / "package" / "thimsy-portmaster"
BASH = shutil.which("bash")
SCRIPTS = ("portmaster-prepare", "start", "run-port")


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
        self.tools.mkdir()
        for t in ("gptokeyb", "gptokeyb2", "libinterpose.so"):
            (self.tools / t).write_text(t)
        self.zz.write_text("7zz")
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
                 THIMSY_PORTS_DIR=str(self.ports), THIMSY_7ZZ=str(self.zz))
        return e

    def run_script(self, name: str, *args: str) -> subprocess.CompletedProcess:
        return subprocess.run([BASH, str(self.share / name), *args], env=self.env(), cwd=str(self.root),
                              capture_output=True, text=True, timeout=30)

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

    def test_a_tool_the_image_lacks_is_left_out(self) -> None:
        (self.tools / "gptokeyb2").unlink()
        r = self.run_script("start", "--prepare")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse(os.path.lexists(str(self.control / "gptokeyb2")))
        self.assertIn("gptokeyb2 is left out", r.stderr)
        self.assertTrue((self.control / "gptokeyb").is_symlink())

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


if __name__ == "__main__":
    unittest.main()
