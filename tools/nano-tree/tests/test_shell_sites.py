"""The shell gate's reach (docs/linux/IMPLEMENTATION.md B.5, H.4; OA-4 migration steps 0 and 1).

- Every process-starting function Nano's Linux-compiled shared files call is wrapped by
  nano/platform/linux/linker-wraps.txt, so none bypasses the gate.
- Every fork-and-exec site has a reviewed row with its Linux behaviour, so a new site arriving from
  nano-144 fails until it has one.
- The program starts may not grow: their ceilings are the "spawners" of tools/nano-tree/linux-ratchets.json
  (shared with test_linux_ratchets.py), and they only shrink as the migration moves the commands behind
  nanoplat.
- The gate refuses by default (ShellGate.cpp). Its temporary allow-list (kAllow) has exactly the reviewed
  entries below, each naming its call site and marked "TODO(OA-4 step 4): remove".

Fork-only. Run with

  py -3.12 -B -m unittest discover -s tools/nano-tree/tests -p test_shell_sites.py
"""
from __future__ import annotations

import json
import os
import re
import sys
import unittest
from typing import Dict, List, Tuple

TOOL_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(TOOL_DIR))
sys.path.insert(0, TOOL_DIR)

from nanotree.ratchets import SPAWNERS, _read, lex, linux_shared_sources  # noqa: E402

NANO = os.path.join(ROOT, "nano")
WRAPS = os.path.join(NANO, "platform", "linux", "linker-wraps.txt")
GATE = os.path.join(NANO, "platform", "linux", "ShellGate.cpp")
BASELINE = os.path.join(TOOL_DIR, "linux-ratchets.json")
LOWER = "py -3.12 tools/nano-tree/tests/test_linux_ratchets.py --lower"

# Functions that start a program (and pclose, which the gate must see to answer its own streams).
WRAPPED_FUNCS = SPAWNERS + ("pclose",)
CALL = re.compile(r"(?<![A-Za-z0-9_.>:])(?:(?:::)?std::|::)?(%s)\s*\(" % "|".join(WRAPPED_FUNCS))
EXEC_FUNCS = ("execv", "execvp", "execve", "execl", "execlp", "execle", "execvpe", "fexecve")
# fork and vfork start nothing by themselves (the exec after them does): they need no wrap.
UNWRAPPED_OK = ("fork", "vfork")

# Fork-and-exec sites in Linux-compiled shared code (files calling an exec function), with what the gate
# does to them on Linux. NanoOtaCheck.cpp's are compiled out (NANO_WITH_OTACHECK, never on Linux: CU-REG-NANO-13).
# NanoMenuEsdeMenu.cpp's esdeRunProc is gone: the theme downloader runs on Http, FileOps and nanoarc
# (CU-ESDE-THEMES), so it starts no program on Linux.
EXEC_SITES: Dict[str, str] = {
    "NanoSdMove.cpp": "runArgv (and the BIOS RunFn callbacks): /system/bin/am, appops, logcat and pidof "
                      "<package> refused (ENOENT, the child _exit(127)s); every caller ignores or only logs "
                      "their result. Its relabels go through FileOps (W39-SYNC035B), which does nothing on Linux",
}

# The gate's temporary allow-list (ShellGate.cpp kAllow): call site -> why it may still run on Linux.
# An entry is added only after review against OA-4, and removed by migration step 4.
ALLOW_LIST: Dict[str, str] = {
    "NanoMenuSetupWizard.cpp:318 tzStandardOffset": "TZ=<zone> date -d @<epoch> +%z: busybox date and the "
                                                     "image's zoneinfo give the setup wizard a zone's offset",
}


def _wrapped():
    with open(WRAPS, "r", encoding="utf-8") as f:
        return {ln.split("#", 1)[0].strip() for ln in f if ln.split("#", 1)[0].strip()}


def _calls():
    """{function: {file: count}} over the Linux-compiled shared files, in code (not comments or strings)."""
    out: Dict[str, Dict[str, int]] = {}
    for rel in linux_shared_sources(NANO):
        code, _ = lex(_read(os.path.join(NANO, *rel.split("/"))))
        for m in CALL.finditer(code):
            per = out.setdefault(m.group(1), {})
            per[rel] = per.get(rel, 0) + 1
    return out


