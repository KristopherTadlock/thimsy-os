# Copyright (C) 2026 The Thimsy OS Project
# SPDX-License-Identifier: Apache-2.0
"""tests/run.sh cxx's and scenarios' own rules, on a copy of the script with a stand-in build
guard, make and python3: which suites each mode asks make for and under which guard class, what
a refused suite does, what cxx says and returns when the guard holds check-unit back
(CU-W40-A3-3), and that scenarios builds nano-headless, fails where it is not built or the guard
refuses it, and only then plays the scenarios, required. Nothing is built.
"""
import os
import re
import shutil
import sys

from tests import util

GUARD = """#!/bin/sh
# Stand-in for linux/tools/build_guard.sh: refuses (3) the targets named in REFUSE.
target=""
while [ $# -gt 0 ]; do
  [ "$1" = --target ] && { shift; target="$1"; }
  shift
done
echo "guard $target" >> "$CXX_LOG"
for t in $REFUSE; do
  [ "$t" = "$target" ] && { echo "build_guard: refused: stand-in" >&2; exit 3; }
done
exit 0
"""

MAKE = """#!/bin/sh
echo "make $*" >> "$CXX_LOG"
# The scenarios mode checks its two products exist (the headless Makefile SKIPs, succeeding,
# without its libraries): leave them where the O= argument puts them, as MAKE_CREATES says
# (1: both, 0: neither, headless or shade: only that one).
o=""
for a in "$@"; do case "$a" in O=*) o=${a#O=} ;; esac; done
case " $* " in
  *" headless "*)
    case "${MAKE_CREATES:-1}" in 1|headless)
      mkdir -p "$o/headless" && : >"$o/headless/nano-headless" && chmod +x "$o/headless/nano-headless" ;;
    esac ;;
  *" tools "*)
    case "${MAKE_CREATES:-1}" in 1|shade)
      mkdir -p "$o/rel" && : >"$o/rel/thimsy-shade-settings" && chmod +x "$o/rel/thimsy-shade-settings" ;;
    esac ;;
esac
exit 0
"""

PYTHON = """#!/bin/sh
echo "python3 $* [mode=$THIMSY_TEST_MODE required=$THIMSY_SCENARIOS_REQUIRED" \\
  "headless=$THIMSY_NANO_HEADLESS shade=$THIMSY_SHADE_SETTINGS assets=$THIMSY_NANO_ASSETS]" >> "$CXX_LOG"
exit ${PYTHON_EXIT:-0}
"""

PKG_CONFIG = """#!/bin/sh
# Stand-in for pkg-config --exists: finds the modules named in HAVE_PKGS.
for m in $HAVE_PKGS; do
  [ "$m" = "$2" ] && exit 0
done
exit 1
"""

# What the mode runs besides the guard, make and pkg-config; flock is left out, so the copy never
# waits for (or takes) the machine's /tmp/thimsy-cxx.lock.
TOOLS = ("bash", "sh", "dirname", "uname", "cksum", "cut", "nice", "mkdir", "chmod", "rm")


