"""The host E2E of Nano (docs/linux/IMPLEMENTATION.md D.3): nano-headless in a jail, driven by the
scenarios in nano/test/host/scenarios/.

- GlstubGen, ScenarioFormat and JailPlan are pure Python and run everywhere (quick).
- JailLayout builds a jail's files (POSIX: links and FIFOs; quick).
- JailRun runs a probe in a jail without Nano: the read-only binds, the writable data tree, the
  FIFO input devices, /proc (slow; skips where no jail can run).
- RunnerWithAFakeNano plays small scenarios with a stand-in for Nano, above all those that must fail (slow;
  skips where no jail can run).
- NanoHeadless plays every scenario but those in scenarios/pending.json (slow; skips unless nano-headless is built: THIMSY_NANO_HEADLESS
  or ~/.cache/thimsy/nano-host/headless/nano-headless, which `make -C nano/test/host headless`
  builds once the libraries of nano/test/host/DEPS.md are installed).
  `tests/run.sh scenarios`, GitHub's "Host scenarios" job, builds it and runs the three slow classes with
  THIMSY_SCENARIOS_REQUIRED=1, under which they fail instead of skipping, so that mode cannot pass with no
  scenario played.

Everything skips where there is no nano/ (nano-144 before the merge back).
"""
from __future__ import annotations

import importlib.util
import json
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import threading
import time
import unittest
from unittest import mock

from tests import util
from tests.e2e import nano_jail, nano_scenario
from tests.e2e.nano_jail import Fifos, Jail, JailLayout
from tests.e2e.nano_scenario import ScenarioError

NANO = os.path.join(util.ROOT, "nano")
HAVE_NANO = os.path.isdir(NANO)
SCENARIOS = os.path.join(NANO, "test", "host", "scenarios")
GEN_PY = os.path.join(NANO, "test", "host", "glstub", "gen.py")
POSIX = os.name == "posix"
BINARY = os.environ.get("THIMSY_NANO_HEADLESS") or os.path.expanduser(
    "~/.cache/thimsy/nano-host/headless/nano-headless")


def lacking(test, why):
    """Something the slow classes need is not here: TEST is skipped, but fails under tests/run.sh scenarios,
    which must not pass with nothing run."""
    if os.environ.get("THIMSY_SCENARIOS_REQUIRED") == "1":
        test.fail(why)
    test.skipTest(why)


def scenario_names(only, names, pending, required):
    """The scenarios NanoHeadless plays: THIMSY_SCENARIO's one, pending or not, else every one that is not
    PENDING. A name that is not there, or (where the mode requires them) nothing left to play, is an
    error, not an empty pass: tests/run.sh scenarios is green only when scenarios ran."""
    if only:
        if only not in names:
            raise AssertionError("THIMSY_SCENARIO=%s is not a scenario in %s" % (only, SCENARIOS))
        return [only]
    play = [n for n in names if n not in pending]
    if required and not play:
        raise AssertionError("nothing to play: %d scenarios in %s, all of them pending" % (len(names), SCENARIOS))
    return play


def pending_scenarios():
    """scenarios/pending.json: the scenarios that cannot pass yet, each with the reason. They are
    parsed like the others and played only when THIMSY_SCENARIO names one."""
    with open(os.path.join(SCENARIOS, "pending.json"), encoding="utf-8") as f:
        return json.load(f)


def load_gen():
    spec = importlib.util.spec_from_file_location("glstub_gen", GEN_PY)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


@unittest.skipUnless(HAVE_NANO, "no nano/ in this checkout")
class GlstubGen(util.TestCase):
    def setUp(self):
        super().setUp()
        self.gen = load_gen()

    def test_parse_nm_formats(self):
        bsd = ("\nmain.o:\n                 U glClear\n0000000000000010 T glGenTextures\n"
               "                 U eglSwapBuffers\n                 U memcpy\n0000000000000000 W eglGetDisplay\n")
        u, d = self.gen.parse_nm(bsd)
        self.assertEqual(u, {"glClear", "eglSwapBuffers", "memcpy"})
        self.assertEqual(d, {"glGenTextures", "eglGetDisplay"})
        posix = "glClear U\nglGenTextures T 0000000000000010 0000000000000020\nfoo@GLIBC_2.2.5 U\n"
        u, d = self.gen.parse_nm(posix)
        self.assertEqual(u, {"glClear", "foo"})
        self.assertEqual(d, {"glGenTextures"})

    def test_generate(self):
        text = self.gen.generate({"glClear", "eglSwapBuffers", "glGenTextures", "glstub_draw_count", "memcpy",
                                  "glEGLImageTargetTexture2DOES", "global_thing"}, {"glGenTextures"})
        lines = [l for l in text.split("\n") if l.startswith("GLSTUB_GENERIC")]
        self.assertEqual(lines, ["GLSTUB_GENERIC_EGL(eglSwapBuffers)", "GLSTUB_GENERIC_GL(glClear)",
                                 "GLSTUB_GENERIC_GL(glEGLImageTargetTexture2DOES)"])
        self.assertIn('#include "glstub.h"', text)
        self.assertIn("const unsigned glstub_generic_count = 3u;", text)
        self.assertIn('    "glClear",', text)

    def test_cli_with_saved_nm_output(self):
        u = self.write("u.txt", "                 U glClear\n                 U glFlush\n")
        d = self.write("d.txt", "0000000000000000 T glFlush\n")
        out = self.path("gen.c")
        self.assertEqual(self.gen.main(["--out", out, "--undefined", u, "--defined", d]), 0)
        with open(out, "r", encoding="utf-8") as f:
            text = f.read()
        self.assertIn("GLSTUB_GENERIC_GL(glClear)", text)
        self.assertNotIn("GLSTUB_GENERIC_GL(glFlush)", text)

    def test_glue_names_are_not_generated(self):
        """Every function glue.c defines is one gen.py would otherwise stub (the regex matches it)."""
        with open(os.path.join(NANO, "test", "host", "glstub", "glue.c"), "r", encoding="utf-8") as f:
            glue = f.read()
        defined = set(re.findall(r"^[A-Za-z][\w \*]*?\b((?:gl|egl)[A-Z]\w*)\(", glue, re.M))
        self.assertIn("glReadPixels", defined)
        self.assertIn("eglChooseConfig", defined)
        for name in defined:
            self.assertRegex(name, self.gen.GL_NAME)


