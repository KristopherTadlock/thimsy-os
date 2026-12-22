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
- Merge Controllers (OA-76 Q1, OA-77): the keys the Android-shared NanoPadMerge.h and
  NanoRumbleRoute.h name are the header's, Linux supports them, padd hears Nano's reassignment
  requests, both menus open the one External Controllers view with the row, the legacy Settings
  tree's External Controllers page has the row and lays out the same shared rows, and the shared player
  cases (nano/test/fixtures/players/cases.json, whose exact change lists Nano's NanoPadMerge_test and
  padd's shared_cases_test run) keep the owner's rule, checked as properties rather than by a second copy of the algorithm: player 1 is the
  built-in pad and at most one external pad; the other numbers are unique and 2 or more; numbers are
  assigned once (an arrival takes the lowest free number, 1 included while merge is on and nobody
  holds it, an unplug moves nobody else); a reassignment moves the pad and swaps with the one that had
  the number, within 1 (merge on) or 2 (merge off) to 8; merge off moves only player 1's pad, merge on
  only the one that joins; and each step's changes turn the players before into the players after.
- rumble under the menu (Q3, CU-W40-D17-1): padd's intercept change stops no effect, as nano-144.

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
# Settings padd reads outside those prefixes, each with why: Toolbox's "%s Button Opens Quick Menu"
# gives the function button to games; PhoneWindowManager reads it on Android, padd's hotkey layer on
# Linux (PADD-CHORDS, S-9, padd_settings.d/chords.inc).
CONTROLS_KEYS = {"persist.gammaos.nano.mode_quick_settings": "the function button's Toolbox switch (S-9)"}
# The keys padd writes for Nano's overlay and the session are Android's (and the session's) own names,
# which Nano's control-key table (platform/linux/ControlKeys.cpp, from tools/nano-tree/control-keys.json)
# lists as data: they are not copies of padd's contract.
# kGamePidKey (padd_settings.d/chords.inc) is the session's own key, which Nano's Launcher writes.
NANOS_OWN = {"kSummonKey", "kShowOverlayKey", "kButtonMapDeviceKey", "kSessionRequestKey", "kGamePidKey"}


def read(path):
    with open(path, "r", encoding="utf-8") as fh:
        return fh.read()


PADD_SETTINGS_D = os.path.join(os.path.dirname(PROTOCOL_H), "padd_settings.d")
FRAGMENT_TABLES = {"SETTING": "kPaddSettings", "WATCH": "kWatchedKeys"}


def padd_fragments(directory=PADD_SETTINGS_D):
    """The lines of the packages' padd_settings.d/*.inc (CU-REG-BUILD), in name order, comments left
    out: ("KEY", name, value), ("SETTING", key, None) and ("WATCH", key, None), a key being a
    constant's name or a string literal."""
    out = []
    if not os.path.isdir(directory):
        return out
    for f in sorted(os.listdir(directory)):
        if not f.endswith(".inc") or f == "fragments.inc":
            continue
        text = re.sub(r"//[^\n]*", "", read(os.path.join(directory, f)))
        for m in re.finditer(r'THIMSY_PADD_KEY\(\s*(k\w+)\s*,\s*"([^"]*)"\s*\)'
                             r'|THIMSY_PADD_(SETTING|WATCH)\(\s*(k\w+|"[^"]*")\s*\)', text):
            if m.group(1):
                out.append(("KEY", m.group(1), m.group(2)))
            else:
                out.append((m.group(3), m.group(4), None))
    return out


def protocol(text, frags=None):
    """The header's string constants {kName: value} and its tables {kName: [values]}, the identifiers
    in a table resolved to their values. The packages' padd_settings.d fragments count too (FRAGS, by
    default the ones on disk): their named keys join the constants and their entries the two tables,
    as the header takes them in."""
    consts = dict(re.findall(r'inline constexpr const char\* (k\w+) = "([^"]*)";', text))
    if frags is None:
        frags = padd_fragments()
    consts.update((a, b) for kind, a, b in frags if kind == "KEY")
    tables = {}
    for name, body in re.findall(r"inline constexpr const char\* (k\w+)\[\] = \{(.*?)\};", text, re.S):
        body = "\n".join(l for l in body.splitlines() if not l.strip().startswith("#"))
        items = [t.strip() for t in body.split(",") if t.strip()]
        tables[name] = [consts[t] if t in consts else t.strip('"') for t in items]
    for kind, a, _b in frags:
        if kind in FRAGMENT_TABLES:
            tables.setdefault(FRAGMENT_TABLES[kind], []).append(consts[a] if a in consts else a.strip('"'))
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


class PaddFragments(unittest.TestCase):
    """CU-REG-BUILD: the packages' padd_settings.d lines, read as padd_protocol.h takes them in."""

    def test_fragment_lines(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, "xform.inc"), "w", encoding="utf-8") as fh:
                fh.write('// SPDX-License-Identifier: MIT\n'
                         '// THIMSY_PADD_SETTING(kNotThis) in a comment counts for nothing\n'
                         'THIMSY_PADD_KEY(kInvertLeftXKey, "persist.gammaos.gamepad.invert_lx")\n'
                         'THIMSY_PADD_SETTING(kInvertLeftXKey)\n'
                         'THIMSY_PADD_WATCH("sys.thimsy.dock.")\n')
            with open(os.path.join(d, "fragments.inc"), "w", encoding="utf-8") as fh:
                fh.write('#include "thimsy/padd_settings.d/xform.inc"\n')
            self.assertEqual(padd_fragments(d), [
                ("KEY", "kInvertLeftXKey", "persist.gammaos.gamepad.invert_lx"),
                ("SETTING", "kInvertLeftXKey", None),
                ("WATCH", '"sys.thimsy.dock."', None)])

    @unittest.skipUnless(os.path.isfile(PROTOCOL_H), "no padd_protocol.h here")
    def test_the_header_takes_the_fragments_in_three_times(self):
        text = read(PROTOCOL_H)
        self.assertEqual(text.count('#include "padd_settings.d/fragments.inc"'), 3)
        for name in ("xform", "chords", "router", "mouse", "actions", "display", "leds"):
            self.assertIn('__has_include("thimsy/padd_settings.d/%s.inc")' % name,
                          read(os.path.join(PADD_SETTINGS_D, "fragments.inc")))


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
        self.assertTrue(all(k.startswith(CONTROLS_PREFIXES) or k in CONTROLS_KEYS
                            for k in self.tables["kPaddSettings"]))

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
PLAN_V1_H = os.path.join(PADD, "core", "PadPlanV1.h")
PLAN_V1_CASES = os.path.join(os.path.dirname(PADD), "tests", "traces", "players", "plan_v1_cases.json")
SETTINGS_TREE = os.path.join(NANO, "NanoMenuSettingsTree.cpp")
SETTINGS_RENDER = os.path.join(NANO, "NanoMenuSettingsRender.cpp")


