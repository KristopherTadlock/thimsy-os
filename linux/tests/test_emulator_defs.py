# SPDX-License-Identifier: MIT
"""The shipped emulator definitions (mods/emulators/*.json, CU-EMU-DEFS, CU-CORES) against their
schema (linux/schema/emulator-def.schema.json) and the rules nano/NanoEmuDefs.cpp adds, the image's
default emulators they name per device (CU-CORES-1 to 3, OA-67), the cores they hide per device
(CU-CORES-5, OA-22), and the image's packaging of them and of CORES' cores and
standalones.

The schema is checked with thimsy-import's draft-07 subset validator (devicejson.py), as the card
contract's schemas are. The rules a schema cannot say are restated here from NanoEmuDefs.h, so a
shipped file that Nano would refuse fails before any build: one libretro frontend, argv[0] absolute
with no placeholder, known placeholders only, absolute paths with no '.' or '..' part, an id that
matches the file name, no package claimed twice, and systems for every definition Linux runs.

Standard library only. Nothing here builds or runs a program.

    py -3.12 -B -I -m unittest discover -s tests -t . -p test_emulator_defs.py   (from linux/)
"""
from __future__ import annotations

import json
import re
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
REPO = LINUX.parent
DEFS = REPO / "mods" / "emulators"
SCHEMA = LINUX / "schema" / "emulator-def.schema.json"
PACKAGES = LINUX / "package"
FEATURES = LINUX / "configs" / "fragments" / "features"
NANO_XMB = REPO / "nano" / "NanoMenuXmb.cpp"

sys.path.insert(0, str(LINUX / "tools" / "thimsy-import"))
from thimsy_import import devicejson  # noqa: E402

PLACEHOLDERS = {"file.path", "file.dir", "file.name", "file.stem", "file.content", "core.path", "home", "config",
                "append", "card"}
PLACEHOLDER = re.compile(r"\{([^{}]*)\}")


def no_repeats(pairs):
    """A JSON object, refused when a name is there twice, as a merge of two branches can leave it. Python takes
    the last one, Nano the first, and thimsy-session refuses the file: each launch of that emulator would fail."""
    out = dict(pairs)
    if len(out) != len(pairs):
        names = [k for k, _ in pairs]
        raise ValueError("there twice: %s" % sorted({k for k in names if names.count(k) > 1}))
    return out


def load(path: Path):
    return json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=no_repeats)


def definitions():
    return {p.stem: load(p) for p in sorted(DEFS.glob("*.json"))}


def good_path(p: str) -> bool:
    """NanoEmuDefs' validPath: absolute (or led by a placeholder), no '.', '..' or empty part."""
    if not p or not (p.startswith("/") or p.startswith("{")):
        return False
    parts = p[1:].split("/") if p.startswith("/") else p.split("/")
    for i, part in enumerate(parts):
        if part in (".", ".."):
            return False
        if part == "" and i != len(parts) - 1:
            return False
    return True


class SchemaTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.schema = load(SCHEMA)
        cls.defs = definitions()

    def test_the_package_ships_its_files(self):
        self.assertEqual(sorted(self.defs), [
            "bsnes", "cog", "doublecherrygb", "flycast", "gpsp", "hakux", "joey64", "mednafen-psx-hw",
            "mednafen-saturn", "mupen64plus", "pocket-native", "portmaster", "portmaster-gui", "ppsspp", "retroarch", "scummvm",
            "seedlessds",
            "swanstation",
            "yabasanshiro2"])

    def test_each_matches_the_schema(self):
        for name, d in self.defs.items():
            with self.subTest(definition=name):
                self.assertEqual(devicejson.validate(d, self.schema), [])

    def test_the_schema_refuses(self):
        base = self.defs["ppsspp"]

        def bad(change, why):
            d = json.loads(json.dumps(base))
            change(d)
            with self.subTest(why=why):
                self.assertTrue(devicejson.validate(d, self.schema), "accepted: " + why)

        bad(lambda d: d.update(schema=2), "a newer schema")
        bad(lambda d: d.update(kind="emulator"), "an unknown kind")
        bad(lambda d: d.update(id="PPSSPP"), "an id in capitals")
        bad(lambda d: d["launch"]["linux"][0].update(shell=True), "an unknown entry key")
        bad(lambda d: d["launch"]["linux"][0].update(hook="inject"), "an unknown hook")
        bad(lambda d: d["launch"]["linux"][0].update(first_frame_timeout_s=0), "no wait for the first frame")
        bad(lambda d: d["launch"]["linux"][0].update(close={"step": "key", "key": "ESC"}), "a key not named KEY_")
        bad(lambda d: d["bios"].append({"slot": "dolphin", "dir": "/storage/x"}), "a slot the installer lacks")
        bad(lambda d: d.update(extensions="core_list"), "extensions neither a list nor core_info")
        bad(lambda d: d.update(defaults=[{"core": "ppsspp"}]), "a default with no system")
        bad(lambda d: d.update(defaults=[{"system": "psp", "rank": 1}]), "an unknown default key")
        bad(lambda d: d.update(defaults=[{"system": "psp", "devices": {"gpu": "mali"}}]), "an unknown devices key")
        bad(lambda d: d.update(core_options=[{"options": {"x": 1}}]), "a core option that is not a string")


