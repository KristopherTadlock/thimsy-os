#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""The RG Arc's panel woken with short waits (patch 0124; docs/linux/DECISIONS.md, CU-BOOT-1S-KERNEL-5)
and switched off with one wait or none at a restart (patch 0125; CU-RESTART-1).
The driver's own way through a wake-up is taken out of the patch, compiled for this computer and run
against a made-up panel, where there is a compiler. That the patch applies is test_kernel_patches.py's."""

from __future__ import annotations

import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import test_boot_slot as slot  # noqa: E402

PANEL = "0124-drm-panel-st7701-rg-arc-short-waits.patch"
OFF = "0125-drm-panel-st7701-rg-arc-short-switch-off-at-a-restart.patch"
DRIVER = "drivers/gpu/drm/panel/panel-sitronix-st7701.c"

KERNEL = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8;
#define ARRAY_SIZE(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define READ_ONCE(x) (x)
#define min(a, b) ((a) < (b) ? (a) : (b))
#define module_param(a, b, c) static const int a##_mode = c
#define module_param_array(a, b, c, d) static const int a##_mode = d
#define MODULE_PARM_DESC(a, b)
#define CHECK(c) do { if (!(c)) { printf("line %d: %s: %s\n", __LINE__, #c, said); failed = 1; } } while (0)
static int failed;
static char said[400];	/* what the panel saw, in order */
#define SAY(...) snprintf(said + strlen(said), sizeof(said) - strlen(said), __VA_ARGS__)

#define MIPI_DCS_SOFT_RESET 0x01
#define MIPI_DCS_EXIT_SLEEP_MODE 0x11
struct drm_panel { int dev; };
struct regulator_bulk_data { int consumer; };
struct st7701;
struct st7701_panel_desc { bool can_wake_fast; void (*gip_sequence)(struct st7701 *st7701); };
struct st7701 {
	struct drm_panel panel; const struct st7701_panel_desc *desc;
	struct regulator_bulk_data supplies[2]; int reset;
	unsigned int sleep_delay, sleep_out_ms; bool wake_fast;
};
#define panel_to_st7701(p) ((struct st7701 *)(p))
#define dev_info(d, ...) ((void)(d))
#define ST7701_WRITE(s, cmd, ...) SAY("%s ", (cmd) == MIPI_DCS_SOFT_RESET ? "swreset" : \
	(cmd) == MIPI_DCS_ENTER_SLEEP_MODE ? "slpin" : "slpout")