@unittest.skipUnless(HAVE_NANO, "no nano/ in this checkout")
class ScenarioFormat(util.TestCase):
    def test_pending_scenarios(self):
        """scenarios/pending.json: each one there is a scenario, with the reason it is not played."""
        for name, why in pending_scenarios().items():
            self.assertTrue(os.path.isfile(os.path.join(SCENARIOS, name)), name)
            self.assertGreater(len(why), 20, name)

    def test_every_scenario_parses(self):
        for f in sorted(os.listdir(SCENARIOS)):
            if f in ("README.md", "pending.json"):
                continue
            self.assertTrue(f.endswith(".jsonl"), "%s would never be played" % f)
            steps = nano_scenario.load(os.path.join(SCENARIOS, f))
            self.assertEqual(steps[0]["_kind"], "boot", f)
            self.assertTrue([s for s in steps if s["_kind"].startswith("expect")], "%s checks nothing" % f)
            cfg = nano_scenario.host_config(steps[0]["boot"])
            json.dumps(cfg)
            self.assertTrue(cfg["devices"], f)
            self.assertEqual(cfg["devices"][0]["path"], "/dev/input/event0")

    def test_the_design_scenarios_exist(self):
        """D.3's first scenarios: boot to the home, navigate, launch a game, a setting persisted."""
        kinds = {}
        for f in os.listdir(SCENARIOS):
            if f.endswith(".jsonl"):
                kinds[f] = {s["_kind"] for s in nano_scenario.load(os.path.join(SCENARIOS, f))}
        self.assertIn("expect_launch", kinds["launch_game.jsonl"])
        self.assertIn("child_exit", kinds["launch_game.jsonl"])
        self.assertIn("expect_persist", kinds["setting_persisted.jsonl"])
        self.assertIn("capture", kinds["boot_home.jsonl"])
        self.assertIn("press", kinds["navigate.jsonl"])
        # Round 2 T2: the parked banner's scenario drives the toast and forbids the pause/silence
        # a raise would make.
        self.assertIn("set_prop", kinds["overlay_parked_banner.jsonl"])
        self.assertIn("expect_no_event", kinds["overlay_parked_banner.jsonl"])
        # The negatives stand after the show and again after the hide, so a pause or a
        # silence anywhere in the banner's life fails it, not only at its start.
        steps = nano_scenario.load(os.path.join(SCENARIOS, "overlay_parked_banner.jsonl"))
        self.assertEqual([s["_kind"] for s in steps].count("expect_no_event"), 4)

        # parity-07's (docs/linux/design/parity-07-quick-resume.md, Testing): the Linux branch of the
        # boot resume, a prime with no saved close, no Quick Resume without the Cap, and the home
        # coming back after a game without starting it again.
        self.assertIn("expect_launch", kinds["quick_resume_linux.jsonl"])
        self.assertIn("expect_no_launch", kinds["quick_resume_stale.jsonl"])
        self.assertIn("expect_no_launch", kinds["quick_resume_cap_off.jsonl"])
        self.assertIn("expect_no_launch", kinds["quick_resume_share_off.jsonl"])
        self.assertIn("expect_no_launch", kinds["quick_resume_share_missing.jsonl"])
        self.assertIn("expect_no_launch", kinds["quick_resume_share_tried.jsonl"])
        self.assertIn("expect_no_launch", kinds["launch_game.jsonl"])

    def test_scenario_selection(self):
        # A THIMSY_SCENARIO typo, or nothing to play where the mode requires it, fails rather
        # than passing with nothing played (tests/run.sh scenarios).
        names = ["a.jsonl", "b.jsonl"]
        self.assertEqual(scenario_names(None, names, {}, True), names)
        self.assertEqual(scenario_names(None, names, {"b.jsonl": "why"}, True), ["a.jsonl"])
        self.assertEqual(scenario_names("b.jsonl", names, {"b.jsonl": "why"}, True), ["b.jsonl"])
        with self.assertRaises(AssertionError):
            scenario_names("typo.jsonl", names, {}, False)
        with self.assertRaises(AssertionError):
            scenario_names(None, [], {}, True)
        with self.assertRaises(AssertionError):
            scenario_names(None, names, dict.fromkeys(names, "why"), True)
        self.assertEqual(scenario_names(None, [], {}, False), [])

    def test_the_scenarios_mode_runs_every_slow_class(self):
        """GitHub runs the slow classes only because tests/run.sh's scenarios mode names them (-k): one
        renamed or added here would drop out of it, and the mode would still pass."""
        with open(os.path.join(util.TESTS, "run.sh"), encoding="utf-8") as f:
            commands = "".join(line for line in f if not line.lstrip().startswith("#"))
        slow = {name for name, c in globals().items() if isinstance(c, type) and
                any(getattr(x, "thimsy_slow", False) for x in [c] + list(vars(c).values()))}
        self.assertEqual(set(re.findall(r"-k (\w+)", commands)), slow)

    def test_errors(self):
        bad = [
            "",                                                      # empty
            '{"press": "A"}',                                        # no boot first
            '{"boot": {}}\n{"boot": {}}',                            # boot twice
            '{"boot": {}}\n{"press": "NOPE"}',                       # unknown key
            '{"boot": {}}\n{"press": "A", "expect": {}}',            # two steps on a line
            '{"boot": {}}\n{"jump": 1}',                             # unknown step
            '{"boot": {"props": {"a": 1}}}',                         # non-string value
            '{"boot": {"shell": {"unexpected": "maybe"}}}',
            '{"boot": {"files": {"relative": "x"}}}',
            '{"boot": {"files": {"/system/bin/sh": "x"}}}',          # hidden by the image's mounts
            '{"boot": {"files": {"/usr/share/x": "x"}}}',
            '{"boot": {}}\n{"expect_prop": {"key": "k", "equals": "a", "contains": "b"}}',
            '{"boot": {}}\n{"expect_persist": {"key": "sys.x", "equals": "1"}}',
            '{"boot": {}}\n{"frames": -1}',
            '{"boot": {}}\n{"capture": "../x.ppm"}',
            '{"boot": {}}\n{"expect": {"present_count_at_least": 1}, "within_ms": 0}',
            '{"boot": {}}\n{"expect": {"present_count_at_least": 1}, "within_ms": true}',
            '{"boot": {}}\n{"press": "A", "hold_ms": true}',
            '{"boot": {}}\n{"expect_launch": {}}',                   # any launch: names nothing
            '{"boot": {}}\n{"child_exit": {"after_ms": "500"}}',
            '{"boot": {}}\n{"write_file": {"path": "/sdcard/a"}}',   # no text
            '{"boot": {}}\n{"write_file": {"path": "a", "text": ""}}',
            '{"boot": {}}\n{"write_file": {"path": "/system/etc/a", "text": ""}}',
            '{"boot": {}}\nnot json',
            '{"boot": {"devices": [{"node": "event0", "keys": ["WARP"]}]}}',
            '{"boot": {"volumes": {"id": "9602-C755"}}}',
            '{"boot": {"volumes": [{"kind": "sd"}]}}',
            '{"boot": {"emulators": {"cores": "snes9x_libretro_android.so"}}}',
            '{"boot": {"emulators": {"games": []}}}',
            '{"boot": {"emulators": {"choices_ready": "yes"}}}',
            '{"boot": {}}\n{"expect_file": {"path": "/data/a", "without": "x"}}',
            '{"boot": {"caps": "android"}}',
            '{"boot": {}}\n{"expect_shader": {}}',
            '{"boot": {}}\n{"expect_shader": {"type": "crt-simple", "shade": 1}}',
            '{"boot": {}}\n{"expect_shader": {"params": {"crt-simple.scan_px": "4"}}}',
            '{"boot": {"caps": {"GlobalShaders": 1}}}',
            '{"boot": {"caps": {"global_shaders": true}}}',   # Caps go by their enumerator names
            '{"boot": {"caps": {"shaders": true}}}',
            '{"boot": {"http": {"files": {"/gitlab.com/a": "x"}}}}',      # relative to the fixture's root
            '{"boot": {"http": {"files": {"h/../x": "x"}}}}',
            '{"boot": {"http": {"files": {"h/a": 1}}}}',
            '{"boot": {"http": {"zips": {"h/a.zip": {}}}}}',               # a zip needs an entry
            '{"boot": {"http": {"zips": {"h/a.zip": {"/x": "y"}}}}}',
            '{"boot": {"http": {"files": {"h/a": "x"}, "zips": {"h/a": {"b": "c"}}}}}',
            '{"boot": {"http": {"routes": {}}}}',
            '{"boot": {"overlay": "yes"}}',                         # W40-D3c
            '{"boot": {}}\n{"expect_no_event": {"op": "pause"}}',   # needs "ev", as expect.event does
            '{"boot": {}}\n{"expect_no_event": []}',
            '{"boot": {}}\n{"expect_no_event": {"ev": 7}}',         # matches nothing, checks nothing
            '{"boot": {}}\n{"expect_no_event": {"ev": "pause", "op": {"x": 1}}}',
            '{"boot": {}}\n{"expect": {"event": {"ev": ["pause"]}}}',
            '{"boot": {}}\n{"feed": []}',
            '{"boot": {}}\n{"feed": {"summon": 1}}',
            '{"boot": {}}\n{"feed": [{"summon": 4}]}',
            '{"boot": {}}\n{"feed": [{"summon": 1, "press": "A"}]}',
            '{"boot": {}}\n{"feed": [{"press": "WARP"}]}',
            '{"boot": {}}\n{"feed": [{"summon": 1, "hold_ms": 5}]}',
            '{"boot": {}}\n{"feed": [{"press": "A", "hold_ms": -1}]}',
            '{"boot": {}}\n{"feed": [{"event": [1, 2]}]}',
            '{"boot": {}}\n{"feed": [{"event": [70000, 1, 1]}]}',
            '{"boot": {}}\n{"feed": [{"key": "A"}]}',
            '{"boot": {}}\n{"expect_order": [{"ev": "sys"}]}',              # parity item 4: two or more
            '{"boot": {}}\n{"expect_order": {"ev": "sys"}}',
            '{"boot": {}}\n{"expect_order": [{"ev": "sys"}, {"call": "x"}]}',  # each needs "ev"
            '{"boot": {}}\n{"expect_no_event": [{"ev": "sys"}]}',
            '{"boot": {}}\n{"expect_no_event": {"call": "x"}}',
            '{"boot": {"quick_resume": "android"}}',                # parity-07: firmware or linux
            '{"boot": {"quick_resume": true}}',
            '{"boot": {}}\n{"expect_no_launch": false}',
            '{"boot": {"caps": {"QuickResume": "no"}}}',
            # parity-13: raw device events, the settings tables, TouchViz's answer, expect after/none
            '{"boot": {}}\n{"events": []}',
            '{"boot": {}}\n{"events": [["ABS", "MT_POSITION_X"]]}',
            '{"boot": {}}\n{"events": [["REL", 0, 1]]}',
            '{"boot": {}}\n{"events": [["ABS", "WARP", 1]]}',
            '{"boot": {}}\n{"events": [["SYN", "LATER", 0]]}',
            '{"boot": {}}\n{"events": [["KEY", "BTN_TOUCH", 1.5]]}',
            '{"boot": {}}\n{"events": [["SYN", "REPORT", 0]], "device": 1}',
            '{"boot": {"settings": {"values": {"prop:x": "1"}}}}',
            '{"boot": {"settings": {"values": {"system:": "1"}}}}',
            '{"boot": {"settings": {"values": {"system:show_touches": 1}}}}',
            '{"boot": {"settings": {"unsupported": ["registry"]}}}',
            '{"boot": {"settings": {"other": {}}}}',
            '{"boot": {"touch_viz_nano_draws": "no"}}',
            '{"boot": {"overlay_layer": 0}}',
            '{"boot": {"exit_status": true}}',
            '{"boot": {"exit_status": 256}}',
            '{"boot": {"devices": [{"node": "event1", "props": [99]}]}}',
            '{"boot": {}}\n{"expect": {"after": {"ev": "overlay"}}}',
            '{"boot": {}}\n{"expect": {"event": {"ev": "overlay"}, "after": {"op": "hide"}}}',
            '{"boot": {}}\n{"expect": {"none": {"op": "show"}}}',
            # W40-D6d: cached shader bundles, each for a preset among the files
            '{"boot": {"shader_bundles": {}}}',
            '{"boot": {"shader_bundles": [{"preset": "/p.slangp", "key": "%s"}]}}' % ("a" * 32),
            '{"boot": {"files": {"/p.slangp": ""}, "shader_bundles": [{"preset": "/p.slangp", "key": "A"}]}}',
            '{"boot": {"files": {"/p.slangp": ""}, "shader_bundles": [{"preset": "/p.slangp", "key": "%s", '
            '"target": "screen"}]}}' % ("a" * 32),
            '{"boot": {"files": {"/p.slangp": ""}, "shader_bundles": [{"preset": "/p.slangp", "key": "%s", '
            '"params": ["CURV|0.5"]}]}}' % ("a" * 32),
            '{"boot": {"files": {"/p.slangp": ""}, "shader_bundles": [{"preset": "/p.slangp", "key": "%s", '
            '"passes": []}]}}' % ("a" * 32),
            # What the host config would drop, take for true or run without, and checks that check nothing
            '{"boot": {"barrier": "false"}}',
            '{"boot": {"display": {"widht": 640}}}',
            '{"boot": {"display": {"rotation": 45}}}',
            '{"boot": {"record_props": "sys."}}',
            '{"boot": {"devices": [{"node": "event0", "keyz": ["A"]}]}}',
            '{"boot": {"devices": [{"node": "event0"}, {"node": "event0"}]}}',
            '{"boot": {"devices": [{"node": "event0", "vendor": "045e"}]}}',
            '{"boot": {"devices": [{"node": "event0", "abs": [{"code": "X", "mim": 0}]}]}}',
            '{"boot": {"devices": [{"node": "event0", "abs": [{"min": 0}]}]}}',
            '{"boot": {"shell": {"rules": [{"match": "am ", "exact": "false"}]}}}',
            '{"boot": {"shell": {"rules": [{"match": "am ", "stauts": 1}]}}}',
            '{"boot": {"shell": {"rules": [{"match": ""}]}}}',      # begins every command
            '{"boot": {"shell": {"default_status": "0"}}}',
            '{"boot": {"volumes": [{"id": "9602-C755"}, {"id": "9602-C755"}]}}',
            '{"boot": {"emulators": {"defaults": [{"sytem": "snes"}]}}}',
            '{"boot": {}}\n{"expect": {"present_count_at_least": "3"}}',
            '{"boot": {}}\n{"expect": {"present_count_at_least": 0}}',
            '{"boot": {}}\n{"expect": {"exited": "false"}}',
            '{"boot": {}}\n{"expect_prop": {"key": "sys.x", "equals": 3}}',
            '{"boot": {}}\n{"expect_prop": {"key": "sys.x", "contains": ""}}',
            '{"boot": {}}\n{"expect_prop": {"key": "sys.x", "nonempty": "false"}}',
            '{"boot": {}}\n{"expect_file": {"path": "/sdcard/a"}}',
            '{"boot": {}}\n{"expect_file": {"path": "/sdcard/a", "equals": "a", "contains": "a"}}',
            '{"boot": {}}\n{"expect_file": {"path": "/sdcard/a", "exists": "no"}}',
            '{"boot": {}}\n{"expect_shader": {"enabled": "false"}}',
            '{"boot": {}}\n{"expect_shader": {"params": {}}}',
            '{"boot": {}}\n{"expect_shader": {"orientation": "upright"}}',
            '{"boot": {}}\n{"expect_launch": {"kind": "Core", "rom_endswith": ""}}',
            '{"boot": {}}\n{"expect_no_shell": []}',
            '{"boot": {}}\n{"child_exit": {"status": 1}}',           # nothing would come of it
            '{"boot": {}}\n{"capture": "events.jsonl"}',
            '{"boot": {}}\n{"press": "A", "within_ms": 100}',       # modifiers of other steps
            '{"boot": {}}\n{"expect": {"exited": false}, "hold_ms": 100}',
            '{"boot": {}}\n{"wait_ms": 100, "device": "event0"}',
            '{"boot": {}}\n{"press": "A", "device": "event1"}',     # no such device
            '{"boot": {"devices": []}}\n{"press": "A"}',
            '{"boot": {}}\n{"expect_no_event": {"ev": "pause"}, "expect_no_event": {"ev": "input"}}',
            '{"boot": {}}\n{"expect": {"none": {"ev": "pause"}, "none": {"ev": "input"}}}',
            # Out of the jail, past the image's folders, or over the runner's own files
            '{"boot": {"files": {"/storage/../../x": "x"}}}',
            '{"boot": {"files": {"/storage/../system/bin/sh": "x"}}}',
            '{"boot": {"files": {"//system/bin/sh": "x"}}}',
            '{"boot": {"files": {"/run/thimsy/headless/events.jsonl": "x"}}}',
            '{"boot": {"files": {"/storage/.config/thimsy/persist.props": "x"}}}',
            '{"boot": {"props": {"../../x": "1"}}}',
            '{"boot": {"devices": [{"node": ".."}]}}',
            '{"boot": {}}\n{"set_prop": {"sys/x": "1"}}',
            '{"boot": {}}\n{"expect_prop": {"key": "../host.json", "nonempty": true}}',
            '{"boot": {}}\n{"expect_file": {"path": "/../../x", "exists": false}}',
            '{"boot": {}}\n{"write_file": {"path": "/storage/../../x", "text": ""}}',
            '{"boot": {}}\n{"write_file": {"path": "/run/thimsy/headless/events.jsonl", "text": ""}}',
        ]
        for text in bad:
            with self.assertRaises(ScenarioError, msg=text):
                nano_scenario.parse(text)

    def test_a_check_named_twice_says_so(self):
        with self.assertRaises(ScenarioError) as cm:
            nano_scenario.parse('{"boot": {}}\n{"expect_no_shell": ["am "], "expect_no_shell": ["pm "]}', "t")
        self.assertIn("t:2: named twice in one object: expect_no_shell", str(cm.exception))

    def test_scenarios_name_events_the_host_writes(self):
        """A mistyped name in a negative (expect_no_event, expect's none) forbids what can never
        happen and passes. So every event a scenario names has a kind the host writes, with fields, an
        "op" and a "call" that are in the sources writing it."""
        texts = []
        host = os.path.join(NANO, "platform", "host")
        for path in [os.path.join(host, f) for f in sorted(os.listdir(host)) if f.endswith(".cpp")] + \
                [os.path.join(NANO, "test", "host", "headless", "main_headless.cpp")]:
            with open(path, encoding="utf-8") as f:
                texts.append(f.read())
        calls = [c for t in texts for args in re.findall(r"recordSys\(([^;]*);", t)
                 for c in re.findall(r'"([^"]+)"', args)]
        self.assertIn("overlayLaunch start ", calls)

        def why_not(want):
            writers = "".join(t for t in texts if re.search(r'\bevent\("%s"' % re.escape(want["ev"]), t))
            if not writers:
                return "no such event"
            for k in want:
                if k not in ("ev", "t_ms") and '\\"%s\\":' % k not in writers:
                    return "no field %s" % k
            if "op" in want and '\\"op\\":\\"%s\\"' % want["op"] not in writers and \
                    not re.search(r'overlayEvent\(\s*"%s"' % re.escape(want["op"]), writers):
                return "no op %s" % want["op"]
            if want["ev"] == "sys" and "call" in want and not any(want["call"].startswith(c) for c in calls):
                return "no call %s" % want["call"]
            return ""
        self.assertEqual(why_not({"ev": "puase"}), "no such event")
        self.assertEqual(why_not({"ev": "pause", "pkg": "a"}), "no field pkg")
        self.assertEqual(why_not({"ev": "overlay", "op": "shown"}), "no op shown")
        self.assertEqual(why_not({"ev": "sys", "call": "overlaylaunch start a"}), "no call overlaylaunch start a")
        seen = 0
        for f in sorted(os.listdir(SCENARIOS)):
            if not f.endswith(".jsonl"):
                continue
            for step in nano_scenario.load(os.path.join(SCENARIOS, f)):
                v = step[step["_kind"]]
                wants = {"expect_no_event": lambda: [v], "expect_order": lambda: v,
                         "expect": lambda: [v[k] for k in ("event", "after", "none") if k in v]}
                for want in wants.get(step["_kind"], list)():
                    seen += 1
                    self.assertEqual(why_not(want), "", "%s: %s" % (step["_where"], want))
        self.assertGreater(seen, 100)

    def test_event_matches(self):
        match = nano_scenario.event_matches
        self.assertTrue(match({"ev": "grab", "on": True, "n": 1}, {"ev": "grab", "on": True}))
        self.assertFalse(match({"ev": "grab", "on": 1}, {"ev": "grab", "on": True}))   # Python has True == 1
        self.assertFalse(match({"ev": "splash", "displays": True}, {"ev": "splash", "displays": 1}))
        self.assertFalse(match({"ev": "grab"}, {"ev": "grab", "on": False}))

    def test_http_fixture_files(self):
        """boot.http laid out as the fixture serves it (CU-ESDE-THEMES): files by "<host>/<path>", zips
        stored with their folders' entries, served on loopback by http_fixture.py in this process."""
        import tempfile
        import urllib.request
        import zipfile
        http = {"files": {"gitlab.com/a/list.json": '{"themes": []}'},
                "zips": {"github.com/o/r/archive/refs/heads/main.zip": {"r-main/capabilities.xml": "<x/>",
                                                                        "r-main/sub/t.xml": "<t/>"}}}
        boot = nano_scenario.parse(json.dumps({"boot": {"http": http}}))[0]["boot"]
        self.assertNotIn("http", nano_scenario.host_config(boot))   # the runner's, not nano-headless's
        root = tempfile.mkdtemp(prefix="thimsy-http-root-")
        self.addCleanup(shutil.rmtree, root, True)
        nano_scenario.write_http_root(boot["http"], root)
        with zipfile.ZipFile(os.path.join(root, "github.com", "o", "r", "archive", "refs", "heads", "main.zip")) as z:
            self.assertEqual(z.namelist(), ["r-main/", "r-main/capabilities.xml", "r-main/sub/", "r-main/sub/t.xml"])
            self.assertTrue(all(i.compress_type == zipfile.ZIP_STORED for i in z.infolist()))
            self.assertEqual(z.read("r-main/sub/t.xml"), b"<t/>")
        fixture = nano_scenario.load_http_fixture()
        server = fixture.make_server(root)
        fixture.serve_in_thread(server)
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        host, port = server.server_address[:2]
        with urllib.request.urlopen("http://%s:%d/gitlab.com/a/list.json" % (host, port), timeout=10) as r:
            self.assertEqual(r.read(), b'{"themes": []}')

    @unittest.skipUnless(POSIX, "the jail's links need symlinks")
    def test_shader_bundle_files(self):
        """boot.shader_bundles in the cache as ShadeCompile.h's lookup reads them: the index by the
        preset's canonical path (through the jail's own links), and deps that match the file and are
        more than two seconds newer than it."""
        import hashlib
        key = "0123456789abcdef" * 2
        preset = "/data/media/0/GammaShader/a.slangp"
        canonical = "/storage/emulated/0/GammaShader/a.slangp"
        boot = nano_scenario.parse(json.dumps({"boot": {"files": {preset: "shaders = 0\n"}, "shader_bundles": [
            {"preset": preset, "key": key, "target": "composition", "target_from": "pragma",
             "params": ["CURV|Curvature|0.5|0|1|0.05"]}]}}))[0]["boot"]
        self.assertNotIn("shader_bundles", nano_scenario.host_config(boot))   # the runner's
        layout = JailLayout(self.path("root"), host=fake_host(self)).build()
        p = layout.resolve(preset)
        os.makedirs(os.path.dirname(p))
        with open(p, "w", encoding="utf-8") as f:
            f.write(boot["files"][preset])
        nano_scenario.write_shader_bundles(boot["shader_bundles"], layout)

        def text(name):
            with open(layout.path("/storage/.cache/thimsy/shaders/" + name), encoding="utf-8") as f:
                return f.read()
        self.assertEqual(text("index/" + hashlib.sha256(canonical.encode()).hexdigest()[:32]), key + "\n")
        self.assertEqual(text(key + "/manifest"), "thimsy-bundle 2\ntarget composition\ntarget-from pragma\n")
        self.assertEqual(text(key + "/param_meta"), "CURV|Curvature|0.5|0|1|0.05\n")
        self.assertEqual(text(key + "/files"), "28 param_meta\n54 manifest\n")
        st = os.stat(p)
        self.assertEqual(text(key + "/deps"),
                         "%d %d %d %s\n" % (st.st_size, st.st_mtime_ns, st.st_ctime_ns, canonical))
        deps = os.stat(layout.path("/storage/.cache/thimsy/shaders/" + key + "/deps"))
        self.assertGreater(deps.st_mtime_ns, st.st_mtime_ns + 2 * 10 ** 9)

    def test_comments_and_line_numbers(self):
        steps = nano_scenario.parse('# c\n\n// c\n{"boot": {}}\n{"wait_ms": 5}', "t")
        self.assertEqual([s["_kind"] for s in steps], ["boot", "wait_ms"])
        self.assertEqual(steps[1]["_where"], "t:5")
        with self.assertRaises(ScenarioError) as cm:
            nano_scenario.parse('{"boot": {}}\n\n{"press": 3.5}', "t")
        self.assertIn("t:3", str(cm.exception))

    def test_host_config(self):
        boot = nano_scenario.parse('{"boot": {"devices": [{"node": "event1", "name": "P", "keys": ["A", 28], '
                                   '"abs": [{"code": "HAT0X", "min": -1, "max": 1}]}], "shell": {"rules": '
                                   '[{"match": "am ", "status": 0}], "default_status": 1}, "barrier": true}}')[0]["boot"]
        cfg = nano_scenario.host_config(boot)
        self.assertEqual(cfg["devices"][0]["path"], "/dev/input/event1")
        self.assertEqual(cfg["devices"][0]["keys"], [0x130, 28])
        self.assertEqual(cfg["devices"][0]["abs"], [{"code": 0x10, "min": -1, "max": 1}])
        self.assertEqual(cfg["shell"]["rules"][0]["match"], "am ")
        self.assertEqual(cfg["shell"]["default_status"], 1)
        self.assertTrue(cfg["barrier"])
        self.assertEqual(cfg["persist_file"], "/storage/.config/thimsy/persist.props")
        # The settings commands the shared code still runs are answered, after the scenario's own rules.
        self.assertEqual(cfg["shell"]["rules"][1:],
                         [{"match": r["match"], "exact": False, "status": 0, "stdout": r.get("stdout", "")}
                          for r in nano_scenario.SETTINGS_RULES])
        # The defaults: one pad with Nano's buttons and the arrow keys.
        pad = nano_scenario.host_config({})["devices"][0]
        self.assertIn(0x130, pad["keys"])
        self.assertIn(106, pad["keys"])
        # The drives (FakeVolumes.h) pass through as written; none by default.
        self.assertEqual(nano_scenario.host_config({})["volumes"], [])
        vols = [{"id": "9602-C755", "kind": "sd", "boot_disk": True}, {"id": "1234-ABCD", "state": "ejected"}]
        boot = nano_scenario.parse(json.dumps({"boot": {"volumes": vols}}))[0]["boot"]
        self.assertEqual(nano_scenario.host_config(boot)["volumes"], vols)
        # The emulators that run (FakeEmulators.h, W8-EMU) pass through; none listed, none run.
        self.assertNotIn("emulators", nano_scenario.host_config({}))
        emus = {"cores": ["snes9x_libretro_android.so"], "defaults": [
            {"system": "snes", "core": "snes9x_libretro_android.so", "package": "", "intent": ""}]}
        boot = nano_scenario.parse(json.dumps({"boot": {"emulators": emus}}))[0]["boot"]
        self.assertEqual(nano_scenario.host_config(boot)["emulators"], emus)
        # The Caps: the firmware's (no member) unless the scenario sets them; "linux" is Linux's.
        self.assertNotIn("caps", nano_scenario.host_config({}))
        boot = nano_scenario.parse('{"boot": {"caps": "linux"}}')[0]["boot"]
        self.assertEqual(nano_scenario.host_config(boot)["caps"],
                         {"GlobalShaders": True, "ShaderStatusEveryCustomType": True, "CustomShaders": False})
        boot = nano_scenario.parse('{"boot": {"caps": {"CustomShaders": false}}}')[0]["boot"]
        self.assertEqual(nano_scenario.host_config(boot)["caps"], {"CustomShaders": False})
        # parity-07: the fake boot's Quick Resume answers, the firmware's unless the scenario says
        # "linux"; and Cap::QuickResume by its name.
        self.assertNotIn("quick_resume_boot", nano_scenario.host_config({}))
        boot = nano_scenario.parse('{"boot": {"quick_resume": "firmware"}}')[0]["boot"]
        self.assertNotIn("quick_resume_boot", nano_scenario.host_config(boot))
        boot = nano_scenario.parse('{"boot": {"quick_resume": "linux", "caps": {"QuickResume": false}}}')[0]["boot"]
        cfg = nano_scenario.host_config(boot)
        self.assertEqual(cfg["quick_resume_boot"], "linux")
        self.assertEqual(cfg["caps"], {"QuickResume": False})
        # parity-13: the settings tables and TouchViz's answer pass through; a touchscreen's props.
        self.assertNotIn("settings", nano_scenario.host_config({}))
        self.assertNotIn("touch_viz_nano_draws", nano_scenario.host_config({}))
        self.assertNotIn("overlay_layer", nano_scenario.host_config({}))
        boot = nano_scenario.parse(json.dumps({"boot": {
            "settings": {"values": {"system:show_touches": "1"}, "unsupported": ["secure:location_mode"]},
            "touch_viz_nano_draws": False, "overlay_layer": False,
            "devices": [{"node": "event0"}, {"node": "event1", "keys": ["BTN_TOUCH"], "props": [1],
                                              "abs": [{"code": "MT_POSITION_X", "min": 0, "max": 1279}]}]}}))[0]["boot"]
        cfg = nano_scenario.host_config(boot)
        self.assertEqual(cfg["settings"], {"values": {"system:show_touches": "1"},
                                           "unsupported": ["secure:location_mode"]})
        self.assertIs(cfg["touch_viz_nano_draws"], False)
        self.assertIs(cfg["overlay_layer"], False)
        self.assertNotIn("props", cfg["devices"][0])
        self.assertEqual(cfg["devices"][1]["props"], [1])
        self.assertEqual(cfg["devices"][1]["keys"], [0x14A])
        self.assertEqual(cfg["devices"][1]["abs"], [{"code": 0x35, "min": 0, "max": 1279}])

    def test_shader_settings(self):
        """expect_shader against thimsy-shade-settings' output (libthimsy-shade/tools)."""
        out = nano_scenario.parse_shade_settings(
            "enabled=1\ntype=crt-simple\nparam.crt-simple.scan_px=4.2\nparam.crt-simple.curv=0\norientation=auto\n")
        self.assertTrue(nano_scenario.shader_matches(out, {"enabled": True, "type": "crt-simple"}))
        self.assertTrue(nano_scenario.shader_matches(out, {"params": {"crt-simple.scan_px": 4.2,
                                                                      "crt-simple.curv": 0}}))
        self.assertFalse(nano_scenario.shader_matches(out, {"params": {"crt-simple.scan_px": 4.1}}))
        self.assertFalse(nano_scenario.shader_matches(out, {"params": {"lcd.gap_px": 0.05}}), "a missing key")
        self.assertFalse(nano_scenario.shader_matches(out, {"enabled": False}))
        self.assertFalse(nano_scenario.shader_matches(out, {"type": "lcd-shader"}))
        steps = nano_scenario.parse('{"boot": {}}\n{"expect_shader": {"type": "off"}}')
        self.assertEqual(steps[1]["_kind"], "expect_shader")

    def test_match_value(self):
        self.assertTrue(nano_scenario.match_value("abc", {"equals": "abc"}))
        self.assertTrue(nano_scenario.match_value("abc", {"contains": "b"}))
        self.assertTrue(nano_scenario.match_value("abc", {"endswith": "bc"}))
        self.assertTrue(nano_scenario.match_value("abc", {"nonempty": True}))
        self.assertTrue(nano_scenario.match_value("", {"nonempty": False}))
        self.assertFalse(nano_scenario.match_value("", {"nonempty": True}))

    @unittest.skipUnless(POSIX and struct.calcsize("l") == 8, "struct input_event's 64-bit layout")
    def test_feed_lines(self):
        """W40-D3c: a feed item's control lines (FakeMenuFeed.h), each key edge with its SYN_REPORT."""
        self.assertEqual(nano_scenario.feed_lines({"summon": 1}), ["feed 245 1 1"])
        self.assertEqual(nano_scenario.feed_lines({"event": [3, 16, -1]}), ["feed 3 16 -1"])
        self.assertEqual(nano_scenario.feed_lines({"press": "B", "hold_ms": 30}),
                         ["feed 1 305 1", "feed 0 0 0", 30, "feed 1 305 0", "feed 0 0 0"])
        steps = nano_scenario.parse('{"boot": {"overlay": true}}\n{"feed": [{"summon": 2}, {"press": "A"}]}')
        self.assertTrue(steps[0]["boot"]["overlay"])
        self.assertEqual(len(steps[1]["feed"]), 2)

    def test_event_items(self):
        """parity-13: an "events" step's items by name, as written (no SYN_REPORT added)."""
        items = nano_scenario.event_items([["ABS", "MT_SLOT", 1], ["ABS", "MT_TRACKING_ID", -1],
                                           ["KEY", "BTN_TOUCH", 0], ["SYN", "REPORT", 0], [3, 0x36, 7],
                                           ["SYN", "DROPPED", 0]])
        self.assertEqual(items, [(3, 0x2F, 1), (3, 0x39, -1), (1, 0x14A, 0), (0, 0, 0), (3, 0x36, 7), (0, 3, 0)])
        steps = nano_scenario.parse('{"boot": {"devices": [{"node": "event0"}, {"node": "event1"}]}}\n'
                                    '{"events": [["SYN", "REPORT", 0]], "device": "event1"}')
        self.assertEqual(steps[1]["_kind"], "events")
        self.assertEqual(steps[1]["device"], "event1")

    @unittest.skipUnless(struct.calcsize("l") == 8, "struct input_event's 64-bit layout")
    def test_raw_events(self):
        data = nano_scenario.raw_events([(3, 0x35, 640), (0, 0, 0)], now=3.25)
        self.assertEqual(len(data), 48)
        self.assertEqual(struct.unpack("llHHi", data[:24]), (3, 250000, 3, 0x35, 640))
        self.assertEqual(struct.unpack("llHHi", data[24:])[2:], (0, 0, 0))

    @unittest.skipUnless(struct.calcsize("l") == 8, "struct input_event's 64-bit layout")
    def test_input_events(self):
        data = nano_scenario.input_events(0x130, 1, now=12.5)
        self.assertEqual(len(data), 48)
        sec, usec, typ, code, value = struct.unpack("llHHi", data[:24])
        self.assertEqual((sec, usec, typ, code, value), (12, 500000, 1, 0x130, 1))
        self.assertEqual(struct.unpack("llHHi", data[24:])[2:], (0, 0, 0))


