#!/usr/bin/env python3
"""~NanoMenu leaves no std::thread member joinable (CU-FIRST-IMAGE-7).

A std::thread member that is still joinable when NanoMenu is destroyed calls std::terminate, which ends the
process before the game is handed over. The theme download's was: leaving the Theme Downloader while it worked,
then starting a game, ended Nano's home. This reads the sources: each member of NanoMenu.h must be joined or
detached in the destructor, or in a NanoMenu function the destructor reaches."""

from __future__ import annotations

import re
import unittest
from pathlib import Path
from typing import Dict, Set

NANO = Path(__file__).resolve().parents[2] / "nano"

# Members the destructor does not reach, each with the reason. None may be added without one.
KNOWN = {
}


def bodies() -> Dict[str, str]:
    """NanoMenu's functions by name (overloads together), their comments and strings cut."""
    out: Dict[str, str] = {}
    for path in sorted(NANO.glob("*.cpp")):
        text = path.read_text(encoding="utf-8")
        if "NanoMenu::" not in text:
            continue
        for m in re.finditer(r"^(?![\s#/]).*?\bNanoMenu::(~?\w+)\(", text, re.M):
            start = text.find("\n{", m.start()) if text[m.start():text.find("\n", m.start())].rstrip()[-1:] != "{" \
                else text.find("\n", m.start())
            end = text.find("\n}", m.start())
            if start < 0 or end < 0:
                continue
            body = re.sub(r"//[^\n]*", "", text[m.start():end])
            out[m.group(1)] = out.get(m.group(1), "") + body
    return out


class TestExitThreads(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.bodies = bodies()
        header = (NANO / "NanoMenu.h").read_text(encoding="utf-8")
        cls.members = sorted(set(re.findall(r"^\s+std::thread\s+(m\w+)\s*;", header, re.M)))

    def reached(self) -> str:
        """The destructor and every NanoMenu function it reaches."""
        seen: Set[str] = set()
        todo = ["~NanoMenu"]
        while todo:
            name = todo.pop()
            if name in seen or name not in self.bodies:
                continue
            seen.add(name)
            todo += re.findall(r"(?<![\w.>:])(\w+)\(", self.bodies[name])
        return "\n".join(self.bodies[n] for n in sorted(seen))

    def test_the_sources_are_read(self) -> None:
        self.assertGreaterEqual(len(self.members), 10)
        self.assertIn("mEsdeDlThread", self.members)

    def test_every_thread_member_is_released(self) -> None:
        text = self.reached()
        left = [m for m in self.members if not re.search(r"\b%s\.(join|detach)\(\)" % m, text)]
        self.assertEqual(left, sorted(KNOWN))

    def test_the_theme_download_is_told_to_end_and_let_go_of(self) -> None:
        # Detached, not joined: a download can take minutes and the game is waiting.
        self.assertIn("esdeDlStop();", self.bodies["~NanoMenu"])
        body = self.bodies["esdeDlStop"]
        self.assertIn("sEsdeDlRun.cancel = true;", body)
        self.assertRegex(body, r"if \(mEsdeDlThread\.joinable\(\)\)\s*mEsdeDlThread\.detach\(\);")
        self.assertNotIn(".join()", body)

    def test_the_radio_scans_are_no_members(self) -> None:
        # The Wi-Fi and Bluetooth scans and the connection test are detached where they start.
        for m in ("mWifiScanThread", "mPs3NetTestThread", "mBtScanThread", "mBtDiscoveryThread"):
            self.assertNotIn(m, self.members)

    def test_the_net_poll_does_not_hold_up_a_game(self) -> None:
        # Joined, and one look at Wi-Fi and Bluetooth can take seconds: told to end before anything else is
        # waited for, and the Bluetooth list is read on the scan's thread.
        end = self.bodies["~NanoMenu"]
        self.assertLess(end.index("mNetPollExitRequested = true;"), end.index("mBios->closing"))
        poll = self.bodies["netPollThreadFunc"]
        self.assertNotIn("refreshBtList(", poll)
        self.assertIn("startBtScanAsync();", poll)
        self.assertRegex(poll, r"if \(mNetPollExitRequested\) break;")

    def test_a_scan_asked_for_by_two_threads_has_no_handle_to_share(self) -> None:
        # The render thread, the network poll and the connect workers all start these scans (CU-NANO-HEAP).
        # A std::thread member assigned by two of them at once ends the process or leaks a running thread;
        # the flag's exchange (the scan's number, 0 = none) lets one through, and its worker is detached at once.
        for name, flag in (("startWifiScanAsync", "mWifiScanInProgress"), ("startBtScanAsync", "mBtScanInProgress"),
                           ("startBtDiscoveryAsync", "mBtDiscoveryInProgress")):
            body = self.bodies[name]
            self.assertRegex(body, r"int idle = 0;\s*const int run = nextRun\(\);\s*"
                                   r"if \(!%s\.compare_exchange_strong\(idle, run\)\) return;" % flag)
            self.assertRegex(body, r"std::thread\(\[this, run\]\(\) \{ \w+\(run\); \}\)\.detach\(\);")

    def test_the_theme_download_never_touches_the_menu(self) -> None:
        # Let go of, it goes on past ~NanoMenu: its lambdas hold the shared state (EsdeDlShared) and
        # neither the menu nor a member of it.
        for name in ("esdeDlStartFetch", "esdeDlStartInstall"):
            body = self.bodies[name]
            at = body.index("mEsdeDlThread = std::thread([")
            captures, worker = body[at + len("mEsdeDlThread = std::thread(["):].split("]", 1)
            self.assertTrue(captures.startswith("dl = mEsdeDl"), captures)
            self.assertNotRegex(captures, r"\bthis\b|&", name)
            self.assertNotRegex(worker, r"\bthis\b|\bm[A-Z]\w+", name)


if __name__ == "__main__":
    unittest.main()