@unittest.skipUnless(all(os.path.isfile(p) for p in (PROTOCOL_H, PAD_MERGE_H, PLAYER_CASES)),
                     "no Merge Controllers sources here")
class MergeControllers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.consts, cls.tables = protocol(read(PROTOCOL_H))
        cls.merge_h = read(PAD_MERGE_H)

    def test_the_shared_headers_name_the_protocols_keys(self):
        self.assertEqual(constant(self.merge_h, "kMergeKey"), self.consts["kMergeKey"])
        # The shared plan has 16 players (owner56-1); padd keeps its own older plan and publishes its 8 until
        # CU-SYNC57-6's padd half, which makes these one number again.
        self.assertEqual(constant(self.merge_h, "kMaxPlayers"), 16)
        self.assertEqual(constant(read(PLAN_V1_H), "kMaxPlayers"), constant(read(PROTOCOL_H), "kMaxPublishedPlayers"))
        self.assertEqual(constant(read(RUMBLE_ROUTE_H), "kVibrationDeviceKey"), self.consts["kVibrationDeviceKey"])

    def test_linux_supports_the_row_and_padd_hears_the_requests(self):
        table = self.tables["kPaddSettings"]
        for name in ("kMergeKey", "kVibrationDeviceKey"):
            self.assertIn(self.consts[name], table, name)
        self.assertIn(self.consts["kAssignKey"], self.tables["kWatchedKeys"])
        # padd writes the players and the pads itself: hearing them would wake its own loop.
        for name in ("kPadsKey", "kMergedKey"):
            self.assertFalse(watched(self.consts[name], self.tables["kWatchedKeys"]), name)
        # OA-76's two keys were never shipped: nothing names them. The old key is read only where the new one
        # is not stored (player_slots_plan.md section 14), by the shared headers' one reader, never by padd.
        # Merging no longer reads the display mode (OA-77 F2).
        readers = {"NanoPadMerge.h", "NanoSlots.h"}
        for old in ("persist.gammaos.gamepad.merge", "persist.gammaos.gamepad.merge.docked",
                    "persist.gammaos.gamepad.merge.handheld"):
            self.assertNotIn(old, self.consts.values())
            for top in (NANO, PADD):
                for path, text in sources(top, skip_dirs=("test", "tests")).items():
                    if top == NANO and old == "persist.gammaos.gamepad.merge" and os.path.basename(path) in readers:
                        self.assertIn('kMergeOldKey = "%s"' % old, text)
                        continue
                    self.assertNotIn('"%s"' % old, text, os.path.relpath(path, ROOT))
        self.assertNotIn("persist.gammaos.display.mode", self.consts.values())
        for path, text in list(sources(PADD).items()) + [(PAD_MERGE_H, self.merge_h)]:
            self.assertNotIn("display.mode", text, os.path.relpath(path, ROOT))
            self.assertNotIn("NanoMonitor", text, os.path.relpath(path, ROOT))

    def test_the_menus_open_one_external_controllers_view(self):
        # The External Controllers screen (player_slots_plan.md section 10), which Quick Menu > Controller and
        # Gamepad Settings > Controllers both open: one view over the shared rows (NanoExtPads.h), one key.
        menu = read(PS3_MENU)
        binding = re.search(r'\{"Merge Controllers", SettingSource::kProp, ([\w:]+), "1", "0:Off,1:On"\}', menu)
        self.assertIsNotNone(binding, "the Merge Controllers binding")
        self.assertEqual(binding.group(1), "padmerge::kMergeKey")
        self.assertNotRegex(menu, r"\bmergeKeyFor\(|\bkMergeDockedKey\b|\bkMergeHandheldKey\b")

        def body(name):
            m = re.search(r"void NanoMenu::%s\(Ps3Level& out\) \{(.*?)\n\}" % name, menu, re.S)
            self.assertIsNotNone(m, name)
            return m.group(1)

        quick, settings, view = body("buildQuickControllerSubmenu"), body("buildGpControllers"), body("buildExtPadsSubmenu")
        self.assertRegex(quick, r'quickActionItem\("External Controllers", QA_EXT_PADS_MENU,')
        self.assertRegex(settings, r'quickActionItem\("External Controllers", QA_EXT_PADS_MENU,')
        self.assertNotIn('"Merge Controllers"', quick)
        self.assertIn('gpLeaf(out, "Merge Controllers", nullptr, 5);', settings)
        self.assertRegex(view, r"case extpads::RowKind::Merge:\s*it\.a = QA_EXT_PADS_MERGE;")
        # The rows and the request are the shared rules', which the tree's page uses too.
        self.assertIn("extpads::buildRows(mExtPads, extPadsMergeOn(), extPadsEnableOn(), extTr())", view)
        self.assertIn("extpads::buildPicker(mExtPads, mExtPadId, extTr())", body("buildExtPadPicker"))
        # The view's rows come from the platform's controller service, and a choice goes back to it.
        self.assertIn("nanoplat::get().pads", menu)
        self.assertRegex(menu, r"case QA_EXT_PADS_MENU:.*buildExtPadsSubmenu")
        self.assertRegex(menu, r"case QA_EXT_PAD_SET:\s*extPadAssign\(it\.b\)")

    def test_the_settings_tree_has_the_external_controllers_page(self):
        # The owner, 2026-12-06 ("Should the old Settings tree get the External Controllers sub-menu
        # too?"): "Yes, add it". Gamepad > External Controllers: the one Merge Controllers toggle on the
        # one key (unset on), then the shared rows; a Player Number page from the shared picker rows;
        # the request, the closing rule, the lights and the reads are the PS3 view's (OA-73).
        tree = read(SETTINGS_TREE)
        gamepad = re.search(r'b\.beginCategory\("gos_gamepad", "Gamepad"\);(.*?)\n      b\.endCategory\(\);', tree, re.S)
        self.assertIsNotNone(gamepad, "the Gamepad category")
        page = re.search(r'b\.beginCategory\(kSettingsExtPadsId, "External Controllers"\);(.*?)b\.endCategory\(\);',
                         gamepad.group(1), re.S)
        self.assertIsNotNone(page, "Gamepad > External Controllers")
        self.assertRegex(page.group(1), r'b\.toggle\("gp_merge", "Merge Controllers",\s*'
                                        r'SettingSource::kProp, padmerge::kMergeKey, "1"\)')
        self.assertEqual(tree.count('"Merge Controllers"'), 1, "one Merge Controllers row in the tree")
        for helper in ("extpads::buildRows(mExtPads, extPadsMergeOn(), extPadsEnableOn(),", "extpads::buildPicker(",
                       "extPadOpen(", "extPadListed()", "extPadRequest(", "extPadStepPress(", "extPadVibrateId(",
                       "extPadsRead()"):
            self.assertIn(helper, tree, helper)
        # The tree does not ask the platform itself or keep a copy of the rule.
        self.assertNotIn("nanoplat::get().pads", tree)
        self.assertNotRegex(tree, r"padmerge::(reassigned|firstChoice|kMaxPlayers)")
        self.assertRegex(tree, r"case SettingNodeType::kExtPad:\s*settingsExtPadOpen\(nodeIdx\)")
        self.assertRegex(tree, r"case SettingNodeType::kExtPadSet: \{\s*const int player = node\.arg;[^\n]*\n\s*settingsExtPadAssign\(player\)")
        self.assertIn("settingsExtPadsTick();", read(SETTINGS_RENDER))

    def test_the_shared_cases_keep_owner56_1(self):
        """The shared table (NanoPadMerge_test, gammapad's and thimsy-padd's suites run it) against the owner's
        words of owner56-1, read without the planner: 16 players, the built-in controls always player 1 and
        never waiting, an arrival takes the lowest free number (a returning one its own), and a connection or
        a departure renumbers nobody. A shared number needs a choice by hand."""
        with open(PLAYER_CASES, encoding="utf-8") as fh:
            doc = json.load(fh)
        self.assertEqual(doc["max_players"], constant(self.merge_h, "kMaxPlayers"))
        steps = 0
        for case in doc["cases"]:
            built_in, before = set(), {}
            for n, st in enumerate(case["steps"]):
                where = "%s, step %d" % (case["name"], n)
                what = st["do"]
                if st.get("built_in"):
                    built_in.add(st["id"])
                for m in st.get("members", []):
                    if m.get("built_in"):
                        built_in.add(m["id"])
                if "players" not in st:
                    continue
                now = {pid: (num, manual) for pid, num, manual in st["players"]}
                for pid, (num, manual) in now.items():
                    self.assertTrue(0 <= num <= 16, where)
                    if pid in built_in:
                        self.assertEqual((num, manual), (1, 0), where)
                holders = {}
                for pid, (num, manual) in now.items():
                    if num > 1:
                        holders.setdefault(num, []).append(manual)
                for num, marks in holders.items():
                    if len(marks) > 1:
                        self.assertTrue(any(marks), "%s: %d shared with no choice by hand" % (where, num))
                self.assertLessEqual(sum(1 for pid, (num, manual) in now.items()
                                         if num == 1 and not manual and pid not in built_in), 1, where)
                if what in ("arrive", "leave"):
                    for pid, was in before.items():
                        if pid in now and pid != st["id"] and was[0] != 0:
                            self.assertEqual(now[pid], was, where + ": renumbered")
                before = now
                steps += 1
        self.assertGreaterEqual(steps, 150)

    def test_padds_plan_cases_keep_the_older_rule(self):
        """thimsy-padd's plan until CU-SYNC57-6 (core/PadPlanV1.h, OA-77): the older table, checked as before."""
        with open(PLAN_V1_CASES, encoding="utf-8") as fh:
            doc = json.load(fh)
        steps = 0
        for case in doc["cases"]:
            merge, order, before, merged_before = True, [], {}, -1
            last_merged = None  # player 1's pad when merge was last turned off
            for n, st in enumerate(case["steps"]):
                where = "%s, step %d" % (case["name"], n)
                what = st["do"]
                was_merge = merge
                if what == "arrive" and st["id"] not in order:
                    order.append(st["id"])
                elif what == "leave" and st["id"] in order:
                    order.remove(st["id"])
                elif what == "merge":
                    merge = st["on"]
                else:
                    self.assertIn(what, ("arrive", "leave", "assign"), where)
                players = {pid: num for pid, num in st["players"]}
                merged = st["merged"]
                # The connected pads, earliest first.
                self.assertEqual([pid for pid, _ in st["players"]], order, where)
                # Player 1: the built-in pad and at most one external pad, the merged one; with merge
                # off, nobody else.
                ones = [pid for pid, num in players.items() if num == 1]
                self.assertEqual(ones, [] if merged < 0 else [merged], where)
                if not merge:
                    self.assertEqual(merged, -1, where)
                # The rest: unique numbers, 2 or more.
                rest = sorted(num for pid, num in players.items() if pid != merged)
                self.assertEqual(len(rest), len(set(rest)), where)
                self.assertTrue(all(num >= 2 for num in rest), where)
                moved = sorted(pid for pid in players if pid in before and players[pid] != before[pid])
                if what == "arrive":
                    # Assigned once: nobody else moves; the arrival takes the lowest free number, 1
                    # while merge is on and nobody holds it.
                    self.assertEqual(moved, [], where)
                    if st["want"]:
                        others = {num for pid, num in players.items() if pid != st["id"]}
                        first = 1 if merge else 2
                        lowest = next(k for k in range(first, 100) if k not in others)
                        self.assertEqual(players[st["id"]], lowest, where)
                elif what == "leave":
                    # No promotion, no renumbering.
                    self.assertEqual(moved, [], where)
                elif what == "assign":
                    pid, want = st["id"], st["player"]
                    ok = pid in before and (1 if merge else 2) <= want <= 8 and before[pid] != want
                    if not ok:
                        self.assertEqual((st["want"], players), ([], before), where)
                    else:
                        self.assertEqual(players[pid], want, where)
                        held = [p for p, num in before.items() if num == want and p != pid]
                        self.assertEqual(moved, sorted([pid] + held), where)
                        for p in held:
                            self.assertEqual(players[p], before[pid], where)
                elif what == "merge" and merge != was_merge:
                    if not merge:
                        # Off: only player 1's pad moves, to the lowest free number of 2 or more.
                        self.assertEqual(moved, [] if merged_before < 0 else [merged_before], where)
                        if merged_before >= 0:
                            others = {num for p, num in players.items() if p != merged_before}
                            self.assertEqual(players[merged_before], next(k for k in range(2, 100) if k not in others),
                                             where)
                        last_merged = merged_before if merged_before >= 0 else None
                    else:
                        # On: the pad that was player 1 when it went off (if still here), else the
                        # earliest connected, joins; nobody else moves.
                        joins = last_merged if last_merged in order else (order[0] if order else -1)
                        self.assertEqual(merged, joins, where)
                        self.assertEqual(moved, [] if joins < 0 else [joins], where)
                        last_merged = None
                if what == "leave" and st["id"] == last_merged:
                    last_merged = None
                self.check_changes(before, merged_before, st["want"], players, merged, where)
                before, merged_before = players, merged
                steps += 1
        self.assertGreaterEqual(steps, 100)

    def check_changes(self, before, merged_before, want, after, merged_after, where):
        """The step's changes, applied in order to the players before, give the players after; each
        unmirror names the pad's number then; no number is ever held twice; every place is given up
        before any is taken."""
        own = {pid: num for pid, num in before.items() if pid != merged_before}
        merged = merged_before
        taking = False
        for kind, pid, num in want:
            if kind in ("unmirror", "unmerge"):
                self.assertFalse(taking, where + ": a place given up after one was taken")
            else:
                taking = True
            if kind == "unmirror":
                self.assertEqual(own.get(pid), num, where)
                del own[pid]
            elif kind == "mirror":
                self.assertNotIn(pid, own, where)
                self.assertNotEqual(pid, merged, where)
                self.assertNotIn(num, own.values(), where + ": number %d held twice" % num)
                self.assertGreaterEqual(num, 2, where)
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

    def test_the_merge_on_cases(self):
        with open(PLAYER_CASES, encoding="utf-8") as fh:
            doc = json.load(fh)
        for c in doc["merge_on"]:
            words = {"1": True, "true": True, "on": True, "yes": True, "y": True,
                     "0": False, "false": False, "off": False, "no": False, "n": False}
            # The older key counts only while the new one is not stored (player_slots_plan.md section 14).
            on = words.get(c["value"] or c["old_value"], True)
            self.assertEqual(c["want"], on, c)


