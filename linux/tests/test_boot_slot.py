#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""The RK3566 kernel's shorter start (docs/linux/DECISIONS.md, CU-BOOT-1S-KERNEL): the options taken
out, the boot slot of the SD card set up in one pass (patches 0120, 0121 and 0123) and the word for
the power chip's bus (0122). The patches' own C is taken out of them, compiled for this computer and
run against made-up cards, where there is a compiler. That the patches apply is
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
PADS = "0120-mmc-dw_mmc-rockchip-first-tuning-waits-for-the-pads.patch"
SWEEP = "0121-mmc-dw_mmc-rockchip-quick-sweep-before-the-full-one.patch"
BUS = "0122-i2c-rk3x-a-bus-speed-from-the-command-line.patch"
SLOT = "0123-arm64-dts-rockchip-rgxx3-boot-slot-in-one-pass.patch"
DRIVER = "drivers/mmc/host/dw_mmc-rockchip.c"
CC = shutil.which("cc") or shutil.which("gcc")


def patched(patch: str, path: str) -> str:
    """What a patch shows of one file as it leaves it: its context and the lines it adds."""
    text = (PATCHES / patch).read_text(encoding="utf-8")
    part = text.split("+++ b/%s\n" % path, 1)[1].split("\ndiff --git ", 1)[0]
    return "\n".join(line[1:] for line in part.split("\n") if line[:1] in ("+", " ")) + "\n"


def added(patch: str) -> str:
    text = (PATCHES / patch).read_text(encoding="utf-8")
    return "\n".join(line[1:] for line in text.split("\n") if re.match(r"\+(?!\+\+ )", line))


def block(text: str, start: str) -> str:
    """From the line that begins with START to the next "}" or "};" at the line's start."""
    begin = text.index("\n" + start) + 1
    return text[begin:begin + re.search(r"^\};?$", text[begin:], re.M).end()] + "\n"