class RulesTest(unittest.TestCase):
    """The rules NanoEmuDefs.cpp checks that the schema cannot."""

    @classmethod
    def setUpClass(cls):
        cls.defs = definitions()

    def test_ids_match_their_files(self):
        for name, d in self.defs.items():
            self.assertEqual(d["id"], name)

    def test_one_libretro_frontend(self):
        fronts = [n for n, d in self.defs.items() for e in d.get("launch", {}).get("linux", [])
                  if e.get("frontend") == "libretro"]
        self.assertEqual(fronts, ["retroarch"])
        self.assertEqual(self.defs["retroarch"]["kind"], "retroarch")
        self.assertIn("{core}", self.defs["retroarch"]["launch"]["linux"][0]["core_file"])

    def test_retroarch_turns_itself_so_its_definitions_ask_for_no_other_turn(self):
        """One turn a game (review fix for #17 and #28). The Linux launcher writes RetroArch's own
        video_rotation into every retroarch-kind launch's append config (CU-W40-D2-4), so such a
        definition's rotation mode is none: mode hook would also switch on the plane hook's turned
        copy (THIMSY_TURN_COPY, CU-W40-D4-4) and the picture would be turned twice on a portrait
        panel. If the launcher ever stops writing video_rotation, this fails and both change together."""
        launcher = (REPO / "nano" / "platform" / "linux" / "Launcher.cpp").read_text(encoding="utf-8")
        self.assertIn('cfgLine(&out, "video_rotation"', launcher)
        self.assertIn('isRetroarch ? std::string("none") : entry->rotation.mode', launcher)
        entries = [(n, e) for n, d in self.defs.items() if d["kind"] == "retroarch"
                   for e in d.get("launch", {}).get("linux", [])]
        self.assertIn("retroarch", [n for n, _ in entries])
        for name, e in entries:
            with self.subTest(definition=name, entry=e["id"]):
                self.assertEqual(e.get("rotation", {}).get("mode", "none"), "none")
        # The turned copy is the hook's, so a definition that asks for it has the hook in its game.
        for name, d in self.defs.items():
            for e in d.get("launch", {}).get("linux", []):
                if e.get("rotation", {}).get("mode") == "hook":
                    with self.subTest(definition=name, entry=e["id"]):
                        self.assertNotEqual(e.get("hook"), "none")

    def test_no_package_twice(self):
        seen = {}
        for name, d in self.defs.items():
            for p in d.get("packages", []):
                self.assertNotIn(p, seen, "%s and %s both claim %s" % (seen.get(p), name, p))
                seen[p] = name

    def test_argv_and_placeholders(self):
        for name, d in self.defs.items():
            for e in d.get("launch", {}).get("linux", []):
                with self.subTest(definition=name, entry=e["id"]):
                    argv0 = e["argv"][0]
                    self.assertTrue(argv0.startswith("/") and "{" not in argv0 and good_path(argv0), argv0)
                    texts = list(e["argv"]) + list(e.get("env", {}).values()) + [e.get("cwd", "")]
                    for t in texts:
                        for m in PLACEHOLDER.finditer(t):
                            # {url}: a browser definition's argv, as a whole item (CU-BROWSER).
                            if m.group(1) == "url":
                                self.assertTrue(d.get("browser") and d["kind"] == "app" and t == "{url}"
                                                and t in e["argv"], t)
                            else:
                                self.assertIn(m.group(1), PLACEHOLDERS, t)
                        self.assertEqual(t.count("{"), t.count("}"), t)
                    if e.get("cwd"):
                        self.assertTrue(good_path(e["cwd"]), e["cwd"])

    def test_app_entries_start_without_content(self):
        # Keep Running's Applications entries (parity item 19, Q6): an "app" entry starts the program
        # with no content (Nano's Launcher takes it for a start with no ROM), so it names no {file.*}.
        with_app = set()
        for name, d in self.defs.items():
            for e in d.get("launch", {}).get("linux", []):
                if e["id"] != "app":
                    continue
                with_app.add(name)
                with self.subTest(definition=name):
                    self.assertEqual(d["kind"], "standalone")
                    texts = list(e["argv"]) + list(e.get("env", {}).values()) + [e.get("cwd", "")]
                    self.assertFalse(any("{file." in t for t in texts), texts)
                    first = d["launch"]["linux"][0]
                    self.assertNotEqual(first["id"], "app")   # the content entry stays the first
                    self.assertEqual(e["argv"][0], first["argv"][0])
        self.assertEqual(with_app, {"ppsspp", "flycast", "hakux", "joey64", "pocket-native",
                                    "scummvm"})   # Mupen64Plus has no screen of its own
        self.assertIn("--config={config}", self.defs["scummvm"]["launch"]["linux"][1]["argv"])

    def test_paths(self):
        for name, d in self.defs.items():
            paths = list(d.get("config", {}).values()) + list(d.get("cores", {}).values())
            for b in d.get("bios", []):
                paths += [b["dir"]] + ([b["no_card_dir"]] if "no_card_dir" in b else [])
            for p in paths:
                with self.subTest(definition=name, path=p):
                    self.assertTrue(good_path(p))
                    for m in PLACEHOLDER.finditer(p):
                        self.assertIn(m.group(1), PLACEHOLDERS)

    def test_saves_go_with_the_card(self):
        """CU-CARD-FILES: which emulators keep files on the card, and that a BIOS slot on the card is a folder
        its emulator reads: the program follows a link, or is told the folder in THIMSY_CARD_FILES."""
        folders = {n: d["storage"]["card_folder"] for n, d in self.defs.items() if "storage" in d}
        self.assertEqual({n: f for n, f in folders.items() if n != f}, {})
        self.assertLessEqual({"flycast", "hakux", "joey64", "mupen64plus", "ppsspp", "scummvm", "yabasanshiro2"}, set(folders))
        for name, d in self.defs.items():
            shared = d.get("files", {}).get("shared", [])
            if shared:
                self.assertIn(name, folders)
            for b in d.get("bios", []):
                if not b["dir"].startswith("{card}/") or name in ("retroarch", "joey64"):
                    continue
                with self.subTest(definition=name):
                    card = b["dir"][len("{card}/emulator_config/%s/" % folders[name]):]
                    moved = [f.get("card", f["rel"]) for f in shared]
                    if b["slot"] == "hakux_c":   # the C: drive, a folder of the hard disk that is moved whole
                        self.assertTrue(card.startswith("native/hdd/") and "native" in moved)
                    else:
                        self.assertIn(card, moved)
                    self.assertIn("no_card_dir", b)
        yaba = (REPO / "tools" / "yabasanshiro2" / "linux" / "main.cpp").read_text(encoding="utf-8")
        self.assertIn('getenv("THIMSY_CARD_FILES")', yaba)

    def test_what_linux_runs_opens_something(self):
        for name, d in self.defs.items():
            if d.get("launch", {}).get("linux") and d["kind"] != "app":
                self.assertTrue(d.get("systems") or any(e.get("systems") for e in d["launch"]["linux"]), name)

    def test_scummvm_is_turned_by_sdl_alone(self):
        """CU-APPS-TURN-5: ScummVM's own turn takes the mouse and touches in the panel's axes, so SDL
        turns the window and scummvm.ini's rotation_mode is 0 at every rotation, in both entries."""
        entries = self.defs["scummvm"]["launch"]["linux"]
        self.assertEqual(len(entries), 2)
        for e in entries:
            self.assertTrue(e["sdl"])
            self.assertEqual(e["rotation"], {"mode": "sdl", "values": {
                deg: {"scummvm": {"rotation_mode": "0"}} for deg in ("0", "90", "180", "270")}})

    def test_scummvm_lists_its_games_from_its_settings(self):
        s = self.defs["scummvm"]
        self.assertEqual(s["game_list"], "scummvm_ini")
        self.assertEqual(s["config"]["main"], "/storage/.config/scummvm/scummvm.ini")   # LIBRARY-FORMAT.md 4.19
        self.assertIn("org.scummvm.scummvm", s["packages"])
        self.assertIn("{file.content}", s["launch"]["linux"][0]["argv"])

    def test_the_user_sample_is_a_valid_definition(self):
        # The README's sample (indented block) of an emulator the user installs: it matches the schema
        # and runs a program under its own folder, from its config home.
        readme = (DEFS / "README.md").read_text(encoding="utf-8")
        start = readme.index('\n    {\n      "schema": 1,\n      "id": "exampleds"')
        end = readme.index("\n    }\n", start) + len("\n    }\n")
        sample = json.loads(readme[start:end], object_pairs_hook=no_repeats)
        self.assertEqual(devicejson.validate(sample, load(SCHEMA)), [])
        self.assertNotIn(sample["id"], self.defs)
        entry = sample["launch"]["linux"][0]
        self.assertTrue(entry["argv"][0].startswith("/storage/.config/thimsy/emulators/%s/" % sample["id"]))
        self.assertNotIn("LD_PRELOAD", entry.get("env", {}))
        self.assertEqual(sample["config"]["home"], entry["cwd"])
        self.assertNotIn("defaults", sample)   # a user definition's defaults are never read

    def test_ports_are_set_aside_in_safe_mode(self):
        self.assertEqual(self.defs["portmaster"]["kind"], "port")   # NanoEmuDefs' safe mode skips kind port


