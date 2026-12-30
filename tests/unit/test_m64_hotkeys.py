"""m64hk53: M64Plus FZ's universal hotkeys, ScummVM's quick save and load, and PPSSPP's button
preference left alone (owner 2026-12-16).

M64Plus FZ: save, load and fast forward are controller-profile commands only (no intent or
broadcast), so Thimsy adds its own "Thimsy" profile (the built-in "Android Gamepad" plus F2 save
slot, F4 load slot, F6 fast forward) and picks it when no profile was picked. Load is a "hold for
functions" command, so the F4 down goes with a repeat count of 10 (the key driver's "repeat"). The
rules run through Nano's own provisioning code (NanoHotkeys.cpp provisionFile, built with g++ beside
tests/fixtures/nano_hotkeys); the injected keys are test_hotkey_controller.py's.
"""
import json
import os
import re
import shutil

from tests import util
from tests.unit import test_nano_units as units

HOTKEYS = os.path.join(util.MODS, "hotkeys")
FIXTURE = os.path.join(util.TESTS, "fixtures", "nano_hotkeys")
M64_CFG = "/data/data/org.mupen64plusae.v3.fzurita/files/Profiles/controller.cfg"
M64_PREFS = "/data/data/org.mupen64plusae.v3.fzurita/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml"
# M64Plus FZ 3.0.335's built-in "Android Gamepad" (assets/mupen64plus_data/profiles/controller.cfg).
GAMEPAD_MAP = ("0:22,0:-31,1:21,1:-32,2:20,2:-33,3:19,3:-34,4:107,4:108,4:66,5:104,5:106,5:-35,5:-47,5:-37,5:40,"
               "6:99,6:42,7:96,7:41,8:-23,8:43,9:-24,9:38,10:-29,10:39,11:-30,11:37,12:103,12:44,13:102,13:55,"
               "16:-1,16:32,17:-2,17:29,18:-3,18:47,19:-4,19:51,32:97,32:100,32:111,")
# InputMap's function commands (NUM_N64_BUTTONS = 16).
SAVE_SLOT, LOAD_SLOT, FAST_FORWARD = 21, 22, 26
F_KEYS = {"F2": 132, "F4": 134, "F6": 136}


def profile(name):
    with open(os.path.join(HOTKEYS, name + ".json"), encoding="utf-8") as f:
        return json.load(f)


def m64_rule(file, mode=None):
    rules = [r for r in profile("mupen64plus-fz").get("provision", [])
             if r.get("file") == file and (mode is None or r.get("mode") == mode)]
    assert len(rules) == 1, (file, mode)
    return rules[0]


