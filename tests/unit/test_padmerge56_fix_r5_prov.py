"""padmerge56 review round 5, provisioning (PROV-1, PROV-2, PROV-3, R57-JAVA-1).

- R57-JAVA-1  InputDispatcher gives every injected key the virtual keyboard's device id (-1), so M64Plus FZ's
              player map needs that keyboard as player 1's, or Thimsy's save, load and fast forward reach
              nobody. The shipped rules run through NanoHotkeys.cpp (M64PlayerMap in
              tests/fixtures/nano_hotkeys/r5_provision_test.cpp): a new map has it, a map an earlier build
              wrote gets it once, a user's map is kept.
- PROV-1      the multitap table is written in passes, by one run at a time, with the config lock let go between them
              (ProvisionRun, and the RaMultitap cases of NanoRaMultitap_test.cpp), and the disc index
              file's writer, on the render thread, waits for that lock for a bounded time.
- PROV-2      the Dolphin step is told Controller Enable (ProvisionRun; its behaviour: DolphinWiiRun.*).
- PROV-3      no multitap row keeps a file extension (the generator: test_multitap_generator.py).
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

from tests import util
from tests.unit import test_nano_units as units
from tests.unit.padmerge56_tier import slow_tier

ROOT = util.ROOT
FIXTURE = os.path.join(util.TESTS, "fixtures", "nano_hotkeys")
CHECKER = os.path.join(ROOT, "scripts", "check_player_provisioning.py")
FLAGS = ["-std=c++17", "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra", "-Werror"]


def event_hub_descriptor(vendor, product, unique_id, name):
    """EventHub's generateDescriptor (frameworks/native services/inputflinger/reader/EventHub.cpp) for a
    device with a unique id: the name is hashed only where vendor and product are both 0."""
    raw = ":%04x:%04x:uniqueId:%s" % (vendor, product, unique_id)
    if vendor == 0 and product == 0 and name:
        raw += "name:" + name
    return hashlib.sha1(raw.encode()).hexdigest()


# EventHub::createVirtualKeyboardLocked: identifier.name = "Virtual", uniqueId = "<virtual>".
KEYBOARD = event_hub_descriptor(0, 0, "<virtual>", "Virtual")


class Provisioning(util.TestCase):
    def build(self, work, name, sources, includes):
        exe = os.path.join(work, name)
        self.assertOk(util.run(["g++"] + FLAGS + ["-pthread"] + [a for i in includes for a in ("-I", i)]
                               + sources + util.nano_rust(work) + ["-o", exe], timeout=300))
        return exe

    def setUp(self):
        super().setUp()
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")

    def test_rules_lock_and_controller_enable(self):
        """Every case of r5_provision_test.cpp (its comments have them)."""
        rels = ("NanoHotkeys.h", "NanoHotkeys.cpp", "NanoHotkeyCombo.h", "NanoJson.h", "NanoJson.cpp",
                "NanoProvisionFile.h", "NanoProvisionFile.cpp", "NanoHotkeysRun.cpp")
        texts = units.sources_or_skip(self, rels, util.thimsy_patch(text=True))
        with tempfile.TemporaryDirectory(prefix="thimsy-r5prov-") as work:
            for rel, text in zip(rels, texts):
                with open(os.path.join(work, rel), "w", encoding="utf-8") as f:
                    f.write(text)
            exe = self.build(work, "r5prov", [os.path.join(FIXTURE, "r5_provision_test.cpp")]
                             + [os.path.join(work, r) for r in rels if r.endswith(".cpp")],
                             [os.path.join(FIXTURE, "stubs"), units.GTEST, work])
            proc = util.run([exe], timeout=120,
                            env=dict(os.environ, THIMSY_HOTKEYS=os.path.join(util.MODS, "hotkeys"),
                                     THIMSY_WORK=work, THIMSY_VIRTUAL_KEYBOARD=KEYBOARD))
        self.assertOk(proc)
        for name in ("M64PlayerMap.ANewMapHasThimsysHotkeys", "M64PlayerMap.AnEarlierBuildsMapGetsThem",
                     "M64PlayerMap.AUsersMapIsKept", "M64PlayerMap.ControllerEnableOffWaits",
                     "ProvisionRun.TheLockIsLetGoBetweenMultitapPasses", "ProvisionRun.AWaiterGetsTheLockWithTwoRunsAtOnce",
                     "ProvisionRun.RunsDoNotPileUpDuringTheBatch", "ProvisionRun.AFailedPassEndsTheRun",
                     "ProvisionRun.LinuxWritesTheMultitapTableInItsOwnFolders",
                     "ProvisionRun.TheDolphinStepKnowsControllerEnable"):
            self.assertIn("[       OK ] " + name + "\n", proc.stdout)

    def test_the_disc_index_writer_does_not_wait_without_end(self):
        """NanoMenu::discWriteIndex as shipped, with the shipped NanoRaConfig.cpp: a busy lock costs its bound
        and no more, says EWOULDBLOCK and leaves the file; a free one writes it, in the folder RetroArch
        sorts saves into when that is not there yet."""
        patch = util.thimsy_patch(text=True)
        xmb = units.section_new_side(patch, f"{units.NANO}/NanoMenuXmb.cpp")
        body = units.SdAdoptWiring.body(xmb, "int NanoMenu::discWriteIndex(") + "\n}\n"
        header = units.section_new_side(patch, f"{units.NANO}/NanoMenu.h")
        waits = re.search(r"^.*kDiscLockWaitMs = \d+, kDiscLockWaitWorkerMs = \d+;", header, re.M).group(0)
        decl = re.search(r"^.*int discWriteIndex\(.*;", header, re.M).group(0)
        rels = ("NanoJson.h", "NanoJson.cpp", "NanoOwnedFiles.h", "NanoOwnedFiles.cpp", "NanoRaConfig.h",
                "NanoRaConfig.cpp") + units.SHARED_FILES
        texts = units.sources_or_skip(self, rels, patch)
        with tempfile.TemporaryDirectory(prefix="thimsy-r5disc-") as work:
            lock = os.path.join(work, "lock")
            for rel, text in zip(rels, texts):
                if rel == "NanoRaConfig.h":
                    self.assertEqual(text.count('"/data/system/gammaos-hotkeys.lock"'), 1)
                    text = text.replace('"/data/system/gammaos-hotkeys.lock"', json.dumps(lock))
                os.makedirs(os.path.dirname(os.path.join(work, rel)), exist_ok=True)
                with open(os.path.join(work, rel), "w", encoding="utf-8") as f:
                    f.write(text)
            with open(os.path.join(work, "disc.cpp"), "w", encoding="utf-8") as f:
                f.write(DISC % {"waits": waits, "decl": decl, "body": body})
            exe = self.build(work, "disc", [os.path.join(work, "disc.cpp")]
                             + [os.path.join(work, r) for r in rels if r.endswith(".cpp")],
                             [work, units.FILEJOB_STUBS])
            proc = util.run([exe, os.path.join(work, "game.ldci")], timeout=60)
        self.assertOk(proc)
        self.assertEqual(proc.stdout.strip(), "ok")


DISC = r"""
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "NanoRaConfig.h"
using namespace android;
namespace nanodiscs {
static std::string ldciImagePath(const std::string&, const std::vector<std::string>& d, int i) { return d[i]; }
static std::string ldciText(int i, const std::string& p) { return std::to_string(i) + " " + p; }
}
static std::string discReadText(const std::string& path, size_t) {
    std::ifstream f(path); std::ostringstream s; s << f.rdbuf(); return s.str();
}
struct DiscIndexWrite { std::string path; int disc = -1; std::vector<std::string> discs; int sortedFolders = 0; };
struct NanoMenu {
%(waits)s
%(decl)s
};
%(body)s
#define CHECK(c) do { if (!(c)) { printf("failed: %%s\n", #c); return 1; } } while (0)
int main(int, char** argv) {
    alarm(30);   // an endless wait ends here, as a failure
    DiscIndexWrite w; w.path = argv[1]; w.disc = 1; w.discs = {"a.chd", "b.chd"};
    { std::ofstream f(w.path); f << "before"; }
    // Its use on the render thread waits far less than the watchdog's 30 s.
    CHECK(NanoMenu::kDiscLockWaitMs <= 2000);
    const int fd = open(nanora::kRaConfigLock, O_RDWR | O_CREAT, 0600);
    CHECK(fd >= 0 && flock(fd, LOCK_EX) == 0);
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    CHECK(NanoMenu::discWriteIndex(w) == EWOULDBLOCK);
    clock_gettime(CLOCK_MONOTONIC, &b);
    const long ms = (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
    CHECK(ms >= NanoMenu::kDiscLockWaitMs - 50 && ms < NanoMenu::kDiscLockWaitMs + 3000);
    CHECK(discReadText(w.path, 0) == "before");
    CHECK(flock(fd, LOCK_UN) == 0);
    CHECK(NanoMenu::discWriteIndex(w) == 0);
    CHECK(discReadText(w.path, 0) == "1 b.chd");
    // The first game that saves there: RetroArch has not made its folders yet.
    w.path = w.path.substr(0, w.path.find_last_of('/')) + "/psx/SwanStation/game.ldci";
    CHECK(NanoMenu::discWriteIndex(w) == ENOENT);
    w.sortedFolders = 2;
    CHECK(NanoMenu::discWriteIndex(w) == 0);
    CHECK(discReadText(w.path, 0) == "1 b.chd");
    puts("ok");
    return 0;
}
"""


class ShippedFiles(util.TestCase):
    def test_the_virtual_keyboards_descriptor(self):
        """The formula gives the slots' known descriptors (vendor and product set: no name), and the keyboard
        in the shipped map is what it gives for Android's virtual keyboard, for player 1 only."""
        with open(os.path.join(util.MODS, "hotkeys", "mupen64plus-fz.json"), encoding="utf-8") as f:
            profile = json.load(f)
        maps = [r["values"]["playerMap"] for r in profile["provision"] if "playerMap" in r.get("values", {})]
        self.assertEqual(len(maps), 2)
        for m in maps:
            players = [e.split("$") for e in m.split(",") if e]
            self.assertEqual(sorted(players), sorted(
                [["1", KEYBOARD]] + [[str(n), event_hub_descriptor(0x045e, 0x0b13, "thimsy-player-%d" % n, "x")]
                                     for n in range(1, 5)]))

    def test_no_multitap_row_keeps_a_file_extension(self):
        with open(os.path.join(util.MODS, "retroarch-multitap", "games.json"), encoding="utf-8") as f:
            games = json.load(f)["games"]
        self.assertEqual([g["game"] for g in games
                          if re.search(r"\.(cue|bin|chd|iso|img|m3u)$", g["game"], re.I)], [])
        cores = {}
        for g in games:
            cores.setdefault(g["game"], set()).add(g["core"])
        for title in ("International Track & Field 2 (Europe)", "NCAA March Madness '98 (USA)",
                      "Ganbare Nippon! Olympic 2000 (Japan)", "International Track & Field 2000 (USA)"):
            self.assertEqual(len(cores[title]), 3, title)


@slow_tier
class CheckerMutations(util.TestCase):
    """scripts/check_player_provisioning.py fails on each of these mistakes."""

    def run_checker(self, rel=None, fn=None):
        root = tempfile.mkdtemp(prefix="thimsy-r5prov-")
        self.addCleanup(shutil.rmtree, root, True)
        for sub in ("mods", "tools/retroarch-multitap"):
            shutil.copytree(os.path.join(ROOT, sub), os.path.join(root, sub))
        if rel:
            path = os.path.join(root, rel)
            with open(path, encoding="utf-8") as f:
                data = json.load(f)
            fn(data)
            with open(path, "w", encoding="utf-8") as f:
                json.dump(data, f)
        return subprocess.run([sys.executable, CHECKER, root], cwd=ROOT, capture_output=True, text=True)

    def assertRefused(self, says, rel, fn):
        ran = self.run_checker(rel, fn)
        self.assertNotEqual(ran.returncode, 0, ran.stdout)
        self.assertIn(says, ran.stdout + ran.stderr)

    M64 = "mods/hotkeys/mupen64plus-fz.json"

    @staticmethod
    def rules(profile, mode):
        return [r for r in profile["provision"] if r.get("mode") == mode and "playerMap" in r.get("values", {})]

    def test_the_shipped_files_pass(self):
        ran = self.run_checker()
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)

    def test_a_map_without_the_keyboard(self):
        for mode in ("onceIfDefault", "once"):
            def drop(p):
                (r,) = self.rules(p, mode)
                r["values"]["playerMap"] = r["values"]["playerMap"].replace("1$%s," % KEYBOARD, "")
            self.assertRefused("mupen64plus-fz", self.M64, drop)

    def test_the_upgrade_rule(self):
        def missing(p):
            p["provision"].remove(self.rules(p, "once")[0])
        def always_replaces(p):
            del self.rules(p, "once")[0]["requires"]
        def another_map(p):
            self.rules(p, "once")[0]["requires"]["line"] = '<string name="playerMap">'
        for fn in (missing, always_replaces, another_map):
            self.assertRefused("mupen64plus-fz", self.M64, fn)

    def test_inject_device_is_gone(self):
        self.assertRefused("inject_device", self.M64, lambda p: p.update(inject_device="player1"))

    def test_the_keyboard_is_a_player_in_no_other_app(self):
        self.assertRefused("yabasanshiro2", "mods/hotkeys/yabasanshiro2.json",
                           lambda p: p.update(note="see " + KEYBOARD))

    def test_a_game_named_for_its_file(self):
        def suffix(t):
            t["games"][0]["game"] += ".CUE"
        self.assertRefused("extension", "mods/retroarch-multitap/games.json", suffix)
