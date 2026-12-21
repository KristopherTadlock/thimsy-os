"""padmerge56 (player slots, PR #145): the planner and PadSlots headers as
the AOSP patch ships them, compiled and run on the host; the shipped
players.txt fed through the actual C++ parser; the provisioning engine
fixture when the AOSP tree's NanoJson is available; Dolphin/Yaba deferred
out of their series; and the provisioning checker."""
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import tempfile
import unittest

from tests import util
from tests.unit.test_screen_arrangement import new_file

ROOT = pathlib.Path(__file__).resolve().parents[2]
PATCH = ROOT / "patches/thimsy/0001-thimsy.patch"
NANO = "frameworks/base/cmds/gammaos-nano"
GAMMAPAD = "frameworks/native/services/gammapad"


def descriptor(n):
    return hashlib.sha1(f":045e:0b13:uniqueId:thimsy-player-{n}".encode()).hexdigest()


class Padmerge56(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = PATCH.read_text(errors="replace")
        cls.work = pathlib.Path(tempfile.mkdtemp(prefix="padmerge56-"))
        cls.files = {}
        for rel in (f"{NANO}/NanoPadMerge.h", f"{NANO}/test/unit/NanoPadMerge_test.cpp",
                    f"{NANO}/test/fixtures/players/cases.json",
                    f"{NANO}/test/unit/nano_test_util.h",
                    f"{GAMMAPAD}/PadSlots.h", f"{GAMMAPAD}/test/PadSlots_test.cpp",
                    f"{NANO}/NanoHotkeys.h", f"{NANO}/NanoHotkeys.cpp",
                    f"{NANO}/NanoHotkeyCombo.h",
                    f"{NANO}/NanoExtPads.h", f"{NANO}/NanoExternalPads.h",
                    f"{NANO}/NanoExternalPads.cpp",
                    f"{NANO}/test/unit/NanoExtPads_test.cpp"):
            cls.files[rel] = new_file(cls.patch, rel)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.work, ignore_errors=True)

    def write(self, rel, text):
        path = self.work / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        return path

    def compile_run(self, name, sources, includes, env=None):
        exe = self.work / name
        cmd = ["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-pthread"]
        for inc in includes:
            cmd += ["-I", str(inc)]
        cmd += [str(s) for s in sources] + ["-o", str(exe)]
        built = subprocess.run(cmd, capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        ran = subprocess.run([str(exe)], capture_output=True, text=True,
                             env=dict(os.environ, **(env or {})))
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        return ran.stdout + ran.stderr

    def test_descriptors(self):
        for n in range(1, 17):
            self.assertIn(descriptor(n), self.patch)

    def test_planner_and_slots_host_tests(self):
        for rel, text in self.files.items():
            self.assertIsNotNone(text, rel)
        nano = self.work / "nano"
        self.write("nano/NanoPadMerge.h", self.files[f"{NANO}/NanoPadMerge.h"])
        self.write("nano/NanoPadMerge_test.cpp",
                   self.files[f"{NANO}/test/unit/NanoPadMerge_test.cpp"])
        self.write("nano/nano_test_util.h", self.files[f"{NANO}/test/unit/nano_test_util.h"])
        self.write("nano/test/fixtures/players/cases.json",
                   self.files[f"{NANO}/test/fixtures/players/cases.json"])
        gtest = ROOT / "tests/fixtures/nano_gtest"
        out = self.compile_run("planner_test", [nano / "NanoPadMerge_test.cpp"],
                               [nano, gtest],
                               {"NANO_TEST_FIXTURES": str(nano / "test/fixtures")})
        self.assertIn("0 failed", out)
        gammapad = self.work / "gammapad"
        self.write("gammapad/PadSlots.h", self.files[f"{GAMMAPAD}/PadSlots.h"])
        self.write("gammapad/test/PadSlots_test.cpp",
                   self.files[f"{GAMMAPAD}/test/PadSlots_test.cpp"])
        out = self.compile_run("slots_test", [gammapad / "test/PadSlots_test.cpp"],
                               [gtest])
        self.assertIn("0 failed", out)

    def test_no_duplicate_main_in_gtest_glob(self):
        for rel in (f"{NANO}/test/unit/NanoPadMerge_test.cpp",
                    f"{GAMMAPAD}/test/PadSlots_test.cpp"):
            text = self.files[rel]
            self.assertIn("#include <gtest/gtest.h>", text, rel)
            self.assertNotIn("int main(", text, rel)
        self.assertIn('#include "../PadSlots.h"',
                      self.files[f"{GAMMAPAD}/test/PadSlots_test.cpp"])

    def test_shipped_players_txt_through_parser(self):
        self.write("gammapad/PadSlots.h", self.files[f"{GAMMAPAD}/PadSlots.h"])
        harness = self.write("players_harness.cpp", r'''
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include "gammapad/PadSlots.h"
int main(int, char** argv) {
    std::ifstream f(argv[1]);
    std::string line;
    int rows = 0, bad = 0;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string trimmed = line.substr(line.find_first_not_of(" \t") == std::string::npos
                                              ? line.size()
                                              : line.find_first_not_of(" \t"));
        if (trimmed.empty() || trimmed[0] == '#') continue;
        ++rows;
        std::string pkg;
        android::padslots::PlayerLimit row;
        if (!android::padslots::parsePlayersLine(line, pkg, row)) {
            std::printf("BAD %s\n", line.c_str());
            ++bad;
        } else {
            std::printf("ROW %s %d %d %d\n", pkg.c_str(), row.limit,
                        row.standby, row.menu ? 1 : 0);
        }
    }
    std::printf("ROWS %d BAD %d\n", rows, bad);
    return bad ? 1 : 0;
}
''')
        exe = self.work / "players_harness"
        built = subprocess.run(
            ["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(self.work),
             str(harness), "-o", str(exe)], capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        ran = subprocess.run([str(exe), str(ROOT / "mods/gammapad/players.txt")],
                             capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        self.assertIn("ROWS 37 BAD 0", ran.stdout)
        self.assertIn("ROW com.joeysretro.joey64 4 4 0", ran.stdout)
        self.assertIn("ROW runner:libretro 8 0 0", ran.stdout)

    def test_provisioning_checker(self):
        ran = subprocess.run(["python3", "scripts/check_player_provisioning.py"],
                             cwd=ROOT, capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        self.assertIn("OK", ran.stdout)

    def test_provisioning_engine_fixture(self):
        # NanoJson is a pre-existing AOSP file the patch only touches; without
        # a synced tree the engine fixture cannot link here (the planner and
        # PadSlots headers above still run). With one, run the shipped rules.
        nano_json_h = pathlib.Path(util.AOSP) / NANO / "NanoJson.h"
        nano_json_cpp = pathlib.Path(util.AOSP) / NANO / "NanoJson.cpp"
        if not (nano_json_h.is_file() and nano_json_cpp.is_file()):
            self.skipTest("no AOSP tree NanoJson to link NanoHotkeys against")
        prov = self.work / "prov"
        prov.mkdir(exist_ok=True)
        for name in ("NanoHotkeys.h", "NanoHotkeys.cpp", "NanoHotkeyCombo.h"):
            (prov / name).write_text(self.files[f"{NANO}/{name}"])
        shutil.copy(nano_json_h, prov / "NanoJson.h")
        shutil.copy(nano_json_cpp, prov / "NanoJson.cpp")
        out = self.compile_run(
            "player_provision_test",
            [ROOT / "tests/fixtures/nano_hotkeys/player_provision_test.cpp",
             prov / "NanoHotkeys.cpp", prov / "NanoJson.cpp"],
            [ROOT / "tests/fixtures/nano_hotkeys/stubs",
             ROOT / "tests/fixtures/nano_gtest", prov],
            {"THIMSY_HOTKEYS": str(ROOT / "mods/hotkeys"),
             "THIMSY_WORK": str(self.work)})
        self.assertIn("0 failed", out)

    def test_dolphin_yaba_deferred_not_in_series(self):
        dolphin_series = (ROOT / "tools/dolphin/patches/series").read_text()
        self.assertNotIn("\n0004-", "\n" + dolphin_series)
        self.assertIn("DEFERRED", (ROOT / "tools/dolphin/patches/"
                                   "0004-wii-remotes-follow-their-device.patch").read_text())
        self.assertIn("THIMSY_BUILD=3", (ROOT / "tools/dolphin/build.sh").read_text())
        yaba_series = (ROOT / "tools/yabasanshiro2/patches/series").read_text()
        self.assertNotIn("\n0012-", "\n" + yaba_series)
        self.assertIn("DEFERRED", (ROOT / "tools/yabasanshiro2/patches/"
                                   "0012-players-follow-their-device.sh").read_text())
        self.assertIn("THIMSY_BUILD=7", (ROOT / "tools/yabasanshiro2/build.sh").read_text())
        added = (ROOT / "mods/added-apps.txt").read_text()
        self.assertIn("thimsy3", added)
        self.assertIn("thimsy7", added)

    def test_hotkey_json_valid(self):
        for p in (ROOT / "mods/hotkeys").glob("*.json"):
            json.loads(p.read_text())

    def test_external_controllers_host_tests(self):
        # Phase 5 (player_slots_plan.md section 10): the shared screen rule
        # and its gtest file as the patch ships them, plus Android's
        # ExternalPads compiled against a properties stub.
        ext = self.work / "extpads"
        for name in ("NanoExtPads.h", "NanoExternalPads.h", "NanoExternalPads.cpp"):
            self.assertIsNotNone(self.files[f"{NANO}/{name}"], name)
            self.write(f"extpads/{name}", self.files[f"{NANO}/{name}"])
        self.write("extpads/NanoExtPads_test.cpp",
                   self.files[f"{NANO}/test/unit/NanoExtPads_test.cpp"])
        self.write("extpads/stub/cutils/properties.h",
                   "#pragma once\n#define PROPERTY_VALUE_MAX 92\n"
                   "static inline int property_get(const char*, char*, const char*)"
                   " { return 0; }\n"
                   "static inline int property_set(const char*, const char*)"
                   " { return 0; }\n")
        gtest = ROOT / "tests/fixtures/nano_gtest"
        out = self.compile_run(
            "extpads_test",
            [ext / "NanoExtPads_test.cpp", ext / "NanoExternalPads.cpp"],
            [ext, ext / "stub", gtest])
        self.assertIn("0 failed", out)

    def test_external_controllers_wiring_in_patch(self):
        # The NanoMenu integration is inside the AOSP patch and cannot link
        # here; pin the wiring the design names (section 10.4-10.6).
        for needle in ("EXT_PADS = 34", "EXT_PAD_PICK = 35",
                       "QA_EXT_PADS_MENU", "QA_EXT_PAD,", "QA_EXT_PAD_SET",
                       "quickActionItem(\"External Controllers\", QA_EXT_PADS_MENU",
                       "case EXT_PADS:", "case EXT_PAD_PICK:",
                       "ps3TopScreenKind() == EXT_PADS",
                       "extPadStepNav(-1)", "extPadStepNav(1)",
                       "case EXT_PADS: case EXT_PAD_PICK:",
                       "extpads::frameTicks(true",
                       "waitMs = std::min<int64_t>(waitMs, 100)",
                       "touchButtonZone(BTN_WEST",
                       "extPadLightAlpha(it)", "extPadLightAlpha(items[i])",
                       "padLights.push_back(extPadLightAlpha(it))",
                       '"NanoExternalPads.cpp"',
                       "sys.gammaos.gamepad.pressed",
                       "sys.gammaos.gamepad.vibrated",
                       "identify(true)", "identify(false)"):
            self.assertIn(needle, self.patch, needle)
        # No assign path for the built-in row (req 13).
        self.assertIn("if (p.id == id && p.builtIn) return;", self.patch)
        # ABXY Swap description is player-1-only now (section 10.3).
        self.assertIn("ABXY Swap swaps A with B and X with Y for player 1 only",
                      self.patch)
        # (the old wording remains only as an orphan catalogue key)
        self.assertNotIn('+    "With Controller Enable on, games get every '
                         'controller\'s face buttons by position: the bottom '
                         'button is A, as on an Xbox controller. ABXY Swap swaps '
                         'A with B and X with Y on every controller.',
                         self.patch)

    def test_external_controllers_i18n_catalogues(self):
        # T-N28: every section 10.3 string has an entry in every locale
        # catalogue the patch carries (identity until translated).
        import re
        header = self.files[f"{NANO}/NanoExtPads.h"]
        block = header.split("kStrings[] = {", 1)[1].split("};", 1)[0]
        strings = re.findall(r'"((?:[^"\\]|\\.)*)"', block)
        strings = [json.loads(f'"{s}"') for s in strings]
        self.assertGreater(len(strings), 20)
        locales = sorted(set(re.findall(
            r"diff --git a/(frameworks/base/cmds/gammaos-nano/ps3xmb/i18n/"
            r"[\w-]+\.json) ", self.patch)))
        self.assertGreater(len(locales), 10)
        for rel in locales:
            section = self.patch.split(f"diff --git a/{rel} ", 1)[1]
            section = section.split("\ndiff --git ", 1)[0]
            keys = set()
            for line in section.splitlines():
                if line[:1] in "+ ":
                    m = re.match(r' "((?:[^"\\]|\\.)*)": "', line[1:])
                    if m:
                        keys.add(json.loads(f'"{m.group(1)}"'))
            for s in strings:
                self.assertIn(s, keys, f"{rel}: {s!r}")


if __name__ == "__main__":
    unittest.main()