def fake_host(test):
    """A host root with the folders the plan looks at: usr/{bin,lib}, a merged-/usr link where links
    work, and etc."""
    host = test.path("host")
    for d in ("usr/bin", "usr/lib", "usr/share/zoneinfo", "etc", "dev"):
        os.makedirs(os.path.join(host, d), exist_ok=True)
    try:
        os.symlink("usr/bin", os.path.join(host, "bin"))
    except (OSError, NotImplementedError):
        os.makedirs(os.path.join(host, "bin"), exist_ok=True)
    os.makedirs(os.path.join(host, "lib64"), exist_ok=True)  # a real top-level folder
    return host


@unittest.skipUnless(HAVE_NANO, "no nano/ in this checkout")
class JailPlan(util.TestCase):
    def test_mount_plan(self):
        host = fake_host(self)
        layout = JailLayout(self.path("root"), host=host, assets=self.path("assets"), binary_dir=self.path("bin"))
        plan = layout.mount_plan()
        self.assertEqual((plan[0].kind, plan[0].target), ("tmpfs", "/usr"))
        targets = [(m.kind, m.target) for m in plan]
        self.assertIn(("bind", "/usr/bin"), targets)
        self.assertIn(("bind", "/usr/lib"), targets)
        self.assertIn(("bind", "/usr/share/zoneinfo"), targets)
        self.assertNotIn(("bind", "/usr/lib32"), targets)          # absent on this host
        self.assertIn(("bind", "/lib64"), targets)                 # a real top-level folder is bound
        self.assertIn(("bind", "/etc"), targets)
        self.assertIn(("bind", "/dev/null"), targets)
        self.assertIn(("bind", "/opt/nano"), targets)
        for m in plan:
            if m.kind == "bind":
                self.assertTrue(m.readonly, m)                    # every bind is read-only
                self.assertNotIn(m.source.rstrip("/\\"), ("", "/", os.path.expanduser("~")))
        # proc after the binds; the asset folder made on the tmpfs only after them, then bound.
        i_proc = targets.index(("proc", "/proc"))
        i_mkdir = targets.index(("mkdir", "/usr/share/thimsy/system/etc"))
        i_assets = targets.index(("bind", "/usr/share/thimsy/system/etc"))
        self.assertLess(i_proc, i_mkdir)
        self.assertLess(i_mkdir, i_assets)
        self.assertTrue(all(k != "bind" or t.startswith("/usr/share") or i < i_proc
                            for i, (k, t) in enumerate(targets)))

    def test_an_image_file_goes_over_the_assets(self):
        """boot.files under /system/etc: the assets are mounted there, so a file written into the root
        would be hidden (systems_seed_linux's seed was)."""
        layout = JailLayout(self.path("root"), host=fake_host(self), assets=self.path("assets"))
        self.assertNotIn("overlay", [m.kind for m in layout.mount_plan()])
        layout.write_image_file("/system/etc/gammaos/nano_systems.json", "{}")
        plan = layout.mount_plan()
        self.assertEqual((plan[-1].kind, plan[-1].target), ("overlay", "/usr/share/thimsy/system/etc"))
        self.assertEqual(plan[-1].source, layout.root + "-image:" + layout.assets)   # the file's folder on top
        self.assertEqual(plan[-2].kind, "bind")
        self.assertIn("mount -t overlay -o ro,lowerdir=", layout.setup_script(["/bin/true"], {}))
        with open(os.path.join(layout.root + "-image", "gammaos", "nano_systems.json"), encoding="utf-8") as f:
            self.assertEqual(f.read(), "{}")
        for bad in ("/data/x", "/system/etc/../bin/sh"):
            with self.assertRaises(ValueError):
                layout.write_image_file(bad, "x")
        # Without assets the folder alone is /system/etc.
        alone = JailLayout(self.path("alone"), host=fake_host(self))
        alone.write_image_file("/system/etc/a.txt", "a")
        self.assertEqual((alone.mount_plan()[-1].kind, alone.mount_plan()[-1].source), ("bind", alone.root + "-image"))

    def test_setup_script(self):
        host = fake_host(self)
        with self.assertRaises(ValueError):
            JailLayout(self.path("ro ot"), host=host)       # mountinfo would escape the space
        layout = JailLayout(self.path("root$x"), host=host)
        script = layout.setup_script(["/opt/nano/nano-headless", "--host-config", "/run/x.json"],
                                     {"A": "1 2"}, aslr_off=False)
        self.assertTrue(script.startswith("set -eu\n"))
        self.assertIn("R='%s'" % layout.root, script)              # quoted: the path has a $
        self.assertIn("mount -t tmpfs -o mode=0755 tmpfs \"$R\"/usr", script)
        self.assertIn("mount --rbind ", script)
        self.assertIn("ro_tree \"$R\"/etc", script)
        self.assertIn("mount -o remount,bind,ro \"$R\"/dev/null 2>/dev/null || true", script)
        self.assertIn("mount -t proc", script)
        last = script.strip().split("\n")[-1]
        self.assertTrue(last.startswith('exec chroot "$R" /usr/bin/env -i'), last)
        self.assertIn("'A=1 2'", last)
        self.assertTrue(last.endswith("/opt/nano/nano-headless --host-config /run/x.json"), last)

    def test_props_round_trip(self):
        layout = JailLayout(self.path("root"))
        os.makedirs(layout.path("/run/thimsy/props/ro"))
        os.makedirs(layout.path("/storage/.config/thimsy"))
        layout.write_props({"persist.b": "two\nlines", "persist.a": "back\\slash", "sys.x": "1", "ro.y": "z"})
        layout.write_props({"persist.c": "3"})
        with open(layout.path("/storage/.config/thimsy/persist.props"), "r", encoding="utf-8") as f:
            text = f.read()
        self.assertEqual(text.split("\n")[1:], ["persist.a=back\\\\slash", "persist.b=two\\nlines", "persist.c=3", ""])
        self.assertEqual(layout.prop("persist.b"), "two\nlines")
        self.assertEqual(layout.prop("sys.x"), "1")
        self.assertEqual(layout.prop("ro.y"), "z")
        self.assertEqual(layout.prop("sys.unset"), "")

    def test_a_running_nano_never_reads_half_written_settings(self):
        """set_prop while Nano watches persist.props: the file is never there empty (one scenario in a full
        run lost its Keep Running list that way), and a step without a persist.* key leaves it alone."""
        layout = JailLayout(self.path("root"))
        os.makedirs(layout.path("/run/thimsy/props/ro"))
        os.makedirs(layout.path("/storage/.config/thimsy"))
        layout.write_props({"persist.a": "1", "sys.x": "1"})
        path = layout.path("/storage/.config/thimsy/persist.props")
        seen = []
        real = os.replace

        def replace(src, dst):
            if os.path.exists(dst):
                with open(dst, "r", encoding="utf-8") as f:
                    seen.append((os.path.basename(dst), f.read()))
            real(src, dst)

        with open(path, "r", encoding="utf-8") as f:
            before = f.read()
        with mock.patch.object(nano_jail.os, "replace", replace):
            layout.write_props({"sys.x": "2"})
            self.assertEqual(seen, [("sys.x", "1")])
            layout.write_props({"persist.b": "2"})
        self.assertEqual(seen[1:], [("persist.props", before)])   # whole until the new one takes its place
        self.assertEqual((layout.prop("persist.a"), layout.prop("persist.b"), layout.prop("sys.x")), ("1", "2", "2"))
        self.assertEqual(sorted(os.listdir(os.path.dirname(path))), ["persist.lock", "persist.props"])

    def _running_store(self):
        """A layout whose program runs: its settings are stored."""
        layout = JailLayout(self.path("root"))
        os.makedirs(layout.path("/run/thimsy/props/ro"))
        os.makedirs(layout.path("/storage/.config/thimsy"))
        layout.write_props({"persist.a": "1", "persist.b": "2"})
        return layout, layout.path("/storage/.config/thimsy/persist.props")

    def test_a_sys_property_leaves_the_settings_file_alone(self):
        layout, persist = self._running_store()
        before = os.stat(persist)
        os.utime(persist, ns=(before.st_atime_ns, before.st_mtime_ns - 10**9))
        before = os.stat(persist)
        layout.write_props({"sys.gammaos.nano.go_home": "1"})
        after = os.stat(persist)
        self.assertEqual((after.st_ino, after.st_mtime_ns), (before.st_ino, before.st_mtime_ns))
        self.assertEqual(layout.prop("sys.gammaos.nano.go_home"), "1")

    @unittest.skipUnless(POSIX, "an open file is replaced on POSIX only")
    def test_a_reader_of_the_settings_never_sees_them_half_written(self):
        layout, persist = self._running_store()
        layout.write_props({"sys.x": "old"})
        with open(persist, encoding="utf-8") as p, open(layout.path("/run/thimsy/props/sys.x"), encoding="utf-8") as x:
            layout.write_props({"persist.c": "3", "sys.x": "new"})
            self.assertIn("persist.a=1\npersist.b=2\n", p.read())   # the old file, whole
            self.assertEqual(x.read(), "old")
        self.assertEqual([layout.prop("persist." + k) for k in "abc"], ["1", "2", "3"])
        self.assertEqual(sorted(os.listdir(os.path.dirname(persist))), ["persist.lock", "persist.props"])
        self.assertEqual(sorted(os.listdir(layout.path("/run/thimsy/props"))), ["ro", "sys.x"])

    @unittest.skipUnless(POSIX, "needs flock")
    def test_a_settings_write_waits_for_the_programs_own(self):
        import fcntl
        layout, persist = self._running_store()
        with open(layout.path("/storage/.config/thimsy/persist.lock"), "r+") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            t = threading.Thread(target=layout.write_props, args=({"persist.c": "3"},))
            t.start()
            t.join(0.3)
            self.assertTrue(t.is_alive())
            with open(persist, "a", encoding="utf-8") as f:   # what the program stores meanwhile
                f.write("persist.d=4\n")
        t.join(30)
        self.assertFalse(t.is_alive())
        self.assertEqual([layout.prop("persist." + k) for k in "abcd"], ["1", "2", "3", "4"])