# What the definitions must come to: every family a Linux device has (linux/catalog) with a memory size
# each such device has, the image's cores, the devices that hide one, and the default per system. The rules
# below are a copy of Nano's; its own code is held to the same table by emulators_test.cpp (ShippedDefinitions).
SHIPPED = load(HERE / "fixtures" / "shipped-emulators.json")
FAMILIES = SHIPPED["devices"]


def visible(devices, family, ram):
    """NanoEmuDefs' visibleOn: an unknown fact hides nothing."""
    devices = devices or {}
    if family:
        if family in devices.get("not_families", []):
            return False
        if devices.get("families") and family not in devices["families"]:
            return False
    if devices.get("min_ram_mb", 0) > 0 and ram > 0 and ram < devices["min_ram_mb"]:
        return False
    return True


def applies(devices, family, ram):
    """Emulators.cpp's defaultApplies: a default's block needs the facts it names known."""
    if devices.get("families") and (not family or family not in devices["families"]):
        return False
    if devices.get("not_families") and (not family or family in devices["not_families"]):
        return False
    if devices.get("min_ram_mb", 0) > 0 and (ram <= 0 or ram < devices["min_ram_mb"]):
        return False
    return True


def core_hidden(defs, core, family, ram):
    """Emulators.cpp's coreHiddenOn."""
    named = False
    for d in defs.values():
        for e in d.get("launch", {}).get("linux", []):
            if e.get("core", "").lower() == core.lower():
                if visible(d.get("devices"), family, ram):
                    return False
                named = True
    return named


def image_defaults(defs, family, ram):
    """Emulators.cpp's imageDefaultsFor over the shipped definitions, in their load order (file
    name order): system -> "core:<name>" or the standalone's package. Only installed
    candidates count (parity-03; the table's cores, which test_defaults_installed.py holds to
    the image's packages, and every standalone named here); a device-specific default wins over a plain one, then
    RetroArch's definition over another, then file order."""
    picks = {}
    for name in sorted(defs):
        d = defs[name]
        if not visible(d.get("devices"), family, ram):
            continue
        for e in d.get("defaults", []):
            specific = "devices" in e
            if specific and not applies(e["devices"], family, ram):
                continue
            if "core" in e:
                if e["core"] not in SHIPPED["cores"] or core_hidden(defs, e["core"], family, ram):
                    continue
                value = "core:" + e["core"]
            else:
                value = d["packages"][0] if d.get("packages") else "emu:" + d["id"]
            system = e["system"].lower()
            rank = (specific, d["id"] == "retroarch")
            if system not in picks or rank > picks[system][1]:
                picks[system] = (value, rank)
    return {s: v for s, (v, _) in picks.items()}


def packaged_cores():
    """Every core the image can build: each libretro-<core> package and its library's name."""
    out = {}
    for d in PACKAGES.glob("libretro-*"):
        mk = d / (d.name + ".mk")
        if not mk.is_file():
            continue
        m = re.search(r"(?m)^LIBRETRO_[A-Z0-9_]+_CORE = (\S+)$", mk.read_text(encoding="utf-8"))
        out[d.name] = m.group(1) if m else d.name[len("libretro-"):].replace("-", "_")
    return out


