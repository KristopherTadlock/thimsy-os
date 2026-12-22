"""The User Guide's text (nano/NanoMenuPS3Menu.cpp) is one string, and it is the key of its translation in
every language file: a change of the text that misses a file leaves that language in English."""
import glob
import json
import os
import re
import unittest

from tests import util

MENU = os.path.join(util.ROOT, "nano", "NanoMenuPS3Menu.cpp")
I18N = os.path.join(util.ROOT, "nano", "ps3xmb", "i18n")
END = '"close.";'


def guide():
    src = util.slurp(MENU, text=True)
    end = src.index(END, src.index("to page through this guide")) + len(END) - 1
    lines = []
    for line in reversed(src[:end].split("\n")):
        m = re.fullmatch(r'\s*(?:mPs3\w+ = )?("(?:[^"\\]|\\.)*")', line)
        if not m:
            break
        lines.append(json.loads(m.group(1)))
    return "".join(reversed(lines))


class UserGuide(unittest.TestCase):
    def test_every_language_translates_the_text_as_it_is(self):
        text = guide()
        self.assertIn("Saves. Each emulator handles its own saves, not the launcher.\n\n", text)
        files = sorted(glob.glob(os.path.join(I18N, "*.json")))
        self.assertEqual(len(files), 21)
        for f in files:
            with self.subTest(os.path.basename(f)):
                strings = json.loads(util.slurp(f, text=True))
                strings = strings.get("strings", strings)
                self.assertIn(text, strings)
                self.assertNotEqual(strings[text], text)

    def test_it_names_no_app_the_images_do_not_have(self):
        self.assertNotIn("DraStic", guide())
        for f in glob.glob(os.path.join(I18N, "*.json")):
            strings = json.loads(util.slurp(f, text=True))
            with self.subTest(os.path.basename(f)):
                self.assertNotIn("DraStic", strings.get("strings", strings)[guide()])


if __name__ == "__main__":
    unittest.main()
