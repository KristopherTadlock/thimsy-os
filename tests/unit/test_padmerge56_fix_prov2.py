"""padmerge56 round 2, cluster prov2: what keeps the Nano host tests honest.

The behaviour of the code these cover is tested where it runs, by the C++ programs test_nano_units builds:
  * NanoOwnedFiles_test (migrationFiles / migrationDone fail closed on a sidecar they cannot read),
  * NanoRaMultitap_test (an unreadable sidecar writes no multitap file; the "already done" memo costs no
    table read and never skips a write a changed input needs),
  * NanoButtonMap_test (the slot identity is fixed: digital_triggers alone gives the pad trigger keys).
This module guards the harness around them, which is how those programs went unrun without a failure:

  1. a host test source that the patch does not carry is a silent skip (the multitap test sat in the scratch
     tree, outside the patch, and test_ra_multitap only skipped);
  2. a program whose sources include a header its list does not name does not compile (NanoButtonMap.h
     includes NanoSlots.h; XM7);
  3. nothing calls the NanoPadAxes helpers the identity change removed (devicePid(), rightStickAxes(int)),
     in Nano or in anything that includes the shared header (the Linux build's nanoplat).
"""
import os
import re

from tests import util
from tests.unit import test_nano_units as units
from tests.unit import test_screen_arrangement as arrangement
from tests.unit.padmerge56_tier import slow_tier

NANO = units.NANO

# The host programs this change touches or depends on: name -> (headers, helpers, test).
PROGRAMS = {
    "nanoslots": units.PLAIN["nanoslots"],
    "ramultitap": units.PLAIN["ramultitap"],
    "ownedfiles": units.PLAIN["ownedfiles"],
    "mameprofiles": units.PLAIN["mameprofiles"],
    "arcaderemap": units.PLAIN["arcaderemap"],
    "readers": (units.READERS_HEADERS, units.READERS_HELPERS, "test/unit/NanoButtonMapReaders_test.cpp"),
    "labels": (units.READERS_HEADERS, units.READERS_HELPERS, "test/unit/NanoButtonLabels_test.cpp"),
    "bmap": (units.BMAP_HEADERS, units.BMAP_HELPERS, "test/unit/NanoButtonMap_test.cpp"),
    "bmapnano": (units.BMAP_HEADERS, units.BMAP_HELPERS, "test/unit/NanoButtonMapNano_test.cpp"),
    "bmapcore": (units.BMAPCORE_HEADERS, units.BMAPCORE_HELPERS, "test/unit/NanoButtonMap_test.cpp"),
}
# Include folders the runner adds that are not Nano's own files (stand-ins and the gtest shim).
STUB_DIRS = (units.FILEJOB_STUBS, units.BMAP_STUBS, units.GTEST)
SYSTEM_INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)


def stub_has(name):
    for d in STUB_DIRS:
        if os.path.isfile(os.path.join(d, name)) or os.path.isfile(os.path.join(d, os.path.basename(name))):
            return True
    return False


class HostTestsAreInThePatch(util.TestCase):
    def test_every_host_test_this_cluster_relies_on_is_created_by_the_patch(self):
        patch = util.thimsy_patch(text=True)
        missing = []
        for name, (_headers, _helpers, test) in sorted(PROGRAMS.items()):
            if arrangement.new_file(patch, f"{NANO}/{test}") is None:
                missing.append(f"{name}: {test}")
        # The sources too: the ones the patch creates for this change.
        for rel in ("NanoOwnedFiles.h", "NanoOwnedFiles.cpp", "NanoSlots.h", "NanoPadAxes.h",
                    "test/unit/NanoRaMultitap_test.cpp", "test/unit/NanoOwnedFiles_test.cpp",
                    "test/unit/NanoSlots_test.cpp", "test/unit/NanoPadAxes_test.cpp"):
            if arrangement.new_file(patch, f"{NANO}/{rel}") is None:
                missing.append(rel)
        self.assertEqual([], sorted(set(missing)),
                         "created by no section of the patch: a host runner skips these without failing")


