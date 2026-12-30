# SPDX-License-Identifier: MIT
"""tools/boot_times.py: the RG ARC-D's first two starts (fixtures/boottimes, lines of their logs), without and
with the loader's times."""
from __future__ import annotations

import contextlib
import io
import shutil
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Dict, List, Tuple

LINUX = Path(__file__).resolve().parent.parent
FIXTURE = LINUX / "tests" / "fixtures" / "boottimes"
sys.path.insert(0, str(LINUX / "tools"))

import boot_times  # noqa: E402

# U-Boot writes the last record first; each has a 32-bit big-endian count of microseconds.
STAGES = [("start_kernel", "mark", 4100000), ("bootm_start", "mark", 2400000), ("dm_f", "accum", 287000),
          ("id=64", "mark", 1300000), ("id=64", "mark", 1400000), ("board_init_r", "mark", 613000),
          ("board_init_f", "mark", 45000), ("reset", "mark", 0)]


class BootTimesTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="boottimes-"))
        self.addCleanup(shutil.rmtree, str(self.tmp), True)
        shutil.copytree(str(FIXTURE), str(self.tmp / "logs"))
        self.logs = self.tmp / "logs"

    def stages(self, start: str, stages: List[Tuple[str, str, int]]) -> None:
        for n, (name, kind, us) in enumerate(stages):
            rec = self.logs / start / "bootstage" / str(n)
            rec.mkdir(parents=True)
            (rec / "name").write_bytes(name.encode() + b"\0")
            (rec / kind).write_bytes(struct.pack(">I", us))

    def clock(self, start: str, counter: int, frequency: int = 24000000, boottime_ns: int = 1700000000) -> None:
        (self.logs / start / "boot" / "clock").write_text(
            "counter=%d\nfrequency=%d\nboottime_ns=%d\n" % (counter, frequency, boottime_ns), encoding="utf-8")

    def run_main(self, *args: str) -> Tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = boot_times.main(list(args))
        return code, out.getvalue(), err.getvalue()

    def table(self, *args: str) -> Dict[str, List[str]]:
        """The printed table: each row's label and its values."""
        code, out, err = self.run_main(*args)
        self.assertEqual((code, err), (0, ""))
        rows = {}
        for line in out.splitlines():
            cells = [c for c in line.split("  ") if c.strip()]
            rows[cells[0].strip() if cells else ""] = [c.strip() for c in cells[1:]]
        return rows

    def test_an_old_log_is_on_the_kernels_clock(self) -> None:
        code, out, _ = self.run_main(str(self.logs / "1"))
        self.assertEqual(code, 0)
        rows = self.table(str(self.logs / "1"))
        for label, at in (("kernel: card ready", "0.844"), ("kernel: /dev/fb0", "1.433"),
                          ("kernel: root mounted", "1.500"), ("kernel: /init runs", "1.503"),
                          ("mark: s00-mounts", "1.640"), ("mark: rcs-done", "2.860"),
                          ("session: starts", "2.901"), ("session: Nano started", "3.069"),
                          ("Nano: first line", "3.386"), ("Nano: empty first frame (DRM splash)", "3.458"),
                          ("session: deferred services start", "3.460"), ("Nano: main loop", "4.363"),
                          ("Nano: first picture (flip #0)", "6.010")):
            self.assertEqual(rows[label][0], at, label)
        self.assertEqual(rows["kernel: /dev/fb0"][1], "0.589")   # the step from the card
        self.assertNotIn("U-Boot", out)
        self.assertNotIn("hidden kernel time", out)
        self.assertIn("without the loader (no bootstage/): 1", out)
        self.assertNotIn("setup.log", out)   # boot/'s other files are no marks

    def test_two_starts_have_a_median_and_the_failed_tuning(self) -> None:
        rows = self.table(str(self.logs))    # a folder of starts, as .bootlog is
        self.assertEqual(rows["1"], ["2", "median", "step"])   # the head: the folders' names
        self.assertEqual(rows["kernel: card ready"][:3], ["0.844", "0.919", "0.881"])
        self.assertEqual(rows["SD card tuning failed (times)"], ["0", "1"])

    def test_the_loader_and_the_kernel_share_the_counters_clock(self) -> None:
        # Counter 6.0 s when the kernel says 1.7 s: its clock began at 4.3 s, 0.2 s after start_kernel.
        self.stages("1", STAGES)
        self.clock("1", 144000000)
        rows = self.table(str(self.logs / "1"))
        for label, at in (("U-Boot: reset", "0.000"), ("U-Boot: board_init_f", "0.045"),
                          ("U-Boot: board_init_r", "0.613"), ("U-Boot: id=64", "1.300"),
                          ("U-Boot: id=64 (2)", "1.400"), ("U-Boot: start_kernel", "4.100"),
                          ("kernel's clock starts", "4.300"), ("kernel: card ready", "5.144"),
                          ("mark: rcs-done", "7.160"), ("Nano: first picture (flip #0)", "10.310")):
            self.assertEqual(rows[label][0], at, label)
        self.assertEqual(rows["loader, counter's start to start_kernel"], ["4.100"])
        self.assertEqual(rows["hidden kernel time"], ["0.200"])
        self.assertEqual(rows["kernel's clock to the first picture"], ["6.010"])
        self.assertEqual(rows["U-Boot spent in dm_f"], ["0.287"])   # a sum, not a moment
        self.assertNotIn("U-Boot: dm_f", rows)
        labels = list(rows)
        self.assertLess(labels.index("U-Boot: board_init_f"), labels.index("U-Boot: bootm_start"))
        self.assertLess(labels.index("U-Boot: start_kernel"), labels.index("kernel: card ready"))

    def test_without_the_clock_reading_the_hidden_time_is_said_to_be_missing(self) -> None:
        self.stages("1", STAGES)
        _, out, _ = self.run_main(str(self.logs / "1"))
        self.assertIn("the hidden kernel time is missing from every later row: 1", out)
        rows = self.table(str(self.logs / "1"))
        self.assertEqual(rows["kernel: card ready"][0], "4.944")
        self.assertNotIn("hidden kernel time", rows)

    def test_an_old_and_a_new_start_side_by_side(self) -> None:
        self.stages("2", STAGES)
        self.clock("2", 144000000)
        rows = self.table(str(self.logs / "1"), str(self.logs / "2"))
        self.assertEqual(rows["U-Boot: board_init_f"][:3], ["-", "0.045", "0.045"])
        self.assertEqual(rows["hidden kernel time"], ["-", "0.200", "0.200"])

    def test_damaged_files_are_left_out(self) -> None:
        self.stages("1", STAGES[:1] + STAGES[6:7])
        (self.logs / "1/bootstage/0/mark").write_bytes(b"\0\1")                      # start_kernel cut short
        for text in ("", "counter=5\n", "counter=5\nfrequency=0\nboottime_ns=1\n",
                     "counter=24\nfrequency=24000000\nboottime_ns=5000000000\n"):     # the zero before the counter's
            (self.logs / "1/boot/clock").write_text(text, encoding="utf-8")
            with self.subTest(clock=text):
                rows = self.table(str(self.logs / "1"))
                self.assertNotIn("U-Boot: start_kernel", rows)
                self.assertEqual(rows["U-Boot: board_init_f"][0], "0.045")
                self.assertEqual(rows["kernel: card ready"][0], "0.844")
        (self.logs / "1/log/nano/nano.log").unlink()
        self.assertNotIn("Nano: first line", self.table(str(self.logs / "1")))

    def test_the_first_nano_counts_not_a_later_one(self) -> None:
        with (self.logs / "1/log/nano/nano.log").open("a", encoding="utf-8", newline="\n") as f:
            f.write("48852 W GammaOSNano: NanoMenu AHB flip #0 slot=0 sync=fence\n")
        with (self.logs / "1/log/session.log").open("a", encoding="utf-8", newline="\n") as f:
            f.write("48.263 nano started (878, 18 eMMC nodes masked, 1 directories hidden)\n")
        rows = self.table(str(self.logs / "1"))
        self.assertEqual(rows["Nano: first picture (flip #0)"][0], "6.010")
        self.assertEqual(rows["session: Nano started"][0], "3.069")

    def test_the_boot_screens_own_times(self) -> None:
        (self.logs / "1/log/splash.log").write_text(
            "0.912 the boot screen is up (640x480, rotation 90)\n1.391 the panel is on\n6.021 the menu is up\n",
            encoding="utf-8")
        rows = self.table(str(self.logs / "1"))
        self.assertEqual(rows["boot screen: picture written"][0], "0.912")
        self.assertEqual(rows["boot screen: panel lit"][0], "1.391")
        # The lines are the program's.
        src = (LINUX.parent / "nano/platform/linux/splash/splash_main.cpp").read_text(encoding="utf-8")
        for said in ('say("the boot screen is up (', 'say("the panel is on")'):
            self.assertIn(said, src)

    def test_the_steps_between_init_and_the_menu(self) -> None:
        # BOOT-1500: a gain is read from one start, so each step has its row. The lines are the RG ARC-D's.
        with (self.logs / "1/dmesg.txt").open("a", encoding="utf-8", newline="\n") as f:
            f.write("[    0.093000] node 0 deferred pages initialised in 40ms\n"
                    "[    0.563697] input: Goodix Capacitive TouchScreen as /devices/platform/fe5b0000.i2c/i2c-2/"
                    "2-0014/input/input2\n"
                    "[    1.446860] [drm] Initialized panfrost 1.6.0 for fde60000.gpu on minor 1\n")
        (self.logs / "1/log/nano/nano.log").write_text(
            "1990 I GammaOSNano: main: the program is loaded\n"
            "2017 I GammaOSNano: GammaOS Nano starting... (earlyDrmFd=-1)\n"
            "2229 I GammaOSNano: startup preload: worker done in 187 ms (fonts opened, 11 faces; icons decoded)\n"
            "2299 D GammaOSNano: NanoMenu: DRM boot path 640x480 (headless EGL, no SF)\n"
            "2988 D GammaOSNano: Watching /dev/input for hotplug\n"
            "3185 I ThimsyDisplay: the menu's first frame is on the screen\n"
            "3635 I GammaOSNano: NanoMenu: launching background scan thread\n", encoding="utf-8")
        with (self.logs / "1/log/session.log").open("a", encoding="utf-8", newline="\n") as f:
            f.write("3.190 the menu is on the screen; Nano waited for the card 345 times\n")
        rows = self.table(str(self.logs / "1"), str(self.logs / "2"))
        for label, at in (("kernel: the rest of the memory is set up", "0.093"),
                          ("kernel: touchscreen ready", "0.564"), ("kernel: GPU ready (panfrost)", "1.447"),
                          ("Nano: main() runs", "1.990"), ("Nano: boot sequence", "2.017"),
                          ("Nano: fonts and icons ready (worker)", "2.229"), ("Nano: GL starts", "2.299"),
                          ("Nano: pads opened", "2.988"), ("Nano: menu on the screen", "3.185"),
                          ("Nano: games scan starts", "3.635")):
            self.assertEqual(rows[label][0], at, label)
        self.assertEqual(rows["Nano waited for the card before the menu (times)"], ["345", "-"])
        # Thimsy's own lines are the programs'.
        for path, said in (("nano/platform/linux/main_linux.cpp", "main: the program is loaded"),
                           ("nano/NanoBootSequence.cpp", "GammaOS Nano starting..."),
                           ("nano/NanoMenuRender.cpp", "startup preload: worker done"),
                           ("nano/NanoMenuInput.cpp", "Watching /dev/input for hotplug"),
                           ("nano/platform/linux/display/Display.cpp", "the menu's first frame is on the screen"),
                           ("rust/crates/thimsy-session/src/modules/boot_end.rs", "; Nano waited for the card ")):
            self.assertIn(said, (LINUX.parent / path).read_text(encoding="utf-8"), path)

    def test_a_folder_without_logs_is_refused(self) -> None:
        (self.tmp / "empty").mkdir()
        for folder in ("empty", "missing"):
            code, out, err = self.run_main(str(self.tmp / folder))
            self.assertEqual((code, out), (2, ""))
            self.assertIn("no start's logs there", err)

    def test_the_clock_text_is_boot_clocks(self) -> None:
        # The names it reads are the ones the program prints (tools/boot-clock/src/bc_core.c).
        src = (LINUX / "tools/boot-clock/src/bc_core.c").read_text(encoding="utf-8")
        for name in ("counter=", "nfrequency=", "nboottime_ns="):
            self.assertIn(name, src)
        self.assertAlmostEqual(
            boot_times.read_clock("counter=48000005\nfrequency=24000000\nboottime_ns=1500000000\n") or 0, 0.5, 5)


if __name__ == "__main__":
    unittest.main()