@unittest.skipUnless(HAVE_NANO and POSIX, "needs POSIX links and FIFOs")
class JailLayoutTest(util.TestCase):
    def test_build(self):
        host = fake_host(self)
        layout = JailLayout(self.path("root"), devices=["event0", "event1"], host=host).build()
        self.assertEqual(os.readlink(layout.path("/data")), "/storage/.config/thimsy/data")
        self.assertEqual(os.readlink(layout.path("/system/etc")), "/usr/share/thimsy/system/etc")
        self.assertEqual(os.readlink(layout.path("/bin")), "usr/bin")       # as the host's
        self.assertTrue(os.path.isdir(layout.path("/lib64")))
        for node in ("event0", "event1"):
            self.assertTrue(stat.S_ISFIFO(os.lstat(layout.fifo(node)).st_mode))
        for d in nano_jail.DATA_DIRS:
            self.assertTrue(os.path.isdir(layout.resolve("/data/" + d)), d)
        # Nano's paths resolve the way the jailed process sees them.
        self.assertEqual(layout.resolve("/data/system/x"), layout.path("/storage/.config/thimsy/data/system/x"))
        self.assertEqual(layout.resolve("/sdcard/a"), layout.path("/storage/emulated/0/a"))
        self.assertEqual(layout.resolve("/data/media/0/a"), layout.path("/storage/emulated/0/a"))
        self.assertEqual(layout.resolve("/mnt/media_rw/1234-ABCD/ROMs"), layout.path("/storage/1234-ABCD/ROMs"))
        self.assertTrue(os.path.isdir(layout.resolve("/storage/1234-ABCD/ES-DE")))
        self.assertEqual(stat.S_IMODE(os.stat(layout.path("/tmp")).st_mode), 0o1777)
        layout.build()  # again: idempotent

    def test_a_machine_that_refuses_the_jail_says_why(self):
        """Containers that allow a user namespace and a tmpfs but not /proc passed for able, and every
        scenario then failed as Nano's fault. unshare is a stand-in here."""
        def refusal(script):
            self.write("bin/unshare", "#!/bin/sh\n" + script, mode=0o755)
            with mock.patch.dict(os.environ, PATH=self.path("bin") + os.pathsep + os.environ["PATH"]):
                return Jail._try()
        why = refusal('case " $* " in *" --mount-proc "*) echo "unshare: mount /proc failed" >&2; exit 1;; esac\n')
        self.assertIn("mount /proc failed", why)
        self.assertIn("status 1", why)
        self.assertEqual(refusal("echo jailed\n"), "")
        self.assertNotEqual(refusal("exit 0\n"), "")   # what was asked for did not run

    def test_fifos_never_hit_end_of_file(self):
        layout = JailLayout(self.path("root"), host=fake_host(self)).build()
        fifos = Fifos(layout, control=layout.path("/run/thimsy/headless/ctl"))
        self.addCleanup(fifos.close)
        # A reader the way Nano opens a device: nothing to read is EAGAIN, not end-of-file.
        fd = os.open(layout.fifo("event0"), os.O_RDONLY | os.O_NONBLOCK)
        self.addCleanup(os.close, fd)
        with self.assertRaises(BlockingIOError):
            os.read(fd, 24)
        fifos.write("event0", b"x" * 24)
        self.assertEqual(os.read(fd, 48), b"x" * 24)
        self.assertTrue(stat.S_ISFIFO(os.stat(layout.path("/run/thimsy/headless/ctl")).st_mode))


