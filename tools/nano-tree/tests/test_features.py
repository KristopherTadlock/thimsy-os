"""Nano's feature table (docs/android-launcher/03-feature-switches.md): nano/features.json, the files
tools/nano-tree/features.py writes from it, and what the builds do with it. Fork-only; reads files, builds
nothing.

  py -3.12 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_features.py
"""
from __future__ import annotations

import copy
import json
import os
import re
import sys
import unittest

TOOL_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(TOOL_DIR))
NANO = os.path.join(ROOT, "nano")
sys.path.insert(0, TOOL_DIR)

import features as tool  # noqa: E402
from nanotree.config import Upstream  # noqa: E402
from nanotree.sources import SourceList  # noqa: E402


def _read(*path):
    with open(os.path.join(NANO, *path), encoding="utf-8") as f:
        return f.read()


class Table(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.features = tool.load()
        cls.by_id = {f["id"]: f for f in cls.features}
        cls.src = SourceList.load(os.path.join(NANO, "build", "sources.txt"))

    def off(self, platform):
        return [f for f in self.features if not tool.is_on(f, platform)]

    def test_no_problems(self):
        # Every Cap and seam in exactly one feature, an answer for each platform, a reason for each off.
        self.assertEqual(tool.problems(self.features, tool.cap_names(), tool.seam_names()), [])

    def test_the_names_are_all_found(self):
        # The parsers read the real headers: the last Cap and every seam header.
        self.assertIn("Swap", tool.cap_names())
        self.assertNotIn("Count", tool.cap_names())
        self.assertGreater(len(tool.cap_names()), 60)
        self.assertGreater(len(tool.seam_names()), 35)

    def test_written_files_are_current(self):
        for rel, text in tool.generated().items():
            with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
                self.assertEqual(f.read(), text, "run tools/nano-tree/features.py write (%s)" % rel)

    def test_the_schema_knows_every_field(self):
        schema = json.loads(_read("features.schema.json"))
        props = schema["$defs"]["feature"]["properties"]
        self.assertEqual(set(props), {"id", "title", "platforms"} | set(tool.LISTS))
        self.assertEqual(set(props["platforms"]["required"]), set(tool.PLATFORMS))

    def test_the_firmware_has_everything(self):
        # But a window the system may take away (the firmware is the system, AL-05), and Nano kept behind a game: it
        # ends there, so that the game has the memory (AL-06).
        self.assertEqual([f["id"] for f in self.off("firmware")], ["app-window", "stays-open"])

    def test_sources_exist(self):
        for f in self.features:
            for s in f.get("sources", []):
                self.assertTrue(os.path.isfile(os.path.join(NANO, s)), s)

    def test_linux_builds_no_source_of_an_off_feature(self):
        # [core] has the files of CMake's own switches too; those the image never turns on are not built.
        built = (set(self.src["core"]) | set(self.src["linux"])) - {"NanoOtaCheck.cpp"}
        self.assertNotIn("NANO_WITH_OTACHECK=ON", _read("..", "linux", "package", "thimsy-nano", "thimsy-nano.mk"))
        self.assertEqual(sorted(set(tool.off_sources(self.features, "linux")) & built), [])

    def test_linux_lacks_a_capability_exactly_where_its_table_says_never(self):
        # A capability Linux may offer one day stays with the run-time answer; the rows cannot change.
        rules = re.findall(r"^    \{Cap::(\w+), (never\(\))?", _read("platform", "linux", "Capabilities.cpp"), re.M)
        self.assertEqual(sorted(c for c, _ in rules), sorted(tool.cap_names()))
        never = {c for c, n in rules if n}
        off = {c for f in self.off("linux") for c in f.get("caps", [])}
        self.assertEqual(off, never)

    def test_linux_offers_no_setting_of_an_off_feature(self):
        text = _read("platform", "linux", "Settings.cpp")
        folder = os.path.join(NANO, "platform", "linux", "settings.d")
        text += "".join(_read("platform", "linux", "settings.d", n) for n in sorted(os.listdir(folder)))
        off_caps = {c for f in self.off("linux") for c in f.get("caps", [])}
        rows = re.findall(r'^\s*THIMSY_SETTING(?:_IF\((\w+), |\()\s*\w+, "([^"]+)"', text, re.M)
        self.assertGreater(len(rows), 30)
        for cap, key in rows:
            for pattern in tool.off_settings(self.features, "linux"):
                if tool.matches(pattern, key):
                    self.assertIn(cap, off_caps, "%s is offered on Linux" % key)

    def test_the_app_builds_no_source_of_an_off_feature(self):
        text = _read("cmake", "android.cmake")
        self.assertIn("list(REMOVE_ITEM NANO_ANDROID_CORE ${NANO_SRC_android_drop} ${NANO_OFF_SOURCES_android})", text)
        self.assertEqual(sorted(set(tool.off_sources(self.features, "android")) & set(self.src["android"])), [])

    def test_the_app_stubs_nothing_of_an_off_feature(self):
        # Its files are neither read for stubs nor dropped by hand, and its seams have no code in the app.
        self.assertIn("    FROM ${NANO_SRC_android_drop})", _read("cmake", "android.cmake"))
        off = tool.off_sources(self.features, "android")
        self.assertEqual(sorted(set(off) & set(self.src["android-drop"])), [])

    def test_seams_the_app_never_has_are_not_in_its_file(self):
        # The seams shared code no longer calls there. The others wait for the pull request of their feature.
        text = _read("platform", "android", "Seams.cpp")
        for fid, seams in (("syncthing", ["SyncthingPaths"]), ("led-follow", ["RgbFollow"]),
                           ("touch-viz", ["TouchViz"]), ("external-display", ["MonitorModes", "Dock"]),
                           ("factory-reset", ["FactoryReset"]), ("manuals", ["Pdf"]), ("debugging", ["Debug"]),
                           ("global-shaders", ["ShaderCompile"]), ("usb-transfer", ["UsbTransfer", "WriteBuffer"])):
            self.assertFalse(tool.is_on(self.by_id[fid], "android"), fid)
            for s in seams:
                self.assertIn(s, self.by_id[fid]["seams"])
                self.assertNotIn("platform/seams/%s.h" % s, text)
                self.assertNotIn("namespace %s " % s.lower(), text)

    def test_swap_is_off_for_the_app_with_no_row(self):
        swap = self.by_id["swap"]
        self.assertFalse(tool.is_on(swap, "android"))
        self.assertTrue(tool.is_on(swap, "linux"))
        self.assertEqual(swap["settings"], ["persist.gammaos.swap.size_mb"])
        for name in ("NanoMenuPS3Data.h", "NanoMenuPS3Menu.cpp"):
            text = _read(name)
            inside = "".join(re.findall(r"^#if NANO_HAS_SWAP\n(.*?)^#endif\n", text, re.M | re.S))
            self.assertIn('"Virtual Memory"', inside, name)
            self.assertNotRegex(re.sub(r"//[^\n]*", "", text.replace(inside, "")), r'\{"Virtual Memory"', name)
        for d, _dirs, names in os.walk(os.path.join(NANO, "platform", "android")):
            for n in names:
                with open(os.path.join(d, n), encoding="utf-8") as f:
                    self.assertNotIn("swap.size_mb", f.read(), n)

    def test_shared_files_that_use_a_switch_include_it(self):
        for n in sorted(os.listdir(NANO)):
            if n.endswith((".cpp", ".h")) and n != "NanoFeatures.gen.h":
                text = _read(n)
                if re.search(r"feature::k[A-Z]|NANO_HAS_[A-Z]", text):
                    self.assertIn('#include "NanoFeatures.gen.h"', text, n)

    def test_every_switch_shared_code_reads_exists(self):
        names = {tool.constant(f["id"]) for f in self.features} | {"kCapOn", "kSettingsOff"}
        macros = {tool.macro(f["id"]) for f in self.features}
        for n in sorted(os.listdir(NANO)):
            if n.endswith((".cpp", ".h")) and n != "NanoFeatures.gen.h":
                text = _read(n)
                self.assertLessEqual(set(re.findall(r"\bfeature::(k[A-Z]\w*)", text)), names, n)
                self.assertLessEqual(set(re.findall(r"\bNANO_HAS_[A-Z0-9_]+", text)), macros, n)

    def test_the_builds_name_their_platform(self):
        text = _read("CMakeLists.txt")
        self.assertLess(text.index("add_compile_definitions(NANO_FEATURES_LINUX)"), text.index("add_library("))
        self.assertIn("add_compile_definitions(NANO_FEATURES_ANDROID)", text)
        self.assertNotIn("NANO_FEATURES_", _read("Android.bp"))   # the firmware is the answer without a name

    def test_what_the_firmware_patch_carries(self):
        cfg = Upstream.load(ROOT)
        self.assertFalse(cfg.is_fork_only("NanoFeatures.gen.h"))
        for rel in ("features.json", "features.schema.json", "cmake/features.gen.cmake"):
            self.assertTrue(cfg.is_fork_only(rel), rel)


class Mistakes(unittest.TestCase):
    """Each mistake the table may have is found, by itself."""
    GOOD = [{"id": "swap", "title": "Swap", "caps": ["Swap"], "seams": ["Memory"], "settings": ["a.b", "a.c.*"],
             "platforms": {"firmware": "on", "linux": "on", "android": {"off": "needs a partition"}}}]

    def problem(self, change):
        table = copy.deepcopy(self.GOOD)
        change(table)
        got = tool.problems(table, ["Swap"], ["Memory"])
        self.assertEqual(len(got), 1, got)
        return got[0]

    def test_a_good_table(self):
        self.assertEqual(tool.problems(self.GOOD, ["Swap"], ["Memory"]), [])

    def test_a_missing_platform(self):
        self.assertIn("no answer for linux", self.problem(lambda t: t[0]["platforms"].pop("linux")))

    def test_an_unknown_platform(self):
        self.assertIn("unknown platform", self.problem(lambda t: t[0]["platforms"].update(windows="on")))

    def test_off_without_a_reason(self):
        self.assertIn("without a reason", self.problem(lambda t: t[0]["platforms"].update(android={"off": ""})))
        self.assertIn("without a reason", self.problem(lambda t: t[0]["platforms"].update(android="off")))

    def test_a_cap_in_no_feature(self):
        self.assertIn("belongs to no feature", self.problem(lambda t: t[0].update(caps=[])))

    def test_a_seam_in_no_feature(self):
        self.assertIn("belongs to no feature", self.problem(lambda t: t[0].update(seams=[])))

    def test_a_cap_that_does_not_exist(self):
        self.assertIn("no such name", self.problem(lambda t: t[0]["caps"].append("Swop")))

    def test_a_name_in_two_features(self):
        def twice(t):
            t.append({"id": "other", "title": "Other", "caps": ["Swap"],
                      "platforms": {p: "on" for p in tool.PLATFORMS}})
        self.assertIn("already belongs to swap", self.problem(twice))

    def test_a_feature_listed_twice(self):
        def twice(t):
            t.append({"id": "swap", "title": "Swap", "platforms": {p: "on" for p in tool.PLATFORMS}})
        self.assertIn("listed twice", self.problem(twice))

    def test_a_bad_name(self):
        self.assertIn("not a feature name", self.problem(lambda t: t[0].update(id="Swap Space")))

    def test_no_title(self):
        self.assertIn("no title", self.problem(lambda t: t[0].update(title="")))

    def test_a_misspelt_field(self):
        self.assertIn("unknown field", self.problem(lambda t: t[0].update(setings=["x"])))

    def test_a_bad_setting_key(self):
        self.assertIn("not a setting key", self.problem(lambda t: t[0]["settings"].append("a.*.b")))

    def test_star_keys(self):
        self.assertTrue(tool.matches("a.*", "a.b"))
        self.assertFalse(tool.matches("a.*", "b.a"))
        self.assertFalse(tool.matches("a", "a.b"))


if __name__ == "__main__":
    unittest.main()