class OptionsTest(unittest.TestCase):
    """linux.d/boot-small.fragment: what is out, and what must have stayed in."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.small = dict(kconfig.read_fragments([BOARD / "linux.d/boot-small.fragment"]))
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
        self.assertEqual(self.value("CONFIG_MODULES"), "y")
        # A person loads it before a mount: this kernel starts one fixed program in modprobe's place, and
        # no image has it. If that changes, the fragment's words about it have to change too.
        self.assertEqual(self.value("CONFIG_STATIC_USERMODEHELPER"), "y")
        self.assertEqual(list((LINUX / "board").rglob("usermode-helper")), [])
        self.assertIn('"modprobe\n# btrfs" first', (BOARD / "linux.d/boot-small.fragment").read_text(encoding="utf-8"))
        self.assertIn("CONFIG_MODPROBE=y", (LINUX / "board/common/busybox.fragment").read_text(encoding="utf-8"))

    def test_loop_devices_are_made_when_asked_for(self) -> None:
        self.assertEqual((self.value("CONFIG_BLK_DEV_LOOP"), self.value("CONFIG_BLK_DEV_LOOP_MIN_COUNT")), ("y", "0"))
        self.assertEqual(self.value("CONFIG_SQUASHFS"), "y")
        # The session asks /dev/loop-control and opens the number it is given.
        session = LINUX.parent / "rust/crates/thimsy-session/src"
        loop = re.sub(r"//[^\n]*", "", (session / "io/loop_device.rs").read_text(encoding="utf-8"))
        self.assertIn('both_ways("/dev/loop-control")', loop)
        self.assertIn("sys::free_loop(control)", loop)
        self.assertIn("ioctl(control.as_raw_fd(), LOOP_CTL_GET_FREE)",
                      (session / "io/sys/device.rs").read_text(encoding="utf-8"))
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

    def test_the_pads_driver_the_slot_waits_for_is_built_in(self) -> None:
        self.assertEqual(self.small["CONFIG_ROCKCHIP_IODOMAIN"], "y")


class SwitchesTest(unittest.TestCase):
    def test_only_the_boot_slot_has_the_new_ways(self) -> None:
        text = (PATCHES / SLOT).read_text(encoding="utf-8")
        self.assertEqual(re.findall(r"^\+\+\+ b/(\S+)$", text, re.M),
                         ["arch/arm64/boot/dts/rockchip/rk3566-anbernic-rgxx3.dtsi"])
        self.assertEqual(text.count("\n@@ "), 1)
        self.assertIn("\n \tpinctrl-0 = <&sdmmc0_bus4 ", text)
        self.assertIn("thimsy,io-domains = <&pmu_io_domains>;", added(SLOT))
        self.assertRegex(added(SLOT), r"thimsy,quick-sweep-ms = <\d+>;")

    def test_the_driver_reads_the_names_the_device_tree_writes(self) -> None:
        for patch, name in ((PADS, "thimsy,io-domains"), (SWEEP, "thimsy,quick-sweep-ms")):
            self.assertIn('"%s"' % name, added(patch))
            self.assertIn(name + " =", added(SLOT))

    def test_the_quick_timeout_is_no_shorter_than_the_specifications_share(self) -> None:
        # 150 ms for 40 tuning commands; and shorter than the full sweep's (patch 0046).
        ms = int(re.search(r"quick-sweep-ms = <(\d+)>", added(SLOT))[1])
        self.assertGreaterEqual(ms, 150 / 40)
        self.assertLess(ms, 15)

    def test_no_card_has_the_faster_bus_or_the_failing_sweep(self) -> None:
        # A wrong bit on this bus is acknowledged like a right one, and the CPU's regulator is on it.
        self.assertNotIn("clock-frequency", added(SLOT))
        words = ("i2c_rk3x.bus_hz", "dw_mmc_rockchip.fail_sweeps")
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

MMC = KERNEL + r"""
#define MMC_CAP_UHS_SDR12 1
#define MMC_CAP_UHS_SDR25 2
#define MMC_CAP_UHS_SDR50 4
#define MMC_CAP_UHS_SDR104 8
#define MMC_CAP_UHS_DDR50 16
struct mmc_host { u32 caps; unsigned int tuning_timeout_ms; };
struct dw_mci { struct device *dev; void *priv; struct mmc_host *mmc; };
struct platform_device { struct device dev; };

/* The pads' driver: there from pads_at on (us, -1: never) */
static struct platform_device pads_dev; static struct device_node pads_node;
static bool has_property, has_device; static long pads_at; static int refs;
static struct device_node *of_parse_phandle(struct device_node *n, const char *p, int i)
{ (void)n; (void)i; if (strcmp(p, "thimsy,io-domains") || !has_property) return NULL; refs++; return &pads_node; }
static void of_node_put(struct device_node *n) { if (n) refs--; }
static struct platform_device *of_find_device_by_node(struct device_node *n)
{ if (n != &pads_node || !has_device) return NULL; refs++; return &pads_dev; }
static void platform_device_put(struct platform_device *p) { if (p) refs--; }
static int locked;
static void device_lock(struct device *d) { (void)d; locked++; }
static void device_unlock(struct device *d) { (void)d; locked--; }
static bool device_is_bound(struct device *d) { CHECK(locked == 1); (void)d; return pads_at >= 0 && now_us >= pads_at; }
static ktime_t ktime_get(void) { return now_us; }
static s64 ktime_ms_delta(ktime_t a, ktime_t b) { return (a - b) / 1000; }
static void usleep_range(long a, long b) { (void)b; CHECK(!locked); now_us += a; }