class M64PlusFz(util.TestCase):
    def test_actions_and_drivers(self):
        """F2 saves on its down, F4 loads from one down that looks held (repeat 10), F6 is held while
        fast forward is on (a tap would be on and off at once); no rewind; quit is the system exit."""
        a = profile("mupen64plus-fz")["actions"]
        self.assertEqual(a["save_state"], {"driver": "key", "key": "F2"})
        self.assertEqual(a["load_state"], {"driver": "key", "key": "F4", "repeat": 10})
        self.assertEqual(a["fast_forward"], {"driver": "key_hold", "key": "F6"})
        self.assertEqual(a["rewind"], {"driver": "none"})
        self.assertEqual(a["quit"], {"driver": "exit"})
        self.assertEqual(a["disc_next"], {"driver": "none"})
        self.assertNotIn("repeat", a["save_state"])   # every down saves again

    def test_profile_is_the_default_plus_the_hotkeys(self):
        """The default pad controls untouched, and each action's key on its command, on keys the
        default profile leaves free (one keycode drives one command)."""
        r = m64_rule(M64_CFG)
        self.assertEqual((r["format"], r["assign"], r["section"], r["mode"]), ("ini", "=", "Thimsy", "add"))
        self.assertEqual(r["template"], "[Thimsy]\n")
        self.assertEqual(r["mkdir"], 2)   # files/ too, after a Clear Data (hkfirst53)
        self.assertEqual(r["values"], {"map": GAMEPAD_MAP + "21:132,22:134,26:136,", "deadzone": 0,
                                       "sensitivity_x": 100, "sensitivity_y": 100})
        used = {int(p.split(":")[1]) for p in GAMEPAD_MAP.rstrip(",").split(",")}
        self.assertFalse(used & set(F_KEYS.values()))
        a = profile("mupen64plus-fz")["actions"]
        pairs = r["values"]["map"].rstrip(",").split(",")
        for action, cmd in (("save_state", SAVE_SLOT), ("load_state", LOAD_SLOT), ("fast_forward", FAST_FORWARD)):
            self.assertIn(f"{cmd}:{F_KEYS[a[action]['key']]}", pairs, action)

    def test_map_matches_the_button_maps_copy(self):
        """The Button Map's embedded "Android Gamepad" (NanoButtonMapReaders.cpp kM64BuiltIn) is the
        same map, so the Thimsy profile shows the same pad controls."""
        text, = units.nano_sources(["NanoButtonMapReaders.cpp"], util.thimsy_patch(text=True))
        if text is None:
            self.skipTest("neither the AOSP tree nor the patch has NanoButtonMapReaders.cpp")
        m = re.search(r'\{"Android Gamepad",\s*((?:"[^"]*"\s*)+)\}', text)
        self.assertTrue(m)
        self.assertEqual("".join(re.findall(r'"([^"]*)"', m[1])), GAMEPAD_MAP)

    def test_profile_choice_only_when_unset_and_there(self):
        """controllerProfile1 set only when missing ("" turns the controller off, and a profile the
        user picked stays), and only once the Thimsy section is in controller.cfg."""
        r = m64_rule(M64_PREFS, "ifUnset")
        self.assertEqual((r["format"], r["type"], r["mode"]), ("xml_prefs", "string", "ifUnset"))
        # hkfirst53: made when missing (a first launch after an install or a Clear Data), as Android
        # writes an empty preferences file; only once the profile is there (requires, checked first).
        self.assertEqual(r["template"], "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n</map>\n")
        self.assertIs(r["mkdir"], True)
        self.assertEqual(r["values"], {"controllerProfile1": "Thimsy"})
        self.assertEqual(r["requires"], {"file": M64_CFG, "line": "[Thimsy]"})
        rules = profile("mupen64plus-fz")["provision"]
        self.assertLess(rules.index(m64_rule(M64_CFG)), rules.index(r))   # the profile first
        # padmerge56: players 1-4 on the slot devices, no shared controller, and the virtual
        # keyboard Thimsy's hotkeys come from is player 1's too (test_padmerge56_fix_r5_prov.py).
        player_rules = [r for r in rules if r.get("mode") == "onceIfDefault"]
        self.assertTrue(all(r["always"] for r in player_rules))
        values = {}
        for r in player_rules:
            values.update(r["values"])
        self.assertIn("playerMap", values)
        self.assertEqual(values["controllerProfile2"], "Thimsy")
        self.assertEqual(values["inputShareController"], "false")
        self.assertNotIn("inject_device", profile("mupen64plus-fz"))

    def test_the_profile_is_made_whenever_a_player_gets_it(self):
        """With Universal Hotkeys off only the "always" rules run. A rule that then gives a player the
        "Thimsy" profile needs it made before, or that player has no controller."""
        rules = profile("mupen64plus-fz")["provision"]
        for run in (rules, [r for r in rules if r.get("always")]):
            made = False
            for r in run:
                made = made or (r["file"], r.get("section"), r["mode"]) == (M64_CFG, "Thimsy", "add")
                named = [k for k, v in r["values"].items() if k.startswith("controllerProfile") and v == "Thimsy"]
                self.assertTrue(made or not named, named)
            self.assertTrue(made)

    def test_note_names_the_profile(self):
        self.assertIn('"Thimsy"', profile("mupen64plus-fz")["note"])


class ScummVM(util.TestCase):
    def test_quick_save_and_load_on_slot_9(self):
        """Alt+9 saves and Ctrl+9 loads: slot 9 in SCUMM and AGOS games, Kyra's hidden quick slot."""
        a = profile("scummvm")["actions"]
        self.assertEqual(a["save_state"], {"driver": "key", "key": "9", "mods": ["ALT"]})
        self.assertEqual(a["load_state"], {"driver": "key", "key": "9", "mods": ["CTRL"]})

    def test_one_modifier_only(self):
        """ScummVM's engines match the modifiers exactly (KeyState::hasFlags)."""
        a = profile("scummvm")["actions"]
        for action in ("save_state", "load_state"):
            self.assertEqual(len(a[action]["mods"]), 1, action)
            self.assertNotIn("SHIFT", a[action]["mods"], action)
            self.assertNotIn("repeat", a[action], action)

    def test_rest_unchanged(self):
        a = profile("scummvm")["actions"]
        self.assertEqual(a["fast_forward"], {"driver": "key_toggle", "key": "F", "mods": ["CTRL"]})
        self.assertEqual(a["quit"], {"driver": "key", "key": "Q", "mods": ["CTRL"], "then": "exit", "timeout_ms": 3000})
        self.assertEqual(a["rewind"], {"driver": "none"})
        self.assertEqual(a["disc_next"], {"driver": "none"})

    def test_no_scummvm_ini_rule(self):
        """The user's own keymaps stay: nothing is written to scummvm.ini."""
        self.assertNotIn("provision", profile("scummvm"))

    def test_note_says_which_games(self):
        note = profile("scummvm")["note"]
        self.assertIn("slot 9", note)
        self.assertIn("LucasArts", note)

    def test_docs_say_other_games_may_read_a_plain_9(self):
        """Engines without quick save keys read the digit as a plain 9 (a menu or dialogue choice in
        Ultima 8, Might and Magic, Humongous games...); the docs must not say the keys do nothing."""
        note = profile("scummvm")["note"]
        self.assertIn("plain 9", note)
        row = next(l for l in util.slurp(os.path.join(util.ROOT, "HOTKEYS.md"), text=True).splitlines()
                   if l.startswith("| ScummVM "))
        self.assertIn("plain 9", row)
        self.assertNotIn("does nothing", row)


