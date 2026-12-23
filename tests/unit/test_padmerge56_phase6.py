"""padmerge56 phase 6 (player_slots_plan.md sections 6.3, 7.8, 12, 13, 14,
15.2, 18; Q1/Q2/Q3/Q18): Nano readers/runners, settings defaults, the
Merge key, slots56.

The pure decisions are compiled and run on the host from the files
the Thimsy patch (patches/thimsy/) ships: NanoSlots.h (slots file, enable/
merge defaults, runner ports, session values, the remap chain's device
types). Wiring in modified AOSP files is checked as patch text (code lines of
the patch's postimage, no comments; every section is a real git diff of BASE
now, and test_padmerge56 checks that none has zero context). No AOSP build or
device run is verified here.
"""
import pathlib
import shutil
import subprocess
import tempfile
import unittest

from tests import util
from tests.unit.test_screen_arrangement import new_file
from tests.unit.test_padmerge56 import code_lines, live_patch

ROOT = pathlib.Path(__file__).resolve().parents[2]
NANO = "frameworks/base/cmds/gammaos-nano"

CPP_HARNESS = r"""
#include <cstdio>
#include <string>
#include <vector>
#include "NanoSlots.h"
static int fails = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); fails++; } } while (0)
int main() {
    using namespace android::nanoslots;
    // Slots file (section 7.8 example): players with a member only.
    Slots s = parseSlots(
        "boot 6f1c0b2e-1234\nsession 41\nmerge 1\n"
        "slot 1 live\nslot 2 live\nslot 3 live\nslot 4 idle\nslot 5 standby\n"
        "pad 1 1 builtin auto norumble 484b:1101:0100 - retrogame_joypad\n"
        "pad 7 1 ext auto rumble 045e:0b13:0517 aa:bb:cc:dd:ee:ff Xbox Wireless Controller\n"
        "pad 9 2 ext auto rumble 054c:0ce6:8111 11:22:33:44:55:66 DualSense Wireless Controller\n"
        "pad 12 3 ext manual rumble 057e:2009:0111 77:88:99:aa:bb:cc Pro Controller\n"
        "pad 14 0 ext waiting rumble 045e:0b13:0517 dd:ee:ff:00:11:22 Xbox Wireless Controller\n"
        "seen 2 auto 12:34:56:78:9a:bc\n");
    CHECK(s.ok && s.sessionSeq == 41 && s.merge);
    CHECK(playersWithMember(s) == (std::vector<int>{1, 2, 3}));   // T-N2/T-N3
    CHECK(membersOf(s, 1).size() == 2);                           // built-in + merged
    CHECK(membersOf(s, 4).empty());                               // idle: no member
    CHECK(s.members[1].name == "Xbox Wireless Controller");
    CHECK(!parseSlots("").ok);
    // Q1/Q2 enable, section 14 merge.
    CHECK(enableOn("") && enableOn("1") && !enableOn("0") && !enableOn("false"));
    CHECK(mergeOn("", "") && !mergeOn("", "0") && mergeOn("1", "0") && !mergeOn("0", "1"));
    // Runner ports + Back (T-N4).
    CHECK(runnerPort(1, true) == 0 && runnerPort(8, true) == 7 && runnerPort(9, true) == -1);
    CHECK(runnerPort(-1, true) == -1 && runnerPort(0, true) == -1);
    CHECK(runnerPort(-1, false) == 0 && runnerPort(0, false) == 0);   // Q18
    CHECK(runnerBackAllowed(1, true) && runnerBackAllowed(0, true));
    CHECK(!runnerBackAllowed(2, true) && !runnerBackAllowed(-1, true));
    CHECK(runnerBackAllowed(-1, false));
    // Session values.
    CHECK(nextSessionValue("41;runner:libretro", "") == "42;");
    CHECK(nextSessionValue("", "runner:drastic") == "1;runner:drastic");
    // Device types from the chain (T-N18).
    std::vector<unsigned> t = deviceTypesFromChain({
        "input_libretro_device_p1 = \"1\"\ninput_libretro_device_p2 = \"5\"\n",
        "input_libretro_device_p2 = \"261\"\n",
        "input_libretro_device_p1 = \"517\"\n"});
    CHECK(t[0] == 517 && t[1] == 261 && t[2] == 1);
    std::printf(fails ? "%d failed\n" : "0 failed\n", fails);
    return fails ? 1 : 0;
}
"""


