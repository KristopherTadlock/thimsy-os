"""RK3566 deep sleep (catch-up package DEEPSLEEP, item Y-1c; decision 18): the pm-config
driver patch, the ARC device-tree patch and its source in board/rk3566/dts/, the kernel
option, and the family hook's deep request. Nothing here builds a kernel; the patches are
checked as text (licence and provenance lines, hunk line counts) and against each other.
"""
from __future__ import annotations

import json
import re
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
PATCHES = LINUX / "gpl" / "board" / "rk3566" / "linux" / "patches"
DRIVER = PATCHES / "0102-soc-rockchip-pm-config.patch"
DTS_PATCH = PATCHES / "0900-arm64-dts-rockchip-rg-arc-bl31-suspend.patch"
DTSI = LINUX / "board" / "rk3566" / "dts" / "rk3566-anbernic-rg-arc-suspend.dtsi"
KERNEL_FRAGMENT = LINUX / "board" / "rk3566" / "linux.d" / "40-deepsleep.fragment"
HOOK = LINUX / "board" / "rk3566" / "common" / "rootfs-overlay" / "usr" / "share" / "thimsy" / \
    "family" / "rk3566" / "hook"
HW_FRAGMENT = LINUX / "configs" / "fragments" / "hw-rk3566.fragment"

HUNK_RE = re.compile(r"^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@")


def file_diffs(text):
    """{path: [lines of its hunks]} of a git-style patch (b/ paths)."""
    out = {}
    cur = None
    for line in text.split("\n"):
        if line.startswith("+++ b/"):
            cur = line[len("+++ b/"):]
            out[cur] = []
        elif cur is not None and not line.startswith("diff --git ") and not line.startswith("--- "):
            out[cur].append(line)
    return out


def new_file(text, path):
    """The body of a file the patch creates."""
    lines = file_diffs(text)[path]
    hunk = lines[0]
    m = HUNK_RE.match(hunk)
    assert m and m.group(1) == "0", hunk
    count = int(m.group(4) or 1)
    body = [ln[1:] for ln in lines[1:1 + count]]
    assert all(ln.startswith("+") for ln in lines[1:1 + count])
    return "\n".join(body) + "\n"


class PatchFormatTest(unittest.TestCase):
    def test_each_patch_has_licence_provenance_and_consistent_hunks(self):
        patches = sorted(PATCHES.glob("*.patch"))
        self.assertIn(DRIVER, patches)
        self.assertIn(DTS_PATCH, patches)
        for p in patches:
            with self.subTest(patch=p.name):
                raw = p.read_bytes()
                self.assertNotIn(b"\r", raw)
                text = raw.decode("utf-8")
                first = text.split("\n", 1)[0]
                self.assertTrue(first.startswith("SPDX-License-Identifier: "), first)
                self.assertRegex(text, r"(?m)^(Thimsy-Provenance|Thimsy-Import-Provenance): \S")
                self.assertRegex(text, r"(?m)^Subject: \[PATCH\] ")
                self.check_hunks(text)

    def check_hunks(self, text):
        lines = text.split("\n")
        i = 0
        hunks = 0
        while i < len(lines):
            m = HUNK_RE.match(lines[i])
            if not m:
                i += 1
                continue
            hunks += 1
            old = int(m.group(2) or 1)
            new = int(m.group(4) or 1)
            i += 1
            while old or new:
                ln = lines[i]
                if ln.startswith(" ") or ln == "":
                    old -= 1
                    new -= 1
                elif ln.startswith("-"):
                    old -= 1
                elif ln.startswith("+"):
                    new -= 1
                elif ln.startswith("\\"):
                    pass
                else:
                    self.fail("hunk ends early at %r" % ln)
                self.assertGreaterEqual(old, 0)
                self.assertGreaterEqual(new, 0)
                i += 1
        self.assertGreater(hunks, 0)


