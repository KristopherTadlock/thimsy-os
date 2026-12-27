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
        self.assertGreaterEqual(len(self.members), 15)
        self.assertIn("mPs3NetTestThread", self.members)
        self.assertIn("mEsdeDlThread", self.members)

    def test_every_thread_member_is_released(self) -> None:
        text = self.reached()
        left = [m for m in self.members if not re.search(r"\b%s\.(join|detach)\(\)" % m, text)]
        self.assertEqual(left, sorted(KNOWN))

    def test_the_theme_download_is_released_with_its_siblings(self) -> None:
        # Detached, not joined: a download can take minutes and the game is waiting.
        body = self.bodies["~NanoMenu"]
        for m in ("mPs3NetTestThread", "mEsdeDlThread"):
            self.assertRegex(body, r"if \(%s\.joinable\(\)\)\s*%s\.detach\(\);" % (m, m))

    def test_a_scan_asked_for_by_two_threads_has_no_handle_to_share(self) -> None:
        # The render thread, the network poll and the connect workers all start these scans (CU-NANO-HEAP).
        # A std::thread member assigned by two of them at once ends the process or leaks a running thread;
        # the flag's exchange lets one through, and its worker is detached at once.
        for name, flag in (("startWifiScanAsync", "mWifiScanInProgress"), ("startBtScanAsync", "mBtScanInProgress"),
                           ("startBtDiscoveryAsync", "mBtDiscoveryInProgress")):
            body = self.bodies[name]
            self.assertIn("if (%s.exchange(true)) return;" % flag, body)
            self.assertRegex(body, r"std::thread\(\[this\]\(\) \{ \w+\(\); \}\)\.detach\(\);")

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
