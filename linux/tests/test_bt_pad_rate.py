# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""tools/bt_pad_rate.sh: the reports a second of each Bluetooth controller, over a made-up device."""
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parents[1] / "tools" / "bt_pad_rate.sh"
SH = shutil.which("sh")
KEY = "0123456789ABCDEF0123456789ABCDEF"


@unittest.skipUnless(SH and shutil.which("timeout"), "needs sh and timeout")
class BtPadRate(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.root)
        (self.root / "sys/class/hidraw").mkdir(parents=True)
        (self.root / "dev").mkdir()

    def pad(self, n, hid_id, name, uniq, reports):
        d = self.root / f"sys/class/hidraw/hidraw{n}/device"
        d.mkdir(parents=True)
        (d / "uevent").write_bytes(f"DRIVER=xpadneo\nHID_ID={hid_id}\nHID_NAME={name}\nHID_UNIQ={uniq}\n".encode())
        (self.root / f"dev/hidraw{n}").write_bytes(b"\x01" * 256 * reports)

    def stored(self, address, text):
        # A colon is no file name on Windows; the test is for Linux's paths, and skips that part there.
        d = self.root / "var/lib/bluetooth/02:00:00:00:00:01" / address
        d.mkdir(parents=True)
        (d / "info").write_bytes(text.encode())

    def run_script(self, *args):
        return subprocess.run([SH, SCRIPT.as_posix(), *args], env={**os.environ, "THIMSY_ROOT": self.root.as_posix()},
                              capture_output=True, text=True, timeout=60)

    def test_only_bluetooth_controllers_each_on_a_line(self):
        self.pad(0, "0005:00002DC8:0000310B", "8BitDo Ultimate 2", "e4:17:d8:00:00:12", 90)
        self.pad(1, "0003:0000045E:0000028E", "A USB pad", "serial", 500)
        self.pad(2, "0005:0000054C:000009CC", "Wireless Controller", "aa:bb:cc:00:00:34", 7)
        p = self.run_script("2")
        self.assertEqual(p.returncode, 0, p.stderr)
        lines = sorted(p.stdout.splitlines())
        self.assertEqual(lines, ["8BitDo Ultimate 2 (00:12), hidraw0: 45.0 reports a second (90 in 2 s)",
                                 "Turn a stick on every controller for 2 seconds.",
                                 "Wireless Controller (00:34), hidraw2: 3.5 reports a second (7 in 2 s)"])
        self.assertNotIn("USB", p.stdout)

    @unittest.skipIf(os.name == "nt", "a colon is no file name there")
    def test_the_stored_interval_and_no_key(self):
        self.pad(0, "0005:00002DC8:0000310B", "8BitDo Ultimate 2", "e4:17:d8:00:00:12", 27)
        self.stored("E4:17:D8:00:00:12", "[General]\nName=x\n\n[LongTermKey]\nKey=" + KEY + "\n\n"
                    "[ConnectionParameters]\nMinInterval=9\nMaxInterval=30\nLatency=0\nTimeout=300\n\n[Other]\nMinInterval=1\n")
        p = self.run_script("1")
        self.assertIn("8BitDo Ultimate 2 (00:12), hidraw0: 27.0 reports a second (27 in 1 s), "
                      "stored interval 11.25 to 37.50 ms\n", p.stdout)
        self.assertNotIn(KEY, p.stdout + p.stderr)
        self.assertNotIn("E4:17", p.stdout + p.stderr)

    def test_none_connected_and_a_wrong_length(self):
        p = self.run_script("1")
        self.assertEqual((p.returncode, p.stdout), (1, "No Bluetooth controller is connected.\n"))
        for bad in ("0", "601", "x", "-1"):
            self.assertEqual(self.run_script(bad).returncode, 2, bad)

    def test_it_writes_to_no_device_or_setting(self):
        # Every redirection is to /dev/null or to standard error, and no program that sets something is run.
        text = "\n".join(l for l in SCRIPT.read_text(encoding="utf-8").splitlines() if not l.lstrip().startswith("#"))
        self.assertEqual(set(re.findall(r">+\s*([^\s;)]+)", text)), {"/dev/null", "&2"})
        self.assertNotIn("of=", text)
        for program in ("bluetoothctl", "hcitool", "btmgmt", "debugfs", "tee ", "sysctl"):
            self.assertNotIn(program, text)


if __name__ == "__main__":
    unittest.main()
