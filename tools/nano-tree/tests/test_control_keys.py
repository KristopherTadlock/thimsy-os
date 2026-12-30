"""Control keys (docs/linux/IMPLEMENTATION.md B.2, H.4): every gammaos-nano.rc trigger, every rc trigger
elsewhere in the patch that names one of Nano's keys, every framework listener of Nano's keys and init's
control keys has a row in tools/nano-tree/control-keys.json, and the rows Nano's Linux process acts on
are exactly kControlRows in nano/platform/linux/ControlKeys.cpp. Fork-only: it never gates an Android
build. Run with

  python3 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_control_keys.py

`python3 tools/nano-tree/tests/test_control_keys.py --list` prints the derived triggers and keys with
their rows.
"""
from __future__ import annotations

import os
import re
import sys
import unittest

TOOL_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(TOOL_DIR))
sys.path.insert(0, TOOL_DIR)

from nanotree.config import Layout, Upstream  # noqa: E402
from nanotree.controlkeys import (check_table, covering_row, cpp_fragment_rows, cpp_rows, derive,  # noqa: E402
                                  effective_cpp_rows, expected_cpp_rows, load_props, load_table, merge_rows,
                                  rc_triggers)

NANO = os.path.join(ROOT, "nano")
TABLE = os.path.join(TOOL_DIR, "control-keys.json")
PROPS = os.path.join(TOOL_DIR, "props.txt")
CPP = os.path.join(NANO, "platform", "linux", "ControlKeys.cpp")
CPP_FRAGMENTS = os.path.join(NANO, "platform", "linux", "controlkeys.d")
RC = os.path.join(NANO, "gammaos-nano.rc")
SESSION_DOC = os.path.join(ROOT, "linux", "docs", "session.md")
SESSION = os.path.join(ROOT, "rust", "crates", "thimsy-session", "src")


def _derived():
    patch = Layout(ROOT).read_patch()
    return derive(NANO, patch, Upstream.load(ROOT).prefix, load_props(PROPS))


def _linux_platform_keys():
    """Quoted property literals in nano/platform/linux/*.cpp, *.h and controlkeys.d/*.inc."""
    keys = set()
    plat = os.path.join(NANO, "platform", "linux")
    paths = [os.path.join(plat, n) for n in os.listdir(plat) if n.endswith((".cpp", ".h"))]
    if os.path.isdir(CPP_FRAGMENTS):
        paths += [os.path.join(CPP_FRAGMENTS, n) for n in os.listdir(CPP_FRAGMENTS) if n.endswith(".inc")]
    for path in paths:
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            keys.update(re.findall(r'"((?:sys|persist|ro)\.[a-z0-9_.]+)"', f.read()))
    return keys


