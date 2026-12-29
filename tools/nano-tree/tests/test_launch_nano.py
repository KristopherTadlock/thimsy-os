"""LAUNCH-NANO's lists that live in more than one place (docs/linux/DECISIONS.md CU-LAUNCH-NANO):

- System Language's choices (nano/NanoMenuStrings.cpp kLocaleInfo), the locales Nano's Linux
  launcher names in a game's LANG (nano/platform/linux/Launcher.cpp kLocales) and the locales the
  image generates (linux/configs/fragments/features/locales.fragment, BR2_GENERATE_LOCALE) are one
  list;
- the launch.json fields the launcher writes are the ones the session's contract reads
  (linux/docs/session.md, "Launches"), and the stage's close values are the two it takes;
- the shipped RetroArch definition passes the per-launch append config ({append}), which the
  launcher writes.

Fork-only, standard library. Run with

  python3 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_launch_nano.py
"""
from __future__ import annotations

import json
import os
import re
import unittest

TOOL_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(TOOL_DIR))
STRINGS = os.path.join(ROOT, "nano", "NanoMenuStrings.cpp")
LAUNCHER = os.path.join(ROOT, "nano", "platform", "linux", "Launcher.cpp")
LOCALES = os.path.join(ROOT, "linux", "configs", "fragments", "features", "locales.fragment")
SESSION_DOC = os.path.join(ROOT, "linux", "docs", "session.md")
RETROARCH_DEF = os.path.join(ROOT, "mods", "emulators", "retroarch.json")
STAGE_INFO = os.path.join(ROOT, "rust", "crates", "thimsy-stage", "src", "core", "launch_info.rs")


def _read(path: str) -> str:
    with open(path, "r", encoding="utf-8") as f:
        return f.read()


def _table(text: str, start: str) -> list:
    """The {"ll", "RR", ...} rows of the C array that begins at `start`."""
    at = text.index(start)
    end = text.index("};", at)
    return re.findall(r'\{\s*"([a-z]{2,3})"\s*,\s*"([A-Z]{2})"', text[at:end])


class LaunchNanoLists(unittest.TestCase):
    def test_locales_are_one_list(self) -> None:
        menu = _table(_read(STRINGS), "kLocaleInfo[LOCALE_COUNT] = {")
        launcher = _table(_read(LAUNCHER), "constexpr LocaleRow kLocales[] = {")
        self.assertEqual(len(menu), 22)
        self.assertEqual(launcher, menu, "Launcher.cpp kLocales must follow NanoMenuStrings.cpp kLocaleInfo")
        m = re.search(r'^BR2_GENERATE_LOCALE="([^"]*)"$', _read(LOCALES), re.M)
        self.assertIsNotNone(m, "locales.fragment sets BR2_GENERATE_LOCALE")
        generated = m.group(1).split()
        self.assertEqual(generated, ["%s_%s.UTF-8" % row for row in menu])

    def test_launch_json_fields_are_the_contract(self) -> None:
        doc = _read(SESSION_DOC)
        at = doc.index("**`/run/thimsy/launch.json`**")
        table = doc[at:doc.index("**The launch channel**", at)]
        documented = set()
        for line in table.splitlines():
            if line.startswith("| `"):
                documented |= set(re.findall(r"`([a-z_]+)`", line.split("|")[1]))
        written = set(re.findall(r'v\.set\("([a-z_]+)"\)', _read(LAUNCHER)))
        # The contract's named fields are all written; the rest are the "any other string field" row
        # or the stage's own (close, close_grace_ms, first_frame_timeout_s).
        for name in ("version", "definition", "kind", "argv", "env", "output", "rotation", "hook", "display", "cwd",
                     "rom"):
            self.assertIn(name, written, name)
        self.assertNotIn("sdl", written, "launch.json's sdl is system or preload; a definition's sdl is neither")
        self.assertTrue({"definition", "kind", "argv", "env"} <= documented, documented)

    def test_close_values_are_the_stages(self) -> None:
        stage = _read(STAGE_INFO)
        self.assertIn('"retroarch"', stage)
        self.assertIn('"sigterm"', stage)
        launcher = _read(LAUNCHER)
        values = set(re.findall(r'plan->close = "([a-z]+)"', launcher))
        self.assertEqual(values, {"retroarch", "sigterm"})

    def test_retroarch_passes_the_append_config(self) -> None:
        with open(RETROARCH_DEF, "r", encoding="utf-8") as f:
            ra = json.load(f)
        argv = ra["launch"]["linux"][0]["argv"]
        self.assertIn("--appendconfig", argv)
        self.assertEqual(argv[argv.index("--appendconfig") + 1], "{append}")
        self.assertEqual(argv[argv.index("-L") + 1], "{core.path}", "planFor drops -L with {core.path}")
        self.assertEqual(argv[-1], "{file.path}")


if __name__ == "__main__":
    unittest.main()
