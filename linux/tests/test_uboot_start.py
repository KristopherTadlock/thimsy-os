#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""The RK3566 card's faster U-Boot (docs/linux/DECISIONS.md, CU-BOOT-1500): each step is on (but the
power chip's bus, which waits for a check of each board), has its switch in uboot-dev.fragment, and
leaves the SPL as it is. The buzz patch's own C is compiled and run
where there is a compiler. That the patches apply is test_kernel_patches.py's."""

from __future__ import annotations

import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
UBOOT = LINUX / "board/rk3566/uboot"
PATCHES = LINUX / "gpl/board/rk3566/uboot/patches"
CC = shutil.which("cc") or shutil.which("gcc")


def options(text: str) -> dict:
    """CONFIG_* of a fragment as Kconfig's merge reads it: the last value counts, "n" for "is not set"."""
    out = {}
    for line in text.splitlines():
        m = re.match(r"(CONFIG_\w+)=(.*)$", line)
        if m:
            out[m[1]] = m[2]
        m = re.match(r"# (CONFIG_\w+) is not set$", line)
        if m:
            out[m[1]] = "n"
    return out


def added(patch: str, path: str) -> str:
    """The lines a patch adds to one file."""
    text = (PATCHES / patch).read_text(encoding="utf-8")
    part = text.split("+++ b/%s\n" % path, 1)[1].split("\ndiff --git ", 1)[0]
    return "\n".join(line[1:] for line in part.split("\n") if line.startswith("+"))


RELEASE = options((UBOOT / "uboot.fragment").read_text(encoding="utf-8"))
DEV = (UBOOT / "uboot-dev.fragment").read_text(encoding="utf-8")


class SwitchesTest(unittest.TestCase):
    # Each step's option, and its value with the step off.
    STEPS = {"CONFIG_RGXX3_BUZZ_IN_BACKGROUND": "n",
             "CONFIG_ROCKCHIP_RK3568_EARLY_DCACHE": "n"}

    def test_every_step_is_on_and_can_be_taken_off_a_test_card(self) -> None:
        off = options("\n".join(line[3:] for line in DEV.splitlines() if line.startswith("#: ")))
        self.assertEqual(off, self.STEPS)
        for option, value in self.STEPS.items():
            self.assertIn(option, RELEASE)
            self.assertNotEqual(RELEASE[option], value, option)

    def test_a_test_card_has_every_step_unless_a_line_is_taken_in(self) -> None:
        self.assertEqual(set(options(DEV)) & set(self.STEPS), set())


class CacheTest(unittest.TestCase):
    def test_the_switch_leaves_nothing_behind_and_the_spl_never_has_it(self) -> None:
        text = (PATCHES / "0005-rockchip-rk3568-dcache-before-relocation.patch").read_text(encoding="utf-8")
        ifs = [line for line in text.splitlines() if line.startswith("+#if")]
        self.assertEqual(ifs, ["+#if !defined(CONFIG_XPL_BUILD) && defined(CONFIG_ROCKCHIP_RK3568_EARLY_DCACHE)"] * 2)
        # Tables larger than the room for them: the cache stays off until relocation, as before.
        self.assertIn("get_page_table_size() > EARLY_TLB_SIZE", text)


class PowerChipBusTest(unittest.TestCase):
    PATCH = "0902-rgxx3-i2c0-faster.patch"
    ON = options("\n".join(line[3:] for line in DEV.splitlines() if line.startswith("#+ ")))

    def test_no_card_has_it_yet(self) -> None:
        # A wrong bit on this bus is acknowledged like a right one, and the CPU's regulator is on it.
        for have in (RELEASE, options(DEV)):
            self.assertNotIn("CONFIG_DEVICE_TREE_INCLUDES", have)
        self.assertEqual(set(self.ON), {"CONFIG_CMD_I2C", "CONFIG_DEVICE_TREE_INCLUDES"})

    def test_the_named_file_keeps_to_fast_mode(self) -> None:
        name = self.ON["CONFIG_DEVICE_TREE_INCLUDES"].strip('"')
        dtsi = added(self.PATCH, "arch/arm/dts/" + name)
        hz = [int(v) for v in re.findall(r"clock-frequency = <(\d+)>;", dtsi)]
        self.assertEqual(hz, [375000])
        self.assertIn("&i2c0 {", dtsi)
        # U-Boot's driver gives SCL two equal halves; fast mode wants at least 1.3 us low.
        self.assertGreaterEqual(1e9 / hz[0] / 2, 1300)

    def test_a_failed_transfer_goes_back_to_100_khz(self) -> None:
        code = added(self.PATCH, "drivers/i2c/rk_i2c.c")
        self.assertIn("if (ret && i2c->speed > I2C_SPEED_STANDARD_RATE) {", code)
        self.assertEqual(code.count("ret = rockchip_i2c_xfer_once(i2c, msg, nmsgs);"), 2)


