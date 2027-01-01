# SPDX-License-Identifier: MIT
"""linux/package/pocket-native/pocket-native-run (CU-POCKET-NATIVE-2), with a stand-in engine."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
RUN = LINUX / "package/pocket-native/pocket-native-run"
TITLE = "0004000000030800"

# Says what it was started with; exits 4 once with a pick when $PICK names one.
ENGINE = """#!/bin/sh
{
    echo "arg=$1"
    echo "so=$ZAKURO_RECOMPILED"
    echo "data=$ZAKURO_DATA"
    echo "roms=$POCKET_NATIVE_ROMS"
    echo "turn=$ZAKURO_PANEL_ROTATE"
    echo "engine=$POCKET_NATIVE_ENGINE"
} >>"$SEEN"
if [ "$1" = --manage ] && [ -n "$PICK" ] && [ ! -e "$SEEN.picked" ]; then
    : >"$SEEN.picked"
    echo "$PICK" >"$ZAKURO_ROOT/engine/next"
    exit 4
fi
exit 0
"""


def cartridge(path):
    image = bytearray(0x200)
    image[0x100:0x104] = b"NCSD"
    image[0x108:0x110] = int(TITLE, 16).to_bytes(8, "little")
    path.write_bytes(bytes(image))


@unittest.skipUnless(os.name == "posix" and shutil.which("od"), "runs the script with a POSIX shell")
class PocketNativeRun(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="thimsy-pn-"))
        self.addCleanup(shutil.rmtree, str(self.dir), True)
        engine = self.dir / "root/usr/lib/pocket-native/engine"
        engine.mkdir(parents=True)
        (engine / "pocket-native").write_text(ENGINE, newline="\n")
        (engine / "pocket-native").chmod(0o755)
        self.files = self.dir / "drive/emulator_config/pocket-native"
        self.rom = self.dir / "game.3ds"
        cartridge(self.rom)
        self.seen = self.dir / "seen"

    def translated(self):
        game = self.files / "games" / TITLE
        game.mkdir(parents=True)
        (game / "title.so").write_text("")

    def run_it(self, *args, **env):
        e = {"PATH": os.environ["PATH"], "THIMSY_ROOT": str(self.dir / "root"),
             "THIMSY_CARD_FILES": str(self.files), "SEEN": str(self.seen)}
        e.update(env)
        done = subprocess.run(["sh", str(RUN)] + [str(a) for a in args], env=e, capture_output=True, text=True,
                              timeout=30)
        self.assertEqual(done.returncode, 0, done.stderr)
        log = self.seen.read_text().splitlines() if self.seen.exists() else []
        log += [line for f in sorted(self.files.glob("**/log.txt")) for line in f.read_text().splitlines()]
        return log

    def starts(self):
        return [line[4:] for line in self.seen.read_text().splitlines() if line.startswith("arg=")]

    def test_a_translated_cartridge_plays_at_once(self):
        self.translated()
        self.run_it(self.rom, THIMSY_PANEL_ROTATION="270")
        seen = self.seen.read_text()
        self.assertEqual(self.starts(), [str(self.rom)])
        self.assertIn("so=%s/games/%s/title.so\n" % (self.files, TITLE), seen)
        self.assertIn("data=%s/saves/%s\n" % (self.files, TITLE), seen)
        self.assertIn("roms=%s/drive/ROMs/n3ds\n" % self.dir, seen)
        self.assertIn("turn=90\n", seen)
        self.assertIn("engine=%s/root/usr/lib/pocket-native/engine\n" % self.dir, seen)

    def test_the_apps_copy_plays_as_the_update_and_dlc_are_beside_it(self):
        self.translated()
        copy = self.files / "roms" / (TITLE + ".3ds")
        copy.parent.mkdir(parents=True)
        cartridge(copy)
        self.run_it(self.rom)
        self.assertEqual(self.starts(), [str(copy)])

    def test_one_not_translated_and_another_format_open_the_app(self):
        other = self.dir / "game.cia"
        other.write_bytes(b"\0" * 0x200)
        for rom in (self.rom, other):
            self.run_it(rom)
        self.assertEqual(self.starts(), ["--manage", "--manage"])

    def test_a_game_picked_in_the_app_goes_back_to_it(self):
        self.translated()
        self.run_it(PICK=TITLE, THIMSY_PANEL_ROTATION="90")
        self.assertEqual(self.starts(), ["--manage", "%s/roms/%s.3ds" % (self.files, TITLE), "--manage"])
        self.assertIn("turn=270\n", self.seen.read_text())

    def test_the_script_is_executable_in_git(self):
        out = subprocess.run(["git", "-C", str(LINUX.parent), "ls-files", "-s",
                              "linux/package/pocket-native/pocket-native-run"], capture_output=True, text=True)
        if out.returncode == 0 and out.stdout:
            self.assertTrue(out.stdout.startswith("100755"), out.stdout)


if __name__ == "__main__":
    unittest.main()
