# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""The power hold's wiring (parity plan item 5, DECISIONS.md CU-POWERHOLD).

The menu builders need the whole of Nano (EGL, the platform), which no unit binary links, so
these checks read the sources, as test_sysinfo.py's do. What they pin: the session's 0.5 s long
press fires for Nano or a game; the answers are non-pure on nanoplat::Power (the firmware keeps
the defaults, so Android is unchanged and no firmware file is touched); Linux and the host fake
answer from the session's keys; the home opens Quick Menu > Power on a taken hold, the overlay
toggles, and a started shutdown lets the held game go. The decision itself is NanoPowerHold.h's,
run by test/unit/NanoPowerHold_test.cpp; the count's once-per-change behaviour is power_test.cpp's
and fake_power_test.cpp's; the overlay's raise/hide is the overlay_power_hold scenario's.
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
        self.assertIn("virtual bool shutdownRestarts() { return false; }", header)
        # The firmware does not override them: PhoneWindowManager does this work on Android.
        firmware = read("nano/platform/firmware/Power.cpp")
        self.assertNotIn("takePowerHold", firmware)
        self.assertNotIn("shutdownStarted", firmware)
        self.assertNotIn("shutdownRestarts", firmware)

    def test_linux_and_host_answer_from_the_session_keys(self):
        for path in ("nano/platform/linux/Power.cpp", "nano/platform/host/FakePower.cpp"):
            src = read(path)
            self.assertIn("sys.thimsy.key.power_long", src, path)
            self.assertIn("sys.thimsy.shutdown_started", src, path)
            self.assertIn("sys.thimsy.shutdown_restart", src, path)
            # One rule for both: Linux's watches, read only when the key's serial moves.
            self.assertIn("sessionkeys::CountWatch", src, path)
            self.assertIn("sessionkeys::FlagWatch", src, path)
            self.assertNotIn("property_get(kPowerLongKey", src, path)
            self.assertNotIn("property_get_bool(kShutdownStartedKey", src, path)

    def test_the_notice_says_which_end_the_session_started(self):
        # CU-SHUTDOWN-4: a factory reset restarts and must not read "Shutting down...".
        for path in ("nano/NanoMenuInput.cpp", "nano/NanoMenuOverlay.cpp"):
            src = read(path)
            self.assertRegex(src, r"sayPowerGoes\([\w:>()\-.]*shutdownRestarts\(\)\);", path)
            self.assertNotIn("sayPowerGoes(false)", src, path)
        session = read("linux/src/thimsy-session/src/Session.cpp")
        # Written before the flag Nano waits for, in both of the session's ends.
        self.assertEqual(session.count('store_->set(kKeyShutdownStarted, "1");'), 2)
        self.assertEqual(len(re.findall(
            r'set\(kKeyShutdownRestart, [^;]*;\s*store_->set\(kKeyShutdownStarted, "1"\);', session)), 2)

    def test_watches_read_only_on_a_serial_change(self):
        src = read("nano/platform/linux/SessionKeyWatch.h")
        self.assertIn("__system_property_serial", src)
        take = src[src.index("bool take()"):src.index("property_get(", src.index("bool take()"))]
        self.assertIn("serial == serial_) return false;", take)
        on = src[src.index("bool on()"):src.index("property_get(", src.index("bool on()"))]
        self.assertIn("serial == serial_) return on_;", on)

    def test_home_opens_quick_power_menu(self):
        src = read("nano/NanoMenuInput.cpp")
        # In overlay mode the hold is not taken here: overlayPoll takes it.
        self.assertRegex(
            src,
            r"!mOverlayMode &&\s*powerhold::homePowerMenu\(nanoplat::get\(\)\.power->takePowerHold\(\), "
            r"mOverlayMode, mPromptUp, mPs3Xmb\)\)\s*openQuickPowerMenu\(\);",
        )

    def test_overlay_toggles_and_lets_go_on_shutdown(self):
        src = read("nano/NanoMenuOverlay.cpp")
        poll = src[src.index("void NanoMenu::overlayPoll()"):]
        poll = poll[:poll.index("\nvoid NanoMenu::")]
        # The shutdown flag is read once per poll, before the launch/killing early returns.
        self.assertEqual(poll.count("shutdownStarted()"), 1)
        shutdown = poll.index("power.shutdownStarted()")
        self.assertLess(shutdown, poll.index("if (mOverlayLaunchPending)"))
        self.assertIn("releaseCall(overlayGameRelease(), false, true, false)", poll[shutdown:poll.index("overlayOskPoll()")])
        # No extra per-poll read of the killing key for the hold: the early returns drop it.
        self.assertNotIn('takePowerHold();\n    } else if (mOverlayLaunchPending || property_get_bool', poll)
        self.assertEqual(poll.count("(void)power.takePowerHold();"), 2)
        block = poll[poll.index("powerhold::overlayAction("):poll.index('property_get("sys.gammaos.nano.show_overlay"')]
        self.assertIn("power.takePowerHold(), shuttingDown, mOverlayShown, mOverlayWallpaper", block)
        self.assertIn('property_set("sys.gammaos.nano.show_overlay", "1")', block)
        self.assertIn('property_set("sys.gammaos.nano.show_overlay", "0")', block)
        self.assertIn("openQuickPowerMenu()", block)

    def test_no_powerlong_control_key(self):
        self.assertFalse((ROOT / "nano/platform/linux/controlkeys.d/powerlong.inc").exists())
        self.assertFalse((ROOT / "tools/nano-tree/control-keys.d/powerlong.json").exists())


if __name__ == "__main__":
    unittest.main()
