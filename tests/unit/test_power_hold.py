# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""The power hold's wiring (parity plan item 5, DECISIONS.md CU-POWERHOLD).

The menu builders need the whole of Nano (EGL, the platform), which no unit binary links, so
these checks read the sources, as test_sysinfo.py's do. What they pin: the session's 0.5 s long
press fires for Nano or a game; the answers are non-pure on nanoplat::Power (the firmware keeps
the defaults, so Android is unchanged and no firmware file is touched); Linux and the host fake
answer from the session's keys; the home opens Quick Menu > Power on a taken hold, the overlay
toggles, and a started shutdown lets the held game go. The count's once-per-change behaviour is
power_test.cpp's and fake_power_test.cpp's; the overlay's raise/hide is the overlay_power_hold
scenario's.
"""

import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]


def read(path):
    return (ROOT / path).read_text()


class TestPowerHold(unittest.TestCase):
    def test_session_long_press_is_phone_window_managers(self):
        header = read("linux/src/thimsy-session/src/core/KeyMachine.h")
        self.assertIn("longPressMs = 500", header)
        self.assertIn("config_globalActionsKeyTimeout", header)
        cpp = read("linux/src/thimsy-session/src/core/KeyMachine.cpp")
        self.assertIn("ctx.nanoRunning || ctx.gameRunning", cpp)

    def test_answers_are_non_pure_defaults(self):
        header = read("nano/NanoPlatform.h")
        self.assertIn("virtual bool takePowerHold() { return false; }", header)
        self.assertIn("virtual bool shutdownStarted() { return false; }", header)
        # The firmware does not override them: PhoneWindowManager does this work on Android.
        firmware = read("nano/platform/firmware/Power.cpp")
        self.assertNotIn("takePowerHold", firmware)
        self.assertNotIn("shutdownStarted", firmware)

    def test_linux_and_host_answer_from_the_session_keys(self):
        for path in ("nano/platform/linux/Power.cpp", "nano/platform/host/FakePower.cpp"):
            src = read(path)
            self.assertIn("sys.thimsy.key.power_long", src, path)
            self.assertIn("sys.thimsy.shutdown_started", src, path)
            self.assertIn("powerHoldSeen_", src, path)

    def test_home_opens_quick_power_menu(self):
        src = read("nano/NanoMenuInput.cpp")
        self.assertRegex(
            src,
            r"!mOverlayMode && nanoplat::get\(\)\.power->takePowerHold\(\) && !mPromptUp && mPs3Xmb\)\s*openQuickPowerMenu\(\);",
        )

    def test_overlay_toggles_and_lets_go_on_shutdown(self):
        src = read("nano/NanoMenuOverlay.cpp")
        # Shutdown first: a hold is not taken while one is under way.
        shutdown = src.index("power->shutdownStarted()")
        hold = src.index("power->takePowerHold()")
        self.assertLess(shutdown, hold)
        block = src[shutdown:src.index('property_get("sys.gammaos.nano.show_overlay"', hold)]
        self.assertIn("releaseCall(overlayGameRelease(), false, true, false)", block)
        self.assertIn('property_set("sys.gammaos.nano.show_overlay", "1")', block)
        self.assertIn('property_set("sys.gammaos.nano.show_overlay", "0")', block)
        self.assertIn("mOverlayWallpaper", block)
        self.assertIn("openQuickPowerMenu()", block)

    def test_no_powerlong_control_key(self):
        self.assertFalse((ROOT / "nano/platform/linux/controlkeys.d/powerlong.inc").exists())
        self.assertFalse((ROOT / "tools/nano-tree/control-keys.d/powerlong.json").exists())


if __name__ == "__main__":
    unittest.main()