/* The card: it answers in WIDTH degrees from FROM on, NEEDS ms after it was asked */
static int from, width, needs_ms, phase_now, asked, in_slot = 1;
static int rockchip_mmc_set_phase(struct dw_mci *h, bool sample, int degrees)
{ (void)h; CHECK(sample); CHECK(degrees >= 0 && degrees < 360); phase_now = degrees; return 0; }
static int mmc_send_tuning(struct mmc_host *mmc, u32 opcode, int *err)
{
	int limit = mmc->tuning_timeout_ms ? (int)mmc->tuning_timeout_ms : 15;
	(void)opcode; (void)err; asked++;
	if ((phase_now - from + 360) % 360 < width && needs_ms <= limit) { now_us += 25; return 0; }
	now_us += limit * 1000;
	return -ETIMEDOUT;
}
static int mmc_gpio_get_cd(struct mmc_host *mmc) { (void)mmc; return in_slot; }
"""

MMC_TESTS = r"""
static struct device dev; static struct mmc_host mmc;
static struct dw_mci_rockchip_priv_data priv;
static struct dw_mci host = { &dev, &priv, &mmc };

static void card(int f, int w, int ms, int quick)
{
	memset(&priv, 0, sizeof(priv)); memset(&mmc, 0, sizeof(mmc));
	priv.sample_clk = (struct clk *)&dev; priv.num_phases = 360; priv.quick_sweep_ms = quick;
	mmc.caps = MMC_CAP_UHS_SDR104;
	from = f; width = w; needs_ms = ms; asked = 0; now_us = 0; phase_now = -1; fail_sweeps = 0; in_slot = 1;
	has_property = has_device = false;
}
static int tune(void) { int ret = dw_mci_rk3288_execute_tuning(&host, 19); CHECK(!mmc.tuning_timeout_ms); return ret; }
static bool good(int phase) { return (phase - from + 360) % 360 < width; }
static int apart(int a, int b) { int d = abs(a - b) % 360; return d > 180 ? 360 - d : d; }
static const u32 SLOW = MMC_CAP_UHS_SDR25 | MMC_CAP_UHS_SDR12;

static void pads(bool property, bool device, long at)
{ card(244, 200, 0, 4); has_property = property; has_device = device; pads_at = at; refs = 0; }