@unittest.skipUnless(os.path.isfile(RC) and os.path.isfile(TABLE), "no nano/ or control-keys.json here")
class ControlKeys(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.table = load_table(TABLE)
        cls.derived = _derived()

    def test_every_trigger_and_listener_has_a_row(self):
        problems = check_table(self.table, self.derived)
        self.assertFalse(problems, "tools/nano-tree/control-keys.json:\n  " + "\n  ".join(problems))

    def test_every_rc_trigger_line_is_covered(self):
        # Independent of derive(): every `on ... property:` line of gammaos-nano.rc, read directly.
        with open(RC, "r", encoding="utf-8") as f:
            text = f.read()
        lines = [ln for ln in text.splitlines() if re.match(r"\s*on\s+.*property:", ln)]
        triggers = rc_triggers(text)
        self.assertGreaterEqual(len(lines), 18)
        self.assertGreaterEqual(len(triggers), 15)
        rows = self.table["rows"]
        missing = [t for t in triggers if covering_row(t, rows) is None]
        self.assertFalse(missing, "gammaos-nano.rc triggers without a row: %s" % missing)

    def test_cpp_table_matches(self):
        # kControlRows less what the controlkeys.d fragments replace, then their rows (CU-REG-NANO),
        # against control-keys.json with control-keys.d's rows merged in (load_table).
        with open(CPP, "r", encoding="utf-8") as f:
            base = cpp_rows(f.read())
        frags = []
        if os.path.isdir(CPP_FRAGMENTS):
            for name in sorted(os.listdir(CPP_FRAGMENTS)):
                if name.endswith(".inc"):
                    with open(os.path.join(CPP_FRAGMENTS, name), "r", encoding="utf-8") as f:
                        frags.extend(cpp_fragment_rows(f.read()))
        have = effective_cpp_rows(base, frags)
        want = expected_cpp_rows(self.table)
        self.assertEqual(len(have), len(set(have)), "duplicate rows in ControlKeys.cpp")
        only_cpp = sorted(set(have) - set(want))
        only_json = sorted(set(want) - set(have))
        self.assertFalse(only_cpp or only_json,
                         "ControlKeys.cpp and control-keys.json disagree:\n  only in ControlKeys.cpp: %s\n"
                         "  only in control-keys.json: %s" % (only_cpp, only_json))

    def test_session_verbs_are_documented(self):
        with open(SESSION_DOC, "r", encoding="utf-8") as f:
            doc = f.read()
        for r in self.table["rows"]:
            route = r.get("route", "")
            if route.startswith("session:"):
                verb = route[len("session:"):]
                # The verb in the first cell of a row of the verb table ("| `poweroff`, `reboot` |").
                self.assertRegex(doc, r"(?m)^\| [^|\n]*`%s`" % re.escape(verb),
                                 "%s: verb %s is not in linux/docs/session.md" % (r["match"], verb))

    def test_session_keys_are_watched_by_the_session(self):
        """A "session-key" row means thimsy-session reads the key itself (G9-8): session.md's key
        table names it as Nano's, and session/watches.rs acts on that literal key."""
        with open(SESSION_DOC, "r", encoding="utf-8") as f:
            doc = f.read()
        with open(os.path.join(SESSION, "session", "watches.rs"), "r", encoding="utf-8") as f:
            watches = f.read()
        keys = sorted({r["match"].split("=", 1)[0] for r in self.table["rows"] if r.get("route") == "session-key"})
        self.assertIn("sys.powerctl", keys)
        self.assertIn("sys.gammaos.nano.scrape_run", keys)
        for key in keys:
            self.assertRegex(doc, r"(?m)^\| `%s` \| Nano" % re.escape(key), "%s: not in session.md's key table" % key)
            name = re.search(r'\nconst (\w+): &str = "%s";' % re.escape(key), watches)
            assert name, "%s: thimsy-session's watches.rs does not read it" % key
            self.assertRegex(watches, r"\n +%s(?: if [^\n]*)? => " % name.group(1), key)
        # sys.boot_completed is ControlKeys' (first-frame), never the session's.
        for folder, dirs, files in os.walk(SESSION):
            dirs[:] = [d for d in dirs if d != "tests"]
            for file in files:
                with open(os.path.join(folder, file), "r", encoding="utf-8") as f:
                    self.assertNotIn('"sys.boot_completed"', f.read(), file)

    def test_routed_triggers_name_nanos_keys(self):
        # props.txt is generated from Nano's shared files. A key only Nano's Linux half names (for
        # example sys.gammaos.ota.prestage, which moved behind the Updater seam) counts too.
        props = set(load_props(PROPS)) | _linux_platform_keys()
        for r in self.table["rows"]:
            if r["disposition"] != "routed":
                continue
            key = r["match"].split("=", 1)[0]
            self.assertIn(key, props, "%s is routed but Nano's files never name %s" % (r["match"], key))


class Unit(unittest.TestCase):
    def test_rc_triggers(self):
        text = ("on property:a.b=1 && property:c.d=\n    setprop x 1\non early-init && property:ro.x=y\n"
                "on late-init\non property:a.b=1\n")
        self.assertEqual(rc_triggers(text), ["a.b=1 && c.d=", "early-init && ro.x=y", "a.b=1"])

    def test_check_table(self):
        derived = {"a.b=1": ["rc"], "sys.k": ["X.java"], "persist.p": ["Y.java"]}
        rows = [
            {"match": "a.b=1", "disposition": "routed", "route": "session:sleep", "note": "n"},
            {"match": "persist.*", "disposition": "store-only", "note": "n"},
            {"match": "old.key", "disposition": "refused", "note": "n"},
            {"match": "man.key", "disposition": "refused", "note": "n", "source": "manual"},
        ]
        problems = check_table({"rows": rows}, derived)
        self.assertTrue(any("no row for sys.k" in p for p in problems), problems)
        self.assertTrue(any("stale row old.key" in p for p in problems), problems)
        self.assertFalse(any("man.key" in p for p in problems), problems)
        self.assertFalse(any("persist" in p for p in problems), problems)

    def test_expected_cpp_rows(self):
        rows = [
            {"match": "a.b=1", "disposition": "routed", "route": "session:sleep", "reset": "0", "note": "n"},
            {"match": "k", "value": "1", "disposition": "routed", "route": "first-frame", "note": "n"},
            {"match": "s", "disposition": "routed", "route": "session-key", "note": "n"},
            {"match": "ctl.start", "disposition": "refused", "note": "n"},
            {"match": "x=1 && y=2", "disposition": "refused", "note": "n"},
            {"match": "st", "disposition": "store-only", "note": "n"},
        ]
        self.assertEqual(expected_cpp_rows({"rows": rows}), [
            ("a.b", "1", "Session", "sleep", "0"),
            ("k", "1", "FirstFrame", "", ""),
            ("ctl.start", "", "Refuse", "", ""),
        ])

    def test_fragments(self):
        # CU-REG-NANO: a fragment row replaces the base row with the same match (JSON) or the same key
        # and value (C++), else it is added; a wildcard matches a wildcard.
        base = [{"match": "a=1", "disposition": "refused", "note": "n"}, {"match": "b", "disposition": "refused", "note": "n"}]
        frag = [{"match": "a=1", "disposition": "routed", "route": "session:x", "note": "n"},
                {"match": "c", "disposition": "refused", "note": "n"}]
        self.assertEqual([r["match"] for r in merge_rows(base, frag)], ["a=1", "b", "c"])
        self.assertEqual(merge_rows(base, frag)[0]["route"], "session:x")
        two = merge_rows(base, [frag[0], dict(frag[0])])
        self.assertEqual(len(two), 3)   # a second fragment row for one match stays: check_table reports it
        self.assertTrue(any("two rows for a=1" in p for p in check_table({"rows": two}, {})))
        inc = "\n".join(['// a comment', '{"a", "1", Action::Session, "x", ""},', '',
                         '{"k", "*", Action::Refuse, "", ""},', ''])
        frows = cpp_fragment_rows(inc)
        self.assertEqual(frows, [("a", "1", "Session", "x", ""), ("k", "*", "Refuse", "", "")])
        base_rows = [("a", "1", "Refuse", "", ""), ("a", "2", "Refuse", "", ""), ("k", "", "Refuse", "", "")]
        self.assertEqual(effective_cpp_rows(base_rows, frows),
                         [("a", "2", "Refuse", "", ""), ("a", "1", "Session", "x", ""), ("k", "*", "Refuse", "", "")])
        with self.assertRaises(ValueError):
            cpp_fragment_rows('{"a", nullptr},')

    def test_cpp_rows(self):
        text = ('x\n// BEGIN control-keys\nconst Row r[] = {\n    {"a.b", "1", Action::Session, "sleep", "0"},\n'
                '};\n// END control-keys\n')
        self.assertEqual(cpp_rows(text), [("a.b", "1", "Session", "sleep", "0")])
        with self.assertRaises(ValueError):
            cpp_rows('// BEGIN control-keys\n    {"a", nullptr, Action::Refuse},\n// END control-keys\n')


def _list() -> int:
    table = load_table(TABLE)
    for item, where in _derived().items():
        r = covering_row(item, table["rows"])
        print("%-60s %-12s %-24s %s" % (item[:60], r["disposition"] if r else "MISSING",
                                        (r or {}).get("route", ""), ", ".join(where[:2])))
    return 0


if __name__ == "__main__":
    if sys.argv[1:] == ["--list"]:
        sys.exit(_list())
    unittest.main()
