"""Nano's detached threads that write into the menu hold NanoMenu's exit token (nano/NanoWorkerExit.h).

One that did not, the USB-C thread, wrote into the menu's freed memory on the way out to a game, and
Nano crashed (docs/linux/DECISIONS.md CU-NANO-HEAP). Such a thread takes mWorkerExit.enter() in its
capture list, so ~NanoMenu waits for it, and one that writes results at its end asks quitAsker() first.
The files here are the ones checked so; a file joins the list once its threads have been looked at.
Fork-only. Run with

  python3 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_worker_exit.py
"""
from __future__ import annotations

import os
import re
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
FILES = ("NanoMenuMtp.cpp", "NanoMenuXmb.cpp")
THREAD = re.compile(r"std::thread\s*\(\s*(\[[^\]]*\]|[^,)]*)")


def _read(name: str) -> str:
    with open(os.path.join(ROOT, "nano", name), "r", encoding="utf-8") as f:
        return f.read()


def without_token(text: str) -> list:
    """The starts of a thread on `this`, or on one of the menu's members, that hold no token."""
    bad = []
    for m in THREAD.finditer(text):
        start = m.group(1)
        on_menu = start.startswith("&NanoMenu::") or re.search(r"[\[,]\s*(this|&|=)\s*[,\]]", start)
        if on_menu and "mWorkerExit.enter()" not in start:
            bad.append(start)
    return bad


class WorkersHoldTheToken(unittest.TestCase):
    def test_the_check_sees_a_thread_without_it(self):
        self.assertEqual(len(without_token("std::thread(&NanoMenu::scan, this, x).detach();")), 1)
        self.assertEqual(len(without_token("std::thread([this, a]() { f(); }).detach();")), 1)
        self.assertEqual(without_token("std::thread([this, running = mWorkerExit.enter()] {}).detach();"), [])
        self.assertEqual(without_token("std::thread([file] {}).detach();"), [])

    def test_the_checked_files(self):
        for name in FILES:
            with self.subTest(name):
                self.assertEqual(without_token(_read(name)), [])

    def test_the_scan_publishes_nothing_once_the_menu_goes(self):
        text = _read("NanoMenuXmb.cpp")
        for write in ("mBgScanResults = std::move(results);", "mSplitHealFound = std::move(found);",
                      "mBulkAddResults = std::move(cands);"):
            at = text.index(write)
            self.assertIn("if (quit()) return;", text[at - 300:at], write)

    def test_an_app_for_the_second_screen_as_the_home_leaves_for_a_game(self):
        """panelLaunch's thread makes the app ready first, which can wait seconds for a lock, while the boot
        home leaves for a game: it wrote into the freed menu, or the process ended and the app never started."""
        overlay = _read("NanoMenuOverlay.cpp")
        launch = overlay[overlay.index("bool NanoMenu::panelLaunch("):]
        launch = launch[:launch.index("\n}\n")]
        self.assertIn("std::thread([this", launch)
        self.assertEqual(without_token(launch), [])
        self.assertIn("if (!quit()) mScreenStarts.fetch_sub(", launch)
        # One of the two starts it, whichever takes `held`; the menu is only used while it is not taken.
        self.assertIn("return start->held.exchange(false) && panelStartWanted(start->gen);", launch)
        self.assertLess(launch.index("start->held.load()"), launch.index("startAppOnScreen("))
        # An app chosen after it (or Android Settings) takes the first one's: the way out knows only the last.
        self.assertLess(launch.index("if (mPanelStart) mPanelStart->held.store(false);"),
                        launch.index("mPanelStart = start;"))
        move = _read("NanoSdMove.cpp")
        fire = move[move.index("void NanoMenu::firePanelStart() {"):]
        fire = fire[:fire.index("\n}\n")]
        self.assertLess(fire.index("held.exchange(false)"), fire.index("launchOnDisplay("))
        ready = move[move.index("void NanoMenu::emuSettingsSyncLaunch("):]
        ready = ready[:ready.index("\n}\n")]
        self.assertEqual(ready.count("backgroundHas("), 1)   # reads the menu: before anything that waits
        self.assertLess(ready.index("backgroundHas("), ready.index("waitWhileAppRefreshes("))
        menu = _read("NanoMenu.cpp")
        self.assertLess(menu.index("    firePanelStart();"), menu.index("IPCThreadState::self()->stopProcess();"))


if __name__ == "__main__":
    unittest.main()