class DriverTest(unittest.TestCase):
    def setUp(self):
        self.text = DRIVER.read_text(encoding="utf-8")
        self.c = new_file(self.text, "drivers/soc/rockchip/rockchip-pm-config.c")

    def test_kconfig_makefile_and_source_agree(self):
        diffs = file_diffs(self.text)
        self.assertIn("+config ROCKCHIP_PM_CONFIG", diffs["drivers/soc/rockchip/Kconfig"])
        self.assertIn("+obj-$(CONFIG_ROCKCHIP_PM_CONFIG) += rockchip-pm-config.o",
                      diffs["drivers/soc/rockchip/Makefile"])
        self.assertTrue(self.c.startswith("// SPDX-License-Identifier: GPL-2.0-only\n"))

    def test_driver_reads_what_the_dtsi_sets(self):
        dtsi = DTSI.read_text(encoding="utf-8")
        compat = re.search(r'compatible = "([^"]+)"', dtsi).group(1)
        self.assertIn('.compatible = "%s"' % compat, self.c)
        for prop in re.findall(r"^\s*(rockchip,[a-z-]+) = <", dtsi, re.M):
            with self.subTest(prop=prop):
                self.assertIn('"%s"' % prop, self.c)

    def test_sip_calls(self):
        # Rockchip's SIP_SUSPEND_MODE sub-calls: mode 1, wake sources 2, debug 5, Linux state 9.
        for name, val in (("RK_PM_SUSPEND_MODE_CONFIG", "0x01"), ("RK_PM_WKUP_SOURCE_CONFIG", "0x02"),
                          ("RK_PM_SUSPEND_DEBUG_ENABLE", "0x05"), ("RK_PM_LINUX_PM_STATE", "0x09")):
            with self.subTest(call=name):
                self.assertRegex(self.c, r"#define %s\s+%s\n" % (name, val))
        self.assertIn("ROCKCHIP_SIP_SUSPEND_MODE", self.c)
        self.assertIn("pm_suspend_target_state", self.c)
        self.assertIn("SMCCC_RET_NOT_SUPPORTED", self.c)

    def test_bl31_hears_nothing_of_s2idle(self):
        # Suspend-to-idle never enters BL31's system suspend, so its settings are none of its business.
        prepare = self.c[self.c.index("static int rk_pm_config_prepare("):self.c.index("static int rk_pm_config_probe(")]
        guard = prepare.index("if (state != PM_SUSPEND_MEM)\n\t\treturn 0;")
        self.assertLess(guard, prepare.index("rk_pm_config_send(pc)"))
        self.assertEqual(self.c.count("\n"), int(re.search(r"rockchip-pm-config\.c \| (\d+) \+",
                                                              self.text).group(1)))


class UsbHostClockTest(unittest.TestCase):
    """The four USB 2.0 host controllers name usb2phy1's 480 MHz clock (0107): their suspend callbacks
    read registers that need it."""

    def test_all_four_nodes_get_the_phy_clock_last(self):
        text = (PATCHES / "0107-arm64-dts-rockchip-rk356x-usb2-host-phy-clock.patch").read_text(encoding="utf-8")
        lines = file_diffs(text)["arch/arm64/boot/dts/rockchip/rk356x-base.dtsi"]
        added = [ln for ln in lines if ln.startswith("+")]
        self.assertEqual(added, ["+\t\t\t <&cru PCLK_USB>, <&usb2phy1>;"] * 4)
        self.assertEqual([ln for ln in lines if ln.startswith("-") and ln.strip("-")],
                         ["-\t\t\t <&cru PCLK_USB>;"] * 4)
        context = "\n".join(lines)
        for irq in (130, 131, 133, 134):   # host0 EHCI, OHCI, host1 EHCI, OHCI
            self.assertIn("GIC_SPI %d " % irq, context)


class PowerKeyTest(unittest.TestCase):
    def test_a_press_while_the_device_falls_asleep_ends_the_suspend(self):
        text = (PATCHES / "0108-input-rk805-pwrkey-press-ends-a-suspend.patch").read_text(encoding="utf-8")
        lines = file_diffs(text)["drivers/input/misc/rk805-pwrkey.c"]
        self.assertIn("+#include <linux/pm_wakeup.h>", lines)
        wake = lines.index("+\tpm_wakeup_hard_event(pwr->dev.parent);")
        self.assertLess(wake, lines.index(" \tinput_report_key(pwr, KEY_POWER, 1);"))
        self.assertIn(" static irqreturn_t pwrkey_fall_irq(int irq, void *_pwr)", lines[:wake])


