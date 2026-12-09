"""Joey64: an extra Nintendo 64 emulator. M64Plus FZ stays the default everywhere."""
import json
import os
import re

from tests import util

M = util.MODS
PROFILES = os.path.join(util.ROOT, "installer/catalog/profiles")
I18N = os.path.join(util.ROOT, "installer/catalog/i18n")
PACKAGE = "com.joeysretro.joey64"
FZ = "org.mupen64plusae.v3.fzurita"


def text(path):
    return util.slurp(path, text=True)


def profile_ids(name):
    return re.findall(r"^\s+- \{ id: ([\w-]+),", text(f"{PROFILES}/{name}.yaml").split("cores:")[0], re.M)


class Joey64(util.TestCase):
    def test_default_n64_emulator_is_unchanged(self):
        nano = [l for l in text(f"{M}/nano-systems.txt").splitlines() if l.startswith("n64 ")]
        self.assertEqual(len(nano), 1)
        self.assertIn(f"package={FZ}", nano[0])
        self.assertNotIn("joey", nano[0].lower())
        for system in ("n64", "n64dd"):
            line = [l for l in text(f"{M}/esde-emulators.txt").splitlines() if l.startswith(system + " ")]
            self.assertEqual(len(line), 1, system)
            self.assertIn("M64Plus FZ (Standalone)", line[0])
            self.assertNotIn("joey", line[0].lower())

    def test_profiles_list_it_after_m64plus_fz(self):
        for name in ("medium", "heavy"):
            ids = profile_ids(name)
            self.assertIn("joey64", ids, name)
            self.assertEqual(ids.index("joey64"), ids.index("m64plus-fz") + 1, name)
        self.assertNotIn("joey64", profile_ids("light"))

    def test_every_translation_file_names_it(self):
        files = [f for f in os.listdir(I18N) if f.endswith(".yaml")]
        self.assertGreaterEqual(len(files), 22)
        for f in files:
            self.assertIn('"Joey64": "Joey64"', text(f"{I18N}/{f}").splitlines(), f)

    def test_apk_line_is_pinned_and_from_the_official_release(self):
        lines = [l for l in text(f"{M}/added-apps.txt").splitlines() if l.startswith("apk") and PACKAGE in l]
        self.assertEqual(len(lines), 1)
        f = dict(re.findall(r"(\w+)=(\S+)", lines[0]))
        self.assertEqual(f["package"], PACKAGE)
        self.assertRegex(f["sha256"], r"^[0-9a-f]{64}$")
        self.assertTrue(f["url"].startswith("https://github.com/JoeysRetroHandhelds/Joey64/releases/download/"))
        self.assertTrue(f["source"].startswith("https://github.com/JoeysRetroHandhelds/Joey64"))
        self.assertIn(os.path.basename(f["url"]), lines[0].split()[1])

    def test_nano_players_are_extra_and_not_first(self):
        """The patch adds the player to the end of Nano's Nintendo 64 list (after M64Plus FZ's entries)
        and to the new Nintendo 64DD list."""
        patch = text(f"{util.ROOT}/patches/thimsy/0001-thimsy.patch")
        for fn, uid in (("Nintendo64.json", "n64"), ("Nintendo64DD.json", "n64dd")):
            head = f"diff --git a/frameworks/base/cmds/gammaos-nano/ps3xmb/daijishou/{fn} "
            section = patch.split(head, 1)[1].split("\ndiff --git ", 1)[0]
            added = [l[1:] for l in section.splitlines() if l.startswith("+") and not l.startswith("+++")]
            self.assertIn(f'      "uniqueId": "{uid}.{PACKAGE}",', added)
            if uid == "n64dd":
                players = json.loads("\n".join(added))["playerList"]
                ids = [p["uniqueId"] for p in players]
                self.assertNotEqual(ids[0], f"{uid}.{PACKAGE}")
                p = players[ids.index(f"{uid}.{PACKAGE}")]
                self.assertIn(f"-n {PACKAGE}/{PACKAGE}.MainActivity", p["amStartArguments"])
                self.assertIn("android.intent.action.VIEW", p["amStartArguments"])
                self.assertIn("-d {file.uri}", p["amStartArguments"])
                self.assertTrue(re.search(p["acceptedFilenameRegex"], "game.ndd"))
            else:
                # An addition to the existing list: the first player (RetroArch's) is context, not added.
                self.assertNotIn(f'"uniqueId": "{uid}.ra64', "\n".join(added[:5]))

    def test_hotkey_profile(self):
        d = json.loads(text(f"{M}/hotkeys/joey64.json"))
        self.assertEqual(d["packages"], [PACKAGE])
        self.assertEqual(d["actions"]["quit"], {"driver": "exit"})
