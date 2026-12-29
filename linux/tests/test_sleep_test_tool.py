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
        self.stub("sync", 'tail -n 1 "$THIMSY_ROOT/storage/.bootlog/sleep-test.txt" >> "$THIMSY_ROOT/synced"\n'
                          'echo "$(cat "$THIMSY_ROOT/sys/power/mem_sleep") $(cat "$THIMSY_ROOT/sys/power/pm_test")"'
                          ' >> "$THIMSY_ROOT/modes"')
        self.stub("thimsy-prop", 'echo "$*" >> "$THIMSY_ROOT/props"')
        self.stub("dmesg", ":")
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
        self.write("sys/power/mem_sleep", "[s2idle] deep\n")   # as the kernel always shows it
        self.run_tool("-f", "-n", "1", "deep")
        self.assertIn("begin deep 1/1", self.steps())
        self.assertIn("deep none", self.read("modes").splitlines())
        self.assertEqual(self.read("sys/power/mem_sleep"), "s2idle\n")   # as it was before the test

    def test_the_way_into_deep_a_step_at_a_time(self):
        parts = ["deep-devices", "deep-platform", "deep-processors", "deep-core"]
        r = self.run_tool("-f", "-n", "1", *parts)
        self.assertEqual((r.returncode, r.stderr), (0, ""))
        self.assertEqual([s for s in self.steps() if s.startswith("begin")], ["begin %s 1/1" % p for p in parts])
        modes = self.read("modes").splitlines()
        for level in ("devices", "platform", "processors", "core"):
            with self.subTest(level=level):
                self.assertIn("deep " + level, modes)
        self.assertNotIn("deep none", modes)          # never the real thing
        self.assertEqual(self.read("sys/class/rtc/rtc0/wakealarm"), "0\n")   # and no alarm for it
        self.assertEqual(self.read("sys/power/pm_test"), "none\n")
        self.assertEqual(self.read("sys/power/mem_sleep"), "s2idle\n")

    def test_a_long_sleep_says_what_it_drew(self):
        self.write("sys/class/power_supply/battery/charge_now", "3000000\n")
        self.stub("date", 'n=$(cat "$THIMSY_ROOT/now" 2>/dev/null || echo 1000); echo "$n"\n'
                          'echo $((n + 2903)) > "$THIMSY_ROOT/now"\n'
                          '[ "$n" = 1000 ] && echo 2920400 > "$THIMSY_ROOT/sys/class/power_supply/battery/charge_now"\n:')
        self.run_tool("-f", "-n", "1", "-s", "3600", "s2idle")
        self.assertIn("end s2idle 1/1: back after 2903 s, 79600 uAh, about 98 mA", self.steps())
        self.write("now", "5000")   # a short one: the gauge's steps are too coarse
        self.stub("date", "echo 5000")
        self.run_tool("-f", "-n", "1", "s2idle")
        self.assertIn("end s2idle 1/1: back after 0 s", self.steps())

    def test_the_draw_is_the_kernels_count_not_a_recalibrated_charge_now(self):
        # As the ARC-D logged it. The driver may then set charge_now from the rested battery's voltage.
        self.write("sys/class/power_supply/battery/charge_now", "3230504\n")
        self.stub("date", 'n=$(cat "$THIMSY_ROOT/now" 2>/dev/null || echo 1000); echo "$n"\n'
                          'echo $((n + 2904)) > "$THIMSY_ROOT/now"\n'
                          '[ "$n" = 1000 ] && echo 3400000 > "$THIMSY_ROOT/sys/class/power_supply/battery/charge_now"\n:')
        line = ("[   69.8] rk817-charger rk817-charger.7.auto: resume after %ds: counter 3150868 uAh "
                "(3230504 at suspend), battery 4061640 uV, relax 4067940 uV")
        self.stub("dmesg", "echo '%s'\necho '%s'" % (line.replace("3150868", "1") % 20, line % 2903))
        self.run_tool("-f", "-n", "1", "-s", "3600", "s2idle")
        self.assertIn("end s2idle 1/1: back after 2904 s, 79636 uAh, about 98 mA", self.steps())
        # Only an earlier sleep's line: not this one's.
        (self.root / "now").unlink()
        self.write("sys/class/power_supply/battery/charge_now", "3480000\n")
        self.stub("dmesg", "echo '%s'" % (line % 20))
        self.run_tool("-f", "-n", "1", "-s", "3600", "s2idle")
        self.assertIn("end s2idle 1/1: back after 2904 s, 80000 uAh, about 99 mA", self.steps())

    def test_the_home_does_not_time_out_during_a_test(self):
        # Its minute (CU-ARCD-SLEEP-11) is shorter than a test, and nothing ends that sleep.
        key = "sys.gammaos.nano.media_playing"
        policy = (LINUX.parent / "nano/NanoMenuInput.cpp").read_text(encoding="utf-8")
        self.assertIn('st.mediaPlaying = property_get_bool("%s", false);' % key, policy)
        self.run_tool("-f", "-n", "1", "freezer")
        self.assertEqual(self.read("props").splitlines(), ["set %s 1" % key, "set %s 0" % key])
        self.assertEqual(self.read("calls").splitlines()[-1], "bluetoothctl power on")
        self.write("props", "")
        self.stub("sleep", 'kill -TERM "$PPID"')   # stopped half way
        self.run_tool("-f", "-n", "2", "freezer", extra={"THIMSY_SLEEP_TEST_PAUSE": "1"})
        self.assertEqual(self.read("props").splitlines()[-1], "set %s 0" % key)

    def facts(self):
        out = self.run_tool("facts")
        self.assertEqual((out.returncode, out.stderr), (0, ""))
        return out.stdout

    def test_facts_read_and_change_nothing(self):
        self.stub("dmesg", 'echo "[    1.2] rockchip-pm-config rockchip-suspend: BL31 sleep mode 0x5ec, wake sources 0x10"')
        clocks = self.root / "proc/device-tree/usb@fd8c0000/clocks"
        clocks.parent.mkdir(parents=True)
        clocks.write_bytes(b"\0" * 28)
        self.write("sys/kernel/debug/regmap/0-0020/registers", "00: 12\nb5: 0f\nb6: 30\nf4: 18\nf5: 00\n")
        self.write("sys/class/power_supply/battery/charge_now", "3000000\n")
        text = self.facts()
        for line in ("mem_sleep:    [s2idle] deep", "BL31 sleep mode 0x5ec, wake sources 0x10",
                     "USB clock:    28 bytes, named", "RK817 0xb5:   0x0f", "RK817 0xb6:   0x30",
                     "RK817 0xf4:   0x18: sleep pin function 3 (0 none, 1 sleep, 2 off, 3 reset), polarity low",
                     "battery:      3000000 uAh", "deep's note:  none"):
            with self.subTest(line=line):
                self.assertIn(line, text)
        self.assertEqual(self.read("sys/power/mem_sleep"), "[s2idle] deep\n")
        self.assertEqual(self.read("sys/power/state"), "freeze mem\n")
        self.assertEqual(self.read("synced"), "")
        clocks.write_bytes(b"\0" * 24)
        self.write("sys/kernel/debug/regmap/0-0020/registers", "f4: 28\n")
        self.write("storage/.config/thimsy/root/deep-sleep", "off v1 1\n")
        text = self.facts()
        self.assertIn("24 bytes, NOT the 28 of kernel patch 0107: do not try deep", text)
        self.assertIn("sleep pin function 1 (0 none, 1 sleep, 2 off, 3 reset), polarity high", text)
        self.assertIn("RK817 0xb5:   not read", text)
        self.assertIn("deep's note:  off v1 1", text)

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
        out = self.run_tool("report").stdout
        self.assertIn("RESULT: it stopped in: devices 2/3.", out)
        self.assertNotIn("firmware", out)
        for part, firmware in (("deep-core", False), ("deep", True)):
            self.write("storage/.bootlog/sleep-test.txt", "1.0 start: x\n2.0 begin %s 1/1\n" % part)
            self.assertEqual("the firmware's sleep" in self.run_tool("report").stdout, firmware, part)

    def test_a_wrong_word_starts_nothing(self):
        for args in (("core",), ("deep-freezer",), ("-n", "0"), ("-n", "x"), ("-s", "5"), ("-z",)):
            with self.subTest(args=args):
                self.assertEqual(self.run_tool("-f", *args).returncode, 2)
        self.assertEqual(self.read("sys/power/state"), "freeze mem\n")

    def test_only_development_images_have_it(self):
        self.assertTrue(TOOL.read_text(encoding="utf-8").startswith("#!/bin/sh\n"))
        self.assertNotIn(b"\r", TOOL.read_bytes())
        self.assertFalse((LINUX / "board/common/rootfs-overlay/usr/bin/thimsy-sleep-test").exists())


if __name__ == "__main__":
    unittest.main()
