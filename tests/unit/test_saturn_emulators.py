"""Saturn emulators on Android: the Beetle Saturn core is the default, the YabaSanshiro core is
gone everywhere, and YabaSanshiro 2 (the standalone app) is an alternative, not a default.
Linux is the exception (CU-YABA2-LINUX-1): its YabaSanshiro 2 standalone is the default there,
pinned by linux/tests/test_emulator_defs.py; nothing here reads the Linux definitions."""
import glob
import json
import os
import re

from tests import util

M = util.MODS
PROFILES = os.path.join(util.ROOT, "installer/catalog/profiles")
SAMPLE = os.path.join(util.ROOT, "installer/docs/protocol-samples/resolve-rg-cube-heavy.jsonl")
NANO = os.path.join(util.AOSP, "frameworks/base/cmds/gammaos-nano")
# The real package has an extra "o": yabasanshioro2.
Y2_PACKAGE = "org.devmiyax.yabasanshioro2"


def text(path):
    return util.slurp(path, text=True)


def y2_apk_is_live():
    return any(l.startswith("apk") and Y2_PACKAGE in l for l in text(f"{M}/added-apps.txt").splitlines())


def profile_lines(name):
    return [l for l in text(f"{PROFILES}/{name}.yaml").splitlines() if "id:" in l]


