#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""The RK3566 kernel's shorter start (docs/linux/DECISIONS.md, CU-BOOT-1S-KERNEL): the options taken
out, and the word for the power chip's bus (patch 0122), whose own C is taken out of it, compiled for
this computer and run, where there is a compiler. That the patches apply is
test_kernel_patches.py's."""

from __future__ import annotations

import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(LINUX / "tools" / "thimsy-import"))

from thimsy_import import kconfig  # noqa: E402

BOARD = LINUX / "board/rk3566"
PATCHES = LINUX / "gpl/board/rk3566/linux/patches"
BUS = "0122-i2c-rk3x-a-bus-speed-from-the-command-line.patch"
CC = shutil.which("cc") or shutil.which("gcc")


def patched(patch: str, path: str) -> str:
    """What a patch shows of one file as it leaves it: its context and the lines it adds."""
    text = (PATCHES / patch).read_text(encoding="utf-8")
    part = text.split("+++ b/%s\n" % path, 1)[1].split("\ndiff --git ", 1)[0]
    return "\n".join(line[1:] for line in part.split("\n") if line[:1] in ("+", " ")) + "\n"


def block(text: str, start: str) -> str:
    """From the line that begins with START to the next "}" or "};" at the line's start."""
    begin = text.index("\n" + start) + 1
    return text[begin:begin + re.search(r"^\};?$", text[begin:], re.M).end()] + "\n"


class OptionsTest(unittest.TestCase):
    """linux.d/boot-small.fragment: what is out, and what must have stayed in."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.release = dict(kconfig.read_fragments(kconfig.fragment_files(BOARD / "linux.d")))
        cls.dev = dict(kconfig.read_fragments([BOARD / "linux-dev.fragment"]))
        cls.base = (LINUX / "gpl/generated/rk3566/linux/config").read_text(encoding="utf-8")

    def value(self, option: str) -> str:
        """A release kernel's value: the fragments' over ROCKNIX's."""
        if option in self.release:
            return self.release[option]
        m = re.search(r"^%s=(.*)$" % option, self.base, re.M)
        return m[1] if m else "n"

    def test_the_random_generators_self_test_is_out(self) -> None:
        # Off, not a module: what asks for "jitterentropy_rng" is only the other one.
        self.assertEqual((self.value("CONFIG_CRYPTO_DRBG"), self.value("CONFIG_CRYPTO_JITTERENTROPY")), ("n", "n"))
        self.assertEqual(self.value("CONFIG_CRYPTO_FIPS"), "n")

    def test_bluetooth_wpa3_and_encrypted_shares_keep_their_ciphers(self) -> None:
        for option in ("ECDH", "CMAC", "AES", "ECB", "GCM", "CCM", "HMAC", "MD5", "SHA256", "SHA512",
                       "USER_API_HASH", "USER_API_SKCIPHER", "USER_API_AEAD", "RNG"):
            self.assertEqual(self.value("CONFIG_CRYPTO_" + option), "y", option)

    def test_btrfs_is_still_there_as_a_module(self) -> None:
        self.assertEqual(self.value("CONFIG_BTRFS_FS"), "m")
        # The kernel loads it itself at a mount.
        self.assertEqual(self.value("CONFIG_MODULES"), "y")
        self.assertIn("CONFIG_MODPROBE=y", (LINUX / "board/common/busybox.fragment").read_text(encoding="utf-8"))

    def test_loop_devices_are_made_when_asked_for(self) -> None:
        self.assertEqual((self.value("CONFIG_BLK_DEV_LOOP"), self.value("CONFIG_BLK_DEV_LOOP_MIN_COUNT")), ("y", "0"))
        self.assertEqual(self.value("CONFIG_SQUASHFS"), "y")
        # The session asks /dev/loop-control and opens the number it is given.
        loop = (LINUX / "src/thimsy-session/src/io/Loop.cpp").read_text(encoding="utf-8")
        self.assertIn("LOOP_CTL_GET_FREE", loop)
        self.assertNotRegex(loop, r'"/dev/loop[0-9]')

    def test_no_ram_disk_and_nobody_asks_for_one(self) -> None:
        self.assertEqual(self.value("CONFIG_BLK_DEV_RAM"), "n")
        self.assertNotIn("/dev/ram", (LINUX / "tools/fit.py").read_text(encoding="utf-8"))

    def test_debugfs_is_on_test_cards_only(self) -> None:
        self.assertEqual(self.value("CONFIG_DEBUG_FS"), "n")
        self.assertEqual((self.dev.get("CONFIG_DEBUG_FS"), self.dev.get("CONFIG_DEBUG_FS_ALLOW_ALL")), ("y", "y"))

    def test_no_program_of_a_release_card_reads_debugfs(self) -> None:
        for path in sorted((LINUX / "board").rglob("rootfs-overlay/**/*")):
            if path.is_file():
                self.assertNotIn(b"/sys/kernel/debug", path.read_bytes(), str(path))


