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
        self.assertEqual(sha, "a7595823673b1808c497876a27f814ac9344f564f6bd33dfe9edc2280aa0dba8")

    def test_pending_hash_stops_before_download(self):
        _, text = ppsspp_entry()
        guard = text.index('"$sha" != PENDING')
        self.assertLess(guard, text.index('fetch_checked "$url"'))

    def test_external_display_is_provisioned_unset_only(self):
        with open(f"{util.MODS}/hotkeys/ppsspp.json") as f:
            profile = json.load(f)
        # The Dual Screen default; the post-processing shader on the same file is a "once" rule (owner54-6).
        rules = [r for r in profile["provision"] if r["file"].endswith("/PSP/SYSTEM/ppsspp.ini") and r["mode"] != "once"]
        self.assertEqual(len(rules), 1)
        self.assertEqual(rules[0]["section"], "Graphics")
        self.assertEqual(rules[0]["mode"], "ifUnset")
        self.assertEqual(rules[0]["values"], {"ExternalDisplay": 1})
        # A card with no ppsspp.ini yet gets one, so a fresh install is covered too.
        self.assertEqual(rules[0]["template"], "[Graphics]\n")
        # A Dual Screen default, not a hotkey: provisioned with Universal Hotkeys Off too (NanoHotkeys.cpp
        # provision). The controls.ini hotkey binds stay with the hotkey switch.
        self.assertIs(rules[0].get("always"), True)
        binds = [r for r in profile["provision"] if r["file"].endswith("/PSP/SYSTEM/controls.ini")]
        self.assertTrue(binds)
        self.assertFalse(any(r.get("always") for r in binds))

    def test_always_rules_run_with_hotkeys_off(self):
        from tests.unit import test_screen_arrangement as arrangement
        src = arrangement.new_file(util.thimsy_patch(text=True),
                                   "frameworks/base/cmds/gammaos-nano/NanoHotkeys.cpp")
        start = src.index("void provisionWith(const Host& host, const std::string& skipPkg) {")
        body = src[start:src.index("\n}\n", start) + 3]   # provisionWith() alone (provision() is it with the platform's Host, CU-SYNC54-4)
        # No return before the rules with hotkeys off: only the rules not marked "always" are skipped
        # (in provisionProfileRules, which the launch-time provisioning shares, hkfirst53).
        self.assertIn('const bool hotkeysOn = property_get_bool("persist.gammaos.hotkeys.enable", true);', body)
        self.assertLess(body.index("const bool hotkeysOn"), body.index("provisionProfileRules(p, hotkeysOn, moved, raConfig, state"))
        self.assertEqual(body.count("return;"), 2)   # a run already waiting, and a lock that could not be taken
        start = src.index("void provisionProfileRules(")
        rules = src[start:src.index("\n}\n", start) + 3]
        self.assertIn('if (!hotkeysOn && !rule.getBool("always")) continue;', rules)
        self.assertLess(rules.index("!rule.getBool(\"always\")"), rules.index("provisionFile(real, rule, state);"))
