#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""Charging while off (FEATURE-GAPS Y-10; docs/linux/DECISIONS.md CU-CHARGE-SCREEN): the pieces
agree with each other. Static checks only (no shell, no compiler): the U-Boot patch's format and the
names it exports, boot.cmd's use of them, S00base's record and the key the session's Charge module
reads, thimsy-charge's exit codes on both sides, the package and its fragment, and I5 for the new
MIT program. The behaviour is tested where it runs: thimsy-charge's and thimsy-session's C++ tests,
the session E2E's ChargeBoot and ChargeUnplugged, test_rcs.py's S00base cases, and
test_post_image.py's BootCmdTest."""

from __future__ import annotations

import json
import re
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
PATCH = LINUX / "gpl/board/rk3566/uboot/patches/0900-rockchip-export-the-boot-mode-and-power-on-source.patch"
BOOT_CMD = LINUX / "board/rk3566/uboot/boot.cmd"
UBOOT_FRAGMENT = LINUX / "board/rk3566/uboot/uboot.fragment"
S00BASE = LINUX / "board/common/rootfs-overlay/etc/init.d/S00base"
CHARGE_H = LINUX / "src/thimsy-session/src/modules/Charge.h"
CHARGE_CPP = LINUX / "src/thimsy-session/src/modules/Charge.cpp"
ARGS_H = LINUX / "src/thimsy-charge/src/core/Args.h"
PROGRAM = LINUX / "src/thimsy-charge"
PACKAGE = LINUX / "package/thimsy-charge"
FRAGMENT = LINUX / "configs/fragments/features/charge.fragment"

HUNK_RE = re.compile(r"^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@")


def code_lines(path: Path):
    text = path.read_text(encoding="utf-8")
    return [x.strip() for x in text.split("\n") if x.strip() and not x.strip().startswith("#")]


class UbootPatch(unittest.TestCase):
    def setUp(self) -> None:
        raw = PATCH.read_bytes()
        self.assertNotIn(b"\r", raw)
        self.text = raw.decode("utf-8")

    def test_licence_provenance_subject(self) -> None:
        self.assertTrue(self.text.startswith("SPDX-License-Identifier: GPL-2.0+\n"))
        self.assertRegex(self.text, r"(?m)^Thimsy-Provenance: \S")
        self.assertRegex(self.text, r"(?m)^Subject: \[PATCH\] ")

    def test_files_and_hunks(self) -> None:
        files = re.findall(r"(?m)^diff --git a/(\S+) b/", self.text)
        self.assertEqual(files, ["arch/arm/mach-rockchip/boot_mode.c", "drivers/power/pmic/rk8xx.c",
                                 "include/power/rk8xx_pmic.h"])
        lines = self.text.split("\n")
        hunks = 0
        i = 0
        while i < len(lines):
            m = HUNK_RE.match(lines[i])
            if not m:
                i += 1
                continue
            hunks += 1
            want_old = int(m.group(2) or 1)
            want_new = int(m.group(4) or 1)
            old = new = 0
            i += 1
            while i < len(lines) and (old < want_old or new < want_new):
                ln = lines[i]
                self.assertTrue(ln[:1] in (" ", "+", "-"), "hunk %d line %r" % (hunks, ln))
                if ln.startswith("+"):
                    new += 1
                elif ln.startswith("-"):
                    old += 1
                else:
                    old += 1
                    new += 1
                i += 1
            self.assertEqual((old, new), (want_old, want_new), "hunk %d" % hunks)
        self.assertEqual(hunks, 6)

    def test_exports_what_boot_cmd_reads(self) -> None:
        added = "\n".join(ln[1:] for ln in self.text.split("\n") if ln.startswith("+") and not ln.startswith("+++"))
        for name in ("boot_mode_raw", "pmic_on_source", "pmic_off_source"):
            self.assertIn('env_set_hex("%s"' % name, added)
        # SPL has no environment: both sides keep out of it.
        self.assertIn("#ifndef CONFIG_XPL_BUILD", added)
        self.assertIn("!IS_ENABLED(CONFIG_XPL_BUILD)", added)
        # The plug-in bit boot.cmd tests is the driver's own RK8XX_ON_PLUG_IN, BIT(6).
        self.assertIn("RK8XX_ON_PLUG_IN", self.text)


