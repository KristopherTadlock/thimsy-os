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
                    "frameworks/native/services/inputflinger/reader/include/ThimsySlot.h",
                    "frameworks/native/services/inputflinger/tests/ThimsySlot_test.cpp",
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

    def test_eventhub_slot_helper_host_tests(self):
        # T-E1..T-E4: phys parsing, uniqueId/descriptor raw form, controller
        # numbering with the enable property, stale-slot release.
        rel_h = "frameworks/native/services/inputflinger/reader/include/ThimsySlot.h"
        rel_t = "frameworks/native/services/inputflinger/tests/ThimsySlot_test.cpp"
        self.assertIsNotNone(self.files[rel_h])
        self.assertIsNotNone(self.files[rel_t])
        self.write("inputflinger/reader/include/ThimsySlot.h", self.files[rel_h])
        self.write("inputflinger/tests/ThimsySlot_test.cpp", self.files[rel_t])
        out = self.compile_run(
            "thimsy_slot_test", [self.work / "inputflinger/tests/ThimsySlot_test.cpp"],
            [ROOT / "tests/fixtures/nano_gtest"])
        self.assertIn("0 failed", out)
        # T-E2: the descriptor EventHub hashes is exactly this raw form.
        for n in range(1, 17):
            raw = f":045e:0b13:uniqueId:thimsy-player-{n}"
            self.assertEqual(hashlib.sha1(raw.encode()).hexdigest(), descriptor(n))
        self.assertIn("thimsySlotFromPhys", self.patch)
        self.assertIn("closeStaleThimsySlotLocked", self.patch)
        self.assertIn("mSlotNumbers", self.patch)
        self.assertIn("persist.gammaos.gamepad.enable", self.patch)

    def test_device_keys_built_in_pad_profiles(self):
        data = json.loads((ROOT / "mods/device-keys.json").read_text())
        profiles = data["devices"]
        self.assertGreaterEqual(len(profiles), 20)
        for profile in profiles:
            self.assertIn("built_in_pad", profile, profile.get("id"))
            self.assertTrue(profile["built_in_pad"].get("name"), profile.get("id"))
        # The shipped file through gammapad's own profile selection (§5.10):
        # the Cube picks retrogame_joypad; a simplepad picks the internal
        # Xbox pad on the non-Bluetooth bus, so a Bluetooth Xbox pad of the
        # same name/vid/pid stays external.
        self.write("gammapad/PadSlots.h", self.files[f"{GAMMAPAD}/PadSlots.h"])
        harness = self.write("profile_harness.cpp", r"""
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include "gammapad/PadSlots.h"
int main(int, char** argv) {
    std::ifstream f(argv[1]);
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string json = ss.str();
    using namespace android::padslots;
    auto cube = selectBuiltInProfile(json, {{"ro.product.vendor.model", "RGCUBE"}});
    std::printf("CUBE %s %s %d %d\n", cube.profileId.c_str(), cube.name.c_str(),
                cube.vid, cube.pid);
    auto simple = selectBuiltInProfile(json, {{"ro.gammaos.device", "trimuibrick"}});
    std::printf("SIMPLE %s %s %s\n", simple.profileId.c_str(), simple.name.c_str(),
                simple.bus.c_str());
    bool btExternal = !matchesBuiltInProfile(simple, "Xbox Wireless Controller",
                                             0x045e, 0x02fd, "aa:bb", "bluetooth");
    bool internal = matchesBuiltInProfile(simple, "Xbox Wireless Controller",
                                          0x045e, 0x02fd, "usb-1/input0", "other");
    std::printf("BT_EXTERNAL %d INTERNAL %d\n", btExternal ? 1 : 0, internal ? 1 : 0);
    return 0;
}
""")
        exe = self.work / "profile_harness"
        built = subprocess.run(
            ["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(self.work),
             str(harness), "-o", str(exe)], capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        ran = subprocess.run([str(exe), str(ROOT / "mods/device-keys.json")],
                             capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        self.assertIn("CUBE anbernic-rgcube retrogame_joypad 18507 4353", ran.stdout)
        self.assertIn("SIMPLE allwinner-a133p Xbox Wireless Controller other", ran.stdout)
        self.assertIn("BT_EXTERNAL 1 INTERNAL 1", ran.stdout)

    def test_selinux_and_gammapad_wiring(self):
        # §7.8.1 exact contexts and rules.
        for name in ("assign", "identify", "vibrate", "session"):
            self.assertIn(f"sys.gammaos.gamepad.{name}", self.patch)
            self.assertIn("gammaos_gamepad_cmd_prop", self.patch)
        for name in ("slots_gen", "pressed", "vibrated"):
            self.assertIn(f"sys.gammaos.gamepad.{name}", self.patch)
        self.assertIn("type gammaos_gamepad_cmd_prop, property_type;", self.patch)
        self.assertIn("type gammaos_gamepad_state_prop, property_type;", self.patch)
        self.assertIn("set_prop(bootanim, gammaos_gamepad_cmd_prop)", self.patch)
        self.assertIn("get_prop(bootanim, gammaos_gamepad_state_prop)", self.patch)
        self.assertIn("get_prop(gammapad, gammaos_gamepad_cmd_prop)", self.patch)
        self.assertIn("set_prop(gammapad, gammaos_gamepad_state_prop)", self.patch)
        self.assertIn("get_prop(system_server, gammaos_gamepad_state_prop)", self.patch)
        # §7 wiring anchors: slot devices, players.txt, slots file, commands,
        # property-wait thread, companion grabs, built-in assign refusal.
        for needle in ("/system/etc/gammapad/players.txt",
                       "/data/misc/gammapad/slots",
                       "gammapad-virtual:p",
                       "Thimsy Player",
                       "__system_property_wait",
                       "EVIOCGRAB",
                       "the built-in controls cannot move from player 1",
                       "All 16 players are taken",
                       "sys.gammaos.gamepad.vibrated",
                       "sys.gammaos.gamepad.pressed",
                       "sys.gammaos.gamepad.slots_gen",
                       "no built-in pad for profile",
                       "NanoPadMerge.h"):
            self.assertIn(needle, self.patch, needle)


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


if __name__ == "__main__":
    unittest.main()
