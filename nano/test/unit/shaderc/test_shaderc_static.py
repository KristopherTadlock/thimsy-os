# SPDX-License-Identifier: Apache-2.0 OR MIT
"""thimsy-shaderc checks that hold before any of its C++ is compiled (OA-36):

- every source file of nano/shaderc is in both builds (CMakeLists.txt and the host Makefile), and
  every test file of nano/test/unit/shaderc is registered in both;
- the bind kinds and the manifest items ShadeBundle.h knows are the ones the design names
  (docs/linux/slang-global-shaders.md 5.2, 5.3, 4.5.2);
- test 12.6's table in ShadercTarget_test.cpp is OA-74's rule, checked against a Python oracle;
- the status values the shared model writes are the ones section 10 lists;
- the Buildroot recipes pass the CMake options CMakeLists.txt declares.

    py -3.12 -B -I nano/test/unit/shaderc/test_shaderc_static.py
"""
from __future__ import annotations

import itertools
import re
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
NANO = HERE.parents[2]
REPO = NANO.parent
SHADERC = NANO / "shaderc"
BUNDLE_H = NANO / "shade" / "ShadeBundle.h"
MODEL_H = NANO / "shade" / "GlobalShaderModel.h"
DESIGN = REPO / "docs" / "linux" / "slang-global-shaders.md"
PKG = REPO / "linux" / "package" / "thimsy-shaderc" / "thimsy-shaderc.mk"


def read(p: Path) -> str:
    return p.read_text(encoding="utf-8")


class BuildFiles(unittest.TestCase):
    def test_every_source_is_built_by_both(self) -> None:
        cmake = read(SHADERC / "CMakeLists.txt")
        make = read(SHADERC / "Makefile")
        names = sorted(p.stem for p in SHADERC.glob("*.cpp"))
        self.assertIn("main", names)
        for n in names:
            with self.subTest(source=n):
                if n == "PlatformAndroid":  # Android's cc_binary only (phase SA1)
                    self.assertNotIn(n, cmake.replace("compiles PlatformAndroid.cpp", ""))
                    self.assertNotIn(n, make)
                    continue
                self.assertIn(n + ".cpp", cmake)
                if n in ("main", "PlatformLinux"):
                    self.assertIn("$(O)/rel/%s.o" % n, make)
                else:
                    self.assertRegex(make, r"(FRONT|CORE)_NAMES :=[^\n]*\b%s\b" % re.escape(n))

    def test_every_test_is_registered_in_both(self) -> None:
        cmake = read(SHADERC / "CMakeLists.txt")
        make = read(SHADERC / "Makefile")
        for p in sorted(HERE.glob("*_test.cpp")) + [HERE / "ShadeBundle_c11.c", HERE / "shade_bundle_fuzzer.cpp"]:
            with self.subTest(test=p.name):
                self.assertIn(p.name, cmake)
                stem = p.stem
                self.assertTrue(stem in make or p.name in make, p.name)

    def test_recipe_passes_declared_options(self) -> None:
        cmake = read(SHADERC / "CMakeLists.txt")
        declared = set(re.findall(r"option\((\w+)", cmake)) | set(re.findall(r"set\((\w+) [^\n]*CACHE", cmake))
        passed = set(re.findall(r"-D(\w+)=", read(PKG)))
        self.assertTrue(passed)
        self.assertLessEqual(passed, declared)


class Bundle(unittest.TestCase):
    def test_bind_kinds_are_the_designs(self) -> None:
        kinds = re.findall(r'\{"([a-z0-9-]+)", SB_ARG_(?:NONE|INDEX|NAME), [01]\}', read(BUNDLE_H))
        self.assertEqual(26, len(kinds))
        design = read(DESIGN)
        for k in kinds:
            if k in ("original-size", "source-size", "history-size", "pass-output-size", "pass-feedback-size",
                     "lut-size", "subframes", "unset", "zero"):
                # Named in 4.5.2 and 5.3 by example or as a family; their spelling is ShadeBundle.h's.
                continue
            with self.subTest(kind=k):
                self.assertIn("`" + k, design)

    def test_items_are_the_designs(self) -> None:
        text = read(BUNDLE_H)
        for item in ("thimsy-bundle", "target", "target-from", "needs", "geometry", "preamble", "pass", "bind",
                     "param", "builtin", "lut", "history", "feedback", "fragcoord-last", "source", "compiler"):
            with self.subTest(item=item):
                self.assertIn('"%s"' % item, text)
                self.assertIn("`%s" % item, read(DESIGN))


class Target(unittest.TestCase):
    def test_12_6_table_is_the_rule(self) -> None:
        text = read(HERE / "ShadercTarget_test.cpp")
        rows = re.findall(r'\{(NONE|SURF|COMP), (NONE|SURF|COMP), (NONE|SURF|COMP), "(\w+)", "(\w+)"\}', text)
        self.assertEqual(27, len(rows))
        word = {"SURF": "surface", "COMP": "composition"}
        seen = set()
        for menu, key, pragma, target, origin in rows:
            seen.add((menu, key, pragma))
            for src, name in ((menu, "menu"), (key, "preset"), (pragma, "pragma")):
                if src != "NONE":
                    want = (word[src], name)
                    break
            else:
                want = ("surface", "default")
            self.assertEqual(want, (target, origin), (menu, key, pragma))
        self.assertEqual(set(itertools.product(("NONE", "SURF", "COMP"), repeat=3)), seen)


class Status(unittest.TestCase):
    def test_status_values_are_section_10s(self) -> None:
        text = read(MODEL_H)
        fmt = re.findall(r'case GS_STATUS_\w+: return snprintf\(out, out_len, "([a-z_]+)"\)', text)
        for v in ("ok", "parse_fail", "compile_fail", "compiling", "unsupported", "no_float_buffers"):
            with self.subTest(value=v):
                self.assertIn(v, fmt)
                self.assertIn('strcmp(text, "%s")' % v, text)


if __name__ == "__main__":
    unittest.main()
