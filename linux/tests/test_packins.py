"""The pack-in games on Linux (FEATURE-GAPS E-25, docs/linux/DECISIONS.md CU-W40-D9b-1).

linux/build.sh runs Android's scripts/bundled_roms.py at HEAD with no GammaOS pack, the
thimsy-packins package installs its tree in /usr/share/thimsy/pack-ins/, and D60firstboot copies
it onto the games drive (its tests are in test_rcs.py, TestD60PackIns). These check the wiring,
and that the script's Linux mode turns the real lists into that tree without a download.
"""

import json
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parents[1]
REPO = LINUX.parent


class Packaging(unittest.TestCase):
    def test_build_sh_runs_the_script_without_a_pack(self):
        text = (LINUX / "build.sh").read_text(encoding="utf-8")
        self.assertIn('scripts/bundled_roms.py" --root= --device-root=@GAMES@/', text)
        self.assertIn('"$packins/src/mods/bundled-roms.txt" - "$packins/out.tar" "$DL/pack-ins"', text)
        self.assertIn('pack-in-media.txt" nano', text)
        self.assertIn('hashfile thimsy-packins "pack-ins-$SHA.tar.gz"', text)

    def test_the_package_installs_the_tree(self):
        mk = (LINUX / "package" / "thimsy-packins" / "thimsy-packins.mk").read_text(encoding="utf-8")
        self.assertIn("THIMSY_PACKINS_SOURCE = pack-ins-$(THIMSY_PACKINS_VERSION).tar.gz", mk)
        self.assertIn("/usr/share/thimsy/pack-ins", mk)
        self.assertIn("data/system/nano_scrape/index.json", mk)
        self.assertIn("nano-index.json", mk)
        frag = (LINUX / "configs" / "fragments" / "features" / "packins.fragment").read_text(encoding="utf-8")
        self.assertIn("BR2_PACKAGE_THIMSY_PACKINS=y", frag)
        self.assertIn("thimsy-packins/Config.in", (LINUX / "package" / "Config.in").read_text(encoding="utf-8"))

    def test_first_boot_reads_what_the_package_installs(self):
        d60 = (LINUX / "board/common/rootfs-overlay/etc/init.d/deferred/D60firstboot").read_text(encoding="utf-8")
        self.assertIn("PACKINS=$R/usr/share/thimsy/pack-ins", d60)
        self.assertIn('"$PACKINS/nano-index.json"', d60)
        self.assertIn("s|@GAMES@|/storage/$EXFAT_ID|g", d60)

    def test_android_keeps_its_layout(self):
        script = (REPO / "mods" / "30-bundled-roms.sh").read_text(encoding="utf-8")
        self.assertNotIn("--root", script)
        self.assertNotIn("--device-root", script)


class RealLists(unittest.TestCase):
    """The committed lists with every download left out: the local games, the folder lines
    and the drawn art (pack-in-art/) only, as the Linux build lays them out."""

    def test_no_game_comes_from_gammaos(self):
        lines = (REPO / "mods" / "bundled-roms.txt").read_text(encoding="utf-8").splitlines()
        self.assertEqual([line for line in lines if line.startswith("upstream")], [])

    def test_local_lines_and_art(self):
        tmp = Path(tempfile.mkdtemp(prefix="packins-"))
        self.addCleanup(lambda: __import__("shutil").rmtree(str(tmp), ignore_errors=True))
        lines = [line for line in (REPO / "mods" / "bundled-roms.txt").read_text(encoding="utf-8").splitlines()
                 if line.split("  ")[0] in ("local", "folder")]
        lines.append("upstream  gb/Only In A Pack.gb  license=CC0")
        lst = tmp / "bundled-roms.txt"
        lst.write_text("\n".join(lines) + "\n", encoding="utf-8")
        local_games = {line.split("  ")[1] for line in lines if line.startswith("local")}
        # Only the media drawn from the games themselves (file=), for the local games.
        media, keep = [], False
        for line in (REPO / "mods" / "pack-in-media.txt").read_text(encoding="utf-8").splitlines():
            if line.startswith("["):
                keep = line[1:-1] in local_games
            if keep and ("url=" not in line):
                media.append(line)
        (tmp / "pack-in-media.txt").write_text("\n".join(media) + "\n", encoding="utf-8")
        art = tmp / "pack-in-art"
        art.symlink_to(REPO / "mods" / "pack-in-art")
        out = tmp / "out.tar"
        proc = subprocess.run(
            [sys.executable, "-I", str(REPO / "scripts" / "bundled_roms.py"), "--root=", "--device-root=@GAMES@/",
             str(lst), "-", str(out), str(tmp / "cache"), str(REPO / "mods" / "rom-licenses"),
             str(REPO / "mods" / "rom-files"), str(tmp / "pack-in-media.txt"), "nano"],
            capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0, proc.stderr + proc.stdout)
        self.assertIn("left out gb/Only In A Pack.gb", proc.stdout)
        with tarfile.open(str(out)) as t:
            names = {m.name: m for m in t}
            data = {m.name: t.extractfile(m).read() for m in t if m.isfile()}
        for game in local_games:
            self.assertIn("ROMs/" + game, names)
            self.assertEqual((names["ROMs/" + game].uid, names["ROMs/" + game].mode), (0, 0o644))
        self.assertTrue(names["ROMs/xbox"].isdir())    # bundled-roms.txt's folder line
        index = json.loads(data["data/system/nano_scrape/index.json"])
        for item in index["items"]:
            self.assertTrue(item["rom"].startswith("@GAMES@/ROMs/"), item)
        self.assertFalse(any(n.startswith("sdcard") for n in names))


if __name__ == "__main__":
    unittest.main()