class Saturn(util.TestCase):
    def test_core_is_gone_from_the_lists(self):
        for path in (f"{M}/retroarch-cores.txt", f"{M}/retroarch-cores.lock", f"{M}/esde-emulators.txt",
                     f"{M}/nano-systems.txt", SAMPLE, *glob.glob(f"{PROFILES}/*.yaml")):
            body = text(path)
            for line in body.splitlines():
                if line.lstrip().startswith("#"):
                    continue
                low = line.lower()
                self.assertNotIn("yabasanshiro_libretro", low, path)
                self.assertNotIn("ra64.yabasanshiro", low, path)
                self.assertFalse(re.search(r"id: yabasanshiro\b(?!2)", low), path)
                self.assertFalse(re.search(r"\"id\":\"yabasanshiro\"", low), path)
                self.assertFalse(re.match(r"(d - )?yabasanshiro\b", low), f"{path}: {line}")
                self.assertFalse(re.match(r"saturn(jp)?\s+yabasanshiro\s*$", low), f"{path}: {line}")

    def test_core_is_gone_from_the_nano_source(self):
        """The patch carries Nano's button map (retropad.json): no YabaSanshiro core entry, and Beetle
        Saturn's entry covers the Saturn. (ES-DE's own table still lists the core; the shipped-core
        check keeps it from showing.)"""
        patch = util.thimsy_patch(text=True)
        self.assertNotIn('+      "library": "YabaSanshiro",', patch)
        self.assertNotIn("yabasanshiro_libretro_android.so", patch)
        saturn = patch.split('+    "mednafen_saturn": {', 1)[1].split('+    "', 1)[0]
        self.assertIn('"library": "Beetle Saturn"', saturn)
        self.assertIn('"saturn"', saturn)

    def test_beetle_saturn_is_the_default_core(self):
        cores = [l for l in text(f"{M}/retroarch-cores.txt").splitlines() if not l.startswith("#")]
        self.assertTrue(any(re.match(r"D - mednafen_saturn\b", l) for l in cores))
        self.assertTrue(text(f"{M}/retroarch-cores.lock").count("mednafen_saturn_libretro_android.so.zip"))
        nano = text(f"{M}/nano-systems.txt")
        self.assertRegex(nano, r"(?m)^saturn\s.*player=saturn\.ra64\.mednafen_saturn\s*$")
        esde = text(f"{M}/esde-emulators.txt")
        self.assertRegex(esde, r"(?m)^saturn\s+Beetle Saturn\s*$")
        self.assertRegex(esde, r"(?m)^saturnjp\s+Beetle Saturn\s*$")

    def test_profiles_default_to_beetle_saturn(self):
        for name in ("heavy", "medium"):
            lines = profile_lines(name)
            saturn = [l for l in lines if 'system: "Saturn"' in l]
            self.assertEqual(len(saturn), 1, name)
            self.assertIn("id: mednafen_saturn", saturn[0], name)
            self.assertIn("default: true", saturn[0], name)
            y2 = [l for l in lines if "id: yabasanshiro2" in l]
            # Setup lists only what a build installs: the row goes in with the APK line.
            self.assertEqual(len(y2), 1 if y2_apk_is_live() else 0, name)
            for l in y2:
                self.assertNotIn("default", l, name)
                self.assertIn("name: YabaSanshiro 2", l, name)
        self.assertFalse([l for l in profile_lines("light") if "yabasanshiro" in l])

    def test_protocol_sample_matches_the_heavy_profile(self):
        sample = json.loads(text(SAMPLE).splitlines()[0])
        found = []

        def walk(node):
            if isinstance(node, dict):
                if node.get("id") in ("mednafen_saturn", "yabasanshiro", "yabasanshiro2"):
                    found.append(node)
                for v in node.values():
                    walk(v)
            elif isinstance(node, list):
                for v in node:
                    walk(v)
        walk(sample)
        by_id = {n["id"]: n for n in found}
        self.assertEqual(sorted(by_id), ["mednafen_saturn", "yabasanshiro2"] if y2_apk_is_live() else ["mednafen_saturn"])
        self.assertTrue(by_id["mednafen_saturn"]["default"])
        self.assertEqual(by_id["mednafen_saturn"]["system"], "Saturn")
        if "yabasanshiro2" in by_id:
            self.assertEqual(by_id["yabasanshiro2"]["name"], "YabaSanshiro 2")

    def test_installer_translations_name_the_app(self):
        for path in glob.glob(f"{util.ROOT}/installer/catalog/i18n/*.yaml"):
            body = text(path)
            self.assertIn('"YabaSanshiro 2": ', body, path)
            self.assertNotIn('"Saturn (accurate)"', body, path)

    def test_yabasanshiro2_has_a_player_and_a_launcher(self):
        catalog = f"{NANO}/ps3xmb/daijishou/SegaSaturn.json"
        if not os.path.isfile(catalog):
            self.skipTest(f"no Nano catalog at {catalog}")
        players = {p["uniqueId"]: p for p in json.loads(text(catalog))["playerList"]}
        player = players[f"saturn.{Y2_PACKAGE}"]
        self.assertIn("org.uoyabause.android.FileNameEx {file.path}", player["amStartArguments"])
        self.assertNotIn("FileNameUri", player["amStartArguments"])
        self.assertIn(Y2_PACKAGE + "/org.uoyabause.android.Yabause", player["amStartArguments"])
        self.assertIn("m3u", player["acceptedFilenameRegex"])
        self.assertIn("m3u", players["saturn.ra64.mednafen_saturn"]["acceptedFilenameRegex"])
        self.assertIn("saturn.ra64.mednafen_saturn", players)

    def test_saturn_lists_only_what_beetle_can_open(self):
        """Beetle Saturn opens ccd, chd, cue, m3u and toc. Nano takes the Saturn list's extensions from
        the player, so .iso, .bin, .mds and .zip Saturn files are not listed any more (yaba2-8)."""
        catalog = f"{NANO}/ps3xmb/daijishou/SegaSaturn.json"
        if not os.path.isfile(catalog):
            self.skipTest(f"no Nano catalog at {catalog}")
        players = {p["uniqueId"]: p for p in json.loads(text(catalog))["playerList"]}
        rx = players["saturn.ra64.mednafen_saturn"]["acceptedFilenameRegex"]
        self.assertEqual(sorted(re.search(r"\(\?:([^)]*)\)", rx).group(1).split("|")),
                         ["ccd", "chd", "cue", "m3u", "toc"])

    def test_yabasanshiro2_is_never_a_default(self):
        for path in (f"{M}/nano-systems.txt", f"{M}/esde-emulators.txt"):
            self.assertNotIn("yabasanshioro2", text(path).lower(), path)
            self.assertNotRegex(text(path), r"(?im)^saturn(jp)?\s.*yaba\s*sanshiro\s*2", path)

    def test_release_needs_the_yabasanshiro2_apk(self):
        """The project publishes no APK, so Thimsy builds one (tools/yabasanshiro2) and mirrors it; the
        line in added-apps.txt must be live. A release check (THIMSY_RELEASE_CHECK=1) fails without it."""
        if os.environ.get("THIMSY_RELEASE_CHECK") != "1":
            self.skipTest("set THIMSY_RELEASE_CHECK=1 to require the YabaSanshiro 2 APK line")
        body = text(f"{M}/added-apps.txt")
        live = [l for l in body.splitlines() if l.startswith("apk") and Y2_PACKAGE in l]
        self.assertTrue(live, "YabaSanshiro 2 is offered to users but its APK is not mirrored yet: "
                              "fill in the commented line in mods/added-apps.txt (file, url, sha256) and enable it")
        self.assertNotIn("<", live[0], "added-apps.txt still has a placeholder in the YabaSanshiro 2 line")

    def test_the_apk_line_is_either_off_or_complete(self):
        body = text(f"{M}/added-apps.txt")
        live = [l for l in body.splitlines() if l.startswith("apk") and Y2_PACKAGE in l]
        if live:
            self.assertRegex(live[0], r"sha256=[0-9a-f]{64}")
            self.assertNotIn("<", live[0])
            self.assertNotIn(".pro", live[0])
        else:
            self.assertIn("# apk  YabaSanshiro2-<VERSION>.apk", body)


