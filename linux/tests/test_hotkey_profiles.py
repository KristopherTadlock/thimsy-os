# SPDX-License-Identifier: MIT
"""Linux's hotkey profiles (DECISIONS.md CU-W40-D2-1): linux/tools/hotkey_profiles.py's merge of
mods/hotkeys/linux/<id>.json onto the shared mods/hotkeys/<id>.json, the profiles the image ships
(every Linux emulator definition has one, or the "*" fallback), and the packaging: build.sh archives
mods/hotkeys for the thimsy-hotkeys package, and Android's installer never reads the linux/ folder.

Standard library only. Nothing here builds or runs a program but the tool itself.

    python3 -B -I -m unittest discover -s tests -t . -p test_hotkey_profiles.py   (from linux/)
"""
from __future__ import annotations

import json
import os
import re
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
REPO = LINUX.parent
sys.path.insert(0, str(LINUX / "tools"))

import hotkey_profiles as hp  # noqa: E402

BASE = REPO / "mods" / "hotkeys"
OVERLAY = BASE / "linux"
DEFS = REPO / "mods" / "emulators"
RA_MENU_COMBO = "input_menu_toggle_gamepad_combo"
# Thimsy's shaders as the retroarch package installs them (SYNC56, owner54-6; test_retroarch.py).
SHIPPED_SHADERS = "/usr/share/retroarch/shaders/shaders_glsl/thimsy/"
SHIPPED_PRESET = SHIPPED_SHADERS + "thimsy-border.glslp"


def _write(d: Path, name: str, obj) -> None:
    (d / name).write_text(json.dumps(obj), encoding="utf-8")


