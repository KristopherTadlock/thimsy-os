"""thimsy-sleep-test, the development images' suspend self-test (CU-ARCD-SLEEP): its script run by sh
against a fake root whose /sys files are plain files. Nothing here suspends anything."""
from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
TOOL = LINUX / "board/common/rootfs-overlay-dev/usr/bin/thimsy-sleep-test"
SH = shutil.which("sh")


@unittest.skipUnless(SH, "needs a POSIX sh")
class SleepTestTool(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name) / "root"
        self.bin = Path(self.tmp.name) / "bin"
        self.bin.mkdir()
        for path, text in {
            "proc/uptime": "12.34 40.00\n",
            "proc/sys/kernel/osrelease": "7.3.5\n",
            "proc/sys/kernel/dpm_watchdog_timeout_secs": "12\n",
            "proc/sys/kernel/panic": "5\n",
            "sys/power/state": "freeze mem\n",
            "sys/power/mem_sleep": "[s2idle] deep\n",
            "sys/power/pm_test": "[none] core processors platform devices freezer\n",
            "sys/power/pm_print_times": "0\n",
            "sys/module/printk/parameters/console_suspend": "Y\n",
            "sys/class/rtc/rtc0/wakealarm": "\n",
            "sys/bus/platform/drivers/ohci-platform/fd8c0000.usb": "",
            "sys/bus/platform/drivers/ohci-platform/unbind": "",
            "sys/bus/platform/drivers/ohci-platform/bind": "",
            "dev/kmsg": "",
            "dev/watchdog0": "",
            "etc/init.d/deferred/D30net": '#!/bin/sh\necho "D30net $1" >> "$THIMSY_ROOT/calls"\n',
            "storage/.bootlog/last": "4\n",
        }.items():
            self.write(path, text)
        os.chmod(str(self.root / "etc/init.d/deferred/D30net"), 0o755)
        # sync says what the card held when it was called.
        self.stub("sync", 'tail -n 1 "$THIMSY_ROOT/storage/.bootlog/sleep-test.txt" >> "$THIMSY_ROOT/synced"')
        self.stub("bluetoothctl", 'echo "bluetoothctl $*" >> "$THIMSY_ROOT/calls"')

    def stub(self, name, body):
        with open(str(self.bin / name), "w", encoding="utf-8", newline="\n") as f:
            f.write("#!/bin/sh\n" + body + "\n")
        os.chmod(str(self.bin / name), 0o755)

    def write(self, path, text):
        p = self.root / path
        p.parent.mkdir(parents=True, exist_ok=True)
        with open(str(p), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)

    def read(self, path):
        p = self.root / path
        return p.read_text(encoding="utf-8") if p.exists() else ""

    def run_tool(self, *args, extra=None):
        env = dict(os.environ, THIMSY_ROOT=self.root.as_posix(), THIMSY_SLEEP_TEST_PAUSE="0")
        env.update(extra or {})
        env["PATH"] = str(self.bin) + os.pathsep + env["PATH"]
        return subprocess.run([SH, str(TOOL), *args], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              universal_newlines=True, timeout=120)

    def steps(self):
        return [ln.split(" ", 1)[1] for ln in self.read("storage/.bootlog/sleep-test.txt").splitlines()]

    def test_each_part_in_order_and_on_the_card_before_it_starts(self):
        r = self.run_tool("-f", "-n", "2")
        self.assertEqual((r.returncode, r.stderr), (0, ""))
        begins = [s for s in self.steps() if s.startswith("begin")]
        self.assertEqual(begins, ["begin %s %d/2" % (p, n) for p in ("freezer", "devices", "platform", "s2idle")
                                  for n in (1, 2)])
        synced = self.read("synced")
        for b in begins:
            self.assertIn(b, synced)
        self.assertEqual(self.read("sys/power/state"), "mem\n")
        self.assertEqual(self.steps()[-1], "done: every round came back, 0 refused")
        self.assertIn("RESULT: done: every round came back", self.run_tool("report").stdout)

    def test_deep_only_when_named(self):
        self.run_tool("-f", "-n", "1")
        self.assertFalse([s for s in self.steps() if "deep" in s])
        self.write("storage/.bootlog/sleep-test.txt", "")
        self.run_tool("-f", "-n", "1", "deep")
        self.assertIn("begin deep 1/1", self.steps())
        self.assertEqual(self.read("sys/power/mem_sleep"), "deep\n")

    def test_everything_it_changed_is_put_back(self):
        self.run_tool("-f", "-n", "1", "-u", "s2idle")
        self.assertEqual(self.read("sys/power/pm_test"), "none\n")
        self.assertEqual(self.read("sys/power/pm_print_times"), "0\n")
        self.assertEqual(self.read("sys/module/printk/parameters/console_suspend"), "Y\n")
        self.assertEqual(self.read("proc/sys/kernel/dpm_watchdog_timeout_secs"), "12\n")
        self.assertEqual(self.read("proc/sys/kernel/panic"), "5\n")
        self.assertEqual(self.read("sys/class/rtc/rtc0/wakealarm"), "0\n")
        self.assertEqual(self.read("sys/bus/platform/drivers/ohci-platform/unbind"), "fd8c0000.usb\n")
        self.assertEqual(self.read("sys/bus/platform/drivers/ohci-platform/bind"), "fd8c0000.usb\n")
        self.assertIn("USB hosts out: ohci-platform/fd8c0000.usb", self.steps())
        self.assertEqual(self.read("calls").splitlines(),
                         ["D30net stop", "bluetoothctl power off", "D30net start", "bluetoothctl power on"])

    def test_the_watchdog_is_fed_and_closed_the_right_way(self):
        # Without the V the SoC would restart a healthy device a minute later.
        self.run_tool("-f", "-n", "1", "freezer")
        fed = self.read("dev/watchdog0")
        self.assertTrue(fed.startswith("."), fed)
        self.assertTrue(fed.endswith("V"), fed)

    def test_a_stopped_test_leaves_the_device_healthy(self):
        # Killed half way: the watchdog closed with its V (else the SoC restarts the device), Wi-Fi back.
        self.stub("sleep", 'kill -TERM "$PPID"')
        env = {"THIMSY_SLEEP_TEST_PAUSE": "1"}
        r = self.run_tool("-f", "-n", "2", "freezer", extra=env)
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertNotIn("done", self.steps()[-1])
        self.assertTrue(self.read("dev/watchdog0").endswith("V"))
        self.assertEqual(self.read("sys/power/pm_test"), "none\n")
        self.assertEqual(self.read("proc/sys/kernel/panic"), "5\n")
        self.assertIn("D30net start", self.read("calls"))

    def test_not_over_a_running_game(self):
        # A hang ends with the power cut: what the game has not saved would be lost.
        self.write("run/thimsy/props/sys.thimsy.game.pid", "4242")
        r = self.run_tool("-f", "-n", "1", "freezer")
        self.assertEqual(r.returncode, 1)
        self.assertIn("a game is running", r.stderr)
        self.assertEqual(self.read("sys/power/state"), "freeze mem\n")
        self.write("run/thimsy/props/sys.thimsy.game.pid", "")
        self.assertEqual(self.run_tool("-f", "-n", "1", "freezer").returncode, 0)

    def test_no_alarm_no_sleep(self):
        # Without an RTC alarm nothing would end a real sleep.
        shutil.rmtree(str(self.root / "sys/class/rtc"))
        self.run_tool("-f", "-n", "1", "s2idle")
        self.assertEqual(self.read("sys/power/state"), "freeze mem\n")
        self.assertIn("s2idle: no RTC alarm, so nothing would end it: not tried", self.steps())

    def test_wifi_stays_with_w(self):
        self.run_tool("-f", "-n", "1", "-w", "freezer")
        self.assertEqual(self.read("calls"), "")

    def test_the_report_names_the_step_that_did_not_end(self):
        self.write("storage/.bootlog/sleep-test.txt", "1.0 start: devices\n2.0 begin devices 2/3\n")
        self.assertIn("RESULT: it stopped in: devices 2/3.", self.run_tool("report").stdout)

    def test_a_wrong_word_starts_nothing(self):
        for args in (("core",), ("-n", "0"), ("-n", "x"), ("-s", "5"), ("-z",)):
            with self.subTest(args=args):
                self.assertEqual(self.run_tool("-f", *args).returncode, 2)
        self.assertEqual(self.read("sys/power/state"), "freeze mem\n")

    def test_only_development_images_have_it(self):
        self.assertTrue(TOOL.read_text(encoding="utf-8").startswith("#!/bin/sh\n"))
        self.assertNotIn(b"\r", TOOL.read_bytes())
        self.assertFalse((LINUX / "board/common/rootfs-overlay/usr/bin/thimsy-sleep-test").exists())


if __name__ == "__main__":
    unittest.main()
