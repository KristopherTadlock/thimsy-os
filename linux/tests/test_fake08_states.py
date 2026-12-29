# SPDX-License-Identifier: MIT
"""PICO-8's save states (fake08, DECISIONS.md CU-PICO8-STATES).

The pinned core says that it can save, but its states held the console's memory and not the cart's Lua state:
a load showed the old picture for a frame and the game went on from where it was. The patch is checked for its
form here. With THIMSY_FAKE08_SOURCE (the recipe's download, or a folder with its files) the core is built for
this computer, with and without the patch, and plays a cart that has everything a state must bring back.
"""
from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(LINUX / "tools"))
import lint_packages as lp  # noqa: E402

PATCH = LINUX / "gpl/patches/libretro-fake08/0001-save-states-hold-the-whole-cart-or-fail.patch"
FIXTURE = LINUX / "tests/fixtures/fake08_states"


class ThePatch(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.text = PATCH.read_text(encoding="utf-8")
        cls.added = "\n".join(l[1:] for l in cls.text.splitlines() if re.match(r"\+(?!\+\+ )", l))

    def test_it_is_for_the_commit_the_recipe_builds(self):
        version = lp.Recipe(LINUX / "package/libretro-fake08/libretro-fake08.mk").vars["LIBRETRO_FAKE08_VERSION"]
        said = re.search(r"against jtothebell/fake-08 ([0-9a-f]{8})", self.text).group(1)
        self.assertEqual(said, version[:8], "a new pin: run this test with THIMSY_FAKE08_SOURCE, then name it")
        self.assertTrue(self.text.startswith("SPDX-License-Identifier: MIT\n"))

    def test_every_hunk_counts_right(self):
        hunks = re.findall(r"^@@ -\d+(?:,(\d+))? \+\d+(?:,(\d+))? @@.*\n((?:[ +\-\\].*\n|\n)+)", self.text, re.M)
        self.assertGreater(len(hunks), 10)
        for old, new, body in hunks:
            lines = body.splitlines()
            self.assertEqual(sum(l[:1] in (" ", "-", "") for l in lines), int(old or 1))
            self.assertEqual(sum(l[:1] in (" ", "+", "") for l in lines), int(new or 1))

    def test_a_state_without_the_lua_state_is_no_success(self):
        """The fault's core: eris failed, nobody heard of it, and RetroArch said "Saved state"."""
        self.assertIn('lua_getfield(luaState, -1, "init_persist_all");', self.added)
        self.assertRegex(self.added, r"if \(luaStateSize == 0\) \{(?:.*\n){1,4}\s+return false;")
        self.assertRegex(self.added, r"if \(!_vm->deserializeLuaState\(lua, luaSize\)\) \{(?:.*\n){1,4}\s+return false;")
        self.assertIn("len > capacity", self.added)


class TheCore(unittest.TestCase):
    """The core on this computer, with test carts."""

    @classmethod
    def setUpClass(cls):
        source = os.environ.get("THIMSY_FAKE08_SOURCE")
        if not source:
            raise unittest.SkipTest("set THIMSY_FAKE08_SOURCE to fake08's source (dl/libretro-fake08/*.tar.gz)")
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.dir = Path(cls.tmp.name)
        cls.core = {}
        for name in ("before", "after"):
            tree = cls.dir / name
            if Path(source).is_dir():
                shutil.copytree(source, tree)
            else:
                tree.mkdir()
                subprocess.run(["tar", "-xf", source, "-C", str(tree), "--strip-components=1"], check=True)
            if name == "after":
                subprocess.run(["patch", "-p1", "--fuzz=0", "-i", str(PATCH)], cwd=tree, check=True,
                               stdout=subprocess.DEVNULL)
            build = subprocess.run(["make", "-j4", "-C", str(tree / "platform/libretro"), "platform=unix"],
                                   capture_output=True, text=True)
            if build.returncode:
                raise AssertionError(build.stderr[-3000:])
            cls.core[name], = (tree / "platform/libretro").glob("*_libretro.so")
        cls.host = cls.dir / "host"
        subprocess.run(["g++", "-std=c++17", "-O1", "-Wall", "-Werror", "-o", str(cls.host),
                        str(FIXTURE / "host.cpp"), "-ldl"], check=True)
        cls.carts = {"states": FIXTURE / "states.p8", "ld45": cls.dir / "after/carts/ld45.p8"}

    def play(self, core: str, cart: str, mode: str, at: int):
        return subprocess.run([str(self.host), str(self.core[core]), str(self.carts[cart]), mode,
                               str(self.dir / (cart + ".state")), str(at)], cwd=self.dir, capture_output=True, text=True,
                              timeout=300)

    def test_a_state_brings_the_game_back(self):
        # 1306 is with the pause menu open (states.p8).
        for cart, at in (("states", 600), ("states", 1306), ("ld45", 600), ("ld45", 2400)):
            for mode in ("save", "fresh", "later"):
                with self.subTest(cart=cart, at=at, mode=mode):
                    run = self.play("after", cart, mode, at)
                    self.assertEqual(run.returncode, 0, run.stdout + run.stderr)

    def test_what_is_no_state_is_refused(self):
        for cart in self.carts:
            with self.subTest(cart=cart):
                self.assertEqual(self.play("after", cart, "save", 600).returncode, 0)
                run = self.play("after", cart, "bad", 600)
                self.assertEqual(run.returncode, 0, run.stdout + run.stderr)

    def test_the_fault_without_the_patch(self):
        run = self.play("before", "ld45", "save", 600)
        self.assertIn("PASS save", run.stdout)  # it says that it saved
        self.assertIn(" 0 bytes of Lua state", run.stdout)
        self.assertIn("FAIL the game after a load in the same session", run.stdout)


if __name__ == "__main__":
    unittest.main()