class ShippedProfiles(unittest.TestCase):
    def setUp(self):
        self.profiles = hp.build(str(BASE), str(OVERLAY))

    @staticmethod
    def definitions():
        return [json.loads(f.read_text(encoding="utf-8")) for f in sorted(DEFS.glob("*.json"))]

    def test_every_linux_definition_has_a_profile(self):
        served = {d: n for n, p in self.profiles.items() for d in p.get("definitions", [])}
        fallback = [n for n, p in self.profiles.items() if "*" in p.get("packages", [])]
        self.assertEqual(fallback, ["fallback.json"])
        for f in sorted(DEFS.glob("*.json")):
            definition = json.loads(f.read_text(encoding="utf-8"))["id"]
            with self.subTest(definition=definition):
                # padd picks the profile by its id, else by its "definitions" list.
                self.assertTrue(definition in served or f"{definition}.json" in self.profiles,
                                f"{definition} would fall to the fallback profile")

    def test_only_profiles_with_a_linux_file_ship(self):
        self.assertEqual(sorted(self.profiles),
                         sorted(p.name for p in OVERLAY.glob("*.json")))

    def test_every_rule_writes_a_file_its_emulator_reads(self):
        # A rule for Android's file, or another emulator's, never reaches the player.
        homes = {d["id"]: d.get("config", {}).get("home") for d in self.definitions()}
        for name, p in self.profiles.items():
            for rule in p.get("provision", []):
                with self.subTest(profile=name, file=rule["file"]):
                    self.assertTrue(hp._clean(rule["file"]))
                    self.assertTrue(any(rule["file"].startswith(homes[d] + "/") for d in p["definitions"] if homes[d]))

    def test_every_launch_finds_its_emulators_rules(self):
        # Nano picks the rules by package, padd the profile by definition. Nano's name for a Linux
        # emulator is its definition's first package, else "emu:<id>" (Launcher.cpp definitionId): one
        # the profile does not list gets no rules at its launch, and has them written while it runs.
        # RetroArch's cores start through retroarch.json (planFor), whose package the profile lists.
        definitions = {d["id"]: d for d in self.definitions()}
        for name, p in self.profiles.items():
            if not p.get("provision"):
                continue
            for d in p["definitions"]:
                definition = definitions[d]
                if definition["kind"] == "retroarch" and d != "retroarch":
                    continue
                with self.subTest(profile=name, definition=d):
                    launched = (definition.get("packages") or ["emu:" + d])[0]
                    self.assertIn(launched, p["packages"])

    def test_no_shared_provision_state_leaks(self):
        # SYNC54 slices 3-4: the shared rules' Android state must not reach Linux through an
        # overlay merge -- no ${sdcard}/${azahar} paths, no "always" rule (PPSSPP's
        # ExternalDisplay is Android's Dual Screen default; Linux routing is the session's),
        # and no freeKey binds (Azahar has no Linux profile). The one stickClicks rule is SeedlessDS's.
        # SYNC56 (owner54-6): "always" and "requires" only on a rule set once ("mode": "once" or
        # "onceFile"), the sharp bilinear defaults, and a "requires" only on a file the image installs
        # (the retroarch package's Thimsy shaders), never on a user's or Android's file.
        for name, p in self.profiles.items():
            blob = json.dumps(p)
            for bad in ("${sdcard}", "${azahar}", "ExternalDisplay", "freeKey",
                        "/data/data/", "/storage/emulated/", "GammaShader"):
                with self.subTest(profile=name, bad=bad):
                    self.assertNotIn(bad, blob)
            for rule in p.get("provision", []):
                with self.subTest(profile=name, file=rule.get("file")):
                    # OA-86: the players' bindings too, written once where still the emulator's default.
                    once = rule.get("mode") in ("once", "onceIfDefault") or rule.get("onceFile") is True
                    # SeedlessDS alone has L3 and R3 on Linux (CU-ARCD-21): swap, and the other layout.
                    sticks = name == "seedlessds.json" and rule.get("values") == {"s_4": "106", "s_5": "107"}
                    self.assertEqual(rule.get("stickClicks", False), sticks)
                    self.assertEqual("while" in rule, sticks)   # not over Nano's moved screens (CU-DS-SIDE-DEFAULT)
                    if not once:
                        # SeedlessDS's _AnalogTriggers and its L3 and R3 are the repeated "always" rules
                        # Linux keeps (parity-17): settings both builds read, no Dual Screen defaults.
                        if not sticks and (name != "seedlessds.json" or rule.get("values") != {"_AnalogTriggers": "true"}):
                            self.assertNotIn("always", rule)
                        self.assertNotIn("requires", rule)
                    if "requires" in rule:
                        self.assertTrue(rule["requires"]["file"].startswith(SHIPPED_SHADERS), rule["requires"])

    def test_ppsspp_provision_is_controls_and_shader(self):
        # Slice 4's non-leak pin: Linux PPSSPP gets the F-key binds in its own controls.ini,
        # never the shared ppsspp.ini ExternalDisplay rule. CU-BORDER-DEFAULT: Thimsy's border
        # shader, which the ppsspp package installs, as the first post-shader, once.
        rules = self.profiles["ppsspp.json"]["provision"]
        self.assertEqual([r["file"] for r in rules],
                         ["/storage/.config/ppsspp/PSP/SYSTEM/controls.ini",
                          "/storage/.config/ppsspp/PSP/SYSTEM/ppsspp.ini",
                          "/storage/.config/ppsspp/PSP/SYSTEM/ppsspp.ini",
                          "/storage/.config/ppsspp/PSP/SYSTEM/controls.ini"])
        self.assertNotIn("template", rules[0])   # PPSSPP's own defaults until it writes the file
        shader = rules[1]
        self.assertEqual(shader["format"], "ini")
        self.assertEqual(shader["section"], "PostShaderList")
        self.assertEqual(shader["mode"], "once")
        self.assertIs(shader["always"], True)
        self.assertEqual(shader["values"], {"PostShader1": "ThimsyBorder"})
        self.assertNotIn("template", shader)   # as Android's: PPSSPP makes ppsspp.ini itself
        self.assertNotIn("ExternalDisplay", json.dumps(rules))
        # Android's rule on Linux's file, with the shader the Linux image adds to PPSSPP's own.
        android = [r for r in json.loads((BASE / "ppsspp.json").read_text(encoding="utf-8"))["provision"]
                   if r.get("mode") == "once"]
        self.assertEqual(len(android), 1)
        self.assertEqual({k: v for k, v in android[0].items() if k not in ("file", "values")},
                         {k: v for k, v in shader.items() if k not in ("file", "values")})
        self.assertEqual(android[0]["values"], {"PostShader1": "UpscaleSharpBilinear"})

    def test_ppsspp_shoulders_are_the_ones_sdl_sends(self):
        # CU-ARCD-PAD-MENUS-3: PPSSPP's default map had the PSP's L and R on button codes its SDL build
        # never sends. gpl/patches/ppsspp 0001 corrects the default; a controls.ini PPSSPP saved with the
        # old one (it writes every key) is corrected once, and only where it still says exactly that.
        patch, = (LINUX / "gpl/patches/ppsspp").glob("0001-*.patch")
        text = patch.read_text(encoding="utf-8")
        codes = {"NKCODE_BUTTON_5": "192", "NKCODE_BUTTON_6": "193",       # Common/Input/KeyCodes.h
                 "NKCODE_BUTTON_7": "194", "NKCODE_BUTTON_8": "195"}
        rule, = [r for r in self.profiles["ppsspp.json"]["provision"] if r["mode"] == "onceIfDefault"]
        self.assertEqual((rule["format"], rule["section"]), ("ini", "ControlMapping"))
        self.assertIs(rule["always"], True)
        self.assertIs(rule["onlyDefaults"], True)   # a cleared L, or a file without the section, is left alone
        self.assertNotIn("template", rule)   # a new install gets the corrected default itself
        self.assertEqual(sorted(rule["values"]), ["L", "R"])
        for key, name, keyboard in (("L", "CTRL_LTRIGGER", "1-45"), ("R", "CTRL_RTRIGGER", "1-51")):
            was, = re.findall(r"^-\t\{%s +, (\w+)\},$" % name, text, re.M)
            now, = re.findall(r"^\+\t\{%s +, (\w+)\},$" % name, text, re.M)
            self.assertEqual(rule["defaults"][key], ["%s,10-%s" % (keyboard, codes[was])])
            self.assertEqual(rule["values"][key], "%s,10-%s" % (keyboard, codes[now]))
        # By position, as Nano's Button Map reads the same codes: 192 is the right shoulder.
        self.assertTrue(rule["values"]["L"].endswith("-193") and rule["values"]["R"].endswith("-192"))
        reader = (REPO / "nano/NanoButtonMapReaders.cpp").read_text(encoding="utf-8")
        self.assertIn("case 192: return sdlInputs(Sdl::RShoulder);", reader)
        self.assertIn("case 193: return sdlInputs(Sdl::LShoulder);", reader)

    def test_ppsspp_does_not_offer_a_download(self):
        # CU-IMAGE-APPS-4: with a version string PPSSPP looks for a newer one, and its banner's
        # Download button opens nothing on the image, which PPSSPP is updated with. Once: the user's
        # own choice stays. The recipe gives the version, so the two belong together.
        rule, = [r for r in self.profiles["ppsspp.json"]["provision"] if r.get("section") == "General"]
        self.assertEqual({k: v for k, v in rule.items() if k != "file"},
                         {"format": "ini", "section": "General", "mode": "once", "always": True,
                          "values": {"CheckForNewVersion": "False"}})
        self.assertNotIn("CheckForNewVersion", (BASE / "ppsspp.json").read_text(encoding="utf-8"))
        mk = (REPO / "linux/package/ppsspp/ppsspp.mk").read_text(encoding="utf-8")
        self.assertIn("PPSSPP_PRE_CONFIGURE_HOOKS += PPSSPP_SET_VERSION\n", mk)

    def _once_rule(self, name):
        """The Linux profile's sharp bilinear rule and Android's (not YabaSanshiro 2's player 1 rule,
        padmerge56's other "once" one: Linux's frontend reads the player from the device, OA-86)."""
        rule, = [r for r in self.profiles[name]["provision"] if r.get("mode") == "once"]
        android, = [r for r in json.loads((BASE / name).read_text(encoding="utf-8"))["provision"]
                    if r.get("mode") == "once" and "pref_player1_inputdevice" not in r["values"]]
        self.assertEqual(rule["mode"], "once")
        self.assertIs(rule["always"], True)
        return rule, android

    def test_yabasanshiro2_sharp_bilinear_once(self):
        # CU-SYNC56-9: Android's filter (7, a custom shader) and preset, under the Linux frontend's own
        # keys. The template makes the ini before the first game: the frontend writes its defaults only
        # when there is none (tools/yabasanshiro2/linux/main.cpp writeFileIfAbsent).
        rule, android = self._once_rule("yabasanshiro2.json")
        home = json.loads((DEFS / "yabasanshiro2.json").read_text(encoding="utf-8"))["config"]
        self.assertEqual(rule["file"], home["main"])
        self.assertEqual((rule["format"], rule["assign"]), ("ini", "="))
        self.assertNotIn("section", rule)
        self.assertTrue(rule["template"].startswith("#"))
        self.assertNotIn("mkdir", rule)   # S00base makes the folder (CU-REVIEW-3)
        self.assertEqual(rule["requires"], {"file": SHIPPED_PRESET, "contains": "shader0"})
        self.assertEqual(rule["values"], {"filter": android["values"]["pref_filter"], "custom_shader": SHIPPED_PRESET})
        config = (REPO / "tools" / "yabasanshiro2" / "linux" / "yaba_linux_config.h").read_text(encoding="utf-8")
        for key in rule["values"]:
            self.assertIn('key == "%s"' % key, config)

    def test_joey64_sharp_bilinear_once(self):
        # Android's rule on the same relative path under Joey64's root. mkdir 3: on the first game's
        # launch joey64, files and video are not there yet (joey64-run seeds after Nano's rules).
        rule, android = self._once_rule("joey64.json")
        home = json.loads((DEFS / "joey64.json").read_text(encoding="utf-8"))["config"]["home"]
        self.assertEqual(rule["file"],
                         home + android["file"][len("/data/data/com.joeysretro.joey64"):])
        self.assertEqual(rule["mkdir"], 3)
        # Linux adds the renderer: GLideN64 until parallel-RDP is fast enough (CU-JOEY64-LINUX-DEFAULT-GL).
        self.assertEqual(rule["values"], {**android["values"], "renderer": "gliden64"})
        self.assertEqual({k: v for k, v in rule.items() if k not in ("file", "mkdir", "values")},
                         {k: v for k, v in android.items() if k not in ("file", "mkdir", "values")})

    def test_scummvm_quick_slot_9_reaches_linux(self):
        # m64hk53's ScummVM half: Alt+9 saves, Ctrl+9 loads (quick slot 9), with the note.
        # The Linux overlay only adds "menu", so these flow from the shared profile; padd's
        # router delivering them is hotkey_router_test's.
        p = self.profiles["scummvm.json"]
        self.assertEqual(p["actions"]["save_state"], {"driver": "key", "key": "9", "mods": ["ALT"]})
        self.assertEqual(p["actions"]["load_state"], {"driver": "key", "key": "9", "mods": ["CTRL"]})
        self.assertIn("quick save slot 9", p["note"])
        self.assertNotIn("provision", p)

    def test_every_rule_can_run_before_a_first_game(self):
        # The launch-time run only takes rules under the HotkeyPaths seam's roots: a rule elsewhere
        # (Joey64's, before the second root) would wait for the next background run.
        with open(os.path.join(REPO, "nano", "platform", "linux", "HotkeyPaths.cpp"), encoding="utf-8") as f:
            body = re.search(r"hotkeyLaunchRoots\(\) \{ return \{(.*?)\}; \}", f.read()).group(1)
        roots = tuple(re.findall(r'"([^"]+)"', body))
        self.assertTrue(roots and all(r.endswith("/") for r in roots), roots)
        files = [(name, rule["file"]) for name, p in self.profiles.items() for rule in p.get("provision", [])]
        self.assertIn(("joey64.json", "/storage/.local/share/joey64/files/video/all.json"), files)
        for name, file in files:
            self.assertTrue(file.startswith(roots), (name, file))

    def test_retroarch_cfg_is_made_before_the_first_game(self):
        # Slice 3: the launch-time run (hotkeyLaunchRoots) can make retroarch.cfg with the
        # binds; a partial cfg is RetroArch's normal override form. Flycast's and PPSSPP's
        # files are deliberately not made (the shipped /etc mapping, PPSSPP's defaults).
        rule, = [r for r in self.profiles["retroarch.json"]["provision"] if r.get("mode") == "add"]
        self.assertEqual(rule["file"], "/storage/.config/retroarch/retroarch.cfg")
        self.assertIs(rule["mkdir"], True)
        self.assertTrue(rule["template"].startswith("#"))

    def test_retroarch_sharp_bilinear_once(self):
        # SYNC56 (owner54-6): shaders on once in retroarch.cfg (after the hotkey rule that makes the
        # file), and the global GLSL preset made once in RetroArch's config folder, naming Thimsy's
        # preset the retroarch package installs. No .slangp: Linux RetroArch runs the gl driver.
        add, _menu, _viewer, _shots, once, glslp, _players = self.profiles["retroarch.json"]["provision"]
        self.assertEqual(add["mode"], "add")
        self.assertEqual(once["file"], "/storage/.config/retroarch/retroarch.cfg")
        self.assertEqual((once["format"], once["mode"]), ("retroarch_cfg", "once"))
        self.assertEqual(once["values"], {"video_shader_enable": "true"})
        self.assertEqual(glslp["file"], "/storage/.config/retroarch/config/global.glslp")
        self.assertIs(glslp["onceFile"], True)
        self.assertIs(glslp["mkdir"], True)
        for rule in (once, glslp):
            self.assertIs(rule["always"], True)
            self.assertEqual(rule["requires"], {"file": SHIPPED_PRESET, "contains": "shader0"})
        self.assertEqual(glslp["template"], '#reference "%s"\n' % SHIPPED_PRESET)
        blob = json.dumps(self.profiles["retroarch.json"])
        self.assertNotIn(".slangp", blob)
        # The preset is one the image ships: Android's own file (mods/shaders/thimsy), which the
        # retroarch package installs at SHIPPED_PRESET (test_retroarch.py ThimsyShaders), and it has a
        # shader0 for "requires" to find.
        self.assertIn("shader0", (REPO / "mods" / "shaders" / "thimsy" / "thimsy-border.glslp")
                      .read_text(encoding="utf-8"))

    def test_retroarch_menu_combo_is_l1_r1_start_select_once(self):
        """CU-ARCD-RA-MENU: RetroArch's value 3, once, in a file that has none, RetroArch's own none (0) or
        L3 + R3 (2), or the 7 Nano itself put there; and the right button (the printed A) confirms in its
        menu, where RetroArch's own default is the bottom one. The user's pick after that stays, None
        included. What the rule does to a file: tests/unit/test_ra_menu_combo.py. Android has no such rule."""
        header = (REPO / "nano/NanoProvisionFile.h").read_text(encoding="utf-8")
        moved = re.search(r'kRaMovedDefault = "([^"]+)"', header).group(1)
        provision = self.profiles["retroarch.json"]["provision"]
        rule = provision[1]   # after the rule that makes retroarch.cfg
        cfg = json.loads((DEFS / "retroarch.json").read_text(encoding="utf-8"))["config"]["main"]
        want = {"file": cfg, "format": "retroarch_cfg", "mode": "onceIfDefault", "always": True,
                "defaults": {RA_MENU_COMBO: ["0", "2", moved], "menu_swap_ok_cancel_buttons": ["true"]},
                "values": {RA_MENU_COMBO: "3", "menu_swap_ok_cancel_buttons": "false"}}
        self.assertEqual(rule, want)
        # The first boot's file has them too.
        for key, value in want["values"].items():
            self.assertIn('\n%s = "%s"\n' % (key, value), provision[0]["template"])

    # ---- the players' bindings, written once by device name (OA-86, player_slots_plan.md 15 and 19) ----

    @staticmethod
    def padd_name(n):
        return "Thimsy Gamepad" if n == 1 else "Thimsy Player %d" % n

    def _player_rules(self, name):
        rules = [r for r in self.profiles[name].get("provision", []) if r.get("mode") == "onceIfDefault"
                 and RA_MENU_COMBO not in r.get("values", {})]
        for r in rules:
            self.assertIs(r["always"], True)     # with Universal Hotkeys off too
            self.assertNotIn("requires", r)
            if "values" in r:   # what Nano's validRule asks: a list of defaults for each value
                self.assertEqual(sorted(r["defaults"]), sorted(r["values"]))
                self.assertTrue(all(isinstance(d, list) for d in r["defaults"].values()))
        return rules

    def test_the_names_are_padds(self):
        spec = (LINUX / "src/thimsy-padd/src/core/PadSpec.h").read_text(encoding="utf-8")
        header = (REPO / "libthimsy/include/thimsy/padd_protocol.h").read_text(encoding="utf-8")
        self.assertIn('kPadName = "%s"' % self.padd_name(1), spec)
        self.assertIn('kPlayerNamePrefix = "Thimsy Player "', header)

    def test_retroarch_reserves_each_port_by_name(self):
        """All 16 ports (Android's RetroArch build has 8), each reserved for its player's device by name alone:
        the devices share one vid:pid, and RetroArch takes a "vid:pid name" value by its ids."""
        rule, = self._player_rules("retroarch.json")
        cfg = json.loads((DEFS / "retroarch.json").read_text(encoding="utf-8"))["config"]["main"]
        self.assertEqual((rule["file"], rule["format"]), (cfg, "retroarch_cfg"))
        want = {"input_max_users": "16"}
        for n in range(1, 17):
            want["input_player%d_reserved_device" % n] = self.padd_name(n)
            want["input_player%d_device_reservation_type" % n] = "1"   # preferred, as on Android
            want["input_player%d_analog_dpad_mode" % n] = "1"   # the left stick is the d-pad; player 1's too, below
        self.assertEqual(rule["values"], want)
        # What counts as nobody's choice: RetroArch's own defaults (configuration.c; 8 users in a retroarch.cfg
        # RetroArch saved), and any "vid:pid name" reservation, which the launcher wrote at every start before
        # the players had devices of their own. Left there, a port waits for a pad that no game sees.
        header = (REPO / "nano/NanoProvisionFile.h").read_text(encoding="utf-8")
        ids = re.search(r'kPadIdsDefault = "([^"]+)"', header).group(1)
        for k, d in rule["defaults"].items():
            self.assertEqual(d, ["", ids] if k.endswith("reserved_device") else
                             ["8"] if k == "input_max_users" else ["0"], k)
        # Android's image ships player 1's in its retroarch.cfg (its Button Map fixture), so its rule has no line
        # for it; the Linux package ships none.
        shipped = REPO / ("nano/test/fixtures/buttonmap/retroarch/shipped/data/media/0/Android/data/"
                          "com.retroarch.aarch64/files/retroarch.cfg")
        self.assertIn('input_player1_analog_dpad_mode = "1"', shipped.read_text(encoding="utf-8"))
        self.assertFalse([k for k in rule["values"] if "joypad_index" in k])   # RetroArch's own, per run
        # Android's rule on the same keys: the same values but player 1's name and the 8 ports.
        android, = [r for r in json.loads((BASE / "retroarch.json").read_text(encoding="utf-8"))["provision"]
                    if r.get("mode") == "onceIfDefault"]
        for k, v in android["values"].items():
            if k in ("input_player1_reserved_device", "input_max_users", "android_input_disconnect_workaround"):
                continue
            self.assertEqual(rule["values"][k], v, k)
        # After the rule that makes retroarch.cfg.
        self.assertIs(self.profiles["retroarch.json"]["provision"][-1], rule)

    def test_mupen64plus_names_each_players_device(self):
        """input-sdl 2.6.0's config.c: mode 1 takes the SDL joystick with the section's "name", and a section
        without version 2 is deleted. The profile it then looks up is InputAutoCfg-thimsy.ini's."""
        rules = self._player_rules("mupen64plus-fz.json")
        cfg = json.loads((DEFS / "mupen64plus.json").read_text(encoding="utf-8"))["config"]["main"]
        self.assertEqual([r["section"] for r in rules], ["Input-SDL-Control%d" % n for n in range(1, 5)])
        for n, r in enumerate(rules, 1):
            self.assertEqual((r["file"], r["format"]), (cfg, "ini"))
            self.assertEqual(r["values"], {"version": "2.000000", "mode": "1", "name": '"%s"' % self.padd_name(n)})
            self.assertEqual(r["defaults"]["mode"], ["2"])   # fully automatic, its default
            self.assertEqual(r["defaults"]["name"], ['""'] + ['"%s"' % self.padd_name(i) for i in range(1, 5)])
        # The first makes the file, so a first game has its players; the others follow it.
        self.assertTrue(rules[0]["template"].startswith("#"))
        self.assertIs(rules[0]["mkdir"], True)
        self.assertFalse([r for r in rules[1:] if "template" in r])
        # Both of padd's names find the one profile: autoconfig.c takes a section whose every word is in the
        # device's name, and headers with nothing between them share what follows.
        ini = (LINUX / "package/mupen64plus/InputAutoCfg-thimsy.ini").read_text(encoding="utf-8")
        self.assertIn("\n[Thimsy Gamepad]\n[Thimsy Player]\nplugged = True\n", ini)

    def test_flycast_plugs_four_controllers_in(self):
        """Android's Flycast rule without its Android device ids: ports 2 to 4 hold a controller (0), not
        nothing (10). Which pad is which port is SDL's order, player 1 first (Launcher.h sdlDeviceOrder)."""
        rule, = self._player_rules("flycast.json")
        self.assertEqual(rule["file"], json.loads((DEFS / "flycast.json").read_text(encoding="utf-8"))["config"]["main"])
        android, = [r for r in json.loads((BASE / "flycast.json").read_text(encoding="utf-8"))["provision"]
                    if r.get("mode") == "onceIfDefault"]
        for part in ("defaults", "values"):
            self.assertEqual(rule[part], {k: v for k, v in android[part].items() if not k.startswith("maple_")})
        self.assertEqual((rule["format"], rule["section"]), (android["format"], android["section"]))

    def test_joey64_binds_players_1_to_4(self):
        """Android's two rules on Linux's files: the same buttons for padd's devices, and no question about a
        new controller. The descriptors are the seed's (mods/joey64/seed.sh, checked against padd's identity by
        test_joey64_first_run.py)."""
        players, ask = self._player_rules("joey64.json")
        android = [r for r in json.loads((BASE / "joey64.json").read_text(encoding="utf-8"))["provision"]
                   if r.get("mode") == "onceIfDefault"]
        root = json.loads((DEFS / "joey64.json").read_text(encoding="utf-8"))["config"]["home"]
        for here, there in zip((players, ask), android):
            self.assertEqual(here["file"], root + there["file"][len("/data/data/com.joeysretro.joey64"):])
        self.assertEqual({k: v for k, v in ask.items() if k not in ("file", "mkdir")},
                         {k: v for k, v in android[1].items() if k not in ("file", "mkdir")})
        self.assertEqual(len(players["players"]), 4)
        seed = (REPO / "mods/joey64/seed.sh").read_text(encoding="utf-8")
        for n, (here, there) in enumerate(zip(players["players"], android[0]["players"]), 1):
            self.assertEqual((here["buttons"], here["stick"]), (there["buttons"], there["stick"]))
            self.assertEqual(here["name"], self.padd_name(n))
            self.assertIn('"descriptor": "%s", "name": "%s"' % (here["descriptor"], here["name"]), seed)

    def test_the_other_emulators_have_no_player_rules(self):
        """PPSSPP, ScummVM and SeedlessDS play with player 1 alone (thimsy-padd's limits), and YabaSanshiro 2's
        frontend reads each player's number from the device."""
        for name in ("scummvm.json", "seedlessds.json", "yabasanshiro2.json", "fallback.json"):
            self.assertEqual(self._player_rules(name), [], name)
        for rule in self._player_rules("ppsspp.json"):   # its shoulders, not a player's device
            self.assertEqual(sorted(rule["values"]), ["L", "R"])

    def test_no_shared_profile_has_menu_row(self):
        # Android's Quick Menu has no "<Emulator> Menu" row: Back opens an app's menu there. Only a
        # Linux file may ask for it (NanoQuickEmuMenu.h reads it from the merged profile).
        for f in sorted(BASE.glob("*.json")):
            with self.subTest(profile=f.name):
                self.assertNotIn("menu_row", json.loads(f.read_text(encoding="utf-8")))

    def test_every_emulator_has_a_menu_row_or_a_reason(self):
        """CU-ARCD-PAD-MENUS-2: every emulator definition in the image has a menu action with a Quick Menu
        row, or a written reason why it has none: the program has no menu, or its menu has a way in of its
        own. A new one without any of them fails here."""
        self.assertEqual(hp.without_menu(str(OVERLAY), str(DEFS)), [])
        rows = {d for p in self.profiles.values() if p.get("menu_row") for d in p.get("definitions", [])}
        reasons = {key: {} for key in hp.MENU_REASONS}
        for f in OVERLAY.glob("*.json"):
            for key in hp.MENU_REASONS:
                reasons[key].update(json.loads(f.read_text(encoding="utf-8")).get(key, {}))
        self.assertEqual(rows, {"ppsspp", "flycast", "scummvm", "joey64", "seedlessds", "hakux"})
        self.assertEqual(set(reasons["no_menu"]), {"mupen64plus", "yabasanshiro2", "portmaster", "portmaster-gui", "cog"})
        self.assertEqual(set(reasons["menu_elsewhere"]), {"retroarch", "bsnes", "doublecherrygb", "gpsp",
                                                          "mednafen-psx-hw", "mednafen-saturn", "swanstation", "pocket-native"})
        for name, p in self.profiles.items():
            for key in hp.MENU_REASONS:   # for readers and tests, not shipped
                self.assertNotIn(key, p, name)

    def test_retroarch_has_no_menu_row(self):
        """CU-ARCD-RA-MENU, the owner's rule: the Quick Menu is not changed for RetroArch, whose menu has its
        own button combination and which Applications lists. The menu action stays, for thimsy-padd."""
        p = self.profiles["retroarch.json"]
        self.assertNotIn("menu_row", p)
        self.assertEqual(p["actions"]["menu"], {"driver": "retroarch_cmd", "command": "MENU_TOGGLE"})
        for d in sorted(DEFS.glob("*.json")):
            if json.loads(d.read_text(encoding="utf-8"))["kind"] == "retroarch":
                self.assertIn(d.stem, p["definitions"])

    def test_the_row_finds_each_emulators_profile(self):
        """nano/NanoQuickEmuMenu.h's rule on what the image ships: over a program Nano has its definition's
        first package in front, or "emu:<id>" with none (NanoFocus.h). Each with a row must reach the
        profile that serves it."""
        def profile_of(pkg):
            named = [p for p in self.profiles.values() if "*" not in p.get("packages", [])]
            if pkg.startswith("emu:"):
                own = [p for p in named if p["id"] == pkg[4:]]
                return (own + [p for p in named if pkg[4:] in p.get("definitions", [])] + [None])[0]
            return ([p for p in named if pkg in p.get("packages", [])] + [None])[0]
        for f in sorted(DEFS.glob("*.json")):
            d = json.loads(f.read_text(encoding="utf-8"))
            served, = [p for p in self.profiles.values() if d["id"] in p.get("definitions", [])]
            with self.subTest(definition=d["id"]):
                found = profile_of((d.get("packages") or ["emu:" + d["id"]])[0])
                self.assertEqual(found, served if "*" not in served.get("packages", []) else None)

    def test_the_menu_actions_are_the_emulators_own(self):
        """The key that opens each program's menu, from its pinned source: PPSSPP's
        Escape (VIRTKEY_PAUSE), Flycast's Tab (EMU_BTN_MENU), ScummVM's Ctrl+F5 (the global menu), Joey64's
        PauseMenu (Android's Back, mods/joey64/seed.sh), SeedlessDS's Escape and hakuX's."""
        key = lambda k, *mods: dict({"driver": "key", "key": k}, **({"mods": list(mods)} if mods else {}))
        # Flycast's Select opens and closes its menu by itself: L1 + R1 + Start + Select sends the key only where
        # Select stayed from it.
        want = {"ppsspp": key("ESCAPE"), "flycast": dict(key("TAB"), own_button="BUTTON_SELECT"), "scummvm": key("F5", "CTRL"),
                "joey64": key("BACK"), "seedlessds": key("ESCAPE"),
                "hakux": key("ESCAPE")}   # native/app/linux_keys.h
        self.assertEqual({p["id"]: p["actions"]["menu"] for p in self.profiles.values() if p.get("menu_row")}, want)
        # Each key is one thimsy-padd can press (a name it does not know makes the action do nothing).
        router = (LINUX / "src/thimsy-padd/src/core/HotkeyRouter.cpp").read_text(encoding="utf-8")
        for a in want.values():
            self.assertIn('{"%s", KEY_' % a["key"], router)
        self.assertIn('"PauseMenu": 4', (REPO / "mods/joey64/seed.sh").read_text(encoding="utf-8"))

    def test_every_menu_row_has_a_menu_action(self):
        for name, p in self.profiles.items():
            if "menu_row" in p:
                with self.subTest(profile=name):
                    self.assertIs(p["menu_row"], True)
                    self.assertIsInstance(p["actions"].get("menu"), dict)

    def test_every_action_has_a_driver(self):
        for name, p in self.profiles.items():
            for action, a in p["actions"].items():
                with self.subTest(profile=name, action=action):
                    self.assertIn("driver", a)

    def test_padd_knows_every_action_key_driver_and_command(self):
        """padd's own tables (HotkeyRouter.cpp): an action with a name it lacks sends nothing, and only
        its log says so."""
        src = (LINUX / "src/thimsy-padd/src/core/HotkeyRouter.cpp").read_text(encoding="utf-8")

        def table(name):
            body = re.search(r"constexpr KeyName %s\[\] = \{(.*?)\n\};" % name, src, re.S).group(1)
            return set(re.findall(r'\{"(\w+)", KEY_\w+\}', body))

        keys, mods = table("kKeyNames"), table("kModNames")
        drivers = set(re.findall(r'\{HotkeyAction::Driver::\w+, "(\w+)"\}', src))
        self.assertIn("exit", drivers)
        actions = {"save_state", "load_state", "fast_forward", "rewind", "quit", "disc_next", "menu"}
        for name, p in self.profiles.items():
            self.assertLessEqual(set(p["actions"]), actions, name)
            for action, shared in p["actions"].items():
                with self.subTest(profile=name, action=action):
                    a = shared.get("linux", shared)
                    self.assertIn(a["driver"], drivers)
                    self.assertIn(a.get("then", "none"), ("exit", "force_stop", "none"))
                    if a["driver"] == "key_sequence":
                        self.assertTrue(a["keys"])
                        self.assertLessEqual(set(a["keys"]), keys)
                    elif a["driver"] in ("key", "key_toggle", "key_hold"):
                        self.assertIn(a["key"], keys)
                    elif a["driver"] == "retroarch_cmd":
                        self.assertRegex(a["command"], r"\A[A-Z][A-Z0-9_]*( [ -~]+)?\Z")   # as the stage takes one
                    self.assertLessEqual(set(a.get("mods", [])), mods)

    def test_retroarch_and_ppsspp_bind_the_keys_they_are_sent(self):
        """The keys are the shared profile's, the binds are the Linux file's own copy: changed in one
        alone, the hotkey does nothing (Flycast, Mupen64Plus and Joey64: Standalones)."""
        p = self.profiles["retroarch.json"]
        binds, = [r["values"] for r in p["provision"] if r.get("mode") == "add"]
        a = p["actions"]
        eject, following, close = a["disc_next"]["keys"]
        self.assertEqual(eject, close)
        for bind, key in (("input_save_state", a["save_state"]["key"]), ("input_load_state", a["load_state"]["key"]),
                          ("input_toggle_fast_forward", a["fast_forward"]["key"]), ("input_rewind", a["rewind"]["key"]),
                          ("input_disk_eject_toggle", eject), ("input_disk_next", following)):
            self.assertEqual(binds[bind], key.replace("_", "").lower(), bind)
        p = self.profiles["ppsspp.json"]
        binds, = [r["values"] for r in p["provision"]
                  if r["section"] == "ControlMapping" and r["mode"] == "append"]   # not its shoulders
        for bind, action in (("Save State", "save_state"), ("Load State", "load_state"),
                             ("Fast-forward", "fast_forward"), ("Rewind", "rewind")):
            code = 130 + int(p["actions"][action]["key"][1:])   # PPSSPP counts keys as Android does: F1 is 131
            self.assertEqual(binds[bind].split(",")[0], "1-%d" % code, bind)

    def test_seedlessds_keeps_the_shared_rules_in_its_config_home(self):
        # parity-17 (CU-SEEDLESS-LINUX): the Linux frontend reads SeedlessDS 1.0.1's files, so the
        # shared rules ship as they are, each moved from the app's folder to the definition's
        # config.home; nothing but the path differs.
        shared = json.loads((BASE / "seedlessds.json").read_text(encoding="utf-8"))["provision"]
        linux = hp.build(str(BASE), str(OVERLAY), str(DEFS))["seedlessds.json"]
        self.assertEqual(linux["definitions"], ["seedlessds"])
        self.assertEqual(len(linux["provision"]), len(shared))
        for a, b in zip(shared, linux["provision"]):
            self.assertTrue(a["file"].startswith("/data/data/com.seedlessds.app/shared_prefs/"))
            self.assertEqual(b["file"], "/storage/.config/seedlessds/" + a["file"][len("/data/data/com.seedlessds.app/"):])
            self.assertEqual({k: v for k, v in a.items() if k != "file"}, {k: v for k, v in b.items() if k != "file"})
        self.assertNotIn("provision_paths", linux)
        home = json.loads((DEFS / "seedlessds.json").read_text(encoding="utf-8"))["config"]["home"]
        for rule in linux["provision"]:
            self.assertTrue(rule["file"].startswith(home + "/"), rule["file"])
        own = json.loads((OVERLAY / "seedlessds.json").read_text(encoding="utf-8"))
        self.assertEqual(sorted(own), ["actions", "definitions", "id", "menu_row", "provision_paths"])   # no copied rule

    def test_seedlessds_offers_its_menu_in_the_quick_menu(self):
        # parity-21 (CU-SEEDLESS-SCREENS-2): the Quick Menu's "SeedlessDS Menu" row runs the menu
        # action, Escape, which the frontend reads as Android's Back; the shared actions stay.
        linux = hp.build(str(BASE), str(OVERLAY), str(DEFS))["seedlessds.json"]
        self.assertIs(linux["menu_row"], True)
        self.assertEqual(linux["actions"]["menu"], {"driver": "key", "key": "ESCAPE"})
        self.assertEqual(linux["name"], "SeedlessDS")
        shared = json.loads((BASE / "seedlessds.json").read_text(encoding="utf-8"))["actions"]
        self.assertEqual(shared.pop("menu"), {"driver": "key", "key": "BACK"})   # Android's own way in
        for action, a in shared.items():
            self.assertEqual(linux["actions"][action], a)

    def test_the_tool_checks_the_shipped_files(self):
        self.assertEqual(hp.main(["--base", str(BASE), "--linux", str(OVERLAY), "--check"]), 0)
        self.assertEqual(hp.main(["--base", str(BASE), "--linux", str(OVERLAY), "--emulators", str(DEFS),
                                  "--check"]), 0)
        with tempfile.TemporaryDirectory() as out:
            self.assertEqual(hp.main(["--base", str(BASE), "--linux", str(OVERLAY), "--out", out]), 0)
            self.assertEqual(sorted(os.listdir(out)), sorted(self.profiles))


