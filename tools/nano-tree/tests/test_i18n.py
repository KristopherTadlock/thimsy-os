"""Nano's own check of its translation files (nano/test/i18n_check.py), run here as well.

It is a Soong host test, which no CI job of the Linux port builds, so a text without a translation went
unseen until somebody ran it by hand (CU-BATCH-NEXT3-3).

  python3 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_i18n.py
"""
from __future__ import annotations

import importlib.util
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


if __name__ == "__main__":
    unittest.main()