class DefaultsTest(unittest.TestCase):
    """The image's default emulators (CU-CORES-1 to 3): OA-67's light defaults on every device."""

    # OA-67's light defaults, plus the image's other systems' cores (CU-CORES-2).
    LIGHT = SHIPPED["defaults"]

    @classmethod
    def setUpClass(cls):
        cls.defs = definitions()

    # CU-YABA2-LINUX-1: the YabaSanshiro 2 standalone is Saturn's Linux default on
    # every family; Beetle Saturn stays a pick where mednafen-saturn.json shows it.
    BEETLE_SATURN = ("rk3588", "sm8250", "sm8550", "sm8650", "sm8750")

    def test_every_family_gets_the_light_defaults(self):
        for family, ram in list(FAMILIES.items()) + [("", 0)]:
            with self.subTest(family=family or "unknown"):
                want = dict(self.LIGHT)
                for system, d in SHIPPED["defaults_not_on"].items():   # Xbox, where Vulkan is (CU-HAKUX-LINUX-2)
                    if family not in d["families"]:
                        want[system] = d["emulator"]
                for system, d in SHIPPED["defaults_only_on"].items():   # 3DS, CU-POCKET-NATIVE-3
                    if family in d["families"]:
                        want[system] = d["emulator"]
                self.assertEqual(image_defaults(self.defs, family, ram), want)

    def test_beetle_saturn_is_a_pick_never_the_default(self):
        """Beetle Saturn shows only on the strong families and no default names it."""
        shown = self.defs["mednafen-saturn"]["devices"]["families"]
        self.assertEqual(sorted(shown), sorted(self.BEETLE_SATURN))
        for name, d in self.defs.items():
            for e in d.get("defaults", []):
                self.assertNotEqual(e.get("core"), "mednafen_saturn", name)

    def test_nanos_built_in_systems_all_have_one(self):
        built_in = re.findall(r'^\s*\{"[^"]+",\s*"[^"]+",\s*"([a-z0-9]+)",', NANO_XMB.read_text(encoding="utf-8"),
                              re.M)
        self.assertIn("psp", built_in)
        for s in built_in:
            self.assertIn(s, self.LIGHT, s)

    def test_one_plain_default_per_system(self):
        """Two plain defaults for one system would make the files' name order decide, except
        the ordered fallbacks: RetroArch's core default (not shipped) and the standalone that is
        the effective default (parity-03), and N64's Joey64 before Mupen64Plus, the default of an
        image without Joey64 (CU-JOEY64-LINUX-2)."""
        seen = {}
        fallbacks = {"n64", "dreamcast", "naomi", "atomiswave"}
        for name, d in self.defs.items():
            for e in d.get("defaults", []):
                if "devices" not in e and e["system"] not in fallbacks:
                    self.assertNotIn(e["system"], seen, "%s and %s" % (seen.get(e["system"]), name))
                    seen[e["system"]] = name
        for system in fallbacks:
            names = [name for name, d in self.defs.items()
                     for e in d.get("defaults", [])
                     if e["system"] == system and "devices" not in e]
            want = ["joey64", "mupen64plus"] if system == "n64" else ["flycast", "retroarch"]
            self.assertEqual(sorted(names), want, system)

    def test_a_default_names_its_core_only_in_retroarchs_definitions(self):
        for name, d in self.defs.items():
            for e in d.get("defaults", []):
                with self.subTest(definition=name, system=e["system"]):
                    self.assertEqual("core" in e, d["kind"] == "retroarch")

    def test_default_cores_are_packaged_and_opened_by_retroarch(self):
        cores = set(packaged_cores().values())
        ra_systems = set(self.defs["retroarch"]["systems"])
        for e in self.defs["retroarch"]["defaults"]:
            self.assertIn(e["core"], cores, e)
            self.assertIn(e["system"], ra_systems, e)

    def test_only_the_image_core_definitions_name_packaged_cores(self):
        cores = {c.lower() for c in packaged_cores().values()}
        for name, d in self.defs.items():
            for e in d.get("launch", {}).get("linux", []):
                if "core" in e:
                    self.assertIn(e["core"], cores, name)
                    self.assertNotIn("frontend", e, name)   # one frontend: retroarch.json's