PROBE = r"""
set -u
fail() { echo "FAIL: $*"; exit 1; }
[ "$(id -u)" = 0 ] || fail "uid $(id -u)"
for p in /usr/bin/probe-x /etc/probe-x /usr/lib/probe-x /opt/nano/probe-x; do
  ( : > "$p" ) 2>/dev/null && fail "wrote $p"
done
[ -e /usr/share/thimsy/system/etc/asset.txt ] || fail "no asset"
[ "$(cat /system/etc/gammaos/added.txt)" = added ] || fail "no file added to the image"
( : > /system/etc/probe-x ) 2>/dev/null && fail "wrote into the assets"
echo written > /data/system/probe.txt || fail "data not writable"
echo sd > /sdcard/probe.txt || fail "sdcard not writable"
echo t > /tmp/probe.txt || fail "tmp not writable"
echo hi > /dev/null || fail "/dev/null"
head -c 4 /dev/urandom | wc -c | grep -q 4 || fail "/dev/urandom"
[ -p /dev/input/event0 ] || fail "event0 is no FIFO"
[ -r /proc/self/maps ] || fail "no /proc/self/maps"
grep -q MemTotal /proc/meminfo || fail "no /proc/meminfo"
# The jail's own /proc (its pid namespace's), not the host's: a handful of processes, and pid 1 in
# this process's namespace. (A check on /proc/1/comm would pass on WSL, whose pid 1 is "init".)
[ "$(ls /proc | grep -c '^[0-9][0-9]*$')" -le 10 ] || fail "the host's processes are visible in /proc"
[ "$(readlink /proc/self/ns/pid)" = "$(readlink /proc/1/ns/pid 2>/dev/null)" ] || fail "/proc is not the jail's"
[ ! -e /home ] || fail "/home is visible"
[ -d /system/bin ] || fail "no /system/bin"
[ -z "$(ls -A /system/bin)" ] || fail "/system/bin is not empty"
[ "$(cat /run/thimsy/props/sys.probe)" = 1 ] || fail "run dir"
echo "env: HOME=$HOME PATH=$PATH"
head -c 24 /dev/input/event0 > /tmp/event.bin
echo "PROBE OK"
"""