class Phase6(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.live = live_patch(cls.patch)

    def test_nanoslots_host(self):
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
        header = new_file(self.patch, f"{NANO}/NanoSlots.h")
        self.assertIsNotNone(header)
        work = pathlib.Path(tempfile.mkdtemp(prefix="pad56-p6-"))
        (work / "NanoSlots.h").write_text(header)
        (work / "harness.cpp").write_text(CPP_HARNESS)
        exe = work / "harness"
        built = subprocess.run(
            ["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", str(work),
             str(work / "harness.cpp"), "-o", str(exe)],
            capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        ran = subprocess.run([str(exe)], capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        self.assertIn("0 failed", ran.stdout)

    def test_wiring_in_patch(self):
        # The postimage without comment lines: removed lines, and a comment that names the code, must not pass.
        patch = code_lines(self.live)
        # Product default on where unset (Q1); stored Off wins over build.prop (Q2).
        self.assertIn("persist.gammaos.gamepad.enable=1", patch)
        # No stored enable=0/false default written by the patch (section 24 check).
        self.assertNotIn('DEFAULTS.put("persist.gammaos.gamepad.enable", "false")', patch)
        self.assertIn('DEFAULTS.put("persist.gammaos.gamepad.enable", "1")', patch)
        self.assertIn('DEFAULTS.put("persist.gammaos.gamepad.merge_external", "1")', patch)
        # Merge key everywhere it is written/read in the patch.
        self.assertIn('PROP_MERGE = "persist.gammaos.gamepad.merge_external"', patch)
        self.assertIn('{"Merge Controllers", SettingSource::kProp, padmerge::kMergeKey', patch)
        self.assertIn('kMergeKey = "persist.gammaos.gamepad.merge_external"', patch)
        self.assertIn("g.merge = padmerge::mergeOn(prop);", patch)   # the one reader of the two keys
        self.assertIn("migrateSlots56Pad", patch)
        self.assertIn("persist.gammaos.migrate.slots56_pad", patch)
        # Runner: 8 ports, device types, session, rescan.
        self.assertIn("void setCurrentPort(int port) { mInput.setWritePort(port); }", patch)
        self.assertIn("runner.setDeviceTypeSource(retroarchConfigFile(), qrRom);", patch)
        self.assertIn("retro_set_controller_port_device", patch)
        self.assertIn('runnerSessionStart("runner:libretro")', patch)
        self.assertIn('runnerSessionStart("runner:drastic")', patch)
        self.assertIn("runnerSessionEnd();", patch)
        self.assertIn("qrSlotsRescan();", patch)
        self.assertIn("nanoslots::runnerPort(player, anySlot)", patch)
        # Button map readers: slot members, players from slots.
        self.assertIn("padModelForSlot", patch)
        self.assertIn("playersWithMember(slots)", patch)
        # Control Center default + migration (T-N16).
        self.assertIn('property_get("persist.gammaos.nano.cc.keydev", dev, "Thimsy Player 1")',
                      patch)
        # Identity fixed (Q3): no 02fd case in NanoPadAxes, slot phys prefix
        # in TriggerTargets, skip Thimsy Player in Settings lists.
        self.assertIn("inline StickAxes rightStickAxes() { return {ABS_Z, ABS_RZ}; }", patch)
        self.assertIn("isPadPhys(firstLine(new File(node,", patch)
        self.assertIn('deviceName.startsWith("Thimsy Player ")', patch)


if __name__ == "__main__":
    unittest.main()