class MergeRules(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name) / "base"
        self.linux = self.base / "linux"
        self.linux.mkdir(parents=True)
        _write(self.base, "emu.json", {
            "id": "emu", "name": "Emu", "packages": ["com.emu"],
            "actions": {"quit": {"driver": "force_stop"}, "save_state": {"driver": "keyevent", "keys": ["F2"]}},
            "provision": [{"file": "/data/emu.ini", "format": "ini", "mode": "add"}],
        })

    def tearDown(self):
        self.tmp.cleanup()

    def test_actions_replace_or_add_and_android_provision_drops(self):
        _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu", "emu-core"],
                                        "actions": {"quit": {"driver": "exit"}, "menu": {"driver": "key", "key": "TAB"}}})
        p = hp.build(str(self.base), str(self.linux))["emu.json"]
        self.assertEqual(p["actions"]["quit"], {"driver": "exit"})
        self.assertEqual(p["actions"]["save_state"]["keys"], ["F2"])  # kept from the shared file
        self.assertIn("menu", p["actions"])
        self.assertNotIn("provision", p)
        self.assertEqual(p["definitions"], ["emu", "emu-core"])
        self.assertEqual(p["packages"], ["com.emu"])

    def test_linux_provision_replaces_the_shared(self):
        rule = {"file": "/storage/.config/emu.ini", "format": "ini", "mode": "add"}
        _write(self.linux, "emu.json", {"id": "emu", "provision": [rule]})
        self.assertEqual(hp.build(str(self.base), str(self.linux))["emu.json"]["provision"], [rule])

    def test_a_linux_only_profile_needs_a_name(self):
        _write(self.linux, "solo.json", {"id": "solo", "actions": {}})
        with self.assertRaises(hp.Error):
            hp.build(str(self.base), str(self.linux))
        _write(self.linux, "solo.json", {"id": "solo", "name": "Solo", "actions": {}})
        self.assertEqual(hp.build(str(self.base), str(self.linux))["solo.json"]["name"], "Solo")

    def test_bad_files_are_refused(self):
        for bad in ({"id": "emu", "packages": ["x"]},                    # an unknown member
                    {"id": "emu", "actions": {"quit": {"keys": []}}},    # an action with no driver
                    {"id": "emu", "definitions": "emu"},                 # not a list
                    {"id": "other"}):                                    # not named for its id
            with self.subTest(bad=bad):
                _write(self.linux, "emu.json", bad)
                with self.assertRaises(hp.Error):
                    hp.build(str(self.base), str(self.linux))

    def test_provision_paths_move_the_shared_rules(self):
        _write(self.base, "app.json", {
            "id": "app", "name": "App", "packages": ["com.app"], "actions": {},
            "provision": [{"file": "/data/data/com.app/shared_prefs/a.xml", "format": "xml_prefs", "always": True},
                          {"file": "/data/data/com.app/files/b.ini", "format": "ini"}]})
        move = {"/data/data/com.app/": "/storage/.config/app/"}
        _write(self.linux, "app.json", {"id": "app", "definitions": ["app"], "provision_paths": move})
        rules = hp.build(str(self.base), str(self.linux))["app.json"]["provision"]
        self.assertEqual([r["file"] for r in rules],
                         ["/storage/.config/app/shared_prefs/a.xml", "/storage/.config/app/files/b.ini"])
        self.assertIs(rules[0]["always"], True)   # everything else as shared
        # With the definitions: the folder must be under the served definition's config.home.
        emus = Path(self.tmp.name) / "emulators"
        emus.mkdir()
        _write(emus, "app.json", {"id": "app", "config": {"home": "/storage/.config/app"}})
        self.assertIn("app.json", hp.build(str(self.base), str(self.linux), str(emus)))
        _write(emus, "app.json", {"id": "app", "config": {"home": "/storage/.config/other"}})
        with self.assertRaises(hp.Error):
            hp.build(str(self.base), str(self.linux), str(emus))

    def test_provision_paths_refusals(self):
        _write(self.base, "app.json", {
            "id": "app", "name": "App", "packages": ["com.app"], "actions": {},
            "provision": [{"file": "/data/data/com.app/a.xml", "format": "xml_prefs"},
                          {"file": "/data/media/0/stray.ini", "format": "ini"}]})
        for bad in ({"/data/data/com.app/": "/storage/.config/app/"},     # a rule matches no folder
                    {"/data/data/com.app/": "/etc/app/"},                  # outside /storage/.config/
                    {"/data/data/com.app/": "/storage/.config/app/../x/"},  # not a clean folder
                    {"/data/data/com.app": "/storage/.config/app/"},       # not a folder ('/')
                    {}):
            with self.subTest(bad=bad):
                _write(self.linux, "app.json", {"id": "app", "provision_paths": bad})
                with self.assertRaises(hp.Error):
                    hp.build(str(self.base), str(self.linux))
        # Both members, or paths with no shared rules to move.
        _write(self.linux, "app.json", {"id": "app", "provision": [],
                                        "provision_paths": {"/data/": "/storage/.config/app/"}})
        with self.assertRaises(hp.Error):
            hp.build(str(self.base), str(self.linux))
        _write(self.linux, "solo.json", {"id": "solo", "name": "Solo",
                                         "provision_paths": {"/data/": "/storage/.config/solo/"}})
        (self.linux / "app.json").unlink()
        with self.assertRaises(hp.Error):
            hp.build(str(self.base), str(self.linux))

    # The Quick Menu's "<Emulator> Menu" row (parity item 21, nano/NanoQuickEmuMenu.h): menu_row is
    # Linux's, a boolean, and needs a menu action to run.
    def test_menu_row_with_a_menu_action_is_kept(self):
        _write(self.linux, "emu.json", {"id": "emu", "menu_row": True,
                                        "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}})
        p = hp.build(str(self.base), str(self.linux))["emu.json"]
        self.assertIs(p["menu_row"], True)
        self.assertEqual(p["actions"]["menu"], {"driver": "key", "key": "ESCAPE"})

    def test_the_shared_menu_action_stays_there(self):
        """It is the Android app's key: a Linux file names its program's own, or none (Mupen64Plus)."""
        _write(self.base, "emu.json", {"id": "emu", "name": "Emu", "packages": ["com.emu"],
                                       "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}})
        _write(self.linux, "emu.json", {"id": "emu"})
        self.assertNotIn("menu", hp.build(str(self.base), str(self.linux))["emu.json"]["actions"])
        _write(self.linux, "emu.json", {"id": "emu", "menu_row": True})
        with self.assertRaisesRegex(hp.Error, "menu_row"):
            hp.build(str(self.base), str(self.linux))
        _write(self.linux, "emu.json", {"id": "emu", "actions": {"menu": {"driver": "key", "key": "TAB"}}})
        self.assertEqual(hp.build(str(self.base), str(self.linux))["emu.json"]["actions"]["menu"],
                         {"driver": "key", "key": "TAB"})

    def test_menu_row_false_is_left_out(self):
        _write(self.linux, "emu.json", {"id": "emu", "menu_row": False})
        self.assertNotIn("menu_row", hp.build(str(self.base), str(self.linux))["emu.json"])

    def test_menu_row_without_a_menu_action_is_refused(self):
        _write(self.linux, "emu.json", {"id": "emu", "menu_row": True})
        with self.assertRaisesRegex(hp.Error, "menu_row"):
            hp.build(str(self.base), str(self.linux))
        _write(self.linux, "emu.json", {"id": "emu", "menu_row": True, "actions": {"quit": {"driver": "exit"}}})
        with self.assertRaisesRegex(hp.Error, "menu_row"):
            hp.build(str(self.base), str(self.linux))

    def test_menu_row_that_is_not_a_boolean_is_refused(self):
        for bad in ("true", 1, 0, [], {}):
            with self.subTest(bad=bad):
                _write(self.linux, "emu.json", {"id": "emu", "menu_row": bad,
                                                "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}})
                with self.assertRaisesRegex(hp.Error, "menu_row"):
                    hp.build(str(self.base), str(self.linux))

    # "no_menu": the reason a definition has no row, checked and left out of the image.
    def test_no_menu_is_checked_and_left_out(self):
        _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu"], "no_menu": {"emu": "it draws none"}})
        self.assertNotIn("no_menu", hp.build(str(self.base), str(self.linux))["emu.json"])
        for bad in ("it draws none", ["emu"], {"emu": ""}, {"emu": 1}, {"other": "it draws none"}):
            with self.subTest(bad=bad):
                _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu"], "no_menu": bad})
                with self.assertRaisesRegex(hp.Error, "no_menu"):
                    hp.build(str(self.base), str(self.linux))
        _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu"], "no_menu": {"emu": "none"},
                                        "menu_row": True, "actions": {"menu": {"driver": "key", "key": "TAB"}}})
        with self.assertRaisesRegex(hp.Error, "together"):
            hp.build(str(self.base), str(self.linux))

    # The shared (Android) profile's reason is Android's: Linux's file has none of it.
    def test_the_shared_profiles_reason_stays_there(self):
        _write(self.base, "emu.json", {"id": "emu", "packages": ["org.emu"], "actions": {},
                                       "menu_elsewhere": "its own buttons"})
        _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu"], "menu_elsewhere": {"emu": "its own"}})
        self.assertNotIn("menu_elsewhere", hp.build(str(self.base), str(self.linux))["emu.json"])

    # "menu_elsewhere": the program's own way into its menu, checked and left out of the image the same.
    def test_menu_elsewhere_is_checked_and_left_out(self):
        _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu", "core"], "no_menu": {"core": "none"},
                                        "menu_elsewhere": {"emu": "its own buttons"}})
        p = hp.build(str(self.base), str(self.linux))["emu.json"]
        self.assertNotIn("menu_elsewhere", p)
        self.assertNotIn("menu_row", p)
        for bad in ("its own buttons", ["emu"], {"emu": " "}, {"emu": 1}, {"other": "its own buttons"}):
            with self.subTest(bad=bad):
                _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu"], "menu_elsewhere": bad})
                with self.assertRaisesRegex(hp.Error, "menu_elsewhere"):
                    hp.build(str(self.base), str(self.linux))
        _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu"], "menu_elsewhere": {"emu": "its own"},
                                        "menu_row": True, "actions": {"menu": {"driver": "key", "key": "TAB"}}})
        with self.assertRaisesRegex(hp.Error, "together"):
            hp.build(str(self.base), str(self.linux))
        # A program has no menu, or one with a way in of its own: not both.
        _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu"], "no_menu": {"emu": "none"},
                                        "menu_elsewhere": {"emu": "its own"}})
        with self.assertRaisesRegex(hp.Error, "emu in \"no_menu\" and in \"menu_elsewhere\""):
            hp.build(str(self.base), str(self.linux))

    def test_a_definition_with_neither_is_named(self):
        emus = Path(self.tmp.name) / "defs"
        emus.mkdir()
        for d in ("emu", "core", "bare"):
            _write(emus, d + ".json", {"id": d})
        _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu"], "menu_row": True,
                                        "actions": {"menu": {"driver": "key", "key": "TAB"}}})
        self.assertEqual(hp.without_menu(str(self.linux), str(emus)), ["bare", "core"])
        _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu", "core"], "no_menu": {"core": "none"}})
        self.assertEqual(hp.without_menu(str(self.linux), str(emus)), ["bare", "emu"])
        _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu", "core"], "no_menu": {"core": "none"},
                                        "menu_elsewhere": {"emu": "its own buttons"}})
        self.assertEqual(hp.without_menu(str(self.linux), str(emus)), ["bare"])
        args = ["--base", str(self.base), "--linux", str(self.linux), "--emulators", str(emus)]
        self.assertEqual(hp.main(args + ["--check"]), 1)

    def test_menu_row_in_a_shared_profile_is_refused(self):
        _write(self.base, "emu.json", {"id": "emu", "name": "Emu", "packages": ["com.emu"], "menu_row": True,
                                       "actions": {"menu": {"driver": "key", "key": "ESCAPE"}}})
        _write(self.linux, "emu.json", {"id": "emu"})
        with self.assertRaisesRegex(hp.Error, "menu_row"):
            hp.build(str(self.base), str(self.linux))

    def test_a_definition_is_served_once(self):
        _write(self.linux, "emu.json", {"id": "emu", "definitions": ["emu"]})
        _write(self.linux, "solo.json", {"id": "solo", "name": "Solo", "definitions": ["emu"]})
        with self.assertRaises(hp.Error):
            hp.build(str(self.base), str(self.linux))


