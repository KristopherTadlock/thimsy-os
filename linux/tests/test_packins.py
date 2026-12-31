"""The pack-in games on Linux (FEATURE-GAPS E-25, docs/linux/DECISIONS.md CU-W40-D9b-1).

linux/build.sh runs Android's scripts/bundled_roms.py at HEAD with no GammaOS pack, the
thimsy-packins package installs its tree in /usr/share/thimsy/pack-ins/, and D60firstboot copies
it onto the games drive (its tests are in test_rcs.py, TestD60PackIns). These check the wiring,
and that the script's Linux mode turns the real lists into that tree without a download.
"""

import json
import re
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

    def test_build_sh_names_the_target_s_packages(self):
        """needs=: the script reads what the target selects from its build-time defconfig."""
        text = (LINUX / "build.sh").read_text(encoding="utf-8")
        self.assertIn('tools/defconfig.py" --build "$TARGET" --out "$packins/defconfig"', text)
        self.assertIn('--installs="$packins/defconfig"', text)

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
        self.assertIn('--installs="$MODS/added-apps.txt"', script)


class RealLists(unittest.TestCase):
    """The committed lists with every download left out: the local games, the folder lines
    and the drawn art (pack-in-art/) only, as the Linux build lays them out."""

    def test_no_game_comes_from_gammaos(self):
        lines = (REPO / "mods" / "bundled-roms.txt").read_text(encoding="utf-8").splitlines()
        self.assertEqual([line for line in lines if line.startswith("upstream")], [])

    def test_no_tier_has_dolphin_s_or_azahar_s_games(self):
        """No Linux image selects Dolphin or Azahar, so none gets the GameCube, Wii or 3DS pack-in. When one does, its
        build gets them by itself (scripts/bundled_roms.py NEEDS) and this test changes with it."""
        sys.path.insert(0, str(LINUX / "tools"))
        sys.path.insert(0, str(REPO / "scripts"))
        import bundled_roms
        import defconfig
        tree = defconfig.Tree(LINUX)
        tiers = [name for name, target in tree.targets.items() if target.kind == "tier"]
        self.assertTrue(tiers)
        for name in tiers:
            with self.subTest(target=name), tempfile.TemporaryDirectory() as tmp:
                out = Path(tmp) / "defconfig"
                self.assertEqual(defconfig.main(["--build", name, "--out", str(out)]), 0)
                self.assertEqual(bundled_roms.installed([str(out)]), set())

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
        # ScummVM's games are listed under Nano's own files for them (NanoScummvmList.h) as well.
        listed = "/data/system/nano_scummvm/org.scummvm.scummvm/scummvm/Beneath a Steel Sky.scummvm"
        roms = [item["rom"] for item in index["items"]]
        for rom in roms:
            self.assertTrue(rom.startswith("@GAMES@/ROMs/") or rom == listed, rom)
        self.assertIn(listed, roms)
        self.assertIn("@GAMES@/ROMs/scummvm/Beneath a Steel Sky.scummvm", roms)
        for kind in ("covers", "screenshots", "titlescreens", "marquees"):
            self.assertIn(f"ES-DE/downloaded_media/scummvm/{kind}/Beneath a Steel Sky.png", data)
        self.assertFalse(any(n.startswith("sdcard") for n in names))

    def test_every_game_has_its_art_and_texts(self):
        """Nano copies a kept library's missing games by the art index's rows (nano/platform/linux/PackInsFiles.h):
        a game without an entry would never get there."""
        games = {re.split(r"\s{2,}", line)[1] for line in
                 (REPO / "mods" / "bundled-roms.txt").read_text(encoding="utf-8").splitlines()
                 if line.split("  ")[0] in ("add", "local")}
        media = {line[1:-1] for line in (REPO / "mods" / "pack-in-media.txt").read_text(encoding="utf-8").splitlines()
                 if line.startswith("[")}
        folders = {game.rsplit("/", 1)[0] for game in media if game.count("/") > 1}   # psp/KleleAtoms' other file
        self.assertEqual(sorted(g for g in games - media if g.rsplit("/", 1)[0] not in folders), [])

    def test_scummvm_s_game_is_listed_as_on_android(self):
        """nano/platform/linux/PackInsFiles.cpp's section [sky] is mods/46-scummvm-game.sh's but for the path, and its
        version is the packaged ScummVM's."""
        android = (REPO / "mods" / "46-scummvm-game.sh").read_text(encoding="utf-8")
        section = dict(line.split("=", 1) for line in android.split("\n[sky]\n", 1)[1].split("\npath=", 1)[0].split("\n"))
        linux = (REPO / "nano" / "platform" / "linux" / "PackInsFiles.cpp").read_text(encoding="utf-8")
        table = linux.split("kSky[][2] = {", 1)[1].split("};", 1)[0]
        self.assertEqual(dict(re.findall(r'\{"([^"]+)", "([^"]+)"\}', table)), section)
        version = re.search(r'kSkyVersion\[\] = "([^"]+)"', linux).group(1)
        self.assertIn("\nversioninfo=$version\n", android)   # the packaged APK's; test_packages.py compares the two
        mk = (LINUX / "package" / "scummvm" / "scummvm.mk").read_text(encoding="utf-8")
        self.assertRegex(mk, rf"(?m)^SCUMMVM_VERSION = {re.escape(version)}$")


if __name__ == "__main__":
    unittest.main()
