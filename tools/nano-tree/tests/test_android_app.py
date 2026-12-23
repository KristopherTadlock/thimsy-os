"""Nano's build for the Android app (docs/android-launcher/02-android-build.md): the source lists, the
pinned libraries and tools/nano-tree/android_build.py. Fork-only; reads files, builds nothing.

  py -3.12 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_android_app.py
"""
from __future__ import annotations

import json
import os
import re
import sys
import unittest

TOOL_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(TOOL_DIR))
sys.path.insert(0, TOOL_DIR)

import android_build  # noqa: E402
import features  # noqa: E402
from nanotree.config import Upstream  # noqa: E402
from nanotree.sources import SourceList  # noqa: E402

NANO = os.path.join(ROOT, "nano")
FRAGMENT = os.path.join(NANO, "build", "sources.d", "android.txt")
DEPS = os.path.join(NANO, "cmake", "android-deps", "CMakeLists.txt")


def _read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


class Sources(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.src = SourceList.load(os.path.join(NANO, "build", "sources.txt"))

    def test_android_is_every_platform_file(self):
        have = []
        for d, _dirs, names in os.walk(os.path.join(NANO, "platform", "android")):
            have += [os.path.relpath(os.path.join(d, n), NANO).replace(os.sep, "/") for n in names if n.endswith(".cpp")]
        self.assertEqual(sorted(self.src["android"]), sorted(have))

    def test_every_dropped_file_has_its_reason(self):
        lines = _read(FRAGMENT).split("\n")
        for p in self.src["android-drop"]:
            above = lines[lines.index(p) - 1]
            self.assertRegex(above, r"^# %s: \S.{15,}" % re.escape(p))

    def test_dropped_files_exist_and_are_shared_or_firmware(self):
        known = set(self.src["core"]) | set(self.src["drm"]) | set(self.src["firmware"])
        self.assertLessEqual(set(self.src["android-drop"]), known)

    def test_what_linux_stubs_the_app_drops(self):
        # A file Linux's link stubs is firmware only: the app drops it too, or lacks its feature.
        off = features.off_sources(features.load(), "android")
        self.assertLessEqual(set(self.src["dropped-linux"]), set(self.src["android-drop"]) | set(off))

    def test_every_core_file_is_built_or_dropped(self):
        # cmake/android.cmake compiles NANO_CORE_SOURCES ([core] less the libraries that are off) less
        # [android-drop] and the features the app lacks, and names no other core file itself (one gets a compile definition).
        text = "\n".join(ln for ln in _read(os.path.join(NANO, "cmake", "android.cmake")).split("\n")
                         if not ln.startswith("#"))
        self.assertIn("set(NANO_ANDROID_CORE ${NANO_CORE_SOURCES})", text)
        self.assertIn("list(REMOVE_ITEM NANO_ANDROID_CORE ${NANO_SRC_android_drop} ${NANO_OFF_SOURCES_android})", text)
        self.assertIn("FROM ${NANO_SRC_android_drop})", text)
        named = [p for p in self.src["core"] if "/" + p in text or " " + p in text]
        self.assertEqual(named, ["NanoButtonMap.cpp"])
        self.assertEqual(text.count("NanoButtonMap.cpp"), 1)

    def test_stubbed_variables_start_at_zero(self):
        # A generated stub is all zeros. A variable that starts as anything else (sDrmFd: -1, no device)
        # is defined in platform/android/DrmState.cpp instead.
        with open(android_build.BUDGET, encoding="utf-8") as f:
            names = [n.split("::")[-1] for n in json.load(f)["stubs"] if "(" not in n]
        self.assertGreater(len(names), 10)
        dropped = "\n".join(_read(os.path.join(NANO, p)) for p in self.src["android-drop"])
        for n in names:
            starts = re.findall(r"^[A-Za-z][^()\n=]*\b%s\s*(?:=\s*([^;]+))?;" % n, dropped, re.M)
            self.assertTrue(starts, n)
            for v in starts:
                self.assertIn(v.strip(), ("", "0", "false", "nullptr", "EGL_NO_DISPLAY"), n)

    def test_not_in_the_firmware_patch(self):
        cfg = Upstream.load(ROOT)
        for rel in self.src["android"] + ["compat/ndk/include/nanondk/prefix.h", "cmake/android.cmake",
                                          "build/android-build.json"]:
            self.assertTrue(cfg.is_fork_only(rel), rel)


class Libraries(unittest.TestCase):
    def test_every_source_is_pinned_and_in_notice(self):
        text, notice = _read(DEPS), _read(os.path.join(ROOT, "NOTICE"))
        blocks = text.split("ExternalProject_Add(")[1:]
        self.assertEqual(len(blocks), 5)
        for b in blocks:
            name = b.split()[0]
            self.assertRegex(b, r"URL_HASH SHA256=[0-9a-f]{64}\n", name)
            self.assertNotIn("http://", b, name)
            version = re.search(r"(\d+\.\d+\.\d+)\.tar", b).group(1)
            self.assertIn(version, notice, "NOTICE lacks %s %s" % (name, version))


class Check(unittest.TestCase):
    def test_stand_ins(self):
        text = ("a.o: #deps 3, deps mtime 1 (VALID)\n    /w/nano/NanoMenu.cpp\n"
                "    /w/nano/compat/stubs/include/gui/Surface.h\n    /w/nano/compat/include/log/log.h\n"
                "    /w/nano/compat/ndk/include/nanondk/prefix.h\n    /ndk/sysroot/usr/include/android/log.h\n")
        self.assertEqual(android_build.stand_ins(text), ["include/log/log.h", "stubs/include/gui/Surface.h"])

    def test_stubs(self):
        text = "// Generated.\n// Two lines.\n#include \"a.h\"\n\n// a::f(int)\nauto a::f(int) -> int {\n}\n\n// g\nint g{};\n"
        self.assertEqual(android_build.stubs(text), ["a::f(int)", "g"])

    READELF = ("  0x01 (NEEDED)       Shared library: [libc.so]\n  0x01 (NEEDED)       Shared library: [libgui.so]\n"
               "   Num:    Value          Size Type    Bind   Vis       Ndx Name\n"
               "     1: 0000000000000000     0 FUNC    GLOBAL DEFAULT   UND __system_property_set@LIBC (2)\n"
               "     2: 0000000000001000    12 FUNC    GLOBAL DEFAULT    14 leaked\n")

    def test_library(self):
        lib = android_build.library(self.READELF)
        self.assertEqual(lib, {"needed": ["libc.so", "libgui.so"], "undefined": ["__system_property_set"],
                               "exported": ["leaked"]})

    def test_problems(self):
        found = {"stand_ins": ["x.h", "y.h"], "stubs": ["f()"]}
        got = android_build.problems(found, {"stand_ins": ["x.h"], "stubs": []}, android_build.library(self.READELF))
        self.assertEqual(len(got), 5, got)
        nm = ("libnano_core.a:NanoMenu.cpp.o:                  U open\n"
              "libnano_core.a:NanoMenu.cpp.o:                  U nanondk_property_get\n"
              "libthimsy/libthimsy.a:x.cpp.o:                  U __system_property_get\n")
        self.assertEqual(len(android_build.property_calls(nm)), 1)
        clean = {"needed": ["libc.so"], "undefined": ["open", "__system_property_get"], "exported": []}
        self.assertEqual(android_build.problems(found, found, clean), [])
        self.assertEqual(len(android_build.problems(found, found, clean, android_build.property_calls(nm))), 1)


if __name__ == "__main__":
    unittest.main()