# SDL scancodes (USB HID usages) of the keys the standalones' profiles name.
SDL_SCANCODE = {f"F{n}": 57 + n for n in range(1, 13)} | {"TAB": 43, "SPACE": 44}


class Standalones(unittest.TestCase):
    """W40-D2c (DECISIONS.md CU-W40-D2-5): Flycast's shipped keyboard mapping and Mupen64Plus' own keys."""

    def setUp(self):
        self.profiles = hp.build(str(BASE), str(OVERLAY))

    def flycast_binds(self):
        text = (LINUX / "package" / "flycast" / "SDL_Keyboard.cfg").read_text(encoding="utf-8")
        binds = {}
        for line in text.splitlines():
            if line.startswith("bind"):
                code, option = line.split("=", 1)[1].strip().split(":")
                binds.setdefault(option, []).append(int(code))
        return text, binds

    def test_flycasts_shipped_mapping_binds_the_profiles_keys(self):
        text, binds = self.flycast_binds()
        self.assertIn("version = 4", text)
        p = self.profiles["flycast.json"]
        for action, option in (("save_state", "btn_quick_save"), ("load_state", "btn_jump_state"),
                               ("fast_forward", "btn_fforward"), ("menu", "btn_menu")):
            with self.subTest(action=action):
                self.assertEqual(binds.get(option), [SDL_SCANCODE[p["actions"][action]["key"]]])
        # Flycast keeps one key per action: each option once.
        self.assertTrue(all(len(codes) == 1 for codes in binds.values()), binds)

    def test_nano_adds_the_same_binds_to_a_users_own_mapping(self):
        _, binds = self.flycast_binds()
        rule, _players = self.profiles["flycast.json"]["provision"]
        self.assertEqual(rule["format"], "flycast_mapping")
        self.assertNotIn("template", rule)   # the user's own file only; the image's is /etc/flycast's
        for bind in rule["binds"]:
            code, option = bind.split(":")
            self.assertEqual(binds[option], [int(code)])
        mk = (LINUX / "package" / "flycast" / "flycast.mk").read_text(encoding="utf-8")
        self.assertIn("$(TARGET_DIR)/etc/flycast/mappings/SDL_Keyboard.cfg", mk)

    def test_mupen64plus_uses_its_own_default_keys(self):
        # mupen64plus-core 2.6.0's eventloop.c defaults: Save State F5, Load State F7, Fast Forward F
        # held (released on key up).
        a = self.profiles["mupen64plus-fz.json"]["actions"]
        self.assertEqual(a["save_state"], {"driver": "key", "key": "F5"})
        self.assertEqual(a["load_state"], {"driver": "key", "key": "F7"})
        self.assertEqual(a["fast_forward"], {"driver": "key_hold", "key": "F"})

    def test_joey64_has_the_shared_keys(self):
        # CU-JOEY64-LINUX-3: the shared profile's F2, F4, F6 and F8 as they are (Joey64 matches Android key
        # codes on both builds), for a game from Nano and one from Joey64's own library; the quit timeout is
        # the shared 10 s on both builds, so Linux changes no action.
        p = self.profiles["joey64.json"]
        self.assertEqual(p["definitions"], ["joey64"])
        a = p["actions"]
        self.assertEqual(a["save_state"], {"driver": "key", "key": "F2"})
        self.assertEqual(a["load_state"], {"driver": "key", "key": "F4"})
        self.assertEqual(a["fast_forward"], {"driver": "key_toggle", "key": "F6"})
        self.assertEqual(a["quit"], {"driver": "key", "key": "F8", "then": "exit", "timeout_ms": 10000})
        # Linux names its pause menu alone (CU-ARCD-PAD-MENUS-2).
        self.assertEqual(sorted(json.loads((OVERLAY / "joey64.json").read_text(encoding="utf-8"))["actions"]), ["menu"])
        self.assertNotIn("Setup", p["note"])   # Linux's first start seeds the keys, not Android's setup


    def test_hakux_menu_row_opens_its_own_menu(self):
        # CU-HAKUX-LINUX-3 and -12: hakux-game reads Escape (its menu) and F2, F4 and F6 (native/app/linux_keys.c).
        p = self.profiles["hakux.json"]
        self.assertEqual(p["definitions"], ["hakux"])
        self.assertIs(p["menu_row"], True)
        self.assertEqual(p["actions"]["menu"], {"driver": "key", "key": "ESCAPE"})
        for action, key in (("save_state", "F2"), ("load_state", "F4"), ("fast_forward", "F6")):
            self.assertEqual(p["actions"][action], {"driver": "key", "key": key})
        self.assertEqual(p["actions"]["quit"], {"driver": "exit"})


class Packaging(unittest.TestCase):
    def test_build_sh_archives_the_profiles(self):
        text = (LINUX / "build.sh").read_text(encoding="utf-8")
        self.assertIn("archive thimsy-hotkeys hotkeys mods/hotkeys\n", text)

    def test_the_package_runs_the_tool(self):
        mk = (LINUX / "package" / "thimsy-hotkeys" / "thimsy-hotkeys.mk").read_text(encoding="utf-8")
        self.assertIn("tools/hotkey_profiles.py", mk)
        self.assertIn("/usr/share/thimsy/hotkeys", mk)
        frag = (LINUX / "configs" / "fragments" / "features" / "emu-defs.fragment").read_text(encoding="utf-8")
        self.assertIn("BR2_PACKAGE_THIMSY_HOTKEYS=y", frag)

    def test_android_never_reads_the_linux_folder(self):
        script = (REPO / "mods" / "55-hotkeys.sh").read_text(encoding="utf-8")
        self.assertIn('"$MODS"/hotkeys/*.json', script)
        self.assertNotIn("hotkeys/linux", script)
        self.assertNotIn("-r", [w for line in script.splitlines() if "hotkeys" in line for w in line.split()])


if __name__ == "__main__":
    unittest.main()