@util.slow
@unittest.skipUnless(HAVE_NANO and POSIX, "needs POSIX")
class JailRun(util.TestCase):
    """A probe in a real jail, no Nano: the read-only binds, the writable trees, the devices."""

    def setUp(self):
        super().setUp()
        if Jail.refusal():
            lacking(self, Jail.refusal())

    def test_probe(self):
        assets = self.write("assets/asset.txt", "a")
        os.makedirs(self.path("bindir"))
        layout = JailLayout(self.path("root"), assets=os.path.dirname(assets),
                            binary_dir=self.path("bindir")).build()
        layout.write_props({"sys.probe": "1", "persist.p": "x"})
        layout.write_image_file("/system/etc/gammaos/added.txt", "added")
        jail = Jail(layout, self.path("work"))
        fifos = Fifos(layout)
        self.addCleanup(fifos.close)
        with open(self.path("work", "probe.sh"), "w", encoding="utf-8") as f:
            f.write(PROBE)
        shutil.copy(self.path("work", "probe.sh"), layout.path("/tmp/probe.sh"))
        proc = jail.spawn(["/bin/sh", "/tmp/probe.sh"], {"PROBE": "1"}, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT)
        try:
            # The probe ends by reading one input_event from the FIFO: write it once the probe is in.
            time.sleep(0.3)
            fifos.write("event0", struct.pack("llHHi", 1, 2, 1, 0x130, 1) if struct.calcsize("l") == 8
                        else b"\0" * 24)
            out, _ = proc.communicate(timeout=60)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        text = out.decode("utf-8", "replace")
        self.assertEqual(proc.returncode, 0, text)
        self.assertIn("PROBE OK", text)
        self.assertIn("HOME=/data/local/tmp", text)
        # Writes landed in the jail's trees, outside the namespace.
        with open(layout.path("/storage/.config/thimsy/data/system/probe.txt")) as f:
            self.assertEqual(f.read(), "written\n")
        self.assertTrue(os.path.isfile(layout.path("/storage/emulated/0/probe.txt")))
        with open(layout.path("/tmp/event.bin"), "rb") as f:
            self.assertEqual(len(f.read()), 24)
        # Nothing was left mounted on the host's side of the root.
        self.assertEqual(os.listdir(layout.path("/usr")), [])
        self.assertEqual(os.path.getsize(layout.path("/dev/null")), 0)

    def test_exit_status_and_pid_namespace(self):
        layout = JailLayout(self.path("root")).build()
        jail = Jail(layout, self.path("work"))
        proc = jail.run(["/bin/sh", "-c", "echo $$; exit 7"])
        self.assertEqual(proc.returncode, 7, proc.stderr)
        self.assertEqual(proc.stdout.decode().strip(), "1")  # sh is the namespace's init: pid 1


# A stand-in for nano-headless that speaks its protocol (HostControl.h) from Python inside the jail,
# so the scenario runner is tested end to end without Nano: presents, the barrier, captures, the
# control FIFO, input from the device FIFO, property writes, a launch (the handshake's writes and the
# fake launcher's "launch" event, FakeLauncher.h) and the exit that follows it.
FAKE_NANO = r'''#!/usr/bin/python3
import json, os, struct, sys, time
cfg = json.load(open(sys.argv[sys.argv.index("--host-config") + 1]))
ev = open(cfg["events"], "a", buffering=1)
def event(ev_kind, **f):
    f.update({"ev": ev_kind, "t_ms": int(time.monotonic() * 1000)})
    ev.write(json.dumps(f) + "\n")
def setprop(k, v):
    open(os.path.join(cfg["run_dir"], k), "w").write(v)
    event("prop", key=k, value=v)
event("start", pid=os.getpid(), config="")
if "--overlay" in sys.argv:
    event("display", op="start", overlay=True)
ctl = os.open(cfg["control"], os.O_RDWR | os.O_NONBLOCK)
pad = os.open(cfg["devices"][0]["path"], os.O_RDONLY | os.O_NONBLOCK)
rules = [i for i, r in enumerate(cfg["shell"]["rules"]) if "settings get global fake".startswith(r["match"])]
event("shell", fn="system", cmd="settings get global fake", rule=rules[0] if rules else -1, status=0)
barrier = cfg["barrier"]; grants = 0; capture = None; n = 0; nav = 0; buf = b""; pending = b""; launched = None
while True:
    try:
        buf += os.read(ctl, 4096)
    except BlockingIOError:
        pass
    while b"\n" in buf:
        line, buf = buf.split(b"\n", 1)
        cmd = line.decode().split(" ", 1)
        if cmd[0] == "barrier": barrier = cmd[1] == "on"; grants = 0
        elif cmd[0] == "grant": grants += int(cmd[1])
        elif cmd[0] == "capture": capture = cmd[1]
        elif cmd[0] == "feed":
            t, c, v = (int(x, 0) for x in cmd[1].split())
            event("feed", type=t, code=c, value=v)
        elif cmd[0] == "quit":
            if os.environ.get("FAKE_STUCK_AT_QUIT"):
                import signal
                signal.signal(signal.SIGABRT, lambda *a: (print("the main thread's stack", flush=True), os._exit(1)))
                time.sleep(120)
            if os.environ.get("FAKE_SHELL_AT_QUIT"):
                event("shell", fn="system", cmd="stop fake-service", rule=-1, status=127)
            if os.environ.get("FAKE_ASAN_AT_QUIT"):
                sys.stderr.write("==1==ERROR: AddressSanitizer: heap-use-after-free on address 0x1\n"); sys.stderr.flush()
            event("exit", code=0); sys.exit(0)
    if barrier and grants == 0:
        time.sleep(0.005); continue
    if barrier: grants -= 1
    n += 1
    if capture:
        open(capture, "wb").write(b"P6\n2 1\n255\n" + b"\0" * 6); event("capture", n=n, path=capture, ok=True, w=2, h=1); capture = None
    event("present", n=n, slot=0, w=2, h=1)
    if n == 5 and os.environ.get("FAKE_LEAVES"):
        event("exit", code=0); sys.exit(0)
    try:
        pending += os.read(pad, 240)
    except BlockingIOError:
        pass
    while len(pending) >= 24:
        sec, usec, typ, code, value = struct.unpack("llHHi", pending[:24]); pending = pending[24:]
        if typ == 1 and value == 1 and code == 106:
            nav += 1; setprop("sys.fake.nav", str(nav))
        if typ == 1 and value == 1 and code == 0x130:
            setprop("sys.gammaos.nano.launch_core", "/data/data/com.retroarch.aarch64/cores/snes9x_libretro_android.so")
            setprop("sys.gammaos.nano.launch_rom", "/storage/1234-ABCD/ROMs/snes/Test Game.sfc")
            setprop("sys.gammaos.nano.launch_app", "com.retroarch.aarch64")
            if os.environ.get("FAKE_CRASH_BEFORE_DO_LAUNCH"):
                os.abort()
            setprop("sys.gammaos.nano.do_launch", "1")
            event("launch", kind="Core", package="com.retroarch.aarch64",
                  core="/data/data/com.retroarch.aarch64/cores/snes9x_libretro_android.so",
                  rom="/storage/1234-ABCD/ROMs/snes/Test Game.sfc", system="snes", intent="",
                  trigger="sys.gammaos.nano.do_launch")
            launched = time.monotonic()
    if launched and time.monotonic() - launched > 0.2:
        open("/data/system/nano_esde_played.txt", "a").write("Test Game\n")
        event("exit", code=0); sys.exit(0)
    time.sleep(0.01)
'''

FAKE_SCENARIO = """
{"boot": {"props": {"persist.gammaos.nano.theme": "xmb"}, "shell": {"rules": [{"match": "settings get "}]}}}
{"expect": {"present_count_at_least": 3}}
{"expect_prop": {"key": "persist.gammaos.nano.mlockall", "equals": "0"}}
{"barrier": true}
{"frames": 2}
{"capture": "home.ppm"}
{"frames": 1}
{"expect": {"event": {"ev": "capture", "ok": true}}}
{"barrier": false}
{"press": "DPAD_RIGHT"}
{"expect_prop": {"key": "sys.fake.nav", "equals": "1"}}
{"set_prop": {"persist.gammaos.nano.fontscale": "1.15"}}
{"expect_persist": {"key": "persist.gammaos.nano.fontscale", "equals": "1.15"}}
{"press": "A"}
{"expect_launch": {"kind": "Core", "core": "snes9x", "rom_endswith": "/ROMs/snes/Test Game.sfc"}}
{"child_exit": {"status": 0, "after_ms": 100}}
{"expect": {"present_count_at_least": 2}}
{"expect_file": {"path": "/data/system/nano_esde_played.txt", "contains": "Test Game"}}
{"expect_no_shell": ["am start"]}
"""


