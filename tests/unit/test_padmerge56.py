"""padmerge56 (player slots, PR #145): the planner and PadSlots headers as
the AOSP patch ships them, compiled and run on the host; the shipped
players.txt fed through the actual C++ parser; the provisioning engine
fixture when the AOSP tree's NanoJson is available; no Dolphin patch
(owner 2026-12-20), YabaSanshiro 2 patch 0012 in series as build 8; the
shipped multitap table; players.txt packages against the image lists;
and the provisioning checker."""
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
                    f"{NANO}/NanoHotkeyCombo.h"):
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

    def test_dolphin_no_patch_yaba_0012_in_series(self):
        # Owner 2026-12-20: "We can implement the Yaba Sanshiro patch but
        # not the dolphin patch" (Q5 superseded, Q13 stands).
        dolphin_series = (ROOT / "tools/dolphin/patches/series").read_text()
        self.assertNotIn("\n0004-", "\n" + dolphin_series)
        self.assertFalse((ROOT / "tools/dolphin/patches/"
                          "0004-wii-remotes-follow-their-device.patch").exists())
        self.assertIn("THIMSY_BUILD=3", (ROOT / "tools/dolphin/build.sh").read_text())
        yaba_series = (ROOT / "tools/yabasanshiro2/patches/series").read_text()
        self.assertIn("\n0012-players-follow-their-device.sh", "\n" + yaba_series)
        yaba_patch = (ROOT / "tools/yabasanshiro2/patches/"
                      "0012-players-follow-their-device.sh").read_text()
        self.assertNotIn("DEFERRED", yaba_patch)
        # The pinned source has onGenericMotionEvent, no dispatch override.
        self.assertIn("onGenericMotionEvent", yaba_patch)
        self.assertIn("THIMSY_BUILD=8", (ROOT / "tools/yabasanshiro2/build.sh").read_text())
        added = (ROOT / "mods/added-apps.txt").read_text()
        self.assertIn("thimsy3", added)
        self.assertIn("thimsy7", added)   # build 8 not yet mirrored

    def test_shipped_multitap_table(self):
        table = json.loads((ROOT / "mods/retroarch-multitap/games.json").read_text())
        games = table["games"]
        self.assertGreater(len(games), 3000)
        for row in games:
            self.assertGreaterEqual(row["users"], 3, row)
            self.assertTrue(row["remap"] or row["options"], row)
            self.assertNotIn("/", row["game"])
            self.assertNotIn("/", row["core"])
        coverage = table["coverage"]
        # Saturn/Sega CD: no upstream users data, explicit zero rows.
        self.assertEqual(coverage["saturn"]["rows"], 0)
        self.assertEqual(coverage["segacd"]["rows"], 0)
        self.assertIn("excluded", coverage["pce"])
        snes8 = [r for r in games if r["system"] == "snes" and r["users"] >= 6]
        self.assertTrue(snes8)
        self.assertEqual(set(snes8[0]["remap"]),
                         {"input_libretro_device_p1", "input_libretro_device_p2"})
        install = (ROOT / "mods/60-player-slots.sh").read_text()
        self.assertIn("retroarch-multitap.json", install)

    def test_players_txt_packages_on_image_lists(self):
        # Every players.txt package is an added app, a hotkeys profile
        # package, a repo-referenced system/base package, or a runner row.
        import re
        added = set(re.findall(r"package=([\w.]+)",
                               (ROOT / "mods/added-apps.txt").read_text()))
        hotkeys = set()
        for f in (ROOT / "mods/hotkeys").glob("*.json"):
            hotkeys.update(json.loads(f.read_text()).get("packages", []))
        system = {"android", "com.android.documentsui", "com.android.launcher3",
                  "com.android.packageinstaller", "com.android.permissioncontroller",
                  "com.android.settings", "com.android.systemui",
                  "com.android.tv.settings", "com.gammaos.shadercontrol",
                  "com.google.android.permissioncontroller", "org.es_de.frontend",
                  "org.es_de.frontend.galaxy", "org.lineageos.lineageparts",
                  "org.lineageos.setupwizard", "org.thimsy.androidgames"}
        for line in (ROOT / "mods/gammapad/players.txt").read_text().splitlines():
            if not line.strip() or line.startswith("#"):
                continue
            pkg = line.split()[0]
            self.assertTrue(pkg in added or pkg in hotkeys or pkg in system
                            or pkg.startswith("runner:"), pkg)

    def test_hotkey_json_valid(self):
        for p in (ROOT / "mods/hotkeys").glob("*.json"):
            json.loads(p.read_text())


if __name__ == "__main__":
    unittest.main()