def allow_entries(text: str) -> List[Tuple[str, str]]:
    """(site, the comment block above it) for each entry of ShellGate.cpp's kAllow."""
    m = re.search(r"constexpr AllowRule kAllow\[\] = \{\n(.*?)\n\};", text, re.S)
    if not m:
        return []
    out = []
    comment: List[str] = []
    for line in m.group(1).split("\n"):
        s = line.strip()
        if s.startswith("//"):
            comment.append(s[2:].strip())
            continue
        e = re.match(r'\{"([^"]+)",\s*kVia', s)
        if e:
            out.append((e.group(1), " ".join(comment)))
            comment = []
    return out


def allow_words(text: str) -> List[Tuple[str, List[str]]]:
    """(site, the pattern's words) for each entry of ShellGate.cpp's kAllow."""
    return [(m.group(1), re.findall(r'"([^"]*)"', m.group(2)))
            for m in re.finditer(r'\{"([^"]+)",\s*kVia\w+,\s*\{((?:"[^"]*",\s*)+)nullptr\}\}', text)]


def sends(source: str, words: List[str]) -> bool:
    """SOURCE builds the command the pattern WORDS allow: its literal parts as whole string literals in
    one statement, with a value in place of each {class}."""
    parts = [re.escape(p) for p in re.split(r"\{\w+\}", " ".join(words))]
    parts[-1] += r"(?: 2>/dev/null)?"
    return re.search(r"[^;]*?".join('"%s"' % p for p in parts), source) is not None