class DeviceTreeTest(unittest.TestCase):
    def test_patch_carries_the_board_dtsi_byte_for_byte(self):
        text = DTS_PATCH.read_text(encoding="utf-8")
        body = new_file(text, "arch/arm64/boot/dts/rockchip/rk3566-anbernic-rg-arc-suspend.dtsi")
        self.assertEqual(body, DTSI.read_text(encoding="utf-8"))

    def test_both_arcs_include_it(self):
        text = DTS_PATCH.read_text(encoding="utf-8")
        hunk = file_diffs(text)["arch/arm64/boot/dts/rockchip/rk3566-anbernic-rg-arc.dtsi"]
        self.assertIn('+#include "rk3566-anbernic-rg-arc-suspend.dtsi"', hunk)
        self.assertIn(' #include "rk3566-anbernic-rgxx3.dtsi"', hunk)

    def test_values(self):
        dtsi = DTSI.read_text(encoding="utf-8")
        mode = int(re.search(r"rockchip,sleep-mode-config = <(0x[0-9a-f]+)>", dtsi).group(1), 16)
        wake = int(re.search(r"rockchip,wakeup-config = <(0x[0-9a-f]+)>", dtsi).group(1), 16)
        # Rockchip's rockchip-rk3568.h bits: CENTER_OFF 2, ARMOFF_LOGOFF 3, PMIC_LP 5,
        # HW_PLLS_OFF 6, PMUALIVE_32K 7, OSC_DIS 8, 32K_PVTM 10; GPIO_WKUP_EN 4.
        self.assertEqual(mode, sum(1 << b for b in (2, 3, 5, 6, 7, 8, 10)))
        self.assertEqual(wake, 1 << 4)
        self.assertNotIn("/dts-v1/", dtsi)  # included after rk3566-anbernic-rg-arc.dtsi's own


class BuildSettingsTest(unittest.TestCase):
    def test_kernel_option_built_in(self):
        text = KERNEL_FRAGMENT.read_text(encoding="utf-8")
        self.assertIn("\nCONFIG_ROCKCHIP_PM_CONFIG=y\n", text)
        self.assertIn("\nCONFIG_SUSPEND=y\n", text)

    def test_hw_fragment_applies_the_family_patches(self):
        # Since Phase 2a the generated fragment names them, after ROCKNIX's series (thimsy-import
        # adds gpl/board/<family>/linux/patches); hw-rk3566.fragment no longer sets the option.
        text = (HW_FRAGMENT.parents[2] / "generated/rk3566/defconfig.fragment").read_text(encoding="utf-8")
        m = re.search(r'^BR2_LINUX_KERNEL_PATCH="([^"]*)"', text, re.M)
        self.assertIsNotNone(m)
        self.assertEqual("$(BR2_EXTERNAL_THIMSY_PATH)/gpl/board/rk3566/linux/patches", m.group(1).split()[-1])
        self.assertNotRegex(HW_FRAGMENT.read_text(encoding="utf-8"), r"(?m)^BR2_LINUX_KERNEL_PATCH=")

    def test_hook_still_asks_for_deep(self):
        text = HOOK.read_text(encoding="utf-8")
        sleep_pre = text[text.index("sleep-pre)"):text.index("sleep-post)")]
        self.assertIn("echo deep >", sleep_pre)
        self.assertIn("/sys/power/mem_sleep", sleep_pre)

    def test_the_arcs_sleep_in_s2idle_until_deep_is_seen_to_wake_them(self):
        # Deep is this one word in the device file, and here, once TEST-PLAN.md's rounds (DEEPSLEEP) have
        # passed on that device (CU-ARCD-SLEEP-14); back is the word s2idle.
        # The first ARC-D wakes from s2idle with kernel patch 0107 (CU-ARCD-SLEEP-1 and 2). "none", for a
        # device that no suspend wakes (sleep_plan_test.cpp, NoneTurnsEverythingOffWithoutASuspend), caps
        # the clocks with the hook's profile, which has to be there.
        self.assertIn("perf-powersave", HOOK.read_text(encoding="utf-8").split("# thimsy-hook-actions:")[1].split("\n")[0])
        for dev in ("anbernic-rg-arc-d", "anbernic-rg-arc-s"):
            doc = json.loads((LINUX / "board/rk3566/devices" / (dev + ".json")).read_text(encoding="utf-8"))
            self.assertEqual(doc["power"].get("mem_sleep"), "s2idle", dev)


if __name__ == "__main__":
    unittest.main()
