"""The shipped PPSSPP: its APKS line in mods/10-update-emulators.sh and its hotkey profile."""
import json
import re

from tests import util

UPDATE = f"{util.MODS}/10-update-emulators.sh"


def ppsspp_entry():
    text = util.slurp(UPDATE, text=True)
    row = re.search(r'^\s*"(PPSSPP [^"]+)"$', text, re.M)
    assert row, "no PPSSPP line in APKS"
    return row.group(1).split("|"), text


class PpssppUpdate(util.TestCase):
    def test_apks_line_is_2_0(self):
        (name, url, sha, file, old), _ = ppsspp_entry()
        self.assertEqual(name, "PPSSPP 2.0")
        self.assertEqual(url, "https://www.ppsspp.org/files/2_0/ppsspp.apk")
        self.assertEqual(file, "ppsspp_2.0.apk")
        self.assertEqual(old, "ppsspp_*.apk")
        self.assertRegex(sha, r"^([0-9a-f]{64}|PENDING)$")

    def test_pending_hash_stops_before_download(self):
        _, text = ppsspp_entry()
        guard = text.index('"$sha" != PENDING')
        self.assertLess(guard, text.index('fetch "$url"'))

    def test_external_display_is_provisioned_unset_only(self):
        with open(f"{util.MODS}/hotkeys/ppsspp.json") as f:
            profile = json.load(f)
        rules = [r for r in profile["provision"] if r["file"].endswith("/PSP/SYSTEM/ppsspp.ini")]
        self.assertEqual(len(rules), 1)
        self.assertEqual(rules[0]["section"], "Graphics")
        self.assertEqual(rules[0]["mode"], "ifUnset")
        self.assertEqual(rules[0]["values"], {"ExternalDisplay": 1})
        # A card with no ppsspp.ini yet gets one, so a fresh install is covered too.
        self.assertEqual(rules[0]["template"], "[Graphics]\n")
