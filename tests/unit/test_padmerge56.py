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
import sys
import tempfile
import unittest

from tests import util
from tests.unit.test_screen_arrangement import new_file

ROOT = pathlib.Path(__file__).resolve().parents[2]
PATCH = ROOT / "patches/thimsy/0001-thimsy.patch"
NANO = "frameworks/base/cmds/gammaos-nano"
GAMMAPAD = "frameworks/native/services/gammapad"


def live_patch(patch):
    """The patch's postimage text: added and context lines, first char
    stripped. Wiring asserts run against this, never the raw patch: a
    needle on a REMOVED line (the code deleted, the assert still green)
    must fail. Mutation-checked in round 2."""
    out = []
    for line in patch.splitlines():
        if line.startswith("-") and not line.startswith("---"):
            continue
        out.append(line[1:] if line[:1] in "+ " else line)
    return "\n".join(out)


def descriptor(n):
    return hashlib.sha1(f":045e:0b13:uniqueId:thimsy-player-{n}".encode()).hexdigest()


class Padmerge56(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = PATCH.read_text(errors="replace")
        cls.live = live_patch(cls.patch)
        cls.work = pathlib.Path(tempfile.mkdtemp(prefix="padmerge56-"))
        cls.files = {}
        for rel in (f"{NANO}/NanoPadMerge.h", f"{NANO}/test/unit/NanoPadMerge_test.cpp",
                    f"{NANO}/test/fixtures/players/cases.json",
                    f"{NANO}/test/unit/nano_test_util.h",
                    f"{GAMMAPAD}/PadSlots.h", f"{GAMMAPAD}/test/PadSlots_test.cpp",
                    "frameworks/native/services/inputflinger/reader/include/ThimsySlot.h",
                    "frameworks/native/services/inputflinger/tests/ThimsySlot_test.cpp",
                    f"{NANO}/NanoHotkeys.h", f"{NANO}/NanoHotkeys.cpp",
                    f"{NANO}/NanoHotkeyCombo.h",
                    f"{NANO}/NanoSlots.h",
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
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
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
            self.assertIn(descriptor(n), self.live)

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
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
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
        for needle in ("thimsySlotFromPhys", "closeStaleThimsySlotLocked",
                       "mSlotNumbers", "persist.gammaos.gamepad.enable"):
            self.assertIn(needle, self.live, needle)

    def test_device_keys_built_in_pad_profiles(self):
        data = json.loads((ROOT / "mods/device-keys.json").read_text())
        profiles = data["devices"]
        self.assertGreaterEqual(len(profiles), 20)
        for profile in profiles:
            self.assertIn("built_in_pad", profile, profile.get("id"))
            self.assertTrue(profile["built_in_pad"].get("name"), profile.get("id"))
            # Review thread 21: a built-in pad on USB shares its identity
            # with external pads, so phys_contains must be recorded -- a
            # string, or null with the unverified tracking note in
            # "verified" (ayaneo-pocketmicro, gamemt-e6max today). A USB
            # profile with no phys_contains key at all would silently
            # claim every external pad of that identity as player 1.
            pad = profile["built_in_pad"]
            if pad.get("bus") == "usb":
                self.assertIn("phys_contains", pad, profile.get("id"))
                if pad["phys_contains"] is None:
                    self.assertIn("phys_contains unverified", profile["verified"],
                                  profile.get("id"))
                else:
                    self.assertTrue(pad["phys_contains"], profile.get("id"))
        # The shipped file through gammapad's own profile selection (§5.10):
        # the Cube picks retrogame_joypad; a simplepad picks the internal
        # Xbox pad on the non-Bluetooth bus, so a Bluetooth Xbox pad of the
        # same name/vid/pid stays external.
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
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
            self.assertIn(f"sys.gammaos.gamepad.{name}", self.live)
            self.assertIn("gammaos_gamepad_cmd_prop", self.live)
        for name in ("slots_gen", "pressed", "vibrated"):
            self.assertIn(f"sys.gammaos.gamepad.{name}", self.live)
        self.assertIn("type gammaos_gamepad_cmd_prop, property_type;", self.live)
        self.assertIn("type gammaos_gamepad_state_prop, property_type;", self.live)
        self.assertIn("set_prop(bootanim, gammaos_gamepad_cmd_prop)", self.live)
        self.assertIn("get_prop(bootanim, gammaos_gamepad_state_prop)", self.live)
        self.assertIn("get_prop(gammapad, gammaos_gamepad_cmd_prop)", self.live)
        self.assertIn("set_prop(gammapad, gammaos_gamepad_state_prop)", self.live)
        self.assertIn("get_prop(system_server, gammaos_gamepad_state_prop)", self.live)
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
            self.assertIn(needle, self.live, needle)
        # Exact property_contexts entries (a prefix-only entry would let
        # appdomain set the commands) and the neverallows.
        for prop, typ in (("assign", "cmd"), ("identify", "cmd"),
                          ("vibrate", "cmd"), ("session", "cmd"),
                          ("slots_gen", "state"), ("pressed", "state"),
                          ("vibrated", "state")):
            self.assertRegex(
                self.live,
                r"(?m)^sys\.gammaos\.gamepad\.%s\s+u:object_r:"
                r"gammaos_gamepad_%s_prop:s0\s+exact$" % (prop, typ), prop)
        self.assertIn("neverallow { domain -init -vendor_init -bootanim } "
                      "gammaos_gamepad_cmd_prop:property_service set;", self.live)
        self.assertIn("neverallow { domain -init -vendor_init -gammapad } "
                      "gammaos_gamepad_state_prop:property_service set;", self.live)

    def test_provisioning_checker(self):
        ran = subprocess.run([sys.executable, "scripts/check_player_provisioning.py"],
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
        self.assertEqual([p.name for p in
                          (ROOT / "tools/dolphin/patches").glob("0004*")], [])
        self.assertRegex((ROOT / "tools/dolphin/build.sh").read_text(),
                         r"(?m)^THIMSY_BUILD=3$")
        yaba_series = (ROOT / "tools/yabasanshiro2/patches/series").read_text()
        self.assertIn("\n0012-players-follow-their-device.sh", "\n" + yaba_series)
        yaba_patch = (ROOT / "tools/yabasanshiro2/patches/"
                      "0012-players-follow-their-device.sh").read_text()
        self.assertNotIn("DEFERRED", yaba_patch)
        # The pinned source has onGenericMotionEvent, no dispatch override.
        self.assertIn("onGenericMotionEvent", yaba_patch)
        # Round-1 review: mask equality (SOURCE_KEYBOARD shares the class
        # bit with SOURCE_GAMEPAD), held releases always pass, and the
        # synthetic release keeps the held key's own source.
        self.assertIn("SOURCE_GAMEPAD ==", yaba_patch)
        self.assertIn("SOURCE_JOYSTICK ==", yaba_patch)
        self.assertNotIn("SOURCE_GAMEPAD !=", yaba_patch)
        self.assertIn("thimsyHeld", yaba_patch)
        self.assertIn("FLAG_FROM_SYSTEM, source", yaba_patch)
        # No stored device connected (Controller Enable Off, a rewritten
        # slot descriptor): input passes and player 1 attaches to a
        # fallback pad, preference untouched (thread 5).
        self.assertIn("!thimsyAnyStoredPresent", yaba_patch)
        self.assertIn("thimsyFallbackP1(selInputdevice)", yaba_patch)
        # The provisioning gate and the default-section/full-map rules
        # are in the shipped NanoHotkeys (threads 7, 19, 25).
        for needle in ("static bool playerRule(const njson::Value& rule)",
                       "if (!state.controllerEnable && playerRule(rule)) return;",
                       'property_get("persist.gammaos.gamepad.enable", enable, "");',
                       "bool defaultSection = true;",
                       '"`Android/0/Device Sensors:Motor 0`"',
                       'players->arr[i].find("buttons")'):
            self.assertIn(needle, self.live, needle)
        self.assertRegex((ROOT / "tools/yabasanshiro2/build.sh").read_text(),
                         r"(?m)^THIMSY_BUILD=8$")
        added = (ROOT / "mods/added-apps.txt").read_text()
        # Exact pins: Dolphin thimsy3 (config-only); Yaba build 8 is in
        # series (THIMSY_BUILD=8, owner 2026-12-20 "Pin Yabba build eight")
        # but not yet built/signed/mirrored, so added-apps pins the
        # complete thimsy7 (real sha256, no TO-FILL placeholder) until
        # build 8 is mirrored.
        self.assertRegex(added, r"dolphin-[^\s]*-thimsy3\.apk")
        self.assertIn("YabaSanshiro2-1.20.55-thimsy7.apk", added)
        self.assertNotIn("YabaSanshiro2-1.20.55-thimsy8.apk", added)
        yaba = [l for l in added.splitlines() if "YabaSanshiro2" in l and l.startswith("apk")][0]
        self.assertNotIn("TO-FILL-AFTER-BUILD", yaba)
        self.assertRegex(yaba, r"sha256=[0-9a-f]{64}\b")

    def test_shipped_multitap_table(self):
        table = json.loads((ROOT / "mods/retroarch-multitap/games.json").read_text())
        games = table["games"]
        self.assertGreater(len(games), 1000)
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
        # Owner 2026-12-21: multitap off by default per game, enabled
        # only where the game supports simultaneous 3+. The per-system
        # audit deny list (alternating/2P-max/link-only/uncertain) gets
        # no row; overrides write the adapter that game supports.
        deny = table["deny_alternating"]
        self.assertTrue({"Pinball Dreams", "Family Feud", "Claymates",
                         "PGA Tour 96"} <= set(deny["snes"]))
        for row in games:
            self.assertNotIn(row["game"].split(" (")[0].strip(),
                             deny.get(row["system"], []), row)
        self.assertRegex(table["libretro_database_commit"], r"^[0-9a-f]{40}$")
        adapters = json.loads(
            (ROOT / "tools/retroarch-multitap/adapters.json").read_text())
        self.assertEqual(adapters["deny_alternating"], deny)
        self.assertEqual(adapters["overrides"], table["overrides"])
        # Spot-check overrides: EA 4-Way Play, PSX port-2 multitap.
        ea = [r for r in games if r["system"] == "genesis"
              and r["game"].startswith("NHL 95")]
        self.assertTrue(ea)
        self.assertEqual(set(ea[0]["remap"].values()), {"1281"})
        tm = [r for r in games if r["system"] == "psx"
              and r["game"].startswith("Twisted Metal 3")]
        self.assertTrue(tm)
        self.assertEqual(tm[0]["options"],
                         {"beetle_psx_hw_enable_multitap_port2": "enabled"})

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

    def test_external_controllers_host_tests(self):
        # Phase 5 (player_slots_plan.md section 10): the shared screen rule
        # and its gtest file as the patch ships them, plus Android's
        # ExternalPads compiled against a properties stub.
        ext = self.work / "extpads"
        for name in ("NanoSlots.h", "NanoExtPads.h", "NanoExternalPads.h",
                     "NanoExternalPads.cpp"):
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
            self.assertIn(needle, self.live, needle)
        # No assign path for the built-in row (req 13).
        self.assertIn("if (p.id == id && p.builtIn) return;", self.live)
        # ABXY Swap description is player-1-only now (section 10.3).
        self.assertIn("ABXY Swap swaps A with B and X with Y for player 1 only",
                      self.live)
        # The old every-controller wording is gone everywhere, catalogue
        # keys included (round 2 removed the orphan i18n entries).
        self.assertNotIn("ABXY Swap swaps A with B and X with Y on every "
                         "controller", self.live)

    def test_inner_patch_hunk_counts(self):
        # Round-1 review: a corrupt inner hunk (NanoExtPads_test.cpp was
        # "@@ -0,1 +0,199 @@") makes git apply refuse the whole monolith.
        # Round 2, strict: every section once, ---/+++ naming the section's
        # file (or /dev/null), no zero index, each hunk body EXACTLY its
        # counts (an extra body line after the counts must fail, not be
        # skipped), new files -0,0 +1,N and deletions +0,0, and hunk
        # starts advancing through the file.
        import re
        lines = self.patch.splitlines()
        bad = []
        seen = set()
        i = 0
        while i < len(lines):
            if not lines[i].startswith("diff --git "):
                i += 1
                continue
            m = re.match(r"diff --git a/(\S+) b/(\S+)$", lines[i])
            if not m or m.group(1) != m.group(2):
                bad.append(("diff header", lines[i]))
                i += 1
                continue
            name = m.group(1)
            if name in seen:
                bad.append(("duplicate section", name))
            seen.add(name)
            i += 1
            old_name = new_name = None
            binary = False
            old_pos = new_pos = None
            while i < len(lines) and not lines[i].startswith("diff --git "):
                line = lines[i]
                if line == "GIT binary patch":
                    binary = True
                elif line.startswith("index ") and set(line[6:].replace(".", "")) <= {"0", " "}:
                    bad.append(("zero index", name, line))
                elif line.startswith("--- "):
                    old_name = line[4:]
                elif line.startswith("+++ "):
                    new_name = line[4:]
                elif line.startswith("@@ -"):
                    hm = re.match(r"@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@",
                                  line)
                    if not hm:
                        bad.append(("hunk header", name, line))
                        i += 1
                        continue
                    o_start, o_count = int(hm.group(1)), int(hm.group(2) or 1)
                    n_start, n_count = int(hm.group(3)), int(hm.group(4) or 1)
                    if old_name == "/dev/null" and (o_start, o_count, n_start) != (0, 0, 1):
                        bad.append(("new-file hunk", name, line))
                    if new_name == "/dev/null" and (n_count, o_start) != (0, 1):
                        bad.append(("deleted-file hunk", name, line))
                    if old_pos is not None and o_count and o_start < old_pos:
                        # git apply searches forward from the last hunk:
                        # an old range behind it never applies (the
                        # GamepadManager companion hunk, round 2).
                        bad.append(("hunk old range overlaps previous", name, line))
                    old_pos, new_pos = o_start + o_count, n_start + n_count
                    i += 1
                    old = new = 0
                    while old < o_count or new < n_count:
                        if i >= len(lines):
                            break
                        body = lines[i]
                        if body.startswith("\\"):
                            pass
                        elif body.startswith("+"):
                            new += 1
                        elif body.startswith("-"):
                            old += 1
                        elif body.startswith(" ") or body == "":
                            old += 1
                            new += 1
                        else:
                            break
                        i += 1
                    if (old, new) != (o_count, n_count):
                        bad.append(("hunk counts", name, line, old, new))
                    # The next line must start something new: an extra
                    # body line here is corruption git apply refuses.
                    if i < len(lines) and lines[i][:1] in "+-" and \
                            not lines[i].startswith(("--- ", "+++ ")):
                        bad.append(("extra hunk body line", name, lines[i][:60]))
                    continue
                i += 1
            for label, got in (("---", old_name), ("+++", new_name)):
                if got is None and (binary or old_name is None and new_name is None):
                    continue  # binary patch, or an empty new/deleted file
                if got not in ("/dev/null", ("a/" if label == "---" else "b/") + name):
                    bad.append((label + " name", name, got))
        self.assertEqual(bad, [])
        self.assertGreater(len(seen), 1000)

    def test_inner_patch_anchors_and_crlf(self):
        # Review threads 9/11/13, the parts checkable without an AOSP
        # tree: BASE signatures/anchors, CRLF sections, and no new
        # zero-context hunks beyond the known hand-written ones.
        raw = PATCH.read_bytes()
        text = raw.decode(errors="replace")
        # Thread 9: BASE's dispatchUnhandledKey signature, in a hunk
        # ordered before the registerDisplayFoldListener hunk (old 5720),
        # so git apply's forward search can reach it.
        self.assertIn("public KeyEvent dispatchUnhandledKey(IBinder focusedToken, "
                      "KeyEvent event, int policyFlags) {", text)
        self.assertNotIn("dispatchUnhandledKey(WindowState", text)
        self.assertLess(text.index("@@ -5540,1 +6585,15 @@"),
                        text.index("@@ -5720,6 +6779,91 @@"))
        # Thread 13: the slot methods append at the BASE file's end
        # (1718 lines), with no spurious fourth applyTriggerMode call.
        self.assertIn("@@ -1718,0 +2202,1049 @@", text)
        self.assertNotIn("@@ -1922,2", text)
        # Thread 11: the CRLF files in BASE keep their CR bytes on every
        # hunk body line (context, removed and added alike).
        sec = None
        in_hunk = False
        crlf = ("GamepadTestFragment.java", "KeyLayoutParser.cpp",
                "KeyLayoutParser.h")
        checked = 0
        for line in raw.split(b"\n"):
            if line.startswith(b"diff --git "):
                sec = line.split(b" b/")[-1].decode(errors="replace")
                in_hunk = False
                continue
            if line.startswith(b"@@ -"):
                in_hunk = bool(sec and sec.endswith(crlf))
                continue
            if in_hunk and line[:1] in b" +-" and \
                    not line.startswith((b"--- ", b"+++ ")):
                self.assertTrue(line.endswith(b"\r"), (sec, line[:60]))
                checked += 1
        self.assertGreater(checked, 200)
        # Zero-context hunks: only the known one-line replacements whose
        # neighbouring BASE lines are not in the patch (their preimage
        # line is the anchor). A new one must be justified here, not
        # slipped in; adjacent pairs were merged into two-line preimages.
        import re
        zero = []
        lines = text.splitlines()
        sec = None
        i = 0
        while i < len(lines):
            line = lines[i]
            if line.startswith("diff --git "):
                sec = line.split(" b/")[-1]
            m = re.match(r"@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@", line)
            if m:
                o_count = int(m.group(2) or 1)
                n_count = int(m.group(4) or 1)
                old = new_ = ctx = 0
                j = i + 1
                while (old < o_count or new_ < n_count) and j < len(lines):
                    body = lines[j]
                    if body.startswith("\\"):
                        pass
                    elif body.startswith("+"):
                        new_ += 1
                    elif body.startswith("-"):
                        old += 1
                    elif body.startswith(" ") or body == "":
                        old += 1
                        new_ += 1
                        ctx += 1
                    else:
                        break
                    j += 1
                if ctx == 0 and o_count and n_count:
                    zero.append((sec, line.split(" @@")[0] + " @@"))
                i = j
                continue
            i += 1
        self.assertEqual(sorted(zero), sorted([
            ("frameworks/base/cmds/gammaos-nano/NanoControlCenter.cpp",
             "@@ -1349,1 +1431,7 @@"),
            ("frameworks/base/cmds/gammaos-nano/NanoMenuPS3Menu.cpp",
             "@@ -10090,2 +11631,2 @@"),
            ("frameworks/base/cmds/gammaos-nano/NanoMenuSettingsTree.cpp",
             "@@ -537,1 +536,1 @@"),
            ("frameworks/base/cmds/gammaos-nano/NanoMenuSettingsTree.cpp",
             "@@ -539,1 +538,1 @@"),
            ("packages/apps/LineageParts/src/org/lineageos/lineageparts/input/"
             "GamepadSettings.java", "@@ -118,1 +118,1 @@"),
            ("packages/apps/Settings/src/com/android/settings/handheld/"
             "GammaOSToolboxFragment.java", "@@ -210,2 +206,2 @@"),
            ("packages/apps/Settings/src/com/android/settings/handheld/"
             "GammaOSToolboxFragment.java", "@@ -223,1 +219,1 @@"),
            ("packages/apps/TvSettings/Settings/src/com/android/tv/settings/"
             "gammaos/GamepadSettingsFragment.java", "@@ -118,1 +118,1 @@"),
        ]))

    def test_inner_patch_applies_to_base(self):
        # Review thread 11: hunk arithmetic cannot tell whether context,
        # positions or line endings match BASE (0bc531e2). Where an AOSP
        # tree at BASE is available, git apply --check the whole patch
        # against it. Without one this skips locally but FAILS in CI
        # (CI or THIMSY_REQUIRE_AOSP set), so a CI run cannot go green
        # on grep-only evidence.
        aosp = pathlib.Path(util.AOSP)
        have_tree = (aosp / "frameworks/base").is_dir() and \
            (aosp / ".git").exists()
        if not have_tree:
            if os.environ.get("CI") or os.environ.get("THIMSY_REQUIRE_AOSP"):
                self.fail(f"no AOSP tree at BASE under {aosp} "
                          "(set AOSP to a 0bc531e2 checkout); CI must not "
                          "skip the git apply --check")
            self.skipTest(f"no AOSP tree at {aosp} to git apply --check against")
        if not shutil.which("git"):
            self.skipTest("git isn't on PATH")
        ran = subprocess.run(
            ["git", "-C", str(aosp), "apply", "--check", str(PATCH)],
            capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0,
                         "git apply --check against BASE failed:\n"
                         + ran.stdout + ran.stderr)

    def test_android_bp_wiring(self):
        # New sources must be in their module's srcs/include path, or the
        # AOSP build fails (or worse, silently does not ship them).
        sections = {}
        cur = None
        for line in self.patch.splitlines():
            if line.startswith("diff --git "):
                cur = line.split(" b/")[-1]
                sections[cur] = []
            elif cur and line[:1] in "+ ":
                sections[cur].append(line[1:])
        nano_bp = "\n".join(sections[f"{NANO}/Android.bp"])
        self.assertIn('"NanoExternalPads.cpp"', nano_bp)
        self.assertIn('"test/unit/*_test.cpp"', nano_bp)  # NanoPadMerge/Slots/ExtPads tests
        gammapad_bp = "\n".join(
            sections["frameworks/native/services/gammapad/Android.bp"])
        self.assertIn('include_dirs: ["frameworks/base/cmds/gammaos-nano"]',
                      gammapad_bp)
        self.assertIn('"test/*_test.cpp"', gammapad_bp)   # PadSlots_test
        input_bp = "\n".join(sections[
            "frameworks/native/services/inputflinger/tests/Android.bp"])
        self.assertIn('"ThimsySlot_test.cpp"', input_bp)
        # gammapad includes the shared planner by name, not a relative
        # path out of its module (the bp include_dirs above is the route).
        self.assertIn('#include "NanoPadMerge.h"', self.live)
        self.assertNotIn('#include "../../../base/cmds/gammaos-nano/', self.live)

    def test_provisioning_checker_mutations(self):
        # The checker itself, mutation-checked (round 2): each of these
        # slipped past it before. Copy the tree it reads, mutate, expect
        # a failure naming the problem.
        import shutil as _shutil
        mutations = {}

        def evade(root):
            path = root / "mods/hotkeys/dolphin.json"
            data = json.loads(path.read_text())
            data["provision"].append({
                "file": "${sdcard}/dolphin-emu/Config/GCPadNew.ini",
                "format": "ini", "mode": "set", "section": "GCPad1",
                "values": {"Device": "Android/9/Thimsy Player 9"}})
            path.write_text(json.dumps(data))
        mutations["evading player rule"] = evade

        def dup_key(root):
            path = root / "mods/hotkeys/yabasanshiro2.json"
            path.write_text(path.read_text().replace(
                '"id":', '"id": "dup", "id":', 1))
        mutations["duplicate JSON key"] = dup_key

        def comment_install(root):
            path = root / "mods/60-player-slots.sh"
            path.write_text(path.read_text().replace(
                'install_system_file "$MODS/gammapad/players.txt"',
                '# install_system_file "$MODS/gammapad/players.txt"'))
        mutations["commented-out players.txt install"] = comment_install

        def yaba_set(root):
            # Player 1 back to "set" rewrites the user's re-pick on
            # every pass (thread 6): not a checked player rule.
            path = root / "mods/hotkeys/yabasanshiro2.json"
            data = json.loads(path.read_text())
            for rule in data["provision"]:
                if "pref_player1_inputdevice" in rule.get("values", {}):
                    rule["mode"] = "set"
            path.write_text(json.dumps(data))
        mutations["yaba player1 set mode"] = yaba_set

        def joey_device_only(root):
            # Appended Joey64 players must carry the full map (thread 25).
            path = root / "mods/hotkeys/joey64.json"
            data = json.loads(path.read_text())
            for rule in data["provision"]:
                for player in rule.get("players", []):
                    player.pop("buttons", None)
                    player.pop("stick", None)
            path.write_text(json.dumps(data))
        mutations["joey64 device-only players"] = joey_device_only

        def gc1_no_rumble(root):
            path = root / "mods/hotkeys/dolphin.json"
            data = json.loads(path.read_text())
            for rule in data["provision"]:
                if rule.get("section") == "GCPad1":
                    rule["values"].pop("Rumble/Motor", None)
            path.write_text(json.dumps(data))
        mutations["GCPad1 without rumble"] = gc1_no_rumble

        for label, mutate in mutations.items():
            root = self.work / ("mut-" + label.replace(" ", "-"))
            for sub in ("mods", "tools/retroarch-multitap"):
                _shutil.copytree(ROOT / sub, root / sub)
            mutate(root)
            ran = subprocess.run(
                [sys.executable, "scripts/check_player_provisioning.py", str(root)],
                cwd=ROOT, capture_output=True, text=True)
            self.assertNotEqual(ran.returncode, 0, label + ": " + ran.stdout)

    def test_round1_review_wiring(self):
        # Pins for integration fixes that cannot link on the host.
        for needle in (
                # Controller Enable: only "1" stored is on (section 14).
                'return stored.empty() || stored == "1";',
                "return nanoslots::enableOn(v);",
                # EventHub stale slot matched by identifier while opening.
                "thimsySlotFromPhys((*it)->identifier.location",
                # FF scoping is explicit, never empty-means-all.
                "if (mScoped && !mMemberFds.count(fd)) continue;",
                # Waiting pads are published as waiting.
                "pad.waiting = pad.player == 0;",
                # Digital-only raw pads do not drive menus.
                "return hasPadKey ? -1 : 0;",
                # Runner session ack wait (section 7.8).
                "did not acknowledge seq",
                # Multitap deleted-stays-deleted + unsafe rows fail.
                "migrationFiles(m.sidecar, \"ra-multitap-\")",
                "unsafe multitap rows",
        ):
            self.assertIn(needle, self.live, needle)
        self.assertNotIn("!mMemberFds.empty() && !mMemberFds.count(fd)",
                         self.live)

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
            if "\nnew file mode" in section:
                # A catalogue the patch creates must be whole JSON: round 2
                # found the External Controllers strings prepended before
                # the "{" in all seven new locales.
                body = "\n".join(line[1:] for line in section.splitlines()
                                 if line.startswith("+")
                                 and not line.startswith("+++"))
                self.assertGreater(len(json.loads(body)), 1000, rel)
            keys = {}
            for line in section.splitlines():
                if line[:1] in "+ ":
                    m = re.match(r' "((?:[^"\\]|\\.)*)": "((?:[^"\\]|\\.)*)"',
                                 line[1:])
                    if m:
                        key = json.loads(f'"{m.group(1)}"')
                        self.assertNotIn(key, keys,
                                         f"{rel}: duplicate key {key!r}")
                        keys[key] = json.loads(f'"{m.group(2)}"')
            for s in strings:
                self.assertIn(s, keys, f"{rel}: {s!r}")
                # Placeholders survive translation (identity included):
                # a dropped %d would print the format string raw.
                self.assertEqual(sorted(re.findall(r"%\d*\$?[ds]", s)),
                                 sorted(re.findall(r"%\d*\$?[ds]", keys[s])),
                                 f"{rel}: placeholders for {s!r}")


if __name__ == "__main__":
    unittest.main()
