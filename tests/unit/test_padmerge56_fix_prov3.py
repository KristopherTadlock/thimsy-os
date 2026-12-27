"""padmerge56 review round 3, cluster "provisioning" (PE-1, PE-3, PE-4, PE-5, PE-7, X6).

The C++ behaviour of the provisioning engine is tested where it runs, in
tests/fixtures/nano_hotkeys/player_provision_test.cpp (built and run by
test_padmerge56.test_provisioning_engine_fixture):

- PE-1  PathVariables, AutoconfigRuleNeedsTheRealPathNotALink: ${ra_autoconfig} expands under /data/data and a
        path whose parent is a symlink fails closed;
- PE-3  GcPadFileIsMadeFromTheTemplateOnce: GCPadNew.ini made from the section template, once, all four
        sections, nothing made with Controller Enable Off or without a sidecar;
- PE-5  YabaPlayerTwoDefaultsAreNotTheUsers: "65535" is Yaba's own "no pad" for player 2, "-1" is the user's;
- PE-7  FlycastPortsSavedAsNone: a saved device2..4 = 10 (MDT_None) is still the default.

This module holds what needs Python: the shipped files themselves, the checker's mutations, the players.txt
table run through the real PadSlots.h parser and gate, and the wiring of PE-4.
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

from tests import util
from tests.unit.test_screen_arrangement import new_file
from tests.unit.padmerge56_tier import slow_tier

ROOT = util.ROOT
HOTKEYS = os.path.join(util.MODS, "hotkeys")
NANO = "frameworks/base/cmds/gammaos-nano"
GAMMAPAD = "frameworks/native/services/gammapad"
CHECKER = os.path.join(ROOT, "scripts", "check_player_provisioning.py")


def profile(name):
    with open(os.path.join(HOTKEYS, name + ".json"), encoding="utf-8") as f:
        return json.load(f)


def patched_text(patch, rel):
    """The text of REL as the patch leaves it: the file it creates, else the added lines of its section."""
    text = new_file(patch, rel)
    if text is not None:
        return text
    cur = None
    out = []
    for line in patch.splitlines():
        if line.startswith("diff --git "):
            cur = line.split(" b/")[-1]
        elif cur == rel and line[:1] in "+ " and not line.startswith("+++"):
            out.append(line[1:])
    return "\n".join(out) if out else None


class RuleFilesShipped(util.TestCase):
    def test_every_rule_names_private_data_under_data_data(self):
        """PE-1: a private path is /data/data/<pkg>/..., never /data/user/0/... (a symlink on Android that
        Nano's O_NOFOLLOW walk refuses). Shared-storage rules use ${sdcard}/${flycast}; the one variable
        for private data, ${ra_autoconfig}, expands under /data/data (the C++ test pins that)."""
        seen = 0
        for name in sorted(os.listdir(HOTKEYS)):
            if not name.endswith(".json"):
                continue
            for rule in profile(name[:-5]).get("provision", []):
                for where in (rule.get("file", ""), (rule.get("requires") or {}).get("file", "")):
                    seen += 1
                    self.assertNotIn("/data/user", where, name)
                    if where.startswith("/data/"):
                        self.assertTrue(where.startswith("/data/data/"), f"{name}: {where}")
        self.assertGreater(seen, 40)

    def test_dolphin_gcpad_rules_carry_the_section_template(self):
        """PE-3: GCPadNew.ini may not exist yet; each [GCPadN] rule can make it (both Config folders), no
        mkdir (only where Dolphin's Config folder already is). The Wii half is made by NanoDolphinWii."""
        rules = [r for r in profile("dolphin")["provision"] if r.get("section", "").startswith("GCPad")]
        self.assertEqual(len(rules), 8)
        for r in rules:
            self.assertEqual(r["template"], "[%s]\n" % r["section"], r["file"])
            self.assertNotIn("mkdir", r)
            self.assertTrue(r["file"].endswith("/GCPadNew.ini"), r["file"])
            self.assertEqual(r["mode"], "onceIfDefault")
            self.assertTrue(r["always"])
        for r in profile("dolphin")["provision"]:
            if r.get("section", "").startswith("Wiimote"):
                self.assertNotIn("template", r)

    def test_flycast_ports_two_to_four_default_is_none(self):
        """PE-7: Flycast 2.7 (the image's pin, mods/10-update-emulators.sh) has MDT_None = 10 as the
        default of device2..4, and a Flycast that has run saves it, so "10" is a default, not a choice."""
        self.assertIn("flycast-2.7.apk", open(os.path.join(ROOT, "mods", "10-update-emulators.sh"),
                                              encoding="utf-8").read())
        (rule,) = [r for r in profile("flycast")["provision"] if r.get("mode") == "onceIfDefault"]
        for n in (2, 3, 4):
            self.assertEqual(rule["defaults"]["device%d" % n], ["10"])
            self.assertEqual(rule["values"]["device%d" % n], "0")
        # The maple ports keep "missing or empty only": a saved port is the user's.
        for k, v in rule["defaults"].items():
            if k.startswith("maple_"):
                self.assertEqual(v, [])

    def test_yaba_player_two_defaults(self):
        """PE-5: player 2's defaults are the empty value and Yaba's "65535" (no pad); player 1 stays the
        decided "once" (plan 15.9: it replaces upstream's arbitrary first-run pick once)."""
        rules = [r for r in profile("yabasanshiro2")["provision"] if r.get("format") == "xml_prefs"]
        p2 = [r for r in rules if "pref_player2_inputdevice" in r.get("values", {})]
        self.assertEqual(len(p2), 1)
        self.assertEqual(p2[0]["mode"], "onceIfDefault")
        self.assertEqual(p2[0]["defaults"], {"pref_player2_inputdevice": ["", "65535"]})
        p1 = [r for r in rules if "pref_player1_inputdevice" in r.get("values", {})]
        self.assertEqual([r["mode"] for r in p1], ["once"])


@slow_tier
class CheckerMutations(util.TestCase):
    """scripts/check_player_provisioning.py must fail on each mistake this round fixed."""

    def run_checker(self, mutate):
        root = tempfile.mkdtemp(prefix="thimsy-prov3-")
        self.addCleanup(shutil.rmtree, root, True)
        for sub in ("mods", "tools/retroarch-multitap"):
            shutil.copytree(os.path.join(ROOT, sub), os.path.join(root, sub))
        mutate(root)
        return subprocess.run([sys.executable, CHECKER, root], cwd=ROOT, capture_output=True, text=True)

    def edit_json(self, root, rel, fn):
        path = os.path.join(root, rel)
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
        fn(data)
        with open(path, "w", encoding="utf-8") as f:
            json.dump(data, f)

    def test_unmodified_tree_passes(self):
        ran = self.run_checker(lambda root: None)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)

    def test_data_user_path_fails(self):
        def mutate(root):
            def fn(data):
                for rule in data["provision"]:
                    if rule.get("file", "").startswith("/data/data/"):
                        rule["file"] = rule["file"].replace("/data/data/", "/data/user/0/", 1)
                        return
            self.edit_json(root, "mods/hotkeys/seedlessds.json", fn)
        ran = self.run_checker(mutate)
        self.assertNotEqual(ran.returncode, 0, ran.stdout)
        self.assertIn("not under /data/data", ran.stdout + ran.stderr)

    def test_gcpad_rule_without_template_fails(self):
        def mutate(root):
            def fn(data):
                for rule in data["provision"]:
                    if rule.get("section") == "GCPad2":
                        rule.pop("template", None)
            self.edit_json(root, "mods/hotkeys/dolphin.json", fn)
        ran = self.run_checker(mutate)
        self.assertNotEqual(ran.returncode, 0, ran.stdout)
        self.assertIn("GCPad2 needs template", ran.stdout)

    def test_flycast_and_yaba_defaults_are_pinned(self):
        def flycast(root):
            def fn(data):
                for rule in data["provision"]:
                    if rule.get("mode") == "onceIfDefault":
                        rule["defaults"]["device2"] = []
            self.edit_json(root, "mods/hotkeys/flycast.json", fn)

        def yaba(root):
            def fn(data):
                for rule in data["provision"]:
                    if "pref_player2_inputdevice" in rule.get("values", {}):
                        rule["defaults"]["pref_player2_inputdevice"] = [""]
            self.edit_json(root, "mods/hotkeys/yabasanshiro2.json", fn)
        for mutate in (flycast, yaba):
            ran = self.run_checker(mutate)
            self.assertNotEqual(ran.returncode, 0, ran.stdout)

    def test_missing_menu_row_for_a_shipped_app_fails(self):
        def mutate(root):
            path = os.path.join(root, "mods/gammapad/players.txt")
            with open(path, encoding="utf-8") as f:
                text = f.read()
            text = "".join(l for l in text.splitlines(True) if not l.startswith("com.brave.browser"))
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
        ran = self.run_checker(mutate)
        self.assertNotEqual(ran.returncode, 0, ran.stdout)
        self.assertIn("com.brave.browser", ran.stdout)

    def test_a_new_added_app_without_a_row_fails(self):
        def mutate(root):
            path = os.path.join(root, "mods/added-apps.txt")
            with open(path, "a", encoding="utf-8") as f:
                f.write("apk  Nope-1.0.apk  name=Nope  package=org.example.nope  url=https://example.invalid/x.apk  "
                        "sha256=" + "0" * 64 + "\n")
        ran = self.run_checker(mutate)
        self.assertNotEqual(ran.returncode, 0, ran.stdout)
        self.assertIn("org.example.nope", ran.stdout)


# Non-game apps the image installs, with the file that names each (so the list cannot drift from the image
# without a failing test). Games are the contrast: they keep their player limit.
SHIPPED_NON_GAME = {
    "com.brave.browser": "mods/15-update-apps.sh",
    "net.slions.fulguris.full.fdroid": "mods/15-update-apps.sh",
    "com.aurora.store": "mods/15-update-apps.sh",
}
BASE_MK_APPS = {
    "com.gammaos.joystickled": "JoystickLedPicker", "com.gammaos.gammaeq": "GammaEQ",
    "com.gammaos.launchguardcontrol": "LaunchGuardControl",
    "com.gammaos.secondarydisplaycontrol": "SecondaryDisplayControl",
    "com.gammaos.dualstackcontrol": "DualStackControl",
}
KEPT_LINEAGE = ["com.topjohnwu.magisk", "org.lineageos.glimpse", "org.lineageos.eleven", "org.lineageos.etar",
                "org.lineageos.recorder", "com.stevesoltys.seedvault", "com.android.calculator2",
                "org.lineageos.audiofx", "com.android.contacts"]
GAMES = {"org.dolphinemu.dolphinemu": 4, "com.retroarch.aarch64": 8, "org.devmiyax.yabasanshioro2": 2,
         "org.ppsspp.ppsspp": 1, "com.flycast.emulator": 4}


class PlayersTxtThroughTheRealGate(util.TestCase):
    HARNESS = r'''
#include <cstdio>
#include <fstream>
#include <string>
#include "gammapad/PadSlots.h"
using namespace android::padslots;
int main(int argc, char** argv) {
    PlayersTable table;
    std::ifstream f(argv[1]);
    std::string line, pkg;
    while (std::getline(f, line)) {
        PlayerLimit row;
        if (parsePlayersLine(line, pkg, row)) table[pkg] = row;
    }
    for (int i = 2; i < argc; ++i) {
        GateInputs in;
        in.appFocus = true;     // the app is in front with the pad, no overlay, no Nano session
        in.fgPkg = argv[i];
        const GateDecision d = decideGate(table, in);
        std::printf("%s menu=%d limit=%d\n", argv[i], d.menuContext ? 1 : 0, d.appLimit);
    }
    return 0;
}
'''

    def test_every_shipped_non_game_app_is_menu_context_and_games_keep_their_limit(self):
        if not shutil.which("g++"):
            self.skipTest("g++ isn't on PATH")
        patch = util.thimsy_patch(text=True)
        header = new_file(patch, f"{GAMMAPAD}/PadSlots.h")
        self.assertIsNotNone(header, "the patch no longer creates PadSlots.h")
        work = tempfile.mkdtemp(prefix="thimsy-prov3-gate-")
        self.addCleanup(shutil.rmtree, work, True)
        os.makedirs(os.path.join(work, "gammapad"))
        with open(os.path.join(work, "gammapad", "PadSlots.h"), "w", encoding="utf-8") as f:
            f.write(header)
        src = os.path.join(work, "gate.cpp")
        with open(src, "w", encoding="utf-8") as f:
            f.write(self.HARNESS)
        exe = os.path.join(work, "gate")
        # The same flags as the AOSP build for gammapad (no exceptions), plus warnings as errors.
        built = subprocess.run(["g++", "-std=c++17", "-fno-exceptions", "-Wall", "-Wextra", "-Werror",
                                "-I", work, src, "-o", exe], capture_output=True, text=True)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        non_game = list(SHIPPED_NON_GAME) + list(BASE_MK_APPS) + KEPT_LINEAGE
        ran = subprocess.run([exe, os.path.join(ROOT, "mods", "gammapad", "players.txt")]
                             + non_game + list(GAMES) + ["com.example.unlisted"],
                             capture_output=True, text=True)
        self.assertEqual(ran.returncode, 0, ran.stdout + ran.stderr)
        got = dict((l.split()[0], l.split()[1:]) for l in ran.stdout.splitlines())
        for pkg in non_game:
            self.assertEqual(got[pkg], ["menu=1", "limit=1"], pkg)
        for pkg, limit in GAMES.items():
            self.assertEqual(got[pkg], ["menu=0", "limit=%d" % limit], pkg)
        # An app nobody listed is a game with 16 players: the rows above are what keep the shipped ones out.
        self.assertEqual(got["com.example.unlisted"], ["menu=0", "limit=16"])

    def test_the_named_sources_do_ship_these_apps(self):
        for pkg, rel in SHIPPED_NON_GAME.items():
            with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
                text = f.read()
            token = {"com.aurora.store": "AuroraStore_"}.get(pkg, pkg)
            self.assertIn(token, text, f"{rel} no longer names {pkg}")
        added = open(os.path.join(ROOT, "mods", "added-apps.txt"), encoding="utf-8").read()
        for line in added.splitlines():
            if line.startswith("apk"):
                for pkg in re.findall(r"\bpackage=([\w.]+)", line):
                    self.assertNotIn(pkg, SHIPPED_NON_GAME, "an added app is listed as a non-game app")


class ControllerEnableStartsProvisioning(util.TestCase):
    """PE-4: turning Controller Enable on writes the player bindings at once. writeSettingValue is where every
    Nano front-end (PS3 screens, Settings tree) writes a property; it needs the Nano build to run, so this
    pins the wiring in the patch (the engine side, a player rule provisioning when enable goes on, is
    ControllerEnableOffGatesPlayerRules in player_provision_test.cpp)."""

    def setUp(self):
        super().setUp()
        self.patch = util.thimsy_patch(text=True)

    def text(self):
        text = patched_text(self.patch, f"{NANO}/NanoMenuSettingsTree.cpp")
        self.assertIsNotNone(text)
        return text

    def test_write_setting_value_starts_the_run_when_enable_goes_on(self):
        text = self.text()
        m = re.search(r'if \(src == SettingSource::kProp && key == "persist\.gammaos\.gamepad\.enable" && '
                      r'val == "1"\)\s*std::thread\(\[\] \{ nanohotkeys::provision\(""\); \}\)\.detach\(\);', text)
        self.assertTrue(m, "writeSettingValue no longer starts nanohotkeys::provision for enable=1")
        # Inside writeSettingValue, after the platform stored the value (platform/firmware/Settings.cpp, which
        # bumps gammapad's config_version with it): provisionState reads the stored value.
        stored = text.index("if (!nanoplat::get().settings->write(platformSource(src), key, val)) return false;")
        self.assertLess(stored, m.start())
        self.assertLess(m.start() - stored, 1200)
        firmware = patched_text(self.patch, f"{NANO}/platform/firmware/Settings.cpp")
        self.assertIn('property_set("persist.gammaos.gamepad.config_version", nb);', firmware)
        self.assertIn('#include "NanoHotkeys.h"', text)

    def test_no_nano_code_stores_enable_around_writeSettingValue(self):
        hits = []
        for line in self.patch.splitlines():
            if (line.startswith("+") and not line.startswith("+++") and "property_set(" in line
                    and '"persist.gammaos.gamepad.enable"' in line):
                hits.append(line)
        self.assertEqual(hits, [], "a direct property_set of Controller Enable skips the provisioning run")


if __name__ == "__main__":
    unittest.main()
