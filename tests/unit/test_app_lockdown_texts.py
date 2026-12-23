"""What the menu and the documents say about the app lockdown (OWNER_DECISIONS_45 lockdown58) is what
the patch does: the Wireless Debugging text in every language, the switch's and the log line's words."""
import json
import os
import re
import unittest

from tests import util
from tests.unit import test_app_lockdown_guard as guard
from tests.unit import test_padmerge56 as pad
from tests.unit import test_screen_arrangement as arrangement

NANO = "frameworks/base/cmds/gammaos-nano"
INIT = "system/core/init"
LANGUAGES = 21


class Texts(unittest.TestCase):
    def test_wireless_debuggings_text_is_translated_everywhere(self):
        rel = f"{NANO}/NanoMenuPS3Data.h"
        row = re.search(r'\{"Wireless Debugging",\d+,"((?:[^"\\]|\\.)*)"',
                        arrangement.section_post(guard.patch_text(), rel))
        self.assertIsNotNone(row)
        text = row.group(1)
        self.assertIn("paired in Android's Developer Options", text)
        self.assertNotIn("without pairing", text)
        folder = os.path.join(util.AOSP, NANO, "ps3xmb/i18n")
        if not os.path.isdir(folder):
            pad.missing_prerequisite(self, "Nano's translations")
        files = sorted(f for f in os.listdir(folder) if f.endswith(".json"))
        self.assertEqual(len(files), LANGUAGES)
        for name in files:
            with open(os.path.join(folder, name), encoding="utf-8") as f:
                strings = json.load(f)
            self.assertNotIn(strings.get(text, text), ("", text), name)
            self.assertIn("USB", strings[text], name)

    def test_the_documents_name_the_switch_and_the_log_lines(self):
        patch = guard.patch_text()
        self.assertIn('kAppOrdersProp[] = "persist.thimsy.app_orders"',
                      arrangement.new_file(patch, f"{INIT}/app_order_guard.h"))
        service = arrangement.section_post(patch, f"{INIT}/property_service.cpp")
        docs = {name: util.slurp(os.path.join(util.ROOT, name), text=True)
                for name in ("README.md", "TODO.md", "OWNER_DECISIONS_45.md")}
        for name, text in docs.items():
            self.assertRegex(text, r"setprop\s+persist\.thimsy\.app_orders log", name)
        for words in ("not for an ordinary app", "app orders"):
            self.assertIn(words, service)
            self.assertIn(words, docs["TODO.md"])
        for n in range(1, 7):
            self.assertIn(f"### lockdown58-{n}: ", docs["OWNER_DECISIONS_45.md"])

    def test_the_volume_keys_hold_is_five_seconds(self):
        hold = arrangement.new_file(guard.patch_text(), f"{NANO}/NanoAdbHold.h")
        self.assertRegex(hold, r"kHoldMs = 5'?000")
        self.assertIn("for five seconds", util.slurp(os.path.join(util.ROOT, "README.md"), text=True))


if __name__ == "__main__":
    unittest.main()