class CoresTest(unittest.TestCase):
    """Android's other cores (Q-20): one definition each, hidden where OA-22's class rule says."""

    CORES = {"doublecherrygb": "doublecherrygb", "gpsp": "gpsp", "bsnes": "bsnes",
             "mednafen-saturn": "mednafen_saturn", "swanstation": "swanstation",
             "mednafen-psx-hw": "mednafen_psx_hw"}

    @classmethod
    def setUpClass(cls):
        cls.defs = definitions()

    def test_each_core_has_its_definition(self):
        for name, core in self.CORES.items():
            d = self.defs[name]
            self.assertEqual(d["kind"], "retroarch")
            self.assertEqual([e["core"] for e in d["launch"]["linux"]], [core])
            self.assertEqual(d["launch"]["linux"][0]["argv"][0], "/usr/bin/retroarch")
            self.assertEqual(d["cores"], self.defs["retroarch"]["cores"])
            self.assertNotIn("defaults", d)   # a pick, never the light default (OA-67)

    def test_visibility_by_family(self):
        shown = {name: {f for f, ram in FAMILIES.items() if not core_hidden(self.defs, core, f, ram)}
                 for name, core in self.CORES.items()}
        for name, core in self.CORES.items():
            self.assertEqual(shown[name], set(FAMILIES) - set(SHIPPED["hidden_cores"].get(core, [])), name)
        self.assertLessEqual(set(SHIPPED["hidden_cores"]), set(self.CORES.values()))
        for name, core in self.CORES.items():   # an unknown device hides nothing
            self.assertFalse(core_hidden(self.defs, core, "", 0), name)

    def test_psx_hw_renders_in_software_on_panfrost(self):
        opts = self.defs["mednafen-psx-hw"]["core_options"]
        self.assertEqual(len(opts), 1)
        self.assertEqual(opts[0]["options"], {"beetle_psx_hw_renderer": "software"})
        families = set(opts[0]["devices"]["families"])
        self.assertEqual(families, {"h700", "rk3326", "rk3566", "rk3399", "rk3576", "rk3588", "s922x"})
        self.assertFalse(families & {"sdm845", "sm4450", "sm6115", "sm8250", "sm8550", "sm8650", "sm8750"})

    def test_doublecherrygb_keeps_the_buildbots_capitals(self):
        mk = (PACKAGES / "libretro-doublecherrygb" / "libretro-doublecherrygb.mk").read_text(encoding="utf-8")
        self.assertRegex(mk, r"(?m)^LIBRETRO_DOUBLECHERRYGB_CORE = DoubleCherryGB$")
        lock = (REPO / "mods" / "retroarch-cores.lock").read_text(encoding="utf-8")
        self.assertIn("DoubleCherryGB_libretro_android.so.zip", lock)   # Android's picks name it so
        # The definition's lower-case core_file and info lookup resolve through links (CU-CORES-13).
        entry = self.defs["doublecherrygb"]["launch"]["linux"][0]
        self.assertEqual(entry["core_file"].replace("{core}", entry["core"]), "doublecherrygb_libretro.so")
        self.assertRegex(mk, r"(?m)^LIBRETRO_DOUBLECHERRYGB_POST_INSTALL_TARGET_HOOKS \+= LIBRETRO_DOUBLECHERRYGB_LOWER_CASE_LINKS$")
        self.assertRegex(mk, r"(?m)^\tln -sf DoubleCherryGB_libretro\.so \$\(TARGET_DIR\)\$\(LIBRETRO_INSTALL_DIR\)/doublecherrygb_libretro\.so$")
        self.assertRegex(mk, r"(?m)^\tln -sf DoubleCherryGB_libretro\.info \$\(TARGET_DIR\)/usr/share/libretro/info/doublecherrygb_libretro\.info$")