class RumbleUnderTheMenu(unittest.TestCase):
    """Q3 (W40-D17, DECISIONS.md CU-W40-D17-1): nano-144's gammapad stops no effect when the Quick
    Menu opens, so padd's intercept change leaves rumble playing."""

    def test_intercept_stops_no_rumble(self):
        with open(os.path.join(PADD, "main.cpp"), encoding="utf-8") as f:
            text = f.read()
        start = text.index("void interceptChanged(bool on) override {")
        end = text.index("\n    }\n", start)
        body = re.sub(r"//[^\n]*", "", text[start:end])
        for call in ("stopAll", "ffStop", "ffErase", "rumble", "Rumble"):
            self.assertNotIn(call, body, f"interceptChanged calls {call}")


class Helpers(unittest.TestCase):
    def test_protocol_constant_and_watched(self):
        consts, tables = protocol('inline constexpr const char* kA = "x.y";\n'
                                  'inline constexpr const char* kT[] = {\n    kA, "b.",\n};\n', frags=[])
        self.assertEqual(consts, {"kA": "x.y"})
        self.assertEqual(tables, {"kT": ["x.y", "b."]})
        self.assertEqual(constant("constexpr int kTapKeyBase = 1023;\n", "kTapKeyBase"), 1023)
        self.assertTrue(watched("a.b", ["a."]))
        self.assertFalse(watched("ab", ["a"]))


if __name__ == "__main__":
    unittest.main()