@unittest.skipUnless(os.path.isfile(WRAPS), "no nano/platform/linux here")
class ShellSites(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.calls = _calls()

    def test_every_spawner_is_wrapped(self):
        missing = sorted(f for f in self.calls if f not in _wrapped() and f not in UNWRAPPED_OK)
        self.assertFalse(missing, "Nano calls %s, which linker-wraps.txt does not wrap: the shell gate would be "
                         "bypassed (%s)" % (missing, {f: sorted(self.calls[f])[:3] for f in missing}))

    def test_exec_sites_have_rows(self):
        sites = set()
        for fn in EXEC_FUNCS:
            sites.update(self.calls.get(fn, {}))
        self.assertEqual(sorted(sites), sorted(EXEC_SITES),
                         "fork-and-exec sites changed: give each new one a row in EXEC_SITES with its Linux "
                         "behaviour (the gate refuses it unless it is on ShellGate.cpp's allow-list)")

    def test_program_starts_do_not_grow(self):
        # A ceiling, not a floor (H.4): the sites only shrink as the migration moves them behind nanoplat.
        with open(BASELINE, "r", encoding="utf-8") as f:
            ceilings = json.load(f)["spawners"]
        problems = []
        for fn in sorted(set(ceilings) | {f for f in self.calls if f in SPAWNERS}):
            n = sum(self.calls.get(fn, {}).values())
            cap = ceilings.get(fn, 0)
            if n > cap:
                problems.append("%s: %d calls, ceiling %d (in %s); OA-4: start programs from "
                                "nano/platform/<platform>/ behind a nanoplat interface instead" % (
                                    fn, n, cap, ", ".join(sorted(self.calls.get(fn, {}))[:5])))
            elif n < cap:
                problems.append("%s: %d calls, ceiling %d: lower the ceiling with %s" % (fn, n, cap, LOWER))
        self.assertFalse(problems, "program starts in Linux-compiled shared code:\n  " + "\n  ".join(problems))


class CallPattern(unittest.TestCase):
    """CALL finds a call bare, as ::f(, std::f( and ::std::f(, and not a member's or another namespace's."""

    def test_qualified_calls(self):
        code = ('void s() { system("a"); ::popen("b", "r"); std::system("c"); ::std::system("d");\n'
                '  pclose(f); ::std::pclose(g); obj.system(); p->popen(); my::system(); notstd::popen();\n'
                '  mystd::fork(); my::std::fork(); ::my::system(); systemd(); }\n')
        found = [m.group(1) for m in CALL.finditer(code)]
        self.assertEqual(found, ["system", "popen", "system", "system", "pclose", "pclose"])


@unittest.skipUnless(os.path.isfile(GATE), "no nano/platform/linux here")
class AllowList(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(GATE, "r", encoding="utf-8") as f:
            cls.text = f.read()
        cls.entries = allow_entries(cls.text)

    def test_entries_are_the_reviewed_ones(self):
        self.assertEqual(sorted(s for s, _c in self.entries), sorted(ALLOW_LIST),
                         "ShellGate.cpp's allow-list changed: OA-4 allows only short-lived, Linux-meaningful "
                         "shapes until migration step 4; review the entry and add it to ALLOW_LIST here")

    def test_each_entry_names_its_site_and_its_removal(self):
        for site, comment in self.entries:
            self.assertIn("TODO(OA-4 step 4): remove", comment, site)
            path = site.split(":", 1)[0]
            self.assertIn(path, comment, "%s: the comment names its call site" % site)
            self.assertTrue(os.path.isfile(os.path.join(NANO, path)), "%s: no such file in nano/" % site)

    def test_each_entry_is_what_its_site_sends(self):
        # The gate matches word for word: a site reworded alone would be refused on Linux without a sign.
        words = allow_words(self.text)
        self.assertEqual([s for s, _w in words], [s for s, _c in self.entries])
        for site, w in words:
            self.assertTrue(sends(_read(os.path.join(NANO, site.split(":", 1)[0])), w),
                            "%s no longer sends %s: change ShellGate.cpp's entry with it" % (site, " ".join(w)))

    def test_sends(self):
        words = ["TZ={zone}", "date", "-d", "@{digits}", "+%z"]
        good = 'std::string c = "TZ=" + id + " date -d @" + when + " +%z 2>/dev/null";'
        self.assertTrue(sends(good, words))
        for old, new in (("date -d", "date -u -d"), ("+%z", "+%:z"), ('"TZ="', '"LC_ALL=C TZ="'),
                         ("2>/dev/null", "| head -1")):
            self.assertFalse(sends(good.replace(old, new), words), new)

    def test_the_gate_refuses_by_default(self):
        # The pre-OA-4 tables (pass by default, /system/bin rewrites, restorecon no-ops) are gone.
        for gone in ("kPosixTools", "kAndroidRoots", "Kind::Noop", "ExecAction::PathSearch", "imageHas"):
            self.assertNotIn(gone, self.text)
        self.assertIn("ExecAction::Refuse", self.text)

    def test_parser(self):
        text = ('constexpr AllowRule kAllow[] = {\n    // a.cpp:1 (f): why.\n    // TODO(OA-4 step 4): remove\n'
                '    {"a.cpp:1 f", kViaShell,\n     {"x", nullptr}},\n    // b.cpp:2\n    {"b.cpp:2 g", kViaExec, '
                '{"y", nullptr}},\n};\n')
        self.assertEqual(allow_entries(text), [("a.cpp:1 f", "a.cpp:1 (f): why. TODO(OA-4 step 4): remove"),
                                               ("b.cpp:2 g", "b.cpp:2")])


class FirmwareNames(unittest.TestCase):
    """What the firmware puts after a Bluetooth or time zone command comes from outside (a device's
    address and PIN, a zone's name), so it is quoted."""

    def test_bluetooth_and_zone_arguments_are_quoted(self):
        seen = 0
        for name in ("Network.cpp", "BtPairing.cpp", "Clock.cpp", "SystemActions.cpp"):
            text = _read(os.path.join(NANO, "platform", "firmware", name))
            for m in re.finditer(r'"(?:gammaos-net bt \w+|cmd alarm set-timezone|setprop persist\.sys\.timezone) '
                                 r'" \+ (\S+)', text):
                seen += 1
                self.assertRegex(m.group(1), r"^(nanolaunch::)?shellQuote\(", "%s: %s" % (name, m.group(0)))
            self.assertNotRegex(text, r'"[^"\n]*(?:gammaos-net bt|timezone)[^"\n]*%s', name)
        self.assertGreaterEqual(seen, 11)


if __name__ == "__main__":
    unittest.main()