int main(int argc, char **argv)
{
	int f, w, full, worst = 0; long quick_us, full_us;
	(void)argc; (void)argv;

	/* The RG ARC-D's card, tuned to 344: one quick sweep, a phase near the full one's, in less time */
	card(244, 200, 0, 0); CHECK(!tune()); full = phase_now; full_us = now_us; CHECK(asked > 100);
	card(244, 200, 0, 4); CHECK(!tune()); quick_us = now_us;
	CHECK(asked <= 36); CHECK(apart(phase_now, full) <= 10); CHECK(quick_us * 3 < full_us);
	CHECK(mmc.caps == MMC_CAP_UHS_SDR104);
	printf("sweep of the usual card on this model: %ld us full, %ld us quick\n", full_us, quick_us);

	/* Wherever the good phases lie: the phase is one of them, far from both ends, and where the full sweep puts it */
	for (w = 110; w <= 330; w += 10)
		for (f = 0; f < 360; f++) {
			card(f, w, 0, 0); CHECK(!tune()); full = phase_now;
			card(f, w, 0, 4); CHECK(!tune()); CHECK(asked <= 36);
			CHECK(good(phase_now)); CHECK(good((phase_now + w / 3) % 360)); CHECK(good((phase_now + 360 - w / 3) % 360));
			if (apart(phase_now, full) > worst) worst = apart(phase_now, full);
		}
	CHECK(worst <= 15);
	printf("quick and full sweep differ by %d degrees at most\n", worst);

	/* Every narrower card starts as well, with the full sweep if need be */
	for (w = 40; w < 110; w += 5)
		for (f = 0; f < 360; f += 7) { card(f, w, 0, 4); CHECK(!tune()); CHECK(good(phase_now)); }

	/* Too few good phases in the quick sweep: the full one decides */
	card(100, 60, 0, 4); CHECK(!tune()); CHECK(asked > 60); CHECK(good(phase_now)); CHECK(mmc.caps == MMC_CAP_UHS_SDR104);

	/* A card that answers after 6 ms: too late for the quick sweep, in time for the full one */
	card(244, 200, 6, 4); CHECK(!tune()); CHECK(good(phase_now)); CHECK(mmc.caps == MMC_CAP_UHS_SDR104);

	/* Every phase works: not believed at once, then as before */
	card(0, 360, 0, 4); CHECK(!tune()); CHECK(asked == 36 + 360); CHECK(phase_now == 0);

	/* No phase works: the core's second try finds a mode without tuning */
	card(0, 0, 0, 4); CHECK(tune() == -EIO); CHECK(mmc.caps == SLOW);

	/* The test word: 1 costs the quick sweep, 2 the fast modes; used up after that */
	card(244, 200, 0, 4); fail_sweeps = 1; CHECK(!tune()); CHECK(good(phase_now)); CHECK(mmc.caps == MMC_CAP_UHS_SDR104);
	card(244, 200, 0, 4); fail_sweeps = 2; CHECK(tune()); CHECK(mmc.caps == SLOW); CHECK(!fail_sweeps); CHECK(!tune());

	/* A card pulled out while it is tuned: the next one keeps the fast modes */
	card(0, 0, 0, 4); in_slot = 0; CHECK(tune()); CHECK(mmc.caps == MMC_CAP_UHS_SDR104);

	/* A slot that does not say whether a card is in it (no switch) */
	card(0, 0, 0, 4); in_slot = -ENOSYS; CHECK(tune()); CHECK(mmc.caps == SLOW);

	/* Any other slot, such as the Wi-Fi's: one full sweep, its modes and the test word left alone */
	card(0, 0, 0, 0); fail_sweeps = 1; CHECK(tune()); CHECK(mmc.caps == MMC_CAP_UHS_SDR104); CHECK(fail_sweeps == 1);

	/* The pads' driver: there already, 30 ms later, never, not named, no such device */
	pads(true, true, 0); CHECK(!tune()); quick_us = now_us; CHECK(!refs);
	pads(true, true, 30000); CHECK(!tune()); CHECK(now_us >= 30000 && now_us <= 32000 + quick_us); CHECK(!refs);
	pads(true, true, -1); CHECK(!tune()); CHECK(now_us >= 2000000 && now_us <= 2010000 + quick_us); CHECK(!refs);
	now_us = 0; CHECK(!tune()); CHECK(now_us == quick_us);	/* and only once */
	pads(false, true, -1); CHECK(!tune()); CHECK(now_us == quick_us); CHECK(!refs);
	pads(true, false, -1); CHECK(!tune()); CHECK(now_us == quick_us); CHECK(!refs);
	return failed;
}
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

    def test_the_boot_slots_tuning(self) -> None:
        text = patched(SWEEP, DRIVER)
        words = text[text.index("#define QUICK_SWEEP_PHASES"):text.index("module_param(fail_sweeps")]
        # The struct, with the word patch 0120 adds before this one's.
        parts = [words, block(text, "struct dw_mci_rockchip_priv_data {"),
                 block(patched(PADS, DRIVER), "static void dw_mci_rockchip_wait_for_pads("),
                 re.search(r"#define TUNING_ITERATION_TO_PHASE.*\\\n.*\n", text)[0]]
        parts += [block(text, start) for start in ("static int dw_mci_rk3288_sweep(",
                                                   "static void dw_mci_rockchip_no_tuned_modes(",
                                                   "static int dw_mci_rk3288_execute_tuning(")]
        out = self.run_c(MMC + "\n".join(parts) + MMC_TESTS)
        self.assertIn("quick and full sweep differ by", out)

    def test_the_word_for_the_power_chips_bus(self) -> None:
        text = patched(BUS, "drivers/i2c/busses/i2c-rk3x.c")
        self.run_c(I2C + "static unsigned int bus_hz[6];\n" + block(text, "static void rk3x_i2c_speed_word(") + I2C_TESTS)
        self.assertIn("\nstatic unsigned int bus_hz[6];\n", text)


if __name__ == "__main__":
    unittest.main()
