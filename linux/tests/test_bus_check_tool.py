"""thimsy-bus-check, the development images' check of the power chip's bus (CU-RESTART-5): its script run
by sh against a fake root and an i2cget that answers from files."""
from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
TOOL = LINUX / "board/common/rootfs-overlay-dev/usr/bin/thimsy-bus-check"
SH = shutil.which("sh")

# i2cget -f -y 0 CHIP REG b. "faults" has lines "CHIP:REG FROM VALUE": from that read of the register on.
I2CGET = """#!/bin/sh
[ "$1 $2 $3 $6" = "-f -y 0 b" ] || { echo "$*" >> "$THIMSY_ROOT/wrong"; exit 9; }
r=$4:$5
echo x >> "$THIMSY_ROOT/count-$4-$5"
n=$(wc -l < "$THIMSY_ROOT/count-$4-$5")
while read -r reg from value; do
	[ "$reg" = "$r" ] && [ "$n" -ge "$from" ] && { [ "$value" = error ] && exit 1; echo "$value"; exit 0; }
done < "$THIMSY_ROOT/faults"
echo 0x5a
"""


@unittest.skipUnless(SH, "needs a POSIX sh")
class BusCheckTool(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root, self.bin = Path(tmp.name) / "root", Path(tmp.name) / "bin"
        self.write(self.bin / "i2cget", I2CGET)
        os.chmod(str(self.bin / "i2cget"), 0o755)
        self.write(self.root / "sys/class/regulator/regulator.1/name", "vcc_3v3\n")
        self.write(self.root / "sys/class/regulator/regulator.9/name", "vdd_cpu\n")
        self.write(self.root / "sys/class/regulator/regulator.9/microvolts", "850000\n")
        self.write(self.root / "sys/kernel/debug/regulator/vdd_cpu/cpu0-cpu/min_uV", "850000\n")
        self.write(self.root / "sys/kernel/debug/regulator/vdd_cpu/other/min_uV", "0\n")

    def write(self, path: Path, text: str) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        with open(str(path), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)

    def check(self, hz: str = "0", faults: str = "", rounds: str = "2"):
        for old in self.root.glob("count-*"):
            old.unlink()
        self.write(self.root / "faults", faults)
        self.write(self.root / "sys/module/i2c_rk3x/parameters/bus_hz", hz + ",0,0,0,0,0\n")
        env = dict(os.environ, THIMSY_ROOT=self.root.as_posix(),
                   PATH=str(self.bin) + os.pathsep + os.environ.get("PATH", ""))
        p = subprocess.run([SH, TOOL.as_posix(), rounds], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           universal_newlines=True)
        self.assertFalse((self.root / "wrong").exists())
        return p.returncode, p.stdout

    def test_both_speeds_the_same(self) -> None:
        rc, out = self.check()
        self.assertEqual(rc, 0, out)
        self.assertIn("bus at 100000 Hz: 2 rounds, 0 reads failed", out)
        self.assertIn("850000=850000", out)
        rc, out = self.check("400000")
        self.assertEqual(rc, 0, out)
        self.assertIn("bus at 400000 Hz", out)
        self.assertIn("the same registers as in bus-100000.txt", out)
        lines = (self.root / "storage/.bootlog/bus-400000.txt").read_text(encoding="utf-8").split("\n")[:-1]
        self.assertEqual((len(lines), lines[0], lines[45], lines[-1]),
                         (53, "0x20:0xb1 0x5a", "0x20:0xde 0x5a", "0x40:0x04 0x5a"))

    def test_a_register_written_wrong_at_the_start(self) -> None:
        self.check()
        rc, out = self.check("400000", "0x20:0xbb 1 0x5b\n")
        self.assertEqual(rc, 1)
        self.assertIn("< 0x20:0xbb 0x5a\n> 0x20:0xbb 0x5b", out)

    def test_a_bit_read_wrong_once(self) -> None:
        rc, out = self.check("400000", "0x20:0xcc 2 0x5e\n")
        self.assertEqual(rc, 1)
        self.assertIn("round 1 differs", out)

    def test_a_read_that_fails(self) -> None:
        rc, out = self.check("400000", "0x20:0xf4 1 error\n")
        self.assertEqual(rc, 1)
        self.assertIn("2 reads failed", out)

    def test_a_cpu_voltage_written_wrong(self) -> None:
        # The regulator's own file reads the chip, so it says the wrong voltage too: only what was asked tells.
        volts = self.root / "sys/class/regulator/regulator.9/microvolts"
        for chip, right in ((837500, False), (850000, True), (862500, True), (875000, False), (1050000, False)):
            with self.subTest(chip):
                self.write(volts, "%d\n" % chip)
                rc, out = self.check("400000", rounds="1")
                self.assertEqual(rc, 0 if right else 1, out)
                self.assertEqual("850000 uV was asked for, the chip has %d uV" % chip in out, not right, out)

    def test_nobody_says_what_was_asked_for(self) -> None:
        shutil.rmtree(str(self.root / "sys/kernel/debug/regulator/vdd_cpu"))
        rc, out = self.check()
        self.assertEqual(rc, 0, out)
        self.assertIn("no CPU voltage was checked", out)

    def test_no_cpu_regulator_is_said(self) -> None:
        shutil.rmtree(str(self.root / "sys/class/regulator/regulator.9"))
        rc, out = self.check()
        self.assertEqual(rc, 0, out)
        self.assertIn("no CPU voltage was checked", out)

    def test_wrong_calls(self) -> None:
        for word in ("0", "x", "-1"):
            self.assertEqual(self.check(rounds=word)[0], 2, word)

    def test_it_never_writes_to_a_chip(self) -> None:
        text = TOOL.read_text(encoding="utf-8")
        self.assertNotIn("i2cset", text)
        # Without the applet in the image it could not run.
        busybox = (LINUX / "board/common/busybox.fragment").read_text(encoding="utf-8")
        self.assertNotIn("CONFIG_I2CGET is not set", busybox)


if __name__ == "__main__":
    unittest.main()