class StandalonesTest(unittest.TestCase):
    """The Flycast, Mupen64Plus and YabaSanshiro 2 standalones (Q-14, CU-YABA2-LINUX-1)."""

    @classmethod
    def setUpClass(cls):
        cls.defs = definitions()

    def test_flycast(self):
        d = self.defs["flycast"]
        self.assertEqual(d["kind"], "standalone")
        self.assertEqual(d["packages"], ["com.flycast.emulator"])   # Android's app: launchPkg and the BIOS slot
        self.assertEqual(sorted(d["systems"]), ["atomiswave", "dreamcast", "naomi"])
        self.assertNotIn(".m3u", d["extensions"])   # Flycast opens a disc, not a playlist (C-7d)
        e = d["launch"]["linux"][0]
        self.assertEqual(e["argv"][0], "/usr/bin/flycast")
        self.assertTrue(e["sdl"])
        self.assertEqual(e["exit_key"], "hotkey+start")
        for entry in d["launch"]["linux"]:   # the game's and Flycast's own menu
            self.assertEqual(entry["close"], {"step": "sigterm", "grace_ms": 5000, "clean": True})
        self.assertEqual([b["slot"] for b in d["bios"]], ["flycast"])
        self.assertEqual(d["config"]["main"], d["config"]["home"] + "/emu.cfg")
        self.assertNotIn("devices", d)   # Dreamcast is in the light package (OA-67)

    def test_the_clean_close_is_androids_list(self):
        """PA-323 (CU-CLOSE58-1): the programs Close Game asks to end itself are the ones Android's
        does (nanoappctl::kCleanClosePackages, ThimsyCleanClose.PACKAGES): one list on both builds."""
        header = (REPO / "nano" / "NanoAppSuspendClient.h").read_text(encoding="utf-8")
        found = re.search(r"kCleanClosePackages\[\] = \{([^}]*)\}", header)
        self.assertIsNotNone(found)
        android = set(re.findall(r'"([^"]+)"', found.group(1)))
        self.assertTrue(android)
        clean = set()
        for name, d in self.defs.items():
            entries = d.get("launch", {}).get("linux", [])
            marks = {e.get("close", {}).get("clean", False) for e in entries}
            self.assertLessEqual(len(marks), 1, name)   # every entry of a program alike
            if marks == {True}:
                clean.update(d["packages"])
        self.assertEqual(clean, android)

    def test_seedlessds(self):
        """parity-17 (DECISIONS.md CU-SEEDLESS-LINUX): SeedlessDS's Linux frontend is the only nds
        default, under Android's package so Nano's SeedlessDS code (Button Map, DS layout, hotkeys,
        BIOS) names it; its settings in /storage/.config/seedlessds; built against thimsy-sdl2, so the
        plane hook is linked; SIGTERM with 5 s, the frontend saving backup memory before it exits."""
        d = self.defs["seedlessds"]
        self.assertEqual(d["kind"], "standalone")
        self.assertEqual(d["packages"], ["com.seedlessds.app"])
        self.assertEqual(d["systems"], ["nds"])
        self.assertEqual(d["defaults"], [{"system": "nds"}])
        nds = [n for n, x in self.defs.items() for e in x.get("defaults", []) if e["system"] == "nds"]
        self.assertEqual(nds, ["seedlessds"])
        self.assertNotIn("melondsds", [e.get("core") for e in self.defs["retroarch"].get("defaults", [])
                                       if e["system"] == "nds"])
        self.assertEqual(d["config"], {"home": "/storage/.config/seedlessds",
                                       "main": "/storage/.config/seedlessds/shared_prefs/seedless_config.xml"})
        self.assertEqual(d["bios"], [{"slot": "seedlessds", "dir": "{card}/emulator_config/seedlessds/system",
                                      "no_card_dir": "{home}/system"}])
        e, = d["launch"]["linux"]
        self.assertEqual(e["argv"], ["/usr/bin/seedlessds", "{file.path}"])
        self.assertEqual(e["env"], {"HOME": "/storage", "SDL_TOUCH_MOUSE_EVENTS": "0"})
        self.assertEqual(e["hook"], "linked")
        self.assertEqual(e["display"], "kms")
        self.assertTrue(e["sdl"])
        self.assertEqual(e["rotation"], {"mode": "sdl"})
        self.assertEqual(e["close"], {"step": "sigterm", "grace_ms": 5000})
        self.assertEqual(e["exit_key"], "hotkey+start")
        self.assertNotIn("devices", d)   # every Linux family runs it (GLES2)
        # The BIOS slot is the installer's (NanoBiosCatalog's SLOT_SEEDLESSDS) and NanoEmuDefs takes it.
        schema = load(SCHEMA)
        self.assertIn("seedlessds", schema["properties"]["bios"]["items"]["properties"]["slot"]["enum"])
        emudefs = (REPO / "nano" / "NanoEmuDefs.cpp").read_text(encoding="utf-8")
        self.assertRegex(emudefs, r'kSlots = \{[^}]*"seedlessds"')

    def test_mupen64plus(self):
        d = self.defs["mupen64plus"]
        self.assertEqual(d["kind"], "standalone")
        self.assertEqual(d["packages"], ["org.mupen64plusae.v3.fzurita"])   # M64Plus FZ's
        self.assertEqual(d["systems"], ["n64"])
        entries = d["launch"]["linux"]
        self.assertEqual([e["id"] for e in entries], ["mupen64plus", "mupen64plus-rice"])
        plugins = []
        for e in entries:
            argv = e["argv"]
            self.assertEqual(argv[0], "/usr/bin/mupen64plus")
            self.assertEqual(argv[-1], "{file.path}")
            self.assertEqual(argv[argv.index("--configdir") + 1], "{home}")
            for flag in ("--audio", "--input", "--rsp"):
                self.assertIn(flag, argv)
            plugins.append(argv[argv.index("--gfx") + 1])
            self.assertTrue(e["sdl"])
        self.assertEqual(plugins, ["mupen64plus-video-GLideN64", "mupen64plus-video-rice"])
        self.assertEqual(d["config"]["main"], d["config"]["home"] + "/mupen64plus.cfg")

    def test_yabasanshiro2(self):
        d = self.defs["yabasanshiro2"]
        self.assertEqual(d["kind"], "standalone")
        self.assertEqual(d["packages"], ["org.devmiyax.yabasanshioro2"])   # Android's app: launchPkg and the BIOS slot
        self.assertEqual(d["systems"], ["saturn"])
        self.assertEqual(d["defaults"], [{"system": "saturn"}])
        self.assertIn(".m3u", d["extensions"])   # Nano disc-chooses; the frontend opens the chosen disc
        e = d["launch"]["linux"][0]
        self.assertEqual(e["argv"], ["/usr/bin/yabasanshiro2", "{file.path}"])
        self.assertTrue(e["sdl"])
        self.assertEqual(e["exit_key"], "hotkey+start")
        self.assertEqual(e["close"], {"step": "key", "key": "KEY_F8", "grace_ms": 5000})
        self.assertEqual([b["slot"] for b in d["bios"]], ["yabasanshiro2"])
        self.assertEqual(d["config"]["main"], d["config"]["home"] + "/yabasanshiro2.ini")
        self.assertNotIn("devices", d)   # the light Saturn emulator, shown everywhere

    def test_the_packages_install_what_the_definitions_start(self):
        fly = (PACKAGES / "flycast" / "flycast.mk").read_text(encoding="utf-8")
        # Pinned to the Android app's Flycast 2.7 tag's commit, not the movable
        # tag: the exact commit `git ls-remote` recorded for v2.7 (read
        # 2026-12-20), so a wrong 40-hex pin fails, and the recipe names the
        # tag it came from.
        self.assertRegex(fly, r"(?m)^FLYCAST_VERSION = 5aa091fde632fb332c8d8c34e280d62dc951954c$")
        self.assertIn("v2.7 tag's commit", fly)
        self.assertIn("-DLIBRETRO=OFF", fly)
        self.assertIn("-DUSE_GLES=ON", fly)
        self.assertIn("-DUSE_VULKAN=OFF", fly)
        upd = (REPO / "mods" / "10-update-emulators.sh").read_text(encoding="utf-8")
        self.assertRegex(upd, r'"Flycast 2\.7\|')
        m64 = (PACKAGES / "mupen64plus" / "mupen64plus.mk").read_text(encoding="utf-8")
        for part in ("ui-console", "input-sdl", "audio-sdl", "rsp-hle", "video-rice"):
            self.assertRegex(m64, r"(?m)^MUPEN64PLUS_PARTS = .*\b%s\b" % re.escape(part))
        self.assertIn("mupen64plus-video-GLideN64.so", m64)
        self.assertIn("USE_GLES=1", m64)
        self.assertIn("HOST_CPU=aarch64", m64)
        for entry in self.defs["mupen64plus"]["launch"]["linux"]:
            argv = entry["argv"]
            self.assertEqual(argv[argv.index("--plugindir") + 1], "/usr/lib/mupen64plus")
            self.assertEqual(argv[argv.index("--datadir") + 1], "/usr/share/mupen64plus")
        self.assertIn("PLUGINDIR=/usr/lib/mupen64plus", m64)
        self.assertIn("SHAREDIR=/usr/share/mupen64plus", m64)

    def test_the_cores_extra_fragment(self):
        frag = (FEATURES / "cores-extra.fragment").read_text(encoding="utf-8")
        self.assertNotRegex(frag, r"(?m)^# tiers:")   # every tier
        for sym in ("LIBRETRO_DOUBLECHERRYGB", "LIBRETRO_GPSP", "LIBRETRO_BSNES", "LIBRETRO_MEDNAFEN_SATURN",
                    "LIBRETRO_SWANSTATION", "LIBRETRO_MEDNAFEN_PSX_HW", "FLYCAST", "MUPEN64PLUS"):
            self.assertRegex(frag, r"(?m)^BR2_PACKAGE_%s=y$" % sym)
            pkg = sym.lower().replace("_", "-")
            self.assertTrue((PACKAGES / pkg / "Config.in").is_file(), pkg)
        # The SDL standalones run on Thimsy's SDL2 (KMSDRM and OpenGL ES only), which sdl.fragment
        # selects in every tier: they depend on thimsy-sdl2, and nothing here selects Buildroot's
        # SDL2 (CU-CORES-12 as revised at the wave 3 merge, CU-WAVE3-5).
        self.assertNotRegex(frag, r"(?m)^BR2_PACKAGE_SDL2\w*=y")
        sdl = (FEATURES / "sdl.fragment").read_text(encoding="utf-8")
        self.assertRegex(sdl, r"(?m)^BR2_PACKAGE_THIMSY_SDL2=y$")
        self.assertNotRegex(sdl, r"(?m)^# tiers:")
        for pkg in ("flycast", "mupen64plus"):
            config = (PACKAGES / pkg / "Config.in").read_text(encoding="utf-8")
            self.assertIn("depends on BR2_PACKAGE_THIMSY_SDL2", config, pkg)
            self.assertNotIn("select BR2_PACKAGE_SDL2", config, pkg)
            mk = (PACKAGES / pkg / (pkg + ".mk")).read_text(encoding="utf-8")
            self.assertRegex(mk, r"(?m)^%s_DEPENDENCIES = .*\bthimsy-sdl2\b" % pkg.upper(), pkg)