class RunCxx(util.TestCase):
    def setUp(self):
        super().setUp()
        if not sys.platform.startswith("linux"):
            self.skipTest("tests/run.sh cxx runs on Linux (elsewhere it starts itself in WSL)")
        self.bin = self.path("bin")
        os.makedirs(self.bin)
        for tool in TOOLS:
            found = shutil.which(tool)
            if not found:
                self.skipTest(f"{tool} isn't on PATH")
            os.symlink(found, os.path.join(self.bin, tool))
        self.write("bin/make", MAKE, mode=0o755)
        self.write("bin/pkg-config", PKG_CONFIG, mode=0o755)
        self.write("bin/python3", PYTHON, mode=0o755)
        self.write("root/linux/tools/build_guard.sh", GUARD)
        shutil.copy(os.path.join(util.TESTS, "run.sh"), self.write("root/tests/run.sh", ""))
        shutil.copy(os.path.join(util.TESTS, "images.txt"), self.path("root/tests/images.txt"))
        shutil.copy(os.path.join(util.ROOT, "nano", "build", "unit-closure.txt"),
                    self.write("root/nano/build/unit-closure.txt", ""))
        self.log = self.path("log")

    def cxx(self, refuse="", github="", pkgs="", jobs="", part="", image="", need_all=""):
        self.write("log", "")
        proc = util.run([os.path.join(self.bin, "bash"), self.path("root/tests/run.sh"), "cxx"],
                        env={"PATH": self.bin, "HOME": self.path("home"), "CXX_LOG": self.log,
                             "REFUSE": refuse, "GITHUB_ACTIONS": github, "HAVE_PKGS": pkgs,
                             "THIMSY_CXX_JOBS": jobs, "THIMSY_CXX_PART": part, "THIMSY_IMAGE": image, "THIMSY_NEED_ALL": need_all})
        with open(self.log, encoding="utf-8") as f:
            return proc, f.read().splitlines()

    def scenarios(self, refuse="", creates="1", python_exit="0", composed=False, assets="", only="",
                  jobs="", part=""):
        self.write("log", "")
        if composed:
            os.makedirs(self.path("root/work/nano-composed"), exist_ok=True)
        proc = util.run([os.path.join(self.bin, "bash"), self.path("root/tests/run.sh"), "scenarios"],
                        env={"PATH": self.bin, "HOME": self.path("home"), "CXX_LOG": self.log,
                             "REFUSE": refuse, "MAKE_CREATES": creates, "PYTHON_EXIT": python_exit,
                             "THIMSY_SCENARIO": only, "THIMSY_CXX_JOBS": jobs, "THIMSY_CXX_PART": part,
                             "THIMSY_NANO_ASSETS": assets, "THIMSY_NANO_HEADLESS": "",
                             "THIMSY_SHADE_SETTINGS": "", "THIMSY_SCENARIOS_REQUIRED": "",
                             "THIMSY_TEST_MODE": "", "THIMSY_IMAGE": ""})
        with open(self.log, encoding="utf-8") as f:
            return proc, f.read().splitlines()

    def guard_of(self, log, make_args):
        """The guard class asked for just before the make call whose arguments start MAKE_ARGS."""
        calls = [i for i, line in enumerate(log) if line.startswith("make --no-print-directory -j1 " + make_args + " ")]
        self.assertEqual(len(calls), 1, f"{make_args}:\n" + "\n".join(log))
        return log[calls[0] - 1]

    def test_every_suite_runs_under_its_guard_class(self):
        proc, log = self.cxx()
        self.assertOk(proc)
        self.assertEqual(proc.stdout.splitlines()[-1], "tests/run.sh cxx: every suite passed")
        self.assertEqual(self.guard_of(log, "-C nano/test/host check-unit"), "guard check-unit")
        self.assertEqual(self.guard_of(log, "-C linux/src/thimsy-stage check"), "guard thimsy-session")
        self.assertEqual(self.guard_of(log, "-C linux/src/libthimsy-shade check"), "guard thimsy-padd")
        self.assertEqual(self.guard_of(log, "-C linux/src/libthimsy-plane check"), "guard thimsy-padd")
        self.assertEqual(self.guard_of(log, "-C linux/src/libthimsy-plane check-shell"), "guard thimsy-padd")
        for tool in ("overlay-z", "gpu-lock-test", "boot-clock"):
            self.assertEqual(self.guard_of(log, f"-C linux/tools/{tool} check"), "guard thimsy-padd")
            # Its own memory floor is off: the guard above replaces it.
            self.assertTrue([line for line in log if f"linux/tools/{tool} check" in line
                             and "MEM_FLOOR_KB=0" in line], log)
        # Every component under linux/src and linux/tools with a Makefile that has a check target has
        # its suite.
        found = 0
        for parent in ("src", "tools"):
            for name in sorted(os.listdir(os.path.join(util.ROOT, "linux", parent))):
                makefile = os.path.join(util.ROOT, "linux", parent, name, "Makefile")
                if os.path.isfile(makefile) and "\ncheck:" in util.slurp(makefile, text=True):
                    self.guard_of(log, f"-C linux/{parent}/{name} check")
                    found += 1
        self.assertGreater(found, 2)

    def test_several_compilers_build_every_program_before_one_make_runs_the_tests(self):
        """THIMSY_CXX_JOBS: the tests themselves still run from the same make -j1 as without it."""
        _, one = self.cxx(pkgs="dbus-1 sdl2")
        proc, log = self.cxx(pkgs="dbus-1 sdl2", jobs="4")
        self.assertOk(proc)
        parallel = "make --no-print-directory -k -j4 --output-sync=target "
        self.assertEqual([line for line in log if not line.startswith(parallel)], one)
        makes = [line for line in log if line.startswith("make ")]
        self.assertEqual(len(makes), 2 * len([line for line in one if line.startswith("make ")]))
        for build, run in zip(makes[::2], makes[1::2]):
            args = run.removeprefix("make --no-print-directory -j1 ").split()
            self.assertEqual(build, parallel + " ".join(a + "-programs" if a.startswith("check") else a for a in args))
        _, log = self.scenarios(jobs="4")
        self.assertTrue(log[1].startswith(parallel + "-C nano/test/host headless "), log)

    def test_every_check_goal_has_its_programs_goal(self):
        """make -k would only say that it has no such rule, and cxx would build one file at a time again."""
        _, log = self.cxx(pkgs="dbus-1 sdl2")
        goals = 0
        for line in log:
            words = line.split()
            if words[0] != "make":
                continue
            where = [words[i + 1] for i, w in enumerate(words) if w in ("-C", "-f")][0]
            path = os.path.join(util.ROOT, *where.split("/"))
            files = [path] if os.path.isfile(path) else [os.path.join(path, "Makefile")]
            if where == "nano/test/host":
                files += [os.path.join(path, "compat", "compat.mk"),
                          os.path.join(util.ROOT, "nano", "compat", "stubs", "stubs.mk")]
            text = "\n".join(util.slurp(f, text=True) for f in files)
            for goal in [w for w in words if w.startswith("check")]:
                self.assertRegex(text, r"(?m)^%s-programs:" % re.escape(goal), where)
                goals += 1
        self.assertGreater(goals, 15)

    def test_the_parts_are_the_whole_and_github_runs_each(self):
        """THIMSY_CXX_PART: no suite is in none of the parts or in two, and host-tests.yml has a job for each."""
        workflow = util.slurp(os.path.join(util.ROOT, ".github", "workflows", "host-tests.yml"), text=True)
        parts = re.findall(r"^ +THIMSY_CXX_PART: (\S+)$", workflow, re.M)
        script = util.slurp(os.path.join(util.TESTS, "run.sh"), text=True)
        self.assertEqual(sorted(parts), sorted(re.findall(r"^    part (\w+) ", script, re.M)))

        def suites(log):
            return sorted(line for line in log if line.startswith("make "))
        _, whole = self.cxx(pkgs="dbus-1 sdl2", github="true")
        found = []
        for part in parts:
            proc, log = self.cxx(pkgs="dbus-1 sdl2", github="true", part=part)
            self.assertOk(proc)
            self.assertEqual(proc.stdout.splitlines()[-1], f"tests/run.sh cxx: every suite passed of the part {part}")
            self.assertTrue(suites(log), part)
            found += suites(log)
        self.assertEqual(sorted(found), suites(whole))
        proc, log = self.cxx(part="nanno")
        self.assertFails(proc, "FAILED: no part nanno", "nano", "services", "screen")

    def test_one_images_suites(self):
        """THIMSY_IMAGE: the other image's own suites and unit programs stay out, the shared ones run in both."""
        def suites(image):
            proc, log = self.cxx(pkgs="dbus-1 sdl2", github="true", image=image)
            self.assertOk(proc)
            return [line for line in log if line.startswith("make ")]
        both, linux, android = suites("both"), suites("linux"), suites("android")
        self.assertEqual(both, suites(""))

        def names(log):
            return [re.sub(r" PROGRAMS=.*", "", line).rstrip() for line in log]
        self.assertEqual(names(linux), names(both))   # Android has no suite of its own
        for goal in ("-C nano/test/host check-unit ", "-C nano/test/host check-headless-0 "):
            self.assertTrue([line for line in android if goal in line], goal)
        self.assertFalse([line for line in android if "linux/" in line or "libthimsy check" in line], android)

        def programs(log):
            line = [line for line in log if " check-unit " in line][0]
            return set(line.split(" PROGRAMS=")[1].split()) if "PROGRAMS=" in line else set()
        closure = util.slurp(os.path.join(util.ROOT, "nano", "build", "unit-closure.txt"), text=True)
        every = set(re.findall(r"^(\w+)\t", closure, re.M))
        self.assertEqual(programs(both), set())
        self.assertEqual(programs(linux) | programs(android), every)
        self.assertEqual(every - programs(linux), {"NanoAppRefresh_test"})
        self.assertIn("NanoProxyKey_test", every - programs(android))

    def test_the_agents_program_builds_only_where_libdbus_is(self):
        proc, log = self.cxx()
        self.assertOk(proc)
        self.assertIn("=== thimsy-btagent-program: skipped: no libdbus-1 development files", proc.stdout)
        self.assertFalse([line for line in log if "linux/src/thimsy-btagent all" in line], log)
        proc, log = self.cxx(pkgs="dbus-1")
        self.assertOk(proc)
        self.assertNotIn("thimsy-btagent-program: skipped", proc.stdout)
        self.assertEqual(self.guard_of(log, "-C linux/src/thimsy-btagent all"), "guard thimsy-padd")

    def test_the_overlay_tools_compile_only_where_sdl_is(self):
        proc, log = self.cxx()
        self.assertOk(proc)
        self.assertIn("=== gpu-lock-test-program: skipped: no SDL 2, EGL and GLES development files", proc.stdout)
        self.assertIn("=== overlay-z-programs: skipped: no SDL 2, libdrm, GBM, EGL and GLES development files",
                      proc.stdout)
        self.assertFalse([line for line in log if "linux/tools/gpu-lock-test all" in line
                          or "linux/tools/overlay-z all" in line], log)
        proc, log = self.cxx(pkgs="sdl2")
        self.assertOk(proc)
        self.assertNotIn("gpu-lock-test-program: skipped", proc.stdout)
        self.assertNotIn("overlay-z-programs: skipped", proc.stdout)
        self.assertEqual(self.guard_of(log, "-C linux/tools/gpu-lock-test all"), "guard thimsy-padd")
        self.assertEqual(self.guard_of(log, "-C linux/tools/overlay-z all"), "guard thimsy-padd")

    def test_a_refused_suite_fails_the_mode(self):
        proc, log = self.cxx(refuse="thimsy-session")
        self.assertFails(proc, "FAILED:", "thimsy-stage(refused)", "thimsy-session(refused)")
        self.assertNotIn("every suite passed", proc.stdout)
        self.assertFalse([line for line in log if "linux/src/thimsy-stage" in line], log)

    def test_check_unit_held_back_runs_the_reduced_set_and_says_so(self):
        proc, log = self.cxx(refuse="check-unit")
        self.assertOk(proc)
        last = proc.stdout.splitlines()[-1]
        self.assertIn("every suite passed, with the reduced unit set", last)
        self.assertIn("check-unit-0 ran in its place", last)
        self.assertEqual(self.guard_of(log, "-C nano/test/host check-unit-0"), "guard check-unit-0")
        self.assertFalse([line for line in log if " check-unit " in line and line.startswith("make")], log)

    def test_check_unit_held_back_fails_under_github_actions(self):
        # So does one image's whole run, on which a build rests (tests/image.sh).
        self.assertFails(self.cxx(refuse="check-unit", need_all="1")[0], "FAILED: nano-unit(refused)")
        proc, log = self.cxx(refuse="check-unit", github="true")
        self.assertFails(proc, "FAILED:", "nano-unit(refused)")
        self.assertNotIn("every suite passed", proc.stdout)
        self.assertFalse([line for line in log if line.startswith("make") and " check-unit" in line], log)
        # The rest still ran, so one log shows everything that is wrong.
        self.guard_of(log, "-C linux/src/thimsy-stage check")

    def test_github_actions_runs_the_whole_unit_set(self):
        proc, log = self.cxx(github="true")
        self.assertOk(proc)
        self.assertEqual(proc.stdout.splitlines()[-1], "tests/run.sh cxx: every suite passed")
        self.guard_of(log, "-C nano/test/host check-unit")

    def test_scenarios_builds_headless_then_plays_them_required(self):
        proc, log = self.scenarios()
        self.assertOk(proc)
        self.assertEqual(proc.stdout.splitlines()[-1], "tests/run.sh scenarios: every scenario played passed")
        self.assertEqual(self.guard_of(log, "-C nano/test/host headless"), "guard headless")
        self.assertEqual(self.guard_of(log, "-C linux/src/libthimsy-shade tools"), "guard thimsy-padd")
        play = [line for line in log if "-k NanoHeadless" in line]
        self.assertEqual(len(play), 1, log)
        self.assertIn("[mode=slow required=1", play[0])
        self.assertIn("/nano-host/headless/nano-headless", play[0])
        self.assertIn("/libthimsy-shade/rel/thimsy-shade-settings", play[0])
        # The jail's and the runner's own tests go with them, but not with one scenario by name.
        self.assertIn("-k JailRun -k RunnerWithAFakeNano", play[0])
        _, log = self.scenarios(only="launch_game.jsonl")
        self.assertNotIn("-k JailRun", log[-1])
        self.assertIn("-k NanoHeadless", log[-1])
        # No composed tree and no THIMSY_NANO_ASSETS: no export, the scenarios play without assets.
        self.assertFalse([line for line in log if "export-assets" in line], log)
        self.assertIn("assets=]", play[0])

    def test_scenarios_builds_and_plays_whatever_part_of_cxx_is_set(self):
        """THIMSY_CXX_PART left in the shell after repeating one of GitHub's cxx jobs."""
        for part in ("nano", "services", "screen"):
            with self.subTest(part):
                proc, log = self.scenarios(part=part)
                self.assertOk(proc)
                self.guard_of(log, "-C nano/test/host headless")
                self.guard_of(log, "-C linux/src/libthimsy-shade tools")
                self.assertEqual(len([line for line in log if "-k NanoHeadless" in line]), 1, log)

    def test_scenarios_a_relative_assets_folder_is_the_checkouts(self):
        # Relative to the checkout, not to wherever the WSL copy plays from.
        proc, log = self.scenarios(assets="rel/assets")
        self.assertOk(proc)
        play = [line for line in log if "-k NanoHeadless" in line]
        self.assertIn("assets=" + self.path("root/rel/assets") + "]", play[0])
        self.assertFalse([line for line in log if "export-assets" in line], log)

    def test_scenarios_exports_assets_from_the_composed_tree(self):
        proc, log = self.scenarios(composed=True)
        self.assertOk(proc)
        export = [line for line in log if "export-assets" in line]
        self.assertEqual(len(export), 1, log)
        self.assertIn("tools/nano-tree/nano_tree.py export-assets", export[0])
        self.assertIn("--from " + self.path("root/work/nano-composed"), export[0])
        play = [line for line in log if "-k NanoHeadless" in line]
        self.assertIn("/scenario-assets]", play[0])

    def test_scenarios_refused_by_the_guard_fails_and_plays_nothing(self):
        proc, log = self.scenarios(refuse="headless")
        self.assertFails(proc, "FAILED:", "nano-headless(refused)")
        self.assertFalse([line for line in log if line.startswith("python3")], log)
        # Nor is the shade tool built under the same memory pressure for a mode already failed.
        self.assertFalse([line for line in log if "libthimsy-shade tools" in line], log)

    def test_scenarios_shade_refused_or_not_built_fails_and_plays_nothing(self):
        proc, log = self.scenarios(refuse="thimsy-padd")
        self.assertFails(proc, "FAILED:", "thimsy-shade-settings(refused)")
        self.assertFalse([line for line in log if line.startswith("python3")], log)
        proc, log = self.scenarios(creates="headless")
        self.assertFails(proc, "thimsy-shade-settings: not built", "FAILED:",
                         "thimsy-shade-settings(not-built)")
        self.assertFalse([line for line in log if line.startswith("python3")], log)

    def test_scenarios_an_assets_export_failure_fails_and_plays_nothing(self):
        proc, log = self.scenarios(composed=True, python_exit="1")
        self.assertFails(proc, "FAILED: nano-assets")
        self.assertEqual(len([line for line in log if line.startswith("python3")]), 1, log)
        self.assertFalse([line for line in log if "-k NanoHeadless" in line], log)

    def test_scenarios_not_built_fails_and_plays_nothing(self):
        # The headless Makefile SKIPs, succeeding, without DEPS.md's libraries: make returns 0
        # and leaves no binary, and the mode must fail rather than pass on NanoHeadless's skip.
        proc, log = self.scenarios(creates="0")
        self.assertFails(proc, "nano-headless: not built", "FAILED:", "nano-headless(not-built)")
        self.assertFalse([line for line in log if line.startswith("python3")], log)

    def test_scenarios_a_failing_scenario_fails_the_mode(self):
        proc, log = self.scenarios(python_exit="1")
        self.assertFails(proc, "FAILED: scenarios")
        self.assertNotIn("every scenario played passed", proc.stdout)