@util.slow
@unittest.skipUnless(HAVE_NANO and POSIX, "needs POSIX")
class RunnerWithAFakeNano(util.TestCase):
    """nano_scenario.HeadlessRun end to end, against FAKE_NANO in a real jail."""

    def setUp(self):
        super().setUp()
        if Jail.refusal():
            lacking(self, Jail.refusal())
        if not os.path.exists("/usr/bin/python3"):
            lacking(self, "no /usr/bin/python3 to run the fake inside the jail")
        self.binary = self.write("bin/fake-nano-headless", FAKE_NANO, mode=0o755)

    def run_text(self, text, work, env=None):
        e = {"PYTHONDONTWRITEBYTECODE": "1"}
        e.update(env or {})
        run = nano_scenario.HeadlessRun(self.binary, nano_scenario.parse(text, "fake"), self.path(work), env=e)
        run.play()
        return run

    def test_scenario_passes(self):
        run = self.run_text(FAKE_SCENARIO, "ok")
        self.assertEqual(run.starts, 2)  # restarted after the launch
        with open(run.layout.path("/run/thimsy/headless/home.ppm"), "rb") as f:
            self.assertTrue(f.read().startswith(b"P6\n"))
        self.assertFalse(run.running())

    def test_failures_are_reported(self):
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            self.run_text('{"boot": {}}\n{"expect_prop": {"key": "sys.never", "equals": "1"}, "within_ms": 300}', "f1")
        self.assertIn("timed out", str(cm.exception))
        self.assertIn("last events", str(cm.exception))
        # A shell command no rule answers fails the scenario at the end.
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            self.run_text('{"boot": {}}\n{"expect": {"present_count_at_least": 1}}', "f2")
        self.assertIn("settings get global fake", str(cm.exception))
        # Unless the scenario allows it.
        self.run_text('{"boot": {"shell": {"unexpected": "allow"}}}\n{"expect": {"present_count_at_least": 1}}', "f3")

    def test_overlay_and_feed(self):
        """W40-D3c: boot.overlay starts the program with --overlay, and a feed step reaches it on the
        control FIFO as `feed T C V` lines."""
        run = self.run_text('{"boot": {"overlay": true, "shell": {"unexpected": "allow"}}}\n'
                            '{"expect": {"event": {"ev": "display", "op": "start", "overlay": true}}}\n'
                            '{"feed": [{"summon": 1}, {"press": "B", "hold_ms": 10}]}\n'
                            '{"expect": {"event": {"ev": "feed", "type": 1, "code": 305, "value": 0}}}\n'
                            '{"quit": true}', "overlay")
        feeds = [(e["type"], e["code"], e["value"]) for e in run.events.all if e.get("ev") == "feed"]
        self.assertEqual(feeds, [(245, 1, 1), (1, 305, 1), (0, 0, 0), (1, 305, 0), (0, 0, 0)])

    def test_expect_no_event(self):
        """A negative event check (the parked banner's no pause, no silence): passes while no such
        event has happened, fails on one that has."""
        self.run_text('{"boot": {"shell": {"unexpected": "allow"}}}\n'
                      '{"expect": {"present_count_at_least": 1}}\n'
                      '{"expect_no_event": {"ev": "pause", "op": "pause"}}\n'
                      '{"quit": true}', "noevent-ok")
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            self.run_text('{"boot": {"shell": {"unexpected": "allow"}}}\n'
                          '{"expect": {"present_count_at_least": 1}}\n'
                          '{"expect_no_event": {"ev": "present"}}', "noevent-bad")
        self.assertIn("events that must not happen", str(cm.exception))

    def test_a_crash_is_not_a_launch(self):
        """test-quality-3: Nano aborting after launch_app but before do_launch is no hand-off."""
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            self.run_text(FAKE_SCENARIO, "crash", env={"FAKE_CRASH_BEFORE_DO_LAUNCH": "1"})
        # The status is the signal's or unshare's own, seen by the launch's wait or just before it.
        self.assertRegex(str(cm.exception).split("\n")[0],
                         r"died of signal|exited with status|ended \(status -?[1-9]\d*\) before")

    def test_an_end_nobody_asked_for_fails_the_scenario(self):
        """Nano leaves with status 0 in the middle: what it did before still meets the steps that follow."""
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            self.run_text('{"boot": {"shell": {"unexpected": "allow"}}}\n{"expect": {"present_count_at_least": 5}}\n'
                          '{"wait_ms": 1000}\n{"press": "DPAD_RIGHT"}\n{"expect": {"event": {"ev": "start"}}}\n'
                          '{"quit": true}', "leaves", env={"FAKE_LEAVES": "1"})
        self.assertIn("ended by itself (status 0) before fake:", str(cm.exception))

    def test_a_shell_command_on_the_way_out_is_checked(self):
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            self.run_text('{"boot": {"shell": {"rules": [{"match": "settings get "}]}}}\n'
                          '{"expect": {"present_count_at_least": 1}}', "way-out", env={"FAKE_SHELL_AT_QUIT": "1"})
        self.assertIn("stop fake-service", str(cm.exception))

    def test_a_sanitizer_report_fails_the_scenario(self):
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            self.run_text('{"boot": {"shell": {"unexpected": "allow"}}}\n{"expect": {"present_count_at_least": 1}}\n'
                          '{"quit": true}', "asan", env={"FAKE_ASAN_AT_QUIT": "1"})
        self.assertIn("sanitizer reports", str(cm.exception))
        self.assertIn("heap-use-after-free", str(cm.exception))

    def test_a_jail_that_cannot_be_set_up_says_so(self):
        """A mount the machine refuses is not Nano's failure, and is not waited for."""
        run = nano_scenario.HeadlessRun(self.binary, nano_scenario.parse('{"boot": {}}'), self.path("no-jail"),
                                        assets=self.path("no-such-folder"))
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            run.play()
        self.assertTrue(str(cm.exception).startswith("the jail could not be set up"), str(cm.exception))
        self.assertIn("no-such-folder", str(cm.exception))   # mount's own words, from the output

    def test_a_nano_that_does_not_end_says_where_it_waits(self):
        """NanoWorkerExit's bug: the process stayed in a destructor. Its threads are listed and SIGABRT
        makes the sanitizer write the main thread's stack; nothing is left running."""
        text = ('{"boot": {"shell": {"unexpected": "allow"}}}\n{"expect": {"present_count_at_least": 1}}\n'
                '{"quit": true, "within_ms": 500}')
        run = nano_scenario.HeadlessRun(self.binary, nano_scenario.parse(text, "fake"), self.path("stuck"),
                                        env={"PYTHONDONTWRITEBYTECODE": "1", "FAKE_STUCK_AT_QUIT": "1"})
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            run.play()
        self.assertIn("nano-headless to exit", str(cm.exception))
        self.assertIn("stuck: thread ", str(cm.exception))
        self.assertIn("the main thread's stack", str(cm.exception))
        self.assertFalse(run.running())

    def test_the_overlay_runs_over_a_game_and_the_home_after_one(self):
        """boot.overlay boots with a game in front (OVERLAY_PROPS), a home with none; the restart after
        child_exit has the game's keys cleared, as the session leaves them (CHILD_END_PROPS)."""
        run = self.run_text('{"boot": {"overlay": true, "shell": {"unexpected": "allow"}}}\n'
                            '{"expect_prop": {"key": "sys.gammaos.nano.app_launched", "equals": "1"}}\n'
                            '{"expect_prop": {"key": "sys.gammaos.gamepad.fg_pkg", "equals": "com.retroarch.aarch64"}}\n'
                            '{"quit": true}', "over-a-game")
        self.assertEqual(run.layout.prop("persist.gammaos.nano.setup_done"), "1")
        run = self.run_text(FAKE_SCENARIO, "after-a-game")
        self.assertEqual(run.layout.prop("sys.gammaos.nano.app_launched"), "0")
        self.assertEqual(run.layout.prop("sys.gammaos.nano.launch_app"), "")


class _Proc:
    """A finished (or running: status None) process, for RunnerChecks."""

    def __init__(self, status):
        self.returncode = status

    def poll(self):
        return self.returncode