class Joey64Test(unittest.TestCase):
    """Joey64 (CU-JOEY64-LINUX-2): the N64 and 64DD default on every device, and its library in Applications."""

    @classmethod
    def setUpClass(cls):
        cls.defs = definitions()

    def test_the_game_definition(self):
        d = self.defs["joey64"]
        self.assertEqual(d["kind"], "standalone")
        self.assertEqual(d["packages"], ["com.joeysretro.joey64"])
        self.assertEqual(d["systems"], ["n64", "n64dd"])
        for ext in (".z64", ".n64", ".v64", ".ndd", ".d64", ".zip", ".7z"):   # Android's N64 line (joey64def-1)
            self.assertIn(ext, d["extensions"])
        self.assertEqual(d["config"]["home"], "/storage/.local/share/joey64")
        self.assertNotIn("main", d["config"])
        self.assertEqual(d["bios"], [{"slot": "joey64", "dir": "{card}/emulator_config/joey64/bios",
                                      "no_card_dir": "{home}/files/bios"}])
        self.assertEqual(d["defaults"], [{"system": "n64"}, {"system": "n64dd"}])
        self.assertNotIn("devices", d)   # the light profile's 1 GB devices too: open question 1, decided (b)
        e = d["launch"]["linux"][0]
        self.assertEqual(e["argv"], ["/usr/share/thimsy/joey64/joey64-run", "{file.path}"])
        self.assertEqual(e["env"], {"HOME": "/storage", "JOEY64_HOME": d["config"]["home"]})
        # Joey64 turns its own picture and touch by the turn joey64-run gives it (CU-JOEY64-LINUX-12).
        self.assertEqual((e["hook"], e["display"], e["sdl"], e["rotation"]), ("linked", "kms", True, {"mode": "none"}))
        self.assertEqual(e["first_frame_timeout_s"], 60)
        self.assertEqual(e["close"], {"step": "sigterm", "grace_ms": 15000})
        self.assertEqual(e["exit_key"], "hotkey+start")

    def test_its_library_is_the_same_apps_other_entry(self):
        # One app on both builds: Applications, Keep Running, Screen Orientation and the Button Map all go
        # by com.joeysretro.joey64, whether a game or the library started it (CU-GROUP-PARITY-B-3).
        g, e = self.defs["joey64"]["launch"]["linux"]
        self.assertEqual(e["id"], "app")
        self.assertEqual(e["argv"], ["/usr/share/thimsy/joey64/joey64-run"])
        for key in ("env", "hook", "display", "sdl", "rotation", "close", "first_frame_timeout_s", "exit_key"):
            self.assertEqual(e[key], g[key], key)

    def test_only_joey64_names_its_package(self):
        named = [n for n, d in self.defs.items() if "com.joeysretro.joey64" in d.get("packages", [])]
        self.assertEqual(named, ["joey64"])

    def test_n64_is_joey64s_then_mupen64plus_and_mupen64plus_next_stays_a_pick(self):
        # The files' order decides between two plain standalones (Emulators.cpp imageDefaultsFor), each
        # counted only while its program is installed: Mupen64Plus is N64's fallback without Joey64.
        defaults = [(n, e) for n, d in sorted(self.defs.items()) for e in d.get("defaults", [])
                    if e["system"] == "n64"]
        self.assertEqual(defaults, [("joey64", {"system": "n64"}), ("mupen64plus", {"system": "n64"})])
        without = {n: d for n, d in self.defs.items() if n != "joey64"}
        picks = image_defaults(without, "rk3566", 1024)
        self.assertEqual(picks["n64"], "org.mupen64plusae.v3.fzurita")
        self.assertNotIn("n64dd", picks)
        self.assertIn("n64", self.defs["retroarch"]["systems"])
        self.assertEqual(self.defs["mupen64plus"]["systems"], ["n64"])

    def test_the_seed_and_the_definition_name_the_same_root(self):
        run = (LINUX / "package" / "joey64" / "joey64-run").read_text(encoding="utf-8")
        first = (LINUX / "package" / "joey64" / "first-run.sh").read_text(encoding="utf-8")
        home = self.defs["joey64"]["config"]["home"]
        self.assertIn("JOEY64_HOME=${JOEY64_HOME:-%s}" % home, run)
        self.assertIn("home=${JOEY64_HOME:-%s}" % home, first)

    def test_only_the_wrappers_opt_into_vulkan(self):
        # D11's amendment (CU-JOEY64-LINUX-9, CU-HAKUX-LINUX-5): PanVK's opt-in is joey64-run's and hakux-run's,
        # on RK3566; no definition, RetroArch preset or other launch names Vulkan.
        for name, d in self.defs.items():
            text = json.dumps(d)
            with self.subTest(definition=name):
                self.assertNotIn("PAN_I_WANT", text)
                for e in d.get("launch", {}).get("linux", []):
                    for k, v in e.get("env", {}).items():
                        self.assertNotIn("VK_", k)
                        self.assertNotIn("vulkan", v.lower())
        for p in (REPO / "mods").rglob("*"):
            if p.is_file() and p.suffix in (".cfg", ".glslp", ".slangp", ".json", ".opt"):
                txt = p.read_text(encoding="utf-8", errors="replace")
                self.assertNotIn("PAN_I_WANT", txt, p)
                self.assertNotRegex(txt, r'video_driver\s*=\s*"vulkan"', p)