class M64PlusFzDocs(util.TestCase):
    def test_delete_or_rename_warning(self):
        """Deleting or renaming "Thimsy" in the app leaves player 1 on a profile that isn't there (no
        controller) until Nano next adds it back: HOTKEYS.md and the decision say so."""
        row = next(l for l in util.slurp(os.path.join(util.ROOT, "HOTKEYS.md"), text=True).splitlines()
                   if l.startswith("| M64Plus FZ "))
        self.assertIn("delete or rename", row)
        decisions = util.slurp(os.path.join(util.ROOT, "OWNER_DECISIONS_45.md"), text=True)
        sec = decisions[decisions.index("### m64hk53-2"):decisions.index("### m64hk53-3")]
        self.assertIn("delete or rename", sec)

    def test_fast_forward_repeat_noted(self):
        """F6 held repeats about 20 times a second inside the app (Android's key repeat): noted."""
        row = next(l for l in util.slurp(os.path.join(util.ROOT, "HOTKEYS.md"), text=True).splitlines()
                   if l.startswith("| M64Plus FZ "))
        self.assertIn("repeat", row)


class Ppsspp(util.TestCase):
    def test_button_preference_left_alone(self):
        """Owner 2026-12-16 ("no leave it as it was before"): PPSSPP keeps its own confirm button."""
        self.assertNotIn("ButtonPreference", json.dumps(profile("ppsspp")))


class Engine(util.TestCase):
    def test_provisioning(self):
        """The M64Plus FZ rules as Nano applies them (m64_provision_test.cpp)."""
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        patch = util.thimsy_patch(text=True)
        rels = ("NanoHotkeys.h", "NanoHotkeys.cpp", "NanoHotkeyCombo.h", "NanoJson.h", "NanoJson.cpp",
                "NanoProvisionFile.h", "NanoProvisionFile.cpp", "NanoHotkeysRun.cpp")
        work = self.path("src")
        os.makedirs(work)
        for rel, text in zip(rels, units.nano_sources(rels, patch)):
            if text is None:
                self.skipTest(f"neither the AOSP tree nor the patch has {rel}")
            with open(os.path.join(work, rel), "w", encoding="utf-8") as f:
                f.write(text)
        exe = self.path("m64provision")
        stubs = os.path.join(FIXTURE, "stubs")
        self.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Werror", "-I", stubs, "-I", units.GTEST, "-I", work,
                                os.path.join(FIXTURE, "m64_provision_test.cpp"), os.path.join(work, "NanoHotkeys.cpp"),
                                os.path.join(work, "NanoJson.cpp"), os.path.join(work, "NanoProvisionFile.cpp"),
                                os.path.join(work, "NanoHotkeysRun.cpp")]
                              + util.nano_rust(work) + ["-o", exe], timeout=300))
        apps = self.path("apps")
        os.makedirs(apps)
        env = dict(os.environ, THIMSY_HOTKEYS=HOTKEYS, THIMSY_WORK=os.path.realpath(apps))
        proc = self.assertOk(util.run([exe], env=env))
        self.assertRegex(proc.stdout, r"\n\d+ tests, 0 failed\n$")
        for name in ("ProfileMadeWithItsFolder", "FilesFolderMadeToo", "NoAppFolderNothingMade", "WithoutMkdirNoFolderNoFile",
                     "UsersProfilesStayByteForByte", "UsersThimsyMapStays", "ProfileChosenOnlyWhenUnsetAndThere",
                     "UsersProfileChoiceStays", "PrefsMadeWhenMissing", "NoProfileNoPrefsMade", "ProfileDeletedIsAddedBack",
                     "NewFolderAndFileTakeTheAppsLabel", "EditedFileTakesTheFoldersLabel",
                     "FolderThatCantBeLabelledIsRemoved", "FileThatCantBeLabelledIsStillMade",
                     "FullDiskKeepsTheOldFile"):
            self.assertIn("[       OK ] M64Provision." + name + "\n", proc.stdout)
        self.assertFalse(re.search(r"FAILED", proc.stdout))