class BootCmd(unittest.TestCase):
    def setUp(self) -> None:
        self.lines = code_lines(BOOT_CMD)

    def index(self, part: str) -> int:
        for n, line in enumerate(self.lines):
            if part in line:
                return n
        self.fail("boot.cmd has no line with %r" % part)
        return -1

    def test_charger_power_on_needs_a_first_boot_and_the_plug_in_bit(self) -> None:
        line = self.lines[self.index("${pmic_on_source} / 40")]
        self.assertIn('test "${boot_mode_raw}" = "0"', line)
        self.assertIn('test -n "${pmic_on_source}"', line)
        self.assertIn("setexpr thimsy_x ${thimsy_x} % 2", line)
        self.assertIn("setenv thimsy_chg 1", line)
        self.assertLess(self.index("setenv thimsy_chg 0"), self.index("${pmic_on_source} / 40"))
        # No "&": hush is not asked to parse one.
        self.assertNotIn("&", line.replace("&&", ""))

    def test_a_charger_power_on_takes_no_try_of_an_update(self) -> None:
        skip = self.index('"${thimsy_try}${thimsy_chg}" = "11"')
        self.assertIn("setenv thimsy_try 3", self.lines[skip])
        self.assertIn("setenv thimsy_slot next", self.lines[skip])
        self.assertLess(self.index("${pmic_on_source} / 40"), skip)
        self.assertLess(self.index('"${thimsy_try}${thimsy_tr}" = "10"'), skip)
        self.assertLess(skip, self.index("setexpr thimsy_tr ${thimsy_tr} - 1"))

    def test_the_command_line_gets_the_reason(self) -> None:
        n = self.index("thimsy.boot_reason=charger")
        self.assertIn('test "${thimsy_chg}" = "1"', self.lines[n])
        self.assertIn('setenv bootargs "${bootargs} thimsy.boot_reason=charger"', self.lines[n])
        self.assertGreater(n, self.index('setenv bootargs "${thimsy_args} root=PARTUUID=${thimsy_root}"'))
        self.assertEqual(self.lines[-1], "bootm ${thimsy_fit}")

    def test_the_uboot_fragment_lets_a_charger_power_on_through(self) -> None:
        text = BOOT_CMD.read_text(encoding="utf-8")
        self.assertIn("ROCKCHIP_RK8XX_DISABLE_BOOT_ON_POWERON", text)
        if UBOOT_FRAGMENT.exists():   # Phase 2a writes it
            frag = UBOOT_FRAGMENT.read_text(encoding="utf-8")
            self.assertIn("# CONFIG_ROCKCHIP_RK8XX_DISABLE_BOOT_ON_POWERON is not set", frag)
            self.assertNotIn("CONFIG_ROCKCHIP_RK8XX_DISABLE_BOOT_ON_POWERON=y", frag)


class S00Base(unittest.TestCase):
    def test_records_the_key_the_charge_module_reads(self) -> None:
        text = S00BASE.read_text(encoding="utf-8")
        self.assertIn("thimsy.boot_reason=*", text)
        key = re.search(r'kKeyBootReason\[\] = "([^"]+)"', CHARGE_CPP.read_text(encoding="utf-8")).group(1)
        self.assertEqual(key, "sys.thimsy.boot.reason")
        self.assertIn('printf \'%s\' "$_why" > "$R/run/thimsy/props/' + key + '"', text)
        start = text[text.index("start)\n"):]
        self.assertLess(start.index("mount_base"), start.index("boot_reason"))
        self.assertLess(start.index("boot_reason"), start.index("mount_storage"))


