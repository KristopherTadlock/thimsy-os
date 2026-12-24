"""Nano's own check of its translation files (nano/test/i18n_check.py), run here as well.

It is a Soong host test, which no CI job of the Linux port builds, so a text without a translation went
unseen until somebody ran it by hand (CU-BATCH-NEXT3-3).

  python3 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_i18n.py
"""
from __future__ import annotations

import importlib.util
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
NANO = os.path.join(ROOT, "nano")


class I18n(unittest.TestCase):
    def test_every_text_has_its_translations(self):
        r = subprocess.run([sys.executable, "-B", os.path.join(NANO, "test", "i18n_check.py"), NANO],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=600)
        out = r.stdout.decode("utf-8", "replace")
        self.assertEqual(r.returncode, 0, out[-6000:])
        self.assertNotIn("skipped", out)


def load_check():
    spec = importlib.util.spec_from_file_location("nano_i18n_check", os.path.join(NANO, "test", "i18n_check.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class WhatTheCheckReads(unittest.TestCase):
    """The check only helps where it sees the text: these are the texts it once passed over."""

    @classmethod
    def setUpClass(cls):
        cls.check = load_check()

    def sentences(self, **files):
        with tempfile.TemporaryDirectory() as nano:
            for name, text in files.items():
                path = os.path.join(nano, *name.split("__")) + ".cpp"
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "w", encoding="utf-8") as f:
                    f.write(text)
            return self.check.sentence_literals(nano)

    def test_a_sentence_a_function_returns_is_read(self):
        found = self.sentences(NanoShare='const char* why() { return "The server refused "\n    "access."; }\n')
        self.assertEqual(found, {"The server refused access.": "NanoShare.cpp:1"})

    def test_a_sentence_put_together_from_pieces_is_read(self):
        # A wrong share server's hint was this, in English in every language.
        found = self.sentences(NanoShare='s = std::string("Something answered at this address, but not as a ") + t;\n')
        self.assertEqual(list(found), ["Something answered at this address, but not as a "])

    def test_a_subfolder_is_read_and_its_tests_are_not(self):
        text = 'it.desc = "The radio is off. Turn it on.";\n'
        found = self.sentences(platform__linux__Radio=text, platform__linux__tests__Radio=text, test__unit__Radio=text)
        self.assertEqual(list(found.values()), ["platform/linux/Radio.cpp:1"])

    def test_log_lines_and_short_labels_are_not(self):
        self.assertEqual(self.sentences(NanoA='ALOGW("The server refused access to %s.", s);\nit.label = "Read Only";\n'
                                              '// "The server refused access."\n'), {})

    def test_every_exception_still_stands_for_a_text(self):
        # One whose text is gone would hide the next text that starts the same way.
        for f, start in self.check.SENTENCES_NOT_SHOWN:
            texts = [t for _at, t in self.check.texts_of(self.check.stripped_source(NANO, f))]
            self.assertTrue(any(t.startswith(start) for t in texts), (f, start))

    def test_every_row_of_the_bios_catalogue_is_read(self):
        # The Neo Geo row is on two lines, and its note was passed over.
        source = self.check.stripped_source(NANO, self.check.BIOS_CATALOG)
        rows = re.findall(r'\{"([a-z0-9_]+)",\s*SEC_', source)
        self.assertIn("neogeo", rows)
        self.assertEqual([re.match(r'\{"([a-z0-9_]+)"', m.group()).group(1)
                          for m in self.check.BIOS_ROW.finditer(source)], rows)


# The Button Map's names for a console's controls that are printed on it, or are the names of the signs printed on
# it: the same in every language (button_map_overlay_plan.md 7.4). Any other word needs a translation.
PRINTED = {
    "PlayStation's signs": {"Circle", "Cross", "Square", "Triangle"},
    "3DO's buttons, with their signs": {"P (Play)", "X (Stop)"},
    "Nintendo 64's C buttons": {"C Up", "C Down", "C Left", "C Right"},
    "Lynx, Jaguar, Neo Geo Pocket": {"Option", "Option 1", "Option 2"},
    "Mega Drive": {"Mode"},
    "GameCube, 3DS": {"C-Stick"},
    "a keyboard's keys": {"Alt", "Backspace", "Caps Lock", "Ctrl", "Esc", "Right Alt", "Right Shift", "Shift", "Space",
                          "Tab"},
}
DIRECTIONS = ("Up", "Down", "Left", "Right")


class ButtonMapNames(unittest.TestCase):
    """The names controllers.json gives the drawings' controls: a word the Button Map has no translation for stayed
    in English in every language, and nothing said so (i18n_check.py reads the sources, not the drawings)."""

    @classmethod
    def setUpClass(cls):
        with open(os.path.join(NANO, "ps3xmb", "controllers", "controllers.json"), encoding="utf-8") as f:
            cls.catalog = json.load(f)
        source = load_check().stripped_source(NANO, "NanoButtonMap.cpp")
        cls.ui = cls.strings(source, r"\buiStrings\(\)\s*\{(.*?)\breturn\b")
        cls.directed = cls.strings(source, r"\bkDirected\[\]\s*=\s*\{(.*?)\}")
        cls.printed = set().union(*PRINTED.values())

    @staticmethod
    def strings(source, pattern):
        return set(re.findall(r'"((?:[^"\\\n]|\\.)*)"', re.search(pattern, source, re.S).group(1)))

    def names(self):
        """{name: where} of every control: the drawings' own, and the ones a system gives a drawing's."""
        out = {}
        for drawing, d in self.catalog["drawings"].items():
            for a in d["anchors"]:
                out.setdefault(a["name"], drawing)
        for system, s in self.catalog["systems"].items():
            for name in s.get("names", {}).values():
                out.setdefault(name, system)
        return out

    def untranslated(self, names):
        """The NAMES that are words, not print, and that bmap::translate leaves in English."""
        out = []
        for name in names:
            base, _, direction = name.rpartition(" ")
            composed = base in self.directed and direction in DIRECTIONS
            if re.search("[a-z]", name) and name not in self.ui | self.printed and not composed:
                out.append(name)
        return sorted(out)

    def test_every_word_is_translated(self):
        names = self.names()
        self.assertEqual({n: names[n] for n in self.untranslated(names)}, {},
                         "add these to uiStrings() in nano/NanoButtonMap.cpp and to every ps3xmb/i18n file, or to "
                         "PRINTED here when the console has them printed on it")

    def test_a_new_word_is_seen(self):
        words = ["Pedal board", "Pedal board Up", "Stick up"]
        fine = ["D-pad", "Stick Up", "C-Stick", "C-Stick Up", "L1", "III", "+"]
        self.assertEqual(self.untranslated(words + fine), words)

    def test_every_printed_name_is_one_a_drawing_has(self):
        # One nothing uses would hide the next control of that name; one that is translated is not print.
        self.assertEqual(self.printed - set(self.names()), set())
        self.assertEqual(self.printed & self.ui, set())

    def test_a_stick_has_its_directions(self):
        # makeRows puts "Up" and the rest after any stick's or D-pad's name.
        sticks = {a["name"] for d in self.catalog["drawings"].values() for a in d["anchors"]
                  if a["kind"] in ("stick", "dpad")}
        missing = sorted(s + " " + d for s in sticks for d in DIRECTIONS
                         if s not in self.directed and s + " " + d not in self.ui)
        self.assertEqual(missing, [])
        self.assertEqual(self.directed - sticks, set())

    def test_every_language_ends_a_stick_with_its_direction(self):
        # bmap::translate takes a language's word for the direction from what follows "Left stick" there, and
        # bmap::directionWord a chip's from what follows the D-pad's or the stick's own name.
        folder = os.path.join(NANO, "ps3xmb", "i18n")
        for name in sorted(os.listdir(folder)):
            with open(os.path.join(folder, name), encoding="utf-8") as f:
                texts = json.load(f)
            for control in ("D-pad", "Left stick", "Right stick"):
                for direction in DIRECTIONS:
                    with self.subTest(language=name, control=control, direction=direction):
                        stick, whole = texts[control], texts[control + " " + direction]
                        self.assertTrue(whole.startswith(stick) and whole != stick, (stick, whole))


if __name__ == "__main__":
    unittest.main()