def patch_section(rel):
    patch = util.thimsy_patch(text=True)
    head = f"diff --git a/{rel} b/{rel}\n"
    return patch.split(head, 1)[1].split("\ndiff --git ", 1)[0]


class YabaSanshiro2Plays(util.TestCase):
    """Build 51 (yabafix52): YabaSanshiro 2 played no game and had no BIOS. The app's own source says why:
    an external launch with FileNameUri is refused unless the app is Pro (it shows a toast and closes), wants
    a content URI of a game in its own library (the free build keeps three), and Nano passed a path in it;
    FileNameEx (a path, what the app's own list and its benchmark use) is not gated. The app reads files by
    path, so it is on the All files access lists like the other emulators on the card."""

    def test_nano_launches_it_with_the_path_extra(self):
        section = patch_section("frameworks/base/cmds/gammaos-nano/ps3xmb/daijishou/SegaSaturn.json")
        added = [l[1:] for l in section.splitlines() if l.startswith("+") and not l.startswith("+++")]
        removed = [l[1:] for l in section.splitlines() if l.startswith("-") and not l.startswith("---")]
        new = [l for l in added if "org.devmiyax.yabasanshioro2/org.uoyabause.android.Yabause" in l]
        old = [l for l in removed if "org.devmiyax.yabasanshioro2/org.uoyabause.android.Yabause" in l]
        self.assertEqual(len(new), 1)
        self.assertEqual(len(old), 1)
        self.assertIn("-e org.uoyabause.android.FileNameEx {file.path}", new[0])
        self.assertNotIn("FileNameUri", new[0])
        self.assertIn("FileNameUri", old[0])
        # The Pro build (a different package) is not touched.
        self.assertFalse([l for l in added if "yabasanshioro2.pro" in l])

    def test_it_reads_games_by_path_so_it_is_on_the_storage_lists(self):
        gammaos = "frameworks/base/services/core/java/com/android/server/gammaos"
        for rel, start in (
                (f"{gammaos}/NanoPermGrantBridge.java", "PACK_IN_EMULATORS = {"),
                ("packages/providers/MediaProvider/src/com/android/providers/media/util/ThimsyStorageDenylist.java",
                 "PACK_IN_EMULATORS = {"),
                (f"{gammaos}/NanoCardGroups.java", "CARD_EMULATORS = List.of(")):
            added = [l for l in patch_section(rel).splitlines() if l.startswith("+")]
            self.assertTrue(any(Y2_PACKAGE in l for l in added), rel)

    def test_a_choice_saved_before_the_fix_is_brought_up_to_date_where_it_is_read(self):
        """review52: a system, a game or a Recently Played row saved with YabaSanshiro 2 on build 51 kept
        FileNameUri; each is rewritten to FileNameEx as it is read (nanolaunch::migrateYaba2Intent,
        host-tested in NanoAppLaunch_test.cpp), the ES-DE game list's before its catalog match."""
        nano = "frameworks/base/cmds/gammaos-nano/"

        def added(rel):
            return "\n".join(l[1:] for l in patch_section(nano + rel).splitlines()
                             if l.startswith("+") and not l.startswith("+++"))

        xmb = added("NanoMenuXmb.cpp")
        self.assertIn("    nanolaunch::migrateYaba2Intent(&sys.launchIntent);", xmb)   # jsonToSystem: config, card, bundled
        self.assertIn("nanolaunch::migrateYaba2Intent(&e.launchIntent);", xmb)        # Recently Played
        self.assertIn("nanolaunch::migrateYaba2Intent(&am);", added("NanoMenuPS3EmuCatalog.cpp"))
        esde = added("NanoEsdeStore.cpp")
        self.assertLess(esde.index("nanolaunch::migrateYaba2Intent(&am);"),
                        esde.index("if (mEmuCatalog[i].amArgs == am) cat = i;"))
        self.assertIn("bool migrateYaba2Intent(std::string* t);", added("NanoLaunch.h"))