#define st7701_switch_cmd_bkx(s, a, b) SAY("end ")
static void msleep(unsigned int ms) { SAY("%u ", ms); }
enum { SYSTEM_RUNNING, SYSTEM_POWER_OFF, SYSTEM_RESTART, SYSTEM_SUSPEND } system_state;
#define MIPI_DCS_ENTER_SLEEP_MODE 0x10
#define min_t(t, a, b) min((t)(a), (t)(b))
static void gpiod_set_value(int g, int v) { (void)g; SAY("%s ", v ? "run" : "reset"); }
static int enable_fails;
static int regulator_is_enabled(int state) { return state; }	/* below 0: it cannot say */
static int regulator_bulk_enable(int n, struct regulator_bulk_data *s)
{ if (enable_fails) return -5; SAY("on "); while (n--) s[n].consumer = 1; return 0; }
static void regulator_bulk_disable(int n, struct regulator_bulk_data *s) { SAY("off "); while (n--) s[n].consumer = 0; }
"""

TESTS = r"""
static const struct st7701_panel_desc arc = { true, rg_arc_gip_sequence }, other = { false, NULL };
#define LONG "reset on 20 run 150 swreset 5 slpout 200 settings "
static const char *wake(const struct st7701_panel_desc *desc, int vcc, int iovcc)
{
	struct st7701 p = { .desc = desc, .supplies = { { vcc }, { iovcc } }, .sleep_delay = 200 };

	said[0] = 0;
	CHECK(st7701_prepare(&p.panel) == (enable_fails ? -5 : 0));
	return said;
}
int main(void)
{
	/* As it comes: today's waits, 495 ms, whatever the supply was */
	CHECK(!strcmp(wake(&arc, 0, 0), LONG "slpout 120 end "));
	CHECK(!strcmp(wake(&arc, 1, 1), LONG "slpout 120 end "));
	CHECK(!strcmp(wake(&other, 0, 0), LONG "end "));

	/* Switched on: one sleep out, no reset by command, and only from a supply that was off */
	rg_arc_short_waits = true;
	CHECK(!strcmp(wake(&arc, 0, 0), "reset on 20 run 10 settings slpout 120 end "));
	CHECK(!strcmp(wake(&arc, 1, 1), LONG "slpout 120 end "));
	CHECK(!strcmp(wake(&arc, 1, 0), LONG "slpout 120 end "));
	CHECK(!strcmp(wake(&arc, 0, 1), LONG "slpout 120 end "));
	CHECK(!strcmp(wake(&arc, -22, 0), LONG "slpout 120 end "));

	/* No other panel of this driver follows the switch */
	CHECK(!strcmp(wake(&other, 0, 0), LONG "end "));

	/* The waits changed while the system runs, and a slip of the finger */
	rg_arc_short_ms[0] = 5; rg_arc_short_ms[1] = 30; rg_arc_short_ms[2] = 150;
	CHECK(!strcmp(wake(&arc, 0, 0), "reset on 5 run 30 settings slpout 150 end "));
	rg_arc_short_ms[2] = 1200000;
	CHECK(!strcmp(wake(&arc, 0, 0), "reset on 5 run 30 settings slpout 500 end "));

	/* Off again: the next wake-up of the same panel has all its waits */
	struct st7701 p = { .desc = &arc, .sleep_delay = 200 };
	CHECK(!st7701_prepare(&p.panel) && p.wake_fast);
	rg_arc_short_waits = false;
	p.supplies[0].consumer = p.supplies[1].consumer = 0;
	said[0] = 0;
	CHECK(!st7701_prepare(&p.panel) && !strcmp(said, LONG "slpout 120 end "));

	/* A supply that does not come on ends the wake-up, as before */
	enable_fails = 1;
	CHECK(!strcmp(wake(&arc, 0, 0), "reset "));

	/* Both files can be written while the system runs, by root alone */
	CHECK(rg_arc_short_waits_mode == 0644 && rg_arc_short_ms_mode == 0644);
	return failed;
}
"""

OFF_TESTS = r"""
static const struct st7701_panel_desc arc = { true, rg_arc_gip_sequence }, other = { false, NULL };
#define BOTH "slpin 200 reset 200 off "
static struct st7701 p;
static const char *off(const struct st7701_panel_desc *desc, int state, int ms)
{
	p = (struct st7701){ .desc = desc, .supplies = { { 1 }, { 1 } }, .sleep_delay = 200 };
	system_state = state;
	rg_arc_restart_off_ms = ms;
	said[0] = 0;
	CHECK(!st7701_unprepare(&p.panel));
	CHECK(!p.supplies[0].consumer && !p.supplies[1].consumer);
	return said;
}
int main(void)
{
	/* As it comes: both waits, at a restart too */
	CHECK(rg_arc_restart_off_ms == -1);
	CHECK(!strcmp(off(&arc, SYSTEM_RESTART, -1), BOTH));
	CHECK(!strcmp(off(&arc, SYSTEM_RUNNING, -1), BOTH));

	/* One wait, the data sheet's, or none; the commands and their order stay */
	CHECK(!strcmp(off(&arc, SYSTEM_RESTART, 120), "slpin 120 reset off "));
	CHECK(!strcmp(off(&arc, SYSTEM_RESTART, 0), "slpin reset off "));

	/* A power off, the screen's time-out and sleep are no restart */
	CHECK(!strcmp(off(&arc, SYSTEM_POWER_OFF, 0), BOTH));
	CHECK(!strcmp(off(&arc, SYSTEM_RUNNING, 0), BOTH));
	CHECK(!strcmp(off(&arc, SYSTEM_SUSPEND, 0), BOTH));

	/* No other panel of this driver follows the parameter */
	CHECK(!strcmp(off(&other, SYSTEM_RESTART, 0), BOTH));

	/* A slip of the finger is never longer than today */
	CHECK(!strcmp(off(&arc, SYSTEM_RESTART, 1200000), "slpin 200 reset off "));
	CHECK(!strcmp(off(&arc, SYSTEM_RESTART, -7), BOTH));
	CHECK(rg_arc_restart_off_ms_mode == 0644);

	/* With the short wake-up (0124): a restart's switch-off leaves the supply off, which is
	 * what the next wake-up asks for; with either one alone the other keeps its waits */
	for (int ms = -1; ms <= 120; ms += ms < 0 ? 1 : 120) {
		for (int fast = 0; fast < 2; fast++) {
			off(&arc, SYSTEM_RESTART, ms);
			system_state = SYSTEM_RUNNING;
			rg_arc_short_waits = fast;
			said[0] = 0;
			CHECK(!st7701_prepare(&p.panel));
			CHECK(!strcmp(said, fast ? "reset on 20 run 10 settings slpout 120 end " :
				      "reset on 20 run 150 swreset 5 slpout 200 settings slpout 120 end "));
		}
	}
	return failed;
}
"""


class PanelTest(unittest.TestCase):
    def test_off_on_every_card(self) -> None:
        self.assertIn("\nstatic bool rg_arc_short_waits;\n", "\n" + slot.added(PANEL))
        self.assertNotIn("rg_arc_short", (slot.LINUX / "tools/fit.py").read_text(encoding="utf-8"))
        script = (slot.BOARD / "post-image.d/25-boot-img.sh").read_text(encoding="utf-8")
        for line in script.splitlines():
            if "rg_arc_short" in line:
                self.assertTrue(line.startswith("#"), line)
        self.assertRegex(script, r'(?m)^#DEV_BOOTARGS="\$DEV_BOOTARGS panel_sitronix_st7701\.rg_arc_short_waits=1"$')

    def test_the_switch_off_is_off_on_every_card(self) -> None:
        self.assertIn("\nstatic int rg_arc_restart_off_ms = -1;\n", slot.added(OFF))
        script = (slot.BOARD / "post-image.d/25-boot-img.sh").read_text(encoding="utf-8")
        self.assertRegex(script, r'(?m)^#DEV_BOOTARGS="\$DEV_BOOTARGS panel_sitronix_st7701\.rg_arc_restart_off_ms=120"$')

    def test_only_the_rg_arcs_description_allows_it(self) -> None:
        text = (slot.PATCHES / PANEL).read_text(encoding="utf-8")
        self.assertEqual(slot.added(PANEL).count(".can_wake_fast = true"), 1)
        hunk = text[text.rindex("\n@@ "):]
        self.assertIn("\n static const struct st7701_panel_desc rg_arc_desc = {\n", hunk)
        self.assertIn("\n+\t.can_wake_fast = true,\n", hunk)

    def wake_up(self) -> str:
        """The wake-up as patch 0124 leaves it, for this computer."""
        text = slot.patched(PANEL, DRIVER)
        words = text[text.index("static bool rg_arc_short_waits;"):text.index("static inline struct st7701 *panel_to")]
        # The patch shows the start of one sequence and the end of the other.
        first = re.search(r"\n(\tif \(!st7701->wake_fast\) \{\n.*?\n\t\}\n)", text, re.S)[1]
        last = re.search(r"\n(\tST7701_WRITE\(st7701, MIPI_DCS_EXIT_SLEEP_MODE, 0x00\);\n\tmsleep\(.*?\);\n)\}", text)[1]
        prepare = text[text.index("static bool st7701_can_wake_fast("):]
        prepare = prepare[:re.search(r"st7701->desc->gip_sequence\(st7701\);\n", prepare).end()]
        return "\n".join([KERNEL, words,
                          "static void st7701_init_sequence(struct st7701 *st7701)\n{\n%s\tSAY(\"settings \");\n}" % first,
                          "static void rg_arc_gip_sequence(struct st7701 *st7701)\n{\n%s}" % last,
                          prepare + "\n\tst7701_switch_cmd_bkx(st7701, false, 0);\n\treturn 0;\n}"])

    @unittest.skipUnless(slot.CC, "no C compiler")
    def test_a_wake_up(self) -> None:
        self.run_c(self.wake_up() + TESTS)

    @unittest.skipUnless(slot.CC, "no C compiler")
    def test_a_switch_off(self) -> None:
        text = slot.patched(OFF, DRIVER)
        word = re.search(r"\nstatic int rg_arc_restart_off_ms = -1;\nmodule_param\(.*\n", text)[0]
        # The patch leaves four lines of a comment out between its last two parts.
        first = text[text.index("static void st7701_off_waits("):text.index("\n\t/**\n\t * During the Resetting")]
        last = text[text.index("\tif (reset_ms)\n"):]
        last = last[:last.index("\n}\n") + 3]
        self.run_c(self.wake_up() + word + first + "\n" + last + OFF_TESTS)

    def run_c(self, source: str) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            c, exe = Path(tmp) / "t.c", Path(tmp) / "t"
            c.write_text(source, encoding="utf-8")
            subprocess.run([slot.CC, "-std=gnu11", "-Wall", "-Wno-unused", "-Werror", "-O1", "-o", str(exe), str(c)],
                           check=True)
            done = subprocess.run([str(exe)], stdout=subprocess.PIPE, universal_newlines=True)
        self.assertEqual(done.returncode, 0, done.stdout)


if __name__ == "__main__":
    unittest.main()