@slow_tier
class EveryIncludedHeaderIsAvailable(util.TestCase):
    def shipped(self, patch, rel):
        return arrangement.shipped_text(patch, f"{NANO}/{rel}")

    def resolve(self, patch, including, inc):
        """The Nano-relative path an #include "inc" in `including` names, when it is one of Nano's files."""
        here = os.path.dirname(including)
        for cand in (os.path.normpath(os.path.join(here, inc)).replace(os.sep, "/"), inc,
                     "test/unit/" + inc):
            if self.shipped(patch, cand) is not None:
                return cand
        return None

    def test_a_program_lists_every_header_its_sources_include(self):
        patch = util.thimsy_patch(text=True)
        problems = []
        checked = 0
        for name, (headers, helpers, test) in sorted(PROGRAMS.items()):
            # Every runner puts Folders.h beside the sources itself (units.add_folders).
            have = set(headers) | set(helpers) | {test, "platform/seams/Folders.h"}
            todo = [r for r in list(helpers) + [test] + list(headers) if r.endswith((".h", ".cpp"))]
            seen = set()
            while todo:
                rel = todo.pop()
                if rel in seen:
                    continue
                seen.add(rel)
                text = self.shipped(patch, rel)
                if text is None:
                    continue   # not Nano's (a stand-in) or a file only an AOSP tree has (the runner skips)
                checked += 1
                for inc in SYSTEM_INCLUDE.findall(text):
                    if stub_has(inc):
                        continue   # the runner's stand-ins are searched first
                    got = self.resolve(patch, rel, inc)
                    if got is None:
                        continue   # not Nano's (a system header in quotes) or only an AOSP tree has it
                    if got not in have:
                        problems.append(f"{name}: {rel} includes {inc} ({got}), which the program does not list")
                    elif got.endswith(".h"):
                        todo.append(got)
        if checked == 0:
            self.skipTest("no shipped source could be read")
        self.assertEqual([], problems)

    def test_the_button_map_programs_have_the_slots_header(self):
        # XM7: NanoButtonMap.h includes NanoSlots.h; every program that builds NanoButtonMap.cpp needs it.
        self.assertIn("NanoSlots.h", units.READERS_HEADERS)
        for headers in (units.BMAP_HEADERS, units.BMAPCORE_HEADERS):
            self.assertIn("NanoSlots.h", headers)
        patch = util.thimsy_patch(text=True)
        text = self.shipped(patch, "NanoButtonMap.h")
        if text is None:
            self.skipTest("NanoButtonMap.h is not shipped here")
        self.assertIn('#include "NanoSlots.h"', text)


class NoCallerOfTheRemovedPadAxesHelpers(util.TestCase):
    """The slot identity is fixed (045e:0b13), so NanoPadAxes.h no longer has devicePid() or a
    rightStickAxes(int): the right stick is ABS_Z/ABS_RZ whatever persist.gammaos.gamepad.device_pid holds.
    The only other place that could still call them is the Linux build, which shares the header through
    nanoplat; this repository has no Linux tree, so the patch (and the repo's own sources) are what can be
    checked."""

    def test_no_added_line_calls_the_old_signatures(self):
        patch = util.thimsy_patch(text=True)
        bad = []
        for line in patch.split("\n"):
            if not line.startswith("+") or line.startswith("+++"):
                continue
            if re.search(r"\bnanopadaxes::devicePid\s*\(|\bdevicePid\s*\(", line):
                bad.append(line[:160])
            m = re.search(r"\brightStickAxes\s*\(([^)]*)\)", line)
            if m and m.group(1).strip():
                # the definition `rightStickAxes()` has no argument; a call with one is the removed form
                bad.append(line[:160])
        self.assertEqual([], bad)

    def test_the_header_has_the_one_zero_argument_function(self):
        patch = util.thimsy_patch(text=True)
        text = arrangement.new_file(patch, f"{NANO}/NanoPadAxes.h")
        self.assertIsNotNone(text)
        self.assertEqual(1, len(re.findall(r"\brightStickAxes\s*\(", text)))
        self.assertIn("inline StickAxes rightStickAxes() { return {ABS_Z, ABS_RZ}; }", text)
        self.assertNotIn("devicePid", text)
        # And its test calls only that form.
        test = arrangement.new_file(patch, f"{NANO}/test/unit/NanoPadAxes_test.cpp")
        self.assertIsNotNone(test)
        for args in re.findall(r"\brightStickAxes\s*\(([^)]*)\)", test):
            self.assertEqual("", args.strip())
