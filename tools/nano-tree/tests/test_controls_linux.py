"""The controls contract between thimsy-padd and Nano on Linux (docs/linux/controls.md, OA-73).

The names and numbers both sides use live in one header both compile, libthimsy's
thimsy/padd_protocol.h, so the compiler keeps them in step. What this file checks is what a compiler
cannot:

- NanoAbxy.h, Android-shared and unable to include libthimsy, accepts the phys prefix the header
  gives padd's devices;
- the settings Linux supports for padd (the header's kPaddSettings, which Nano's Settings.cpp uses)
  are the ones padd reads: every one is read by padd, padd reads no controls key the table lacks,
  and padd hears every one of them change (kWatchedKeys);
- neither side writes the header's values out again in its own sources;
- the tap key range NanoAbxy.h keys each player by stays clear of padd's player numbers' range;
- Merge Controllers (OA-76 Q1): the keys the Android-shared NanoPadMerge.h and NanoRumbleRoute.h name
  are the header's, Linux supports them, both menus have the row, and the shared player cases
  (nano/test/fixtures/players/cases.json, whose exact change lists Nano's NanoPadMerge_test and padd's
  shared_cases_test run) keep the owner's rule, checked as properties rather than by a second copy of
  the algorithm: player 1 is the built-in pad and at most one external pad, the earliest connected;
  the other numbers are unique and 2 or more, and 2 to N with no gap whenever the merged pad changes;
  an arrival takes the lowest free number; and each step's changes turn the players before into the
  players after.

Fork-only: it never gates an Android build. Run with

  python3 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_controls_linux.py
"""
from __future__ import annotations

import json
import os
import re
import sys
import unittest

TOOL_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(TOOL_DIR))
NANO = os.path.join(ROOT, "nano")
PADD = os.path.join(ROOT, "linux", "src", "thimsy-padd", "src")
NANO_LINUX = os.path.join(NANO, "platform", "linux")

sys.path.insert(0, TOOL_DIR)

PROTOCOL_H = os.path.join(ROOT, "libthimsy", "include", "thimsy", "padd_protocol.h")
SETTINGS_CPP = os.path.join(NANO_LINUX, "Settings.cpp")
ABXY_H = os.path.join(NANO, "NanoAbxy.h")

# The controls keys padd's sources may name that Nano's Settings rows are not to write on Linux,
# each with why. None today: every controls key padd reads is a setting Linux supports.
DELIBERATELY_UNSUPPORTED: dict = {}
CONTROLS_PREFIXES = ("persist.gammaos.hotkeys.", "persist.gammaos.gamepad.", "sys.gammaos.bindings.")
# The keys padd writes for Nano's overlay and the session are Android's (and the session's) own names,
# which Nano's control-key table (platform/linux/ControlKeys.cpp, from tools/nano-tree/control-keys.json)
# lists as data: they are not copies of padd's contract.
NANOS_OWN = {"kSummonKey", "kShowOverlayKey", "kButtonMapDeviceKey", "kSessionRequestKey"}


def read(path):
    with open(path, "r", encoding="utf-8") as fh:
        return fh.read()


def protocol(text):
    """The header's string constants {kName: value} and its tables {kName: [values]}, the identifiers
    in a table resolved to their values."""
    consts = dict(re.findall(r'inline constexpr const char\* (k\w+) = "([^"]*)";', text))
    tables = {}
    for name, body in re.findall(r"inline constexpr const char\* (k\w+)\[\] = \{(.*?)\};", text, re.S):
        items = [t.strip() for t in body.split(",") if t.strip()]
        tables[name] = [consts[t] if t in consts else t.strip('"') for t in items]
    return consts, tables


def constant(text, name):
    """The value of `constexpr <type> NAME = <value>;` (a number or a string literal)."""
    m = re.search(r"constexpr\s+(?:const\s+)?[\w:]+\s*\*?\s*" + re.escape(name) + r"\s*=\s*([^;]+);", text)
    if not m:
        raise AssertionError("no constant %s" % name)
    v = m.group(1).strip()
    if v.startswith('"'):
        return v.strip('"')
    return int(v, 0)


def watched(key, watched_keys):
    """Whether a change to KEY wakes padd: a watched key equal to it, or a prefix ending in '.'."""
    return any(key == w or (w.endswith(".") and key.startswith(w)) for w in watched_keys)