class SilentTest(unittest.TestCase):
    def test_a_release_card_prints_nothing_and_a_test_card_prints(self) -> None:
        self.assertEqual((RELEASE["CONFIG_SILENT_CONSOLE"], RELEASE["CONFIG_SILENT_U_BOOT_ONLY"]), ("y", "y"))
        self.assertEqual(options(DEV)["CONFIG_SILENT_CONSOLE"], "n")
        self.assertIn("#ifdef CONFIG_SILENT_CONSOLE\nsilent=1\n#endif",
                      added("0903-rgxx3-silent-console.patch", "board/anbernic/rgxx3_rk3566/rgxx3_rk3566.env"))

    def test_the_spl_stays_as_it_is(self) -> None:
        self.assertEqual(RELEASE["CONFIG_SPL_SILENT_CONSOLE"], "n")
        code = added("0903-rgxx3-silent-console.patch", "common/console.c")
        self.assertEqual(code.count("CONFIG_IS_ENABLED(SILENT_CONSOLE)"), 4)


HARNESS = """
#include <assert.h>
#include <stddef.h>
#define CONFIG_RGXX3_BUZZ_IN_BACKGROUND 1
#define GD_FLG_RELOC 1
enum { BOOTSTAGE_ID_NEED_RESET = 7, BOOTSTAGE_ID_BOOTM_START = 40 };
typedef unsigned long ulong;
struct udevice { int on; };
struct cyclic_info { int registered; };
static struct { unsigned long flags; } gd_, *gd = &gd_;
static ulong now;
static int stops;
static ulong get_timer(ulong base) { return now - base; }
static int pwm_set_enable(struct udevice *dev, unsigned int channel, int on)
{ (void)channel; dev->on = on; stops += !on; return 0; }
static void cyclic_unregister(struct cyclic_info *c) { c->registered = 0; }
%s
static struct udevice pwm;
static void start(void)
{ stops = 0; pwm.on = 1; buzz_pwm = &pwm; buzz_start = now; buzz_cyclic.registered = 1; }
#define STOPPED() assert(!pwm.on && stops == 1 && !buzz_cyclic.registered && !buzz_pwm)
#define RUNNING() assert(pwm.on && !stops && buzz_cyclic.registered && buzz_pwm)
int main(void)
{
	/* No buzz yet: nothing to stop, and before relocation nothing is looked at. */
	show_boot_progress(BOOTSTAGE_ID_BOOTM_START);
	board_quiesce_devices();
	assert(!stops);
	gd->flags = GD_FLG_RELOC;
	board_quiesce_devices();
	assert(!stops);

	/* The time is up. The cyclic function's first run is at once. */
	now = 5000; start();
	startup_buzz_poll(&buzz_cyclic); RUNNING();
	now += STARTUP_BUZZ_MS - 1;
	startup_buzz_poll(&buzz_cyclic); RUNNING();
	now += 1;
	startup_buzz_poll(&buzz_cyclic); STOPPED();
	board_quiesce_devices(); STOPPED();

	/* Earlier: bootm, Linux, hang(). Any other mark lets it run. */
	start(); show_boot_progress(3); show_boot_progress(-3); show_boot_progress(BOOTSTAGE_ID_NEED_RESET); RUNNING();
	show_boot_progress(BOOTSTAGE_ID_BOOTM_START); STOPPED();
	start(); show_boot_progress(-BOOTSTAGE_ID_NEED_RESET); STOPPED();
	start(); board_quiesce_devices(); STOPPED();
	return 0;
}
"""


class BuzzTest(unittest.TestCase):
    BOARD = added("0901-rgxx3-buzz-beside-the-card-read.patch", "board/anbernic/rgxx3_rk3566/rgxx3-rk3566.c")

    def test_the_motor_runs_well_under_half_a_second(self) -> None:
        self.assertEqual(re.findall(r"#define STARTUP_BUZZ_MS\s+(\d+)", self.BOARD), ["200"])
        self.assertIn('cyclic_register(&buzz_cyclic, startup_buzz_poll, 5000, "startup_buzz");', self.BOARD)
        # The step off, and the SPL: today's wait.
        self.assertIn("+#else\n+\tmdelay(STARTUP_BUZZ_MS);\n \tpwm_set_enable(dev, 0, 0);\n+#endif\n",
                      (PATCHES / "0901-rgxx3-buzz-beside-the-card-read.patch").read_text(encoding="utf-8"))

    def test_the_long_waits_let_it_stop(self) -> None:
        self.assertEqual(added("0901-rgxx3-buzz-beside-the-card-read.patch",
                               "drivers/mmc/dw_mmc.c").count("schedule();"), 2)
        self.assertIn("schedule();", added("0901-rgxx3-buzz-beside-the-card-read.patch", "common/cli_readline.c"))

    @unittest.skipUnless(CC, "no C compiler")
    def test_it_stops_in_time_and_at_every_way_out(self) -> None:
        code = self.BOARD[self.BOARD.index("#define STARTUP_BUZZ_MS"):]
        code = code[:code.index("#endif") + len("#endif")]
        with tempfile.TemporaryDirectory() as tmp:
            src, exe = Path(tmp) / "buzz.c", Path(tmp) / "buzz"
            src.write_text(HARNESS % code, encoding="utf-8")
            subprocess.run([CC, "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-o", str(exe), str(src)],
                           check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
