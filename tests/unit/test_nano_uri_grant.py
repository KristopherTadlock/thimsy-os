"""NanoUriGrant: the folders Nano may give an app through system_server (NanoNetBridge's uri_grant).

hakuX, Azahar, SeedlessDS, WatermelonDS and ScummVM may be given any folder of internal storage or a card
or drive, but never a volume's root, Android/ (other apps' files; an app's own Android/data, media and obb folders
are its to have), the user's photos, videos, recordings and documents, or Nano Backup. Any other app is refused, so a property any root process can set never grants
more. An argument too long for the property (a card with a 36-character volume id, as on the Cube) comes in a file
Nano writes, named by a token in the command. The sources are the ones the patch creates.
"""
import os
import re
import tempfile

from tests import util
from tests.unit import test_screen_arrangement as arrangement

GAMMAOS = "frameworks/base/services/core/java/com/android/server/gammaos"
FIXTURES = os.path.join(util.TESTS, "fixtures/uri_grant")
CARD = "1A2B-3C4D"
CUBE = "00000000-0000-0000-0000-000000000001"   # the Cube's card


class UriGrantArgs(util.TestCase):
    classes = None

    @classmethod
    def setUpClass(cls):
        cls.build_error = None
        cls.javac, cls.java = util.java_tools()
        if not (cls.javac and cls.java):
            cls.build_error = "no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts"
            return
        text = arrangement.new_file(util.thimsy_patch(text=True), f"{GAMMAOS}/NanoUriGrant.java")
        assert text is not None, "the patch doesn't create NanoUriGrant.java"
        cls.work = tempfile.mkdtemp(prefix="thimsy-urigrant-")
        cls.classes = os.path.join(cls.work, "classes")
        os.makedirs(cls.classes)
        source = os.path.join(cls.work, "NanoUriGrant.java")
        with open(source, "w", encoding="utf-8") as f:
            f.write(text)
        proc = util.run([cls.javac, "-nowarn", "-encoding", "UTF-8", "-d", cls.classes, source,
                         os.path.join(FIXTURES, "UriGrantCheck.java")], timeout=300)
        if proc.returncode:
            raise AssertionError("javac failed:\n" + proc.stdout + proc.stderr)

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "work", None):
            util.rmtree(cls.work)

    def setUp(self):
        super().setUp()
        if self.build_error:
            self.skipTest(self.build_error)

    def parse(self, *args):
        proc = self.assertOk(util.run([self.java, "-cp", self.classes, "com.android.server.gammaos.UriGrantCheck"],
                                      input="".join(a + "\n" for a in args)))
        return [None if line == "-" else tuple(line.split("\t")) for line in proc.stdout.splitlines()]

    def resolve(self, *pairs):
        """(argFile, resolve) for each (command argument, file text or None), None for null."""
        proc = self.assertOk(util.run([self.java, "-cp", self.classes, "com.android.server.gammaos.UriGrantCheck",
                                       "resolve"],
                                      input="".join(f"{a}\t{'-' if t is None else t}\n" for a, t in pairs)))
        return [tuple(None if v == "-" else v for v in line.split("\t")) for line in proc.stdout.splitlines()]

    def test_the_cubes_card(self):
        """The Cube names its card by a UUID's 8-4-4-4-12."""
        self.assertEqual(self.parse(f"org.azahar_emu.azahar|{CUBE}|emulator_config/azahar",
                                    f"com.rfandango.haku_x|{CUBE.upper()}|ROMs/xbox",
                                    "org.scummvm.scummvm|0a1B2c3D-4e5F-6789-abcd-EF0123456789|Roms/scummvm"),
                         [("org.azahar_emu.azahar", f"{CUBE}:emulator_config/azahar"),
                          ("com.rfandango.haku_x", f"{CUBE.upper()}:ROMs/xbox"),
                          ("org.scummvm.scummvm", "0a1B2c3D-4e5F-6789-abcd-EF0123456789:Roms/scummvm")])
        refused = [f"org.azahar_emu.azahar|{v}|emulator_config/azahar" for v in (
            "00000000-0000-0000-0000-00000000000g", "000000000-000-0000-0000-000000000001",
            "00000000-0000-0000-0000-0000000000011", "00000000-0000-0000-0000-00000000001",
            "000000000000000000000000000000000001", f"{CUBE}-1", f"{CUBE}/..", f"../{CUBE}")]
        refused += [f"org.azahar_emu.azahar|{CUBE}|",                         # the card's root
                    f"org.azahar_emu.azahar|{CUBE}|DCIM"]
        self.assertEqual(self.parse(*refused), [None] * len(refused))

    def test_an_argument_too_long_for_the_property_comes_in_a_file(self):
        """SeedlessDS's folder on the Cube's card: 82 characters, more than the property holds with the
        sequence and verb. The command names the file by a token; the file holds the argument."""
        arg = f"com.seedlessds.app|{CUBE}|emulator_config/seedlessds"
        self.assertGreaterEqual(len(arg) + 25, 92)
        file = "/data/system/nano_uri_grant_1234567890123456.txt"
        self.assertEqual(self.resolve(("com.seedlessds.app|@1234567890123456", arg)), [(file, arg)])
        self.assertEqual(self.parse(arg), [("com.seedlessds.app", f"{CUBE}:emulator_config/seedlessds")])
        # A file for another package, or none: refused. So is anything in a file that parse refuses.
        one = "/data/system/nano_uri_grant_1.txt"
        self.assertEqual(self.resolve(("org.azahar_emu.azahar|@1234567890123456", arg),
                                      ("com.seedlessds.app|@1234567890123456", None),
                                      ("com.seedlessds.app|@1", "com.seedlessds.app"),
                                      ("com.seedlessds.app|@1", "com.seedlessds.appx|primary|ROMs")),
                         [(file, None), (file, None), (one, None), (one, None)])
        self.assertEqual(self.parse(f"com.seedlessds.app|{CUBE}|DCIM"), [None])

    def test_only_a_digit_token_names_a_file(self):
        """Anything else is the argument itself, which parse then refuses (two fields): never a path
        into another folder."""
        plain = f"com.seedlessds.app|{CUBE}|emulator_config/seedlessds"
        cases = ["com.seedlessds.app|@", "com.seedlessds.app|@12a", "com.seedlessds.app|@../../x",
                 "com.seedlessds.app|@" + "1" * 25, "com.seedlessds.app|@-1", "com.seedlessds.app|12",
                 "com.seedlessds.app|@1|x", plain]
        self.assertEqual(self.resolve(*[(c, plain) for c in cases]), [(None, c) for c in cases])
        self.assertEqual(self.parse(*cases[:-1]), [None] * (len(cases) - 1))

    def test_nano_sends_it_as_system_server_reads_it(self):
        """NanoSdMove.cpp's sdUriCommand writes the file NanoUriGrant.argFile names, holding the
        argument, with a digit token, and refuses one longer than ARG_FILE_MAX bytes."""
        patch = util.thimsy_patch(text=True)
        java = arrangement.new_file(patch, f"{GAMMAOS}/NanoUriGrant.java")
        nano = arrangement.new_file(patch, "frameworks/base/cmds/gammaos-nano/NanoSdMove.cpp")
        prefix = re.search(r'ARG_FILE_PREFIX = "([^"]+)"', java).group(1)
        self.assertIn(f'return "{prefix}" + token + ".txt";', nano)
        limit = re.search(r"ARG_FILE_MAX = (\d+);", java).group(1)
        self.assertIn(f"if (arg.size() > {limit}) {{", nano)
        self.assertIn('arg = std::string(pkg) + "|@" + token;', nano)
        self.assertIn("const std::string token = std::to_string(uptimeMillis()) + std::to_string(getpid());", nano)
        self.assertIn("sdUriArgWrite(sdUriArgFile(token), arg)", nano)
        self.assertNotIn("too long to send (volume", nano)

    def test_emulator_folders(self):
        self.assertEqual(self.parse(f"org.azahar_emu.azahar|{CARD}|emulator_config/azahar",
                                    f"com.seedlessds.app|{CARD.lower()}|emulator_config/seedlessds",
                                    "com.rfandango.haku_x|primary|ROMs/xbox",
                                    "org.azahar_emu.azahar|primary|3DS/sdmc"),
                         [("org.azahar_emu.azahar", f"{CARD}:emulator_config/azahar"),
                          ("com.seedlessds.app", f"{CARD.lower()}:emulator_config/seedlessds"),
                          ("com.rfandango.haku_x", "primary:ROMs/xbox"),
                          ("org.azahar_emu.azahar", "primary:3DS/sdmc")])

    def test_armsx2_gets_the_system_folders_nano_seeds_it_with(self):
        """Item romseed49: ARMSX2 lists a folder of its game list only while the system holds a grant for
        it (romsAccessible), so Nano gives it the PS2 system folder as if picked in the folder picker. A system
        folder's name may hold spaces; the ROMs root and the protected folders stay refused."""
        self.assertEqual(self.parse("com.armsx2|primary|Roms/Sony Playstation 2",
                                    f"com.armsx2|{CARD}|Roms/Sony Playstation 2"),
                         [("com.armsx2", "primary:Roms/Sony Playstation 2"),
                          ("com.armsx2", f"{CARD}:Roms/Sony Playstation 2")])
        self.assertEqual(self.parse("org.dolphinemu.dolphinemu|primary|Roms/Nintendo GameCube"),
                         [("org.dolphinemu.dolphinemu", "primary:Roms/Nintendo GameCube")])
        self.assertEqual(self.parse("org.dolphinemu.dolphinemu|primary|", "org.dolphinemu.dolphinemu|primary|DCIM"),
                         [None, None])
        refused = ["com.armsx2|primary|", "com.armsx2|primary|Android/data/other.app", "com.armsx2|primary|DCIM",
                   f"com.armsx2|{CARD}|Nano Backup/x", "com.armsx2|primary|Roms/a|b"]
        self.assertEqual(self.parse(*refused), [None] * len(refused))
        # Only the apps Nano seeds a folder for: not the others whose settings it edits without one.
        for pkg in ("com.retroarch.aarch64", "org.ppsspp.ppsspp", "com.flycast.emulator"):
            self.assertEqual(self.parse(f"{pkg}|primary|Roms/gc"), [None], pkg)
    def test_joey64_folders(self):
        """Joey64's first-run hook (mods/joey64-first-run.hook) asks for its ROMs folder and its data folder on the card."""
        self.assertEqual(self.parse("com.joeysretro.joey64|primary|ROMs/n64",
                                    f"com.joeysretro.joey64|{CUBE}|emulator_config/joey64",
                                    f"com.joeysretro.joey64|{CUBE}|DCIM"),
                         [("com.joeysretro.joey64", "primary:ROMs/n64"),
                          ("com.joeysretro.joey64", f"{CUBE}:emulator_config/joey64"), None])

    def test_m64plus_fz_folders(self):
        """romseed53-3: M64Plus FZ gets the N64 folders whose games Nano writes into its library (it opens each
        game by a document URI under one of its grants), on internal storage and on the Cube's card."""
        self.assertEqual(self.parse("org.mupen64plusae.v3.fzurita|primary|ROMs/n64",
                                    f"org.mupen64plusae.v3.fzurita|{CUBE}|ROMs/n64",
                                    "org.mupen64plusae.v3.fzurita|primary|DCIM",
                                    "org.mupen64plusae.v3.fzurita.pro|primary|ROMs/n64"),
                         [("org.mupen64plusae.v3.fzurita", "primary:ROMs/n64"),
                          ("org.mupen64plusae.v3.fzurita", f"{CUBE}:ROMs/n64"), None, None])

    def test_drive_with_a_long_uuid(self):
        uuid = "0123456789abcdef0123456789ABCDEF"
        self.assertEqual(self.parse(f"com.rfandango.haku_x|{uuid}|ROMs/xbox"),
                         [("com.rfandango.haku_x", f"{uuid}:ROMs/xbox")])

    def test_an_ntfs_drive(self):
        """Android names an NTFS drive by its serial, 16 hex digits: its folders are given as a card's are."""
        ntfs = "0123456789ABCDEF"
        self.assertEqual(self.parse(f"com.rfandango.haku_x|{ntfs}|ROMs/xbox",
                                    f"me.magnum.melondualds|{ntfs.lower()}|ROMs/nds"),
                         [("com.rfandango.haku_x", f"{ntfs}:ROMs/xbox"),
                          ("me.magnum.melondualds", f"{ntfs.lower()}:ROMs/nds")])
        refused = [f"com.rfandango.haku_x|{v}|ROMs/xbox" for v in (
            ntfs[:-1], ntfs + "0", ntfs[:-1] + "G", "01234567-89ABCDEF")]
        refused += [f"com.rfandango.haku_x|{ntfs}|", f"com.rfandango.haku_x|{ntfs}|DCIM"]
        self.assertEqual(self.parse(*refused), [None] * len(refused))

    def test_any_folder_but_the_protected_ones(self):
        self.assertEqual(self.parse("me.magnum.melondualds|primary|ROMs/nds",
                                    f"me.magnum.melondualds|{CARD}|BIOS",
                                    "me.magnum.melondualds|primary|Download",
                                    "org.scummvm.scummvm|primary|ROMs/scummvm/Monkey Island (CD)",
                                    f"org.scummvm.scummvm|{CARD}|Games/ScummVM",
                                    "org.scummvm.scummvm|primary|Music/Androids",
                                    "com.rfandango.haku_x|primary|ROMs"),
                         [("me.magnum.melondualds", "primary:ROMs/nds"),
                          ("me.magnum.melondualds", f"{CARD}:BIOS"),
                          ("me.magnum.melondualds", "primary:Download"),
                          ("org.scummvm.scummvm", "primary:ROMs/scummvm/Monkey Island (CD)"),
                          ("org.scummvm.scummvm", f"{CARD}:Games/ScummVM"),
                          ("org.scummvm.scummvm", "primary:Music/Androids"),
                          ("com.rfandango.haku_x", "primary:ROMs")])

    def test_the_apps_own_android_folders(self):
        self.assertEqual(self.parse("org.scummvm.scummvm|primary|Android/data/org.scummvm.scummvm/files",
                                    "me.magnum.melondualds|primary|Android/media/me.magnum.melondualds",
                                    f"org.vita3k.emulator|{CARD}|Android/data/org.vita3k.emulator",
                                    f"com.rfandango.haku_x|{CARD}|android/obb/com.rfandango.haku_x"),
                         [("org.scummvm.scummvm", "primary:Android/data/org.scummvm.scummvm/files"),
                          ("me.magnum.melondualds", "primary:Android/media/me.magnum.melondualds"),
                          None,                                     # not one of the apps
                          ("com.rfandango.haku_x", f"{CARD}:android/obb/com.rfandango.haku_x")])

    def test_refused(self):
        refused = [
            "me.magnum.melondualds|primary|",                      # the whole storage
            f"org.scummvm.scummvm|{CARD}|",
            "com.rfandango.haku_x|primary|Android",                # other apps' files
            "org.scummvm.scummvm|primary|android/data/org.ppsspp.ppsspp",
            "org.scummvm.scummvm|primary|Android/data",
            "org.scummvm.scummvm|primary|Android/data/org.scummvm.scummvm.evil",
            "org.scummvm.scummvm|primary|Android/data/ORG.SCUMMVM.SCUMMVM",
            "org.scummvm.scummvm|primary|Android/system/org.scummvm.scummvm",
            "org.scummvm.scummvm|primary|Android/data/../data/org.ppsspp.ppsspp",
            f"org.azahar_emu.azahar|{CARD}|Android/obb",
            "me.magnum.melondualds|primary|DCIM",                  # the user's own files
            "com.seedlessds.app|primary|DCIM/Camera",
            "org.scummvm.scummvm|primary|pictures",
            "org.scummvm.scummvm|primary|Movies",
            "com.rfandango.haku_x|primary|Recordings",
            "org.scummvm.scummvm|primary|Documents/ROMs",
            "me.magnum.melondualds|primary|Nano Backup",           # what Nano set aside
            "me.magnum.melondualds|primary|ROMs/../DCIM",
            f"org.azahar_emu.azahar|{CARD}|emulator_config/../Android/data",
            "me.magnum.melondualds|primary|./DCIM",
            "com.rfandango.haku_x|primary|ROMs/",
            "me.magnum.melondualds|primary|ROMs//nds",
            "me.magnum.melondualds|primary|/ROMs",
            "me.magnum.melondualds|primary|ROMs/a:b",
            "me.magnum.melondualds|primary|ROMs/a\\b",
            "com.rfandango.haku_x|primary:ROMs|xbox",
            "com.rfandango.haku_x|primary|ROMs/xbox|extra",
            "com.rfandango.haku_x|primary",
            "",
            "|primary|ROMs/xbox",                                 # no package
            "haku_x|primary|ROMs/xbox",                           # not one of the apps
            "com.example.app|primary|ROMs/xbox",
            f"com.example.app|{CARD}|emulator_config/azahar",
            "com.rfandango.haku x|primary|ROMs/xbox",
            "com.rfandango.haku_x|Primary|ROMs/xbox",             # not a volume
            "com.rfandango.haku_x|-|ROMs/xbox",
            "com.rfandango.haku_x|1A2B|ROMs/xbox",
            f"com.rfandango.haku_x|{CARD}-0|ROMs/xbox",
            "org.azahar_emu.azahar|../x|emulator_config/azahar",
            "org.azahar_emu.azahar||emulator_config/azahar",
        ]
        self.assertEqual(self.parse(*refused), [None] * len(refused))

    def test_other_spellings_of_protected_folders(self):
        refused = [
            "me.magnum.melondualds|primary|DCIM.",                 # trailing dot
            "me.magnum.melondualds|primary|DCIM ",                 # trailing space
            "me.magnum.melondualds|primary|DC\u200bIM",            # zero-width space
            "me.magnum.melondualds|primary|D\u00adCIM/Camera",     # soft hyphen
            "me.magnum.melondualds|primary|NANOBA~1",              # FAT 8.3 alias of Nano Backup
            f"me.magnum.melondualds|{CARD}|DOCUME~1/ROMs",
            f"me.magnum.melondualds|{CARD}|PICTUR~1",
            f"me.magnum.melondualds|{CARD}|RE1A2B~1",
            "me.magnum.melondualds|primary|Nano Bac\u212aup",      # Kelvin sign folds to k
            "me.magnum.melondualds|primary|Picture\u017f",         # long s folds to s
            "me.magnum.melondualds|primary|\u200b",                # folds to nothing
            "org.scummvm.scummvm|primary|Android./data/org.scummvm.scummvm",
            "org.scummvm.scummvm|primary|Andr\u200boid/data/org.scummvm.scummvm",
            "org.scummvm.scummvm|primary|Android/data./org.scummvm.scummvm",
            "org.scummvm.scummvm|primary|Android/da\u200bta/org.scummvm.scummvm",
            "org.scummvm.scummvm|primary|ANDROI~1/data/org.scummvm.scummvm",
            "org.scummvm.scummvm|primary|Android ",
        ]
        self.assertEqual(self.parse(*refused), [None] * len(refused))

    def test_non_ascii_folders(self):
        allowed = [
            "com.rfandango.haku_x|primary|\u30b2\u30fc\u30e0/GBA",
            "com.rfandango.haku_x|primary|Juegos cl\u00e1sicos",
            "org.scummvm.scummvm|primary|M\u00fasica",
            f"org.scummvm.scummvm|{CARD}|\u00c9mulateurs/ScummVM",
            "org.scummvm.scummvm|primary|GAMES~1",
            "org.scummvm.scummvm|primary|DCIM2",
        ]
        results = self.parse(*allowed)
        self.assertEqual(len(results), len(allowed))
        for arg, result in zip(allowed, results):
            self.assertIsNotNone(result, arg)
            self.assertEqual(result[0], arg.split("|")[0])