class HakuxTest(unittest.TestCase):
    """hakuX (CU-HAKUX-LINUX-2): Xbox where a device can run it, and its library in Applications."""

    @classmethod
    def setUpClass(cls):
        cls.defs = definitions()

    def test_the_definition(self):
        d = self.defs["hakux"]
        self.assertEqual(d["kind"], "standalone")
        self.assertEqual((d["packages"], d["systems"]), (["com.rfandango.haku_x"], ["xbox"]))
        home = d["config"]["home"]
        g, e = d["launch"]["linux"]
        self.assertEqual((g["id"], e["id"]), ("hakux", "app"))
        self.assertEqual(g["argv"], ["/usr/share/thimsy/hakux/hakux-run", "{file.path}"])
        self.assertEqual(e["argv"], g["argv"][:1])
        self.assertEqual(g["env"], {"HOME": "/storage", "HAKUX_HOME": home})
        self.assertEqual((g["hook"], g["display"], g["rotation"]), ("preload", "kms", {"mode": "none"}))
        for key in ("env", "hook", "display", "sdl", "rotation", "close", "first_frame_timeout_s", "exit_key"):
            self.assertEqual(e[key], g[key], key)
        self.assertGreater(g["close"]["grace_ms"], 10000)   # hakux kills its program after 10 s
        run = (LINUX / "package" / "hakux" / "hakux-run").read_text(encoding="utf-8")
        self.assertIn("HAKUX_HOME=${HAKUX_HOME:-%s}" % home, run)

    def test_the_disk_and_the_states_are_on_the_card(self):
        """CU-HAKUX-LINUX-6: the whole native folder, in the place Android's move gives it, the dashboard's C: too."""
        d = self.defs["hakux"]
        self.assertEqual(d["storage"]["card_folder"], "hakux")
        rows = {r["class"]: r for r in d["files"]["shared"]}
        # Nano takes the share base only for a home that is /storage/.local/share/<card_folder> (NanoEmuDefs.cpp).
        self.assertEqual({r["base"] for r in rows.values()}, {"share"})
        self.assertEqual(d["config"]["home"], "/storage/.local/share/hakux")
        self.assertEqual((rows["drive"]["rel"], rows["drive"]["card"], rows["drive"].get("point", "link")),
                         ("files/native", "native", "link"))
        self.assertEqual((rows["states"]["rel"], rows["states"]["card"], rows["states"]["point"]),
                         ("files/native/states", "native/states", "none"))
        self.assertEqual(d["files"]["shared"][0], rows["states"])   # moved one by one before the folder is
        bios = {b["slot"]: b for b in d["bios"]}
        self.assertEqual(bios["hakux"]["dir"], "{home}/files/console")
        self.assertEqual(bios["hakux_c"], {
            "slot": "hakux_c", "dir": "{card}/emulator_config/hakux/native/hdd/Partition2",
            "no_card_dir": "{home}/files/native/hdd/Partition2"})

    def test_shown_with_vulkan_and_two_gigabytes(self):
        devices = self.defs["hakux"]["devices"]
        self.assertTrue(visible(devices, "rk3566", 1980))     # the ARC-D
        self.assertFalse(visible(devices, "rk3566", 990))     # the ARC-S
        self.assertFalse(visible(devices, "h700", 990))
        self.assertTrue(visible(devices, "rk3588", 8192))


class PackagingTest(unittest.TestCase):
    def test_features_fragments(self):
        light = (FEATURES / "emulators-light.fragment").read_text(encoding="utf-8")
        for symbol in ("BR2_PACKAGE_LIBRETRO_FBNEO=y", "BR2_PACKAGE_LIBRETRO_MAME2003_PLUS=y",
                       "BR2_PACKAGE_LIBRETRO_MELONDSDS=y", "BR2_PACKAGE_PPSSPP=y",
                       "BR2_PACKAGE_SCUMMVM=y"):
            self.assertIn(symbol, light)
        for symbol in ("MAMEARCADE", "LIBRETRO_FLYCAST", "MUPEN64PLUS_NEXT", "YABASANSHIRO"):
            self.assertNotIn(symbol, light)
        defs = (FEATURES / "emu-defs.fragment").read_text(encoding="utf-8")
        self.assertIn("BR2_PACKAGE_THIMSY_EMULATORS=y", defs)

    def test_definitions_package_installs_every_file(self):
        mk = (LINUX / "package" / "thimsy-emulators" / "thimsy-emulators.mk").read_text(encoding="utf-8")
        self.assertIn("/usr/share/thimsy/emulators", mk)
        header = (REPO / "nano" / "NanoEmuDefs.h").read_text(encoding="utf-8")   # where Nano looks for them
        self.assertIn('kImageDir = "/usr/share/thimsy/emulators";', header)
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        self.assertRegex(build, r"(?m)^archive thimsy-emulators emulators mods/emulators$")


if __name__ == "__main__":
    unittest.main()