def sources(top, skip_dirs=()):
    """{path: text} of the .h and .cpp files under TOP, leaving out SKIP_DIRS (relative names)."""
    out = {}
    for dirpath, dirs, files in os.walk(top):
        dirs[:] = sorted(d for d in dirs if os.path.relpath(os.path.join(dirpath, d), top) not in skip_dirs)
        for f in sorted(files):
            if f.endswith((".cpp", ".h")):
                out[os.path.join(dirpath, f)] = read(os.path.join(dirpath, f))
    return out


def literals(text):
    """The string literals of C++ TEXT, comments left out."""
    from nanotree.ratchets import lex
    return [s for _line, s in lex(text)[1]]


ALL = (PROTOCOL_H, SETTINGS_CPP, ABXY_H, os.path.join(PADD, "core", "Chords.cpp"))


@unittest.skipUnless(all(os.path.isfile(p) for p in ALL), "no thimsy-padd or Nano Linux sources here")
class ControlsContract(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.consts, cls.tables = protocol(read(PROTOCOL_H))
        cls.padd = sources(PADD)
        cls.nano_linux = sources(NANO_LINUX, skip_dirs=("tests",))

    def test_the_header_parses(self):
        for name in ("kInterceptKey", "kPhysPrefix", "kSdlMappingPath", "kPlayerKeyPrefix", "kStagePidKey"):
            self.assertIn(name, self.consts)
        self.assertEqual(self.consts["kSdlMappingPath"],
                         self.consts["kInputDir"] + "/" + self.consts["kSdlMappingFile"])
        self.assertGreaterEqual(len(self.tables["kPaddSettings"]), 10)
        self.assertTrue(all(k.startswith(CONTROLS_PREFIXES) for k in self.tables["kPaddSettings"]))

    def test_phys_prefix(self):
        prefix = self.consts["kPhysPrefix"]
        self.assertEqual(prefix, "thimsy-padd/")
        abxy = read(ABXY_H)
        m = re.search(r'strncmp\(phys, "([^"]+)", (\d+)\)', abxy)
        self.assertIsNotNone(m, "NanoAbxy.h's isGammapadPad no longer accepts padd's phys prefix")
        self.assertEqual(m.group(1), prefix)
        self.assertEqual(int(m.group(2)), len(prefix))
        self.assertIn('strcmp(phys, "gammapad-virtual") == 0', abxy)  # Android's pad still counts

    def test_nanos_table_is_the_headers(self):
        self.assertIn("constexpr const auto& kPaddSettings = thimsy::padd::kPaddSettings;", read(SETTINGS_CPP))

    def test_padd_reads_every_setting_the_table_holds(self):
        # A key in kPaddSettings that padd never reads would be a Settings row that does nothing.
        names = {v: k for k, v in self.consts.items()}
        text = "".join(self.padd.values())
        unread = [v for v in self.tables["kPaddSettings"] if not re.search(r"\b%s\b" % names[v], text)]
        self.assertEqual(unread, [], "keys thimsy-padd does not read are unsupported on Linux")

    def test_padd_reads_no_controls_key_the_table_lacks(self):
        # The other way: a controls key padd reads (by the header's name or written out) that the
        # table lacks could never be written from Nano's Settings row on Linux.
        table = set(self.tables["kPaddSettings"]) | set(DELIBERATELY_UNSUPPORTED)
        named = [v for v in self.consts.values() if v.startswith(CONTROLS_PREFIXES)]
        written = [s for t in self.padd.values() for s in literals(t)
                   if s.startswith(CONTROLS_PREFIXES) and not s.endswith(".")]
        self.assertEqual(sorted(set(named + written) - table), [],
                         "controls keys padd reads that no Settings row can write (add them to kPaddSettings, "
                         "or to DELIBERATELY_UNSUPPORTED with the reason)")
        self.assertEqual(written, [], "padd names controls keys through thimsy/padd_protocol.h")

    def test_padd_hears_every_setting_linux_supports_for_it(self):
        keys = self.tables["kPaddSettings"]
        watched_keys = self.tables["kWatchedKeys"]
        unheard = [k for k in keys if not watched(k, watched_keys)]
        self.assertEqual(unheard, [], "settings padd would not notice changing")
        # The stage's pid gates the hotkey layer, and intercept is the menu: padd must hear both.
        self.assertTrue(watched(self.consts["kStagePidKey"], watched_keys))
        self.assertTrue(watched(self.consts["kInterceptKey"], watched_keys))

    def test_the_contract_is_written_once(self):
        # Neither side spells the header's values out again: a copy would be one the compiler no
        # longer keeps in step.
        values = {v: k for k, v in self.consts.items() if k not in NANOS_OWN}
        copies = []
        for path, text in list(self.padd.items()) + list(self.nano_linux.items()):
            for s in literals(text):
                if s in values:
                    copies.append("%s: \"%s\" (%s)" % (os.path.relpath(path, ROOT), s, values[s]))
        self.assertEqual(copies, [])

    def test_tap_keys_stay_clear_of_real_descriptors(self):
        abxy = read(ABXY_H)
        base = constant(abxy, "kTapKeyBase")
        # FdState's table has 1024 slots, keyed by fd % 1024; a tap key is base - player, players 1..63.
        self.assertLess(base, 1024)
        self.assertGreaterEqual(base - 63, 900)


PAD_MERGE_H = os.path.join(NANO, "NanoPadMerge.h")
RUMBLE_ROUTE_H = os.path.join(NANO, "NanoRumbleRoute.h")
PS3_MENU = os.path.join(NANO, "NanoMenuPS3Menu.cpp")
PLAYER_CASES = os.path.join(NANO, "test", "fixtures", "players", "cases.json")


@unittest.skipUnless(all(os.path.isfile(p) for p in (PROTOCOL_H, PAD_MERGE_H, PLAYER_CASES)),
                     "no Merge Controllers sources here")
class MergeControllers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.consts, cls.tables = protocol(read(PROTOCOL_H))
        cls.merge_h = read(PAD_MERGE_H)

    def test_the_shared_headers_name_the_protocols_keys(self):
        for name in ("kMergeDockedKey", "kMergeHandheldKey", "kDisplayModeKey"):
            self.assertEqual(constant(self.merge_h, name), self.consts[name], name)
        self.assertEqual(constant(read(RUMBLE_ROUTE_H), "kVibrationDeviceKey"), self.consts["kVibrationDeviceKey"])

    def test_linux_supports_the_rows_and_padd_hears_the_dock(self):
        table = self.tables["kPaddSettings"]
        for name in ("kMergeDockedKey", "kMergeHandheldKey", "kVibrationDeviceKey"):
            self.assertIn(self.consts[name], table, name)
        self.assertIn(self.consts["kDisplayModeKey"], self.tables["kWatchedKeys"])
        # The old key is retired: nothing names it any more, so a value an older build left is ignored.
        old = "persist.gammaos.gamepad.merge"
        self.assertNotIn(old, self.consts.values())
        for top in (NANO, PADD):
            for path, text in sources(top, skip_dirs=("test", "tests")).items():
                self.assertNotIn('"%s"' % old, text, os.path.relpath(path, ROOT))

    def test_both_menus_have_the_toggle(self):
        menu = read(PS3_MENU)
        binding = re.search(r'\{"Merge Controllers", SettingSource::kProp, ([\w:]+), "1", "0:Off,1:On"\}', menu)
        self.assertIsNotNone(binding, "the Merge Controllers binding")
        self.assertEqual(binding.group(1), "padmerge::kMergeDockedKey")
        quick = re.search(r"void NanoMenu::buildQuickControllerSubmenu\(Ps3Level& out\) \{(.*?)\n\}", menu, re.S)
        self.assertIsNotNone(quick)
        self.assertRegex(quick.group(1), r'quickLeafItem\(out\.items, "Merge Controllers",\s*nullptr, \d+, "merge"')
        settings = re.search(r"void NanoMenu::buildGpControllers\(Ps3Level& out\) \{(.*?)\n\}", menu, re.S)
        self.assertIsNotNone(settings)
        self.assertRegex(settings.group(1), r'gpLeaf\(out, "Merge Controllers"')
        # The row reads and writes the key of the dock state the device is in (the shared header's
        # mergeKeyFor), not only the docked key its binding names.
        self.assertRegex(menu, r"\bmergeKeyFor\(")

    def test_the_shared_player_cases_keep_the_owners_rule(self):
        with open(PLAYER_CASES, encoding="utf-8") as fh:
            doc = json.load(fh)
        steps = 0
        for case in doc["cases"]:
            merge, order, before, merged_before = False, [], {}, -1
            for n, st in enumerate(case["steps"]):
                where = "%s, step %d" % (case["name"], n)
                what = st["do"]
                if what == "arrive" and st["id"] not in order:
                    order.append(st["id"])
                elif what == "leave" and st["id"] in order:
                    order.remove(st["id"])
                elif what == "merge":
                    merge = st["on"]
                else:
                    self.assertIn(what, ("arrive", "leave"), where)
                players = {pid: num for pid, num in st["players"]}
                merged = st["merged"]
                # The connected pads, earliest first.
                self.assertEqual([pid for pid, _ in st["players"]], order, where)
                # Player 1: the built-in pad and, with merge on, the earliest connected pad; nobody
                # else. With merge off nothing is merged.
                ones = [pid for pid, num in players.items() if num == 1]
                if merge and order:
                    self.assertEqual(merged, order[0], where)
                    self.assertEqual(ones, [order[0]], where)
                else:
                    self.assertEqual(merged, -1, where)
                    self.assertEqual(ones, [], where)
                # The rest: unique numbers, 2 or more.
                rest = sorted(num for pid, num in players.items() if pid != merged)
                self.assertEqual(len(rest), len(set(rest)), where)
                self.assertTrue(all(num >= 2 for num in rest), where)
                # "The rest are players 2 - N" whenever the merged pad changes.
                if merged != merged_before or (what == "merge" and st["want"]):
                    self.assertEqual(rest, list(range(2, 2 + len(rest))), where)
                else:
                    # Otherwise nobody else's number moves, and an arrival takes the lowest free.
                    for pid, num in players.items():
                        if pid in before and (what != "arrive" or pid != st["id"]):
                            self.assertEqual(num, before[pid], where + ": pad %d" % pid)
                    if what == "arrive" and st["want"] and st["id"] != merged:
                        others = {num for pid, num in players.items() if pid != st["id"]}
                        lowest = next(k for k in range(2, 100) if k not in others)
                        self.assertEqual(players[st["id"]], lowest, where)
                self.check_changes(before, merged_before, st["want"], players, merged, where)
                before, merged_before = players, merged
                steps += 1
        self.assertGreaterEqual(steps, 60)

    def check_changes(self, before, merged_before, want, after, merged_after, where):
        """The step's changes, applied in order to the players before, give the players after; each
        unmirror names the pad's number then; no number is ever held twice; a renumber comes lowest
        new number first."""
        own = {pid: num for pid, num in before.items() if pid != merged_before}
        merged = merged_before
        renumbered = []
        for kind, pid, num in want:
            if kind == "unmirror":
                self.assertEqual(own.get(pid), num, where)
                del own[pid]
            elif kind == "mirror":
                self.assertNotIn(pid, own, where)
                self.assertNotEqual(pid, merged, where)
                self.assertNotIn(num, own.values(), where + ": number %d held twice" % num)
                self.assertGreaterEqual(num, 2, where)
                if pid in before and pid != merged_before:
                    renumbered.append(num)
                own[pid] = num
            elif kind == "merge":
                self.assertEqual((merged, num), (-1, 1), where)
                self.assertNotIn(pid, own, where)
                merged = pid
            else:
                self.assertEqual(kind, "unmerge", where)
                self.assertEqual((merged, num), (pid, 1), where)
                merged = -1
        self.assertEqual(merged, merged_after, where)
        want_after = dict(own)
        if merged >= 0:
            want_after[merged] = 1
        # A pad that left is in neither; every other pad is as the step says.
        self.assertEqual(want_after, after, where)
        self.assertEqual(renumbered, sorted(renumbered), where)

    def test_the_docked_and_merge_on_cases(self):
        with open(PLAYER_CASES, encoding="utf-8") as fh:
            doc = json.load(fh)
        for c in doc["docked"]:
            want = c["monitor"] and c["mode"] not in ("dual", "mirror")
            self.assertEqual(c["want"], want, c)
        for c in doc["merge_on"]:
            key = self.consts["kMergeDockedKey"] if c["docked"] else self.consts["kMergeHandheldKey"]
            value = c["docked_value"] if c["docked"] else c["handheld_value"]
            on = {"1": True, "true": True, "on": True, "yes": True, "y": True,
                  "0": False, "false": False, "off": False, "no": False, "n": False}.get(value, c["docked"])
            self.assertEqual(c["key"], key, c)
            self.assertEqual(c["want"], on, c)


class Helpers(unittest.TestCase):
    def test_protocol_constant_and_watched(self):
        consts, tables = protocol('inline constexpr const char* kA = "x.y";\n'
                                  'inline constexpr const char* kT[] = {\n    kA, "b.",\n};\n')
        self.assertEqual(consts, {"kA": "x.y"})
        self.assertEqual(tables, {"kT": ["x.y", "b."]})
        self.assertEqual(constant("constexpr int kTapKeyBase = 1023;\n", "kTapKeyBase"), 1023)
        self.assertTrue(watched("a.b", ["a."]))
        self.assertFalse(watched("ab", ["a"]))


if __name__ == "__main__":
    unittest.main()