@unittest.skipUnless(HAVE_NANO, "no nano/ in this checkout")
class RunnerChecks(util.TestCase):
    """HeadlessRun's exit, sanitizer and launch bookkeeping on recorded events, without a process."""

    def run_over(self, events):
        run = nano_scenario.HeadlessRun(self.path("bin", "nano-headless"), nano_scenario.parse('{"boot": {}}'),
                                        self.path("work"))
        run.events.all = list(events)
        run.events.poll = lambda: []
        return run

    LAUNCH = [{"ev": "start"},
              {"ev": "prop", "key": "sys.gammaos.nano.launch_core", "value": "/cores/snes9x_libretro_android.so"},
              {"ev": "prop", "key": "sys.gammaos.nano.launch_rom", "value": "/ROMs/a.sfc"},
              {"ev": "prop", "key": "sys.gammaos.nano.launch_app", "value": "com.retroarch.aarch64"}]
    LAUNCH_EVENT = {"ev": "launch", "kind": "Core", "package": "com.retroarch.aarch64",
                    "core": "/cores/snes9x_libretro_android.so", "rom": "/ROMs/a.sfc", "system": "snes",
                    "intent": "", "trigger": "sys.gammaos.nano.do_launch"}
    SNES = {"kind": "Core", "core": "snes9x", "rom_endswith": "/a.sfc"}

    def test_a_dead_process_ends_the_wait(self):
        """Nothing more can come from a process that has ended: the step fails at once, not at its
        deadline; what it had already done still counts."""
        run = self.run_over(self.LAUNCH)
        run.proc = _Proc(-6)
        run.wait_for(lambda: True, 60000, "a thing that is there")
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            run.wait_for(lambda: False, 60000, "a frame")
        self.assertIn("ended (status -6) before a frame", str(cm.exception))

    def test_nano_ends_only_where_the_scenario_has_it_end(self):
        def alive(events, status, kind="expect", overlay=False, end_expected=False):
            run = self.run_over(events)
            run.boot["overlay"] = overlay
            run.proc = _Proc(status)
            run.end_expected = end_expected
            run.check_alive(kind, "t:2")
        ended = [{"ev": "start"}, {"ev": "exit", "code": 0}]
        launched = [{"ev": "start"}, dict(self.LAUNCH_EVENT), {"ev": "exit", "code": 0}]
        alive(ended, None)
        alive(launched, 0)                            # the home's hand-off
        alive(ended, 0, end_expected=True)            # after a quit step
        for events, status, more, said in (
                (ended, 0, {}, "ended by itself (status 0) before t:2"),
                (launched, 0, {"overlay": True}, "ended by itself"),          # the overlay stays
                (launched + ended, 0, {}, "ended by itself"),                 # an earlier process's launch
                (launched, -6, {}, "died of signal 6"),
                (launched, 0, {"kind": "press"}, "nothing takes t:2"),
                (ended, 0, {"kind": "frames", "end_expected": True}, "nothing takes t:2")):
            with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
                alive(events, status, **more)
            self.assertIn(said, str(cm.exception))

    def test_play_checks_between_the_steps_and_after_the_quit(self):
        def play(leaves, at_quit, last='{"expect": {"present_count_at_least": 1}}'):
            """A Nano over a real event log that ends at the first step when LEAVES, and writes the lines
            AT_QUIT at the end, after the last step has read the log."""
            run = self.run_over([])
            log = self.write("play.jsonl", '{"ev": "start"}\n{"ev": "present", "n": 1}\n')
            run.events = nano_scenario.Events(log)
            run.fifos = mock.Mock()
            run.steps = nano_scenario.parse('{"boot": {}}\n{"wait_ms": 1}\n' + last, "p")
            run.prepare = lambda: None
            run.context = lambda: ""

            def start():
                run.starts, run.proc = 1, _Proc(None)

            def sleep(seconds):
                run.proc.returncode = 0 if leaves else None

            def stop():
                if run.running():
                    with open(log, "a", encoding="utf-8") as f:
                        f.writelines(ln + "\n" for ln in at_quit)
                    run.proc.returncode = 0
            run.start, run.stop = start, stop
            with mock.patch.object(nano_scenario.time, "sleep", sleep):
                run.play()
        play(False, [])
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            play(True, [])
        self.assertIn("ended by itself (status 0) before p:3", str(cm.exception))
        play(True, [], '{"expect": {"exited": true}}')   # gone before the step that waits for its end
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            play(False, ['{"ev": "shell", "cmd": "stop some-service", "rule": -1}'])
        self.assertIn("stop some-service", str(cm.exception))
        for line, said in (('{"ev": "control_error", "line": "feed 1 304"}', '"line": "feed 1 304"'),
                           ('{"ev":"she', '"ev": "unparsed"')):
            with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
                play(False, [line])
            self.assertIn("control lines nano-headless refused", str(cm.exception))
            self.assertIn(said, str(cm.exception))
        # A capture as the last step is written at the next frame, which may be after that step.
        play(False, ['{"ev": "capture", "path": "%s/a.ppm", "ok": true}' % nano_scenario.HEADLESS_DIR],
             '{"capture": "a.ppm"}')

    def test_child_exit_needs_a_launch(self):
        run = self.run_over([{"ev": "start"}, {"ev": "exit", "code": 0}])
        run.proc = _Proc(0)
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            run.do({"_kind": "child_exit", "_where": "t:3", "child_exit": {"after_ms": 0}})
        self.assertIn("t:3: Nano ended without a launch", str(cm.exception))

    def test_a_capture_must_be_written(self):
        run = self.run_over([{"ev": "start"}])
        run.captures = ["/run/thimsy/headless/a.ppm"]
        done = {"ev": "capture", "path": "/run/thimsy/headless/a.ppm", "ok": True}
        for events in ([], [dict(done, ok=False)], [dict(done, path="/run/thimsy/headless/b.ppm")]):
            run.events.all = events
            with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
                run.check_captures()
            self.assertIn("a.ppm", str(cm.exception))
        run.events.all = [done]
        run.check_captures()

    def test_a_failure_shows_the_value_at_the_end_of_the_wait(self):
        run = self.run_over([{"ev": "start"}])
        values = ["first", "second"]
        run.prop_now = lambda key: values.pop(0) if len(values) > 1 else values[0]
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            run.do({"_kind": "expect_prop", "_where": "t:2", "within_ms": 1, "expect_prop": {"key": "k", "equals": "x"}})
        self.assertIn("now 'second'", str(cm.exception))

    def test_a_folder_is_there_too(self):
        run = self.run_over([])
        run.layout.resolve = lambda inside: self.path("jail" + inside)
        self.assertTrue(run._file_holds({"path": "/a", "exists": False}))
        self.assertFalse(run._file_holds({"path": "/a", "exists": True}))
        os.makedirs(self.path("jail", "a"))
        self.assertFalse(run._file_holds({"path": "/a", "exists": False}))
        self.assertFalse(run._file_holds({"path": "/a", "exists": True}))
        self.write("jail/b", "text")
        self.assertTrue(run._file_holds({"path": "/b", "exists": True}))
        self.assertFalse(run._file_holds({"path": "/b", "exists": False}))

    def test_the_handshake_alone_is_no_launch(self):
        """G7-launch-b: a launch is the fake launcher's event; keys written, or a clean exit after
        them (the firmware's hand-off), are not one, and a crash never is (test-quality-3)."""
        run = self.run_over(self.LAUNCH + [{"ev": "prop", "key": "sys.gammaos.nano.do_launch", "value": "1"},
                                           {"ev": "exit", "code": 0}])
        for status in (-6, 0, None):
            run.proc = _Proc(status)
            self.assertFalse(run._launched(self.SNES))
        self.assertEqual(run.handshake()["launch_rom"], "/ROMs/a.sfc")
        run.events.all.append(dict(self.LAUNCH_EVENT))
        self.assertTrue(run._launched(self.SNES))
        self.assertEqual(run.launch_matched, len(run.events.all) - 1)

    def test_the_launch_must_match(self):
        run = self.run_over(self.LAUNCH + [dict(self.LAUNCH_EVENT)])
        self.assertTrue(run._launched({"kind": "Core"}))
        self.assertTrue(run._launched({"kind": "Core", "package": "com.retroarch.aarch64"}))
        self.assertFalse(run._launched({"kind": "Package"}))
        self.assertFalse(run._launched({"kind": "Core", "core": "mgba"}))
        self.assertFalse(run._launched({"kind": "Core", "rom_endswith": "/b.sfc"}))
        self.assertTrue(run._launched({"rom_endswith": "a.sfc"}))   # kind defaults to Core
        pkg = dict(self.LAUNCH_EVENT, kind="Package", core="", package="org.ppsspp.ppsspp", rom="/ROMs/b.iso")
        run.events.all.append(pkg)
        self.assertTrue(run._launched({"kind": "Package", "package": "org.ppsspp.ppsspp", "rom_endswith": ".iso"}))

    def test_an_earlier_processs_launch_does_not_count_again(self):
        """test-quality-6"""
        run = self.run_over(self.LAUNCH + [dict(self.LAUNCH_EVENT), {"ev": "exit", "code": 0}, {"ev": "start"}])
        run.proc = _Proc(None)
        self.assertTrue(run._launched(self.SNES))     # before the restart's bookkeeping
        run.start_index = run.launch_from = 6         # what start() sets for the second process
        self.assertFalse(run._launched(self.SNES))
        self.assertEqual(run.handshake()["launch_rom"], "/ROMs/a.sfc")   # the store's values still show
        run.events.all.append(dict(self.LAUNCH_EVENT))
        self.assertTrue(run._launched(self.SNES))
        run.launch_from = run.launch_matched + 1      # an expect_launch matched it
        self.assertFalse(run._launched(self.SNES))

    def test_expect_no_event_over_recorded_events(self):
        """The parked banner's negative check without a jail: only the current process's events
        count, and a matching one fails the step."""
        run = self.run_over([{"ev": "start"}, {"ev": "overlay", "op": "show", "applied": True}])
        run.do({"_kind": "expect_no_event", "_where": "t:1",
                "expect_no_event": {"ev": "pause", "op": "pause"}})
        with self.assertRaises(nano_scenario.ScenarioFailure):
            run.do({"_kind": "expect_no_event", "_where": "t:2",
                    "expect_no_event": {"ev": "overlay", "op": "show"}})
        # An earlier process's pause is not this one's.
        run = self.run_over([{"ev": "start"}, {"ev": "pause", "op": "pause"}, {"ev": "exit", "code": 0},
                             {"ev": "start"}])
        run.do({"_kind": "expect_no_event", "_where": "t:3",
                "expect_no_event": {"ev": "pause", "op": "pause"}})

    def test_each_negative_check_fails_on_what_it_forbids(self):
        """A check that something did not happen passes when it is broken: every scenario would stay green."""
        def fails(events, step, value):
            run = self.run_over([{"ev": "start"}] + events)
            run.proc = _Proc(None)
            step = {"_kind": step, "_where": "t:2", step: value, "within_ms": 1}
            try:
                run.do(step)
            except nano_scenario.ScenarioFailure:
                return True
            return False
        shown = {"ev": "overlay", "op": "show"}
        command = {"ev": "shell", "cmd": "am start -n a/.B", "rule": 0}
        for events, step, value in (
                ([dict(self.LAUNCH_EVENT)], "expect_no_launch", True),
                ([command], "expect_no_shell", ["pm ", "am start"]),
                ([shown], "expect", {"none": shown}),
                ([shown], "expect_no_event", shown)):
            self.assertTrue(fails(events, step, value), step)
            self.assertFalse(fails([{"ev": "present", "n": 1}], step, value), step)
        self.assertTrue(fails([], "expect", {"exited": True}))
        self.assertFalse(fails([], "expect", {"exited": False}))

    def test_an_event_read_in_two_halves_is_one(self):
        """The log is read while Nano writes it, so a read can end inside a line."""
        line = b'{"ev": "shell", "cmd": "caf\xc3\xa9"}\n'
        log = self.write("events.jsonl", b'{"ev": "start"}\n' + line[:28])
        events = nano_scenario.Events(log)
        self.assertEqual(events.poll(), [{"ev": "start"}])
        with open(log, "ab") as f:
            f.write(line[28:])
        self.assertEqual(events.poll(), [{"ev": "shell", "cmd": "caf\u00e9"}])
        self.assertEqual(events.poll(), [])
        self.assertEqual(len(events.all), 2)

    def test_events_in_order(self):
        """Parity item 4: expect_order finds its events in that order in the current process, each
        after the one before, and the next expect_order looks only past the last one it matched."""
        close = {"ev": "sys", "call": "overlayLaunch closeForSwitch gone"}
        start = {"ev": "sys", "call": "overlayLaunch start com.retroarch.aarch64"}
        run = self.run_over([{"ev": "start"}, dict(start), {"ev": "sys", "call": "x"}, dict(close)])
        run.start_index = 0
        self.assertIsNone(run._in_order([close, {"ev": "sys", "call": "x"}]))   # x came before the close
        self.assertEqual(run._in_order([start, close]), (1, 3))
        self.assertIsNone(run._in_order([close, start]))
        run.events.all.append(dict(start))
        self.assertEqual(run._in_order([close, start]), (3, 4))
        run.order_from = 5                            # an expect_order matched up to there
        self.assertIsNone(run._in_order([close, start]))
        run.events.all += [dict(close), dict(start)]
        self.assertEqual(run._in_order([close, start]), (5, 6))
        # expect_no_event looks from the first event the last expect_order matched.
        run.do({"_kind": "expect_order", "_where": "t", "expect_order": [close, start], "within_ms": 100})
        self.assertEqual((run.order_mark, run.order_from), (5, 7))
        run.do({"_kind": "expect_no_event", "_where": "t", "expect_no_event": {"ev": "sys", "call": "x"}})
        with self.assertRaises(nano_scenario.ScenarioFailure):
            run.do({"_kind": "expect_no_event", "_where": "t", "expect_no_event": start})
        # Partial fields match, as expect's event does.
        self.assertTrue(nano_scenario.event_matches(dict(close, extra=1), {"ev": "sys"}))
        self.assertFalse(nano_scenario.event_matches(close, {"ev": "sys", "call": "y"}))

    def test_exit_statuses_and_sanitizer_reports(self):
        run = self.run_over([{"ev": "start"}])
        run.starts = 1
        run.proc = _Proc(0)
        run.check_exits()
        run.starts = 2
        run.proc = _Proc(-6)
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            run.check_exits()
        self.assertIn("nano-headless #2 died of signal 6", str(cm.exception))
        run.check_exits()                             # reported once
        run.starts = 3
        run.proc = _Proc(1)
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            run.check_exits()
        self.assertIn("#3 exited with status 1", str(cm.exception))
        os.makedirs(os.path.dirname(run.log_path), exist_ok=True)
        with open(run.log_path, "w", encoding="utf-8") as f:
            f.write("ok\nsrc/x.cpp:3:5: runtime error: signed integer overflow\n")
        with self.assertRaises(nano_scenario.ScenarioFailure) as cm:
            run.check_exits()
        self.assertIn("runtime error: signed integer overflow", str(cm.exception))


@util.slow
@unittest.skipUnless(HAVE_NANO and POSIX, "needs POSIX")
class NanoHeadless(util.TestCase):
    """Every scenario against nano-headless."""

    def setUp(self):
        super().setUp()
        if not os.path.isfile(BINARY):
            lacking(self, "nano-headless is not built (%s; make -C nano/test/host headless)" % BINARY)
        if Jail.refusal():
            lacking(self, Jail.refusal())

    def test_scenarios(self):
        scale = float(os.environ.get("THIMSY_HEADLESS_TIME_SCALE", "1"))
        assets = os.environ.get("THIMSY_NANO_ASSETS") or None
        fonts = os.environ.get("THIMSY_NANO_FONTS") or None
        names = sorted(f for f in os.listdir(SCENARIOS) if f.endswith(".jsonl"))
        required = os.environ.get("THIMSY_SCENARIOS_REQUIRED") == "1"
        pending = pending_scenarios()
        passed = []
        for name in scenario_names(os.environ.get("THIMSY_SCENARIO"), names, pending, required):
            with self.subTest(scenario=name):
                steps = nano_scenario.load(os.path.join(SCENARIOS, name))
                run = nano_scenario.HeadlessRun(BINARY, steps, self.path(name[:-6]), assets=assets, fonts=fonts,
                                                time_scale=scale)
                run.play()
                passed.append(name)
        print("%d of the %d scenarios in %s played and passed" % (len(passed), len(names), SCENARIOS))
        for name in sorted(set(pending) - set(passed)):
            print("scenario %s is not played yet: %s" % (name, pending[name]))


if __name__ == "__main__":
    unittest.main()