class SwitchesTest(unittest.TestCase):
    def test_no_card_has_the_faster_bus(self) -> None:
        # A wrong bit on this bus is acknowledged like a right one, and the CPU's regulator is on it.
        words = ("i2c_rk3x.bus_hz",)
        script = (BOARD / "post-image.d/25-boot-img.sh").read_text(encoding="utf-8")
        live = "\n".join(line for line in script.splitlines() if not line.lstrip().startswith("#"))
        for word in words:
            self.assertNotIn(word, (LINUX / "tools/fit.py").read_text(encoding="utf-8"))
            self.assertNotIn(word, live)
            # Its line for a test card.
            self.assertRegex(script, r'(?m)^#DEV_BOOTARGS="\$DEV_BOOTARGS %s=\d+"$' % re.escape(word))


# What the patches' functions use of the kernel, for this computer.
KERNEL = r"""
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint32_t u32; typedef long long s64, ktime_t;
struct clk;
struct device_node { int nr; };
struct device { struct device_node *of_node; };
#define module_param(a, b, c)
#define module_param_array(a, b, c, d)
#define MODULE_PARM_DESC(a, b)
#define GFP_KERNEL 0
#define kmalloc_objs(v, n) malloc(sizeof(v) * (n))
#define kfree free
#define IS_ERR(p) (!(p))
#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#define ARRAY_SIZE(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define min(a, b) ((a) < (b) ? (a) : (b))
static int quiet = 1;
#define dev_err(d, ...) do { (void)(d); if (!quiet) printf(__VA_ARGS__); } while (0)
#define dev_warn dev_err
#define dev_info dev_err
#define dev_dbg(d, ...) do { (void)(d); } while (0)
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); failed = 1; } } while (0)
static int failed;
static long now_us;	/* the time on this made-up device */
"""

I2C = KERNEL + r"""
#define I2C_MAX_STANDARD_MODE_FREQ 100000
#define I2C_MAX_FAST_MODE_FREQ 400000
struct i2c_timings { u32 bus_freq_hz, scl_rise_ns, scl_fall_ns; };
static int of_alias_get_id(struct device_node *n, const char *s) { CHECK(!strcmp(s, "i2c")); return n->nr; }
"""

I2C_TESTS = r"""
static struct i2c_timings bus(int nr, unsigned int word)
{
	struct device_node node = { nr }; struct device dev = { &node };
	struct i2c_timings t = { 100000, 1000, 300 };
	bus_hz[0] = word;
	rk3x_i2c_speed_word(&dev, &t);
	return t;
}
int main(void)
{
	struct i2c_timings t;
	/* No word: the device tree's speed */
	t = bus(0, 0); CHECK(t.bus_freq_hz == 100000 && t.scl_rise_ns == 1000);
	/* The word: fast mode with fast mode's edges, on the power chip's bus only */
	t = bus(0, 400000); CHECK(t.bus_freq_hz == 400000 && t.scl_rise_ns == 300 && t.scl_fall_ns == 300);
	t = bus(1, 400000); CHECK(t.bus_freq_hz == 100000 && t.scl_rise_ns == 1000);
	/* A bus without a number, or one past the list */
	t = bus(-ENODEV, 400000); CHECK(t.bus_freq_hz == 100000);
	t = bus(6, 400000); CHECK(t.bus_freq_hz == 100000);
	/* Not a speed the chips take: nothing changes */
	t = bus(0, 1000000); CHECK(t.bus_freq_hz == 100000 && t.scl_rise_ns == 1000);
	t = bus(0, 400); CHECK(t.bus_freq_hz == 100000 && t.scl_rise_ns == 1000);
	/* The standard speed keeps the standard edges */
	t = bus(0, 100000); CHECK(t.bus_freq_hz == 100000 && t.scl_rise_ns == 1000);
	return failed;
}
"""


@unittest.skipUnless(CC, "no C compiler")
class DriverTest(unittest.TestCase):
    def run_c(self, source: str) -> str:
        with tempfile.TemporaryDirectory() as tmp:
            c, exe = Path(tmp) / "t.c", Path(tmp) / "t"
            c.write_text(source, encoding="utf-8")
            subprocess.run([CC, "-std=gnu11", "-Wall", "-Wno-maybe-uninitialized", "-Wno-unused",
                            "-Werror", "-O1", "-o", str(exe), str(c)], check=True)
            done = subprocess.run([str(exe)], stdout=subprocess.PIPE, universal_newlines=True)
        self.assertEqual(done.returncode, 0, done.stdout)
        return done.stdout

    def test_the_word_for_the_power_chips_bus(self) -> None:
        text = patched(BUS, "drivers/i2c/busses/i2c-rk3x.c")
        self.run_c(I2C + "static unsigned int bus_hz[6];\n" + block(text, "static void rk3x_i2c_speed_word(") + I2C_TESTS)
        self.assertIn("\nstatic unsigned int bus_hz[6];\n", text)


if __name__ == "__main__":
    unittest.main()