class ChargeProgram(unittest.TestCase):
    def test_exit_codes_agree(self) -> None:
        h = CHARGE_H.read_text(encoding="utf-8")
        a = ARGS_H.read_text(encoding="utf-8")
        for session, program in (("kChargeExitBoot", "kExitBoot"), ("kChargeExitPowerOff", "kExitPowerOff")):
            sv = re.search(r"constexpr int %s = (\d+);" % session, h).group(1)
            pv = re.search(r"constexpr int %s = (\d+);" % program, a).group(1)
            self.assertEqual(sv, pv, session)

    def test_the_tool_path_is_where_cmake_installs_it(self) -> None:
        cpp = CHARGE_CPP.read_text(encoding="utf-8")
        self.assertIn('kChargeTool[] = "/usr/bin/thimsy-charge"', cpp)
        cm = (PROGRAM / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("install(TARGETS thimsy-charge RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})", cm)

    def test_mit_and_no_nano_code(self) -> None:
        self.assertTrue((PROGRAM / "LICENSE").read_text(encoding="utf-8").startswith("MIT License"))
        sources = sorted(PROGRAM.glob("src/**/*.[ch]*")) + sorted(PROGRAM.glob("tests/*.cpp"))
        self.assertGreater(len(sources), 10)
        for p in sources:
            text = p.read_text(encoding="utf-8")
            self.assertTrue(text.startswith("// SPDX-License-Identifier: MIT\n"), p.name)
            # I5: Nano's Apache-2.0 code is neither included nor linked.
            self.assertNotRegex(text, r'#include\s+"(nano|Nano|platform/)', p.name)
        for build in ("Makefile", "CMakeLists.txt"):
            self.assertNotIn("nano/", (PROGRAM / build).read_text(encoding="utf-8"), build)

    def test_every_test_and_source_is_built(self) -> None:
        mk = (PROGRAM / "Makefile").read_text(encoding="utf-8")
        cm = (PROGRAM / "CMakeLists.txt").read_text(encoding="utf-8")
        for p in sorted(PROGRAM.glob("src/**/*.cpp")):
            rel = p.relative_to(PROGRAM / "src").with_suffix("").as_posix()
            self.assertIn(rel, mk, rel)
            self.assertIn("src/" + rel + ".cpp", cm, rel)
        self.assertIn("$(wildcard $(SRC)/tests/*_test.cpp)", mk)
        self.assertIn('"${CMAKE_CURRENT_SOURCE_DIR}/tests/*_test.cpp"', cm)

    def test_the_power_key_shows_no_hold_from_before_the_power_off(self) -> None:
        # thimsy-charge counts a key that is down when it opens it (src/io/Keys.h). That is safe with
        # the RK817's key, reported from interrupts only: the hold that shut the device down reads as
        # up. A key that reports its level at the start (gpio-keys) would switch the device on again.
        boards = [p.parents[1] for p in sorted(LINUX.glob("board/*/uboot/boot.cmd"))
                  if "thimsy.boot_reason=charger" in "\n".join(code_lines(p))]
        self.assertIn(LINUX / "board/rk3566", boards)
        for board in boards:
            devices = sorted(board.glob("devices/*.json"))
            self.assertTrue(devices, board.name)
            for d in devices:
                key = json.loads(d.read_text(encoding="utf-8"))["power"]["key"]
                self.assertEqual(key["match"]["name"], "rk805 pwrkey", d.name)


class Package(unittest.TestCase):
    def test_package_fragment_and_menu(self) -> None:
        mk = (PACKAGE / "thimsy-charge.mk").read_text(encoding="utf-8")
        self.assertIn("THIMSY_CHARGE_LICENSE = MIT", mk)
        self.assertIn("THIMSY_CHARGE_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/thimsy-charge", mk)
        self.assertIn("libdrm", mk)
        conf = (PACKAGE / "Config.in").read_text(encoding="utf-8")
        self.assertIn("config BR2_PACKAGE_THIMSY_CHARGE", conf)
        self.assertIn("select BR2_PACKAGE_LIBDRM", conf)
        self.assertIn("BR2_PACKAGE_THIMSY_CHARGE=y", FRAGMENT.read_text(encoding="utf-8"))
        menu = (LINUX / "package/Config.in").read_text(encoding="utf-8")
        self.assertIn('source "$BR2_EXTERNAL_THIMSY_PATH/package/thimsy-charge/Config.in"', menu)
        run = (LINUX.parent / "tests/run.sh").read_text(encoding="utf-8")
        self.assertIn("suite thimsy-charge thimsy-padd -C linux/src/thimsy-charge check", run)


if __name__ == "__main__":
    unittest.main()
