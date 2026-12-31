# SPDX-License-Identifier: MIT
"""package/thimsy-portmaster/ports-files.py (CU-PORTS-FOLDERS-5, -7): what ports save in their home folder, and the
ports of an older system's image or of the device, on a card whose format holds no links."""
from __future__ import annotations

import errno
import importlib.util
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

TOOL = Path(__file__).resolve().parent.parent / "package" / "thimsy-portmaster" / "ports-files.py"


def load():
    spec = importlib.util.spec_from_file_location("thimsy_ports_files", TOOL)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    module.log = lambda text: module.said.append(text)
    module.said = []
    return module


def put(path: Path, text: str = "x", when: int = 0) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    if when:
        os.utime(path, (when, when))
    return path


@unittest.skipUnless(os.name == "posix", "needs a POSIX system")
class Base(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.root = Path(self._tmp.name).resolve()
        self.tool = load()
        for name in ("sync", "fsync"):
            patch = mock.patch.object(self.tool.os, name)
            patch.start()
            self.addCleanup(patch.stop)
        # Other suites beside this one are in its process group, as a port that still runs would be.
        patch = mock.patch.object(self.tool, "port_runs", return_value=False)
        patch.start()
        self.addCleanup(patch.stop)

    def like_exfat(self) -> None:
        """The card's own rules: names that differ in capitals are one, and some characters are not allowed."""
        real_open, real_mkdir = open, os.mkdir

        def check(path) -> None:
            path = Path(path)
            if set(path.name) & set(':*?"<>|'):
                raise OSError(errno.EINVAL, "Invalid argument", str(path))
            if any(n.lower() == path.name.lower() for n in os.listdir(path.parent)):
                raise FileExistsError(errno.EEXIST, "File exists", str(path))

        def opened(path, mode="r", *a, **k):
            if "x" in mode:
                check(path)
            return real_open(path, mode, *a, **k)

        def made(path, *a, **k):
            check(path)
            return real_mkdir(path, *a, **k)
        for patch in (mock.patch.object(self.tool, "open", opened, create=True), mock.patch.object(self.tool.os, "mkdir", made)):
            patch.start()
            self.addCleanup(patch.stop)


class HomeFolder(Base):
    def setUp(self) -> None:
        super().setUp()
        self.home, self.saves = self.root / "home", self.root / "card"
        (self.home / ".config").mkdir(parents=True)
        self.saves.mkdir()

    def collect(self, when: str = "end") -> None:
        self.assertEqual(self.tool.main(["home", when, str(self.home), str(self.saves)]), 0)

    def test_files_and_folders_move_and_a_link_stays(self) -> None:
        put(self.home / ".config/game/sub/s", "save")
        put(self.home / ".rc", "rc")
        (self.home / ".config/empty").mkdir()
        self.collect()
        self.assertEqual((self.saves / ".config/game/sub/s").read_text(), "save")
        self.assertEqual((self.saves / ".rc").read_text(), "rc")
        for name in (".config/game", ".rc"):
            self.assertEqual(os.readlink(self.home / name), str(self.saves / name))
        self.assertFalse((self.home / ".config").is_symlink())     # each program's folder in it is one thing
        self.assertEqual(sorted(os.listdir(self.home)), [".config", ".rc"])
        self.assertEqual(sorted(os.listdir(self.saves)), [".config", ".rc"])

    def test_a_link_in_a_folder_stays_and_the_files_beside_it_move(self) -> None:
        put(self.home / ".game/a", "a")
        put(self.home / ".game/deep/b", "b")
        os.symlink("/roms/ports/game/conf", self.home / ".game/conf")
        self.collect()
        self.assertEqual(os.readlink(self.home / ".game/conf"), "/roms/ports/game/conf")
        self.assertEqual((self.saves / ".game/a").read_text(), "a")
        self.assertTrue((self.home / ".game/deep").is_symlink())
        self.assertEqual((self.home / ".game/deep/b").read_text(), "b")

    def test_after_a_port_its_own_file_wins(self) -> None:
        put(self.saves / ".rc", "before", 9_000_000_000)
        for text, kept in (("one", "before"), ("two", "one")):      # one older copy is kept
            (self.home / ".rc").unlink(missing_ok=True)
            put(self.home / ".rc", text, 1000)
            self.collect()
            self.assertEqual((self.saves / ".rc").read_text(), text)
            self.assertEqual((self.saves / ".previous/.rc").read_text(), kept)

    def test_before_a_port_the_newer_one_wins_and_the_other_is_kept(self) -> None:
        for left, wins in ((2000, "left"), (500, "card")):
            with self.subTest(wins):
                self.setUp()
                put(self.saves / ".game/s", "card", 1000)
                put(self.home / ".game/s", "left", left)
                self.collect("start")
                self.assertEqual((self.home / ".game/s").read_text(), wins)
                kept = [p.read_text() for p in (self.saves / "older-saves").rglob("s")]
                self.assertEqual(kept, ["card" if wins == "left" else "left"])

    def test_the_same_content_is_only_linked(self) -> None:
        put(self.saves / ".game/s", "same")
        put(self.home / ".game/s", "same")
        self.collect("start")
        self.assertTrue((self.home / ".game").is_symlink())
        self.assertEqual(os.listdir(self.saves), [".game"])

    def test_what_a_cut_left(self) -> None:
        """A copy that was not whole is made again; an original whose copy was whole does not come back."""
        put(self.saves / ".thimsy-part/half")
        put(self.home / ".thimsy-moved/s", "half removed")
        put(self.home / ".game/s", "save")
        self.collect("start")
        self.assertEqual((self.saves / ".game/s").read_text(), "save")
        self.assertEqual(os.listdir(self.saves), [".game"])
        self.assertEqual(sorted(os.listdir(self.home)), [".config", ".game"])

    def test_what_the_card_cannot_hold_stays_on_the_device(self) -> None:
        self.like_exfat()
        put(self.home / ".config/a/what?", "1")
        put(self.home / ".config/b/Save", "1")
        put(self.home / ".config/b/save", "2")
        put(self.home / ".config/c/s", "3")
        self.collect()
        self.assertEqual((self.home / ".config/a/what?").read_text(), "1")
        self.assertEqual((self.home / ".config/b/save").read_text(), "2")
        self.assertEqual(os.listdir(self.saves / ".config"), ["c"])
        self.assertEqual(len([s for s in self.tool.said if "stays on the device" in s]), 2)
        self.assertFalse((self.saves / ".thimsy-part").exists())

    def test_a_name_in_other_capitals_is_another_folder(self) -> None:
        """On the card Foo and foo are one: the second port's folder must not take the first one's place."""
        real = os.path.lexists

        def lexists(path) -> bool:
            path = Path(path)
            return real(path) or (path.parent.is_dir() and path.name.lower() in map(str.lower, os.listdir(path.parent)))
        for at in (".local/share/%s/s", ".%s/s"):
            put(self.home / (at % "Foo"), "one")
            self.collect()
            with mock.patch.object(self.tool.os.path, "lexists", lexists):
                for when in ("end", "start"):
                    put(self.home / (at % "foo"), "two")
                    self.collect(when)
            self.assertEqual((self.saves / (at % "Foo")).read_text(), "one")
            self.assertEqual((self.home / (at % "Foo")).read_text(), "one")
            self.assertEqual((self.home / (at % "foo")).read_text(), "two")
            self.assertFalse((self.home / (at % "foo")).parent.is_symlink())
        self.assertFalse((self.saves / ".previous").exists())
        self.assertFalse((self.saves / "older-saves").exists())

    def test_a_port_that_filled_the_device(self) -> None:
        """The files go before the link is made, which may need the room they had."""
        put(self.home / ".game/s", "save")
        real = os.symlink

        def link(to, at) -> None:
            self.assertEqual(sorted(os.listdir(self.home)), [".config"])
            real(to, at)
        with mock.patch.object(self.tool.os, "symlink", link):
            self.collect()
        self.assertEqual((self.home / ".game/s").read_text(), "save")

    def test_a_full_card_loses_nothing(self) -> None:
        put(self.home / ".game/s", "save")
        with mock.patch.object(self.tool.shutil, "copyfileobj", side_effect=OSError(errno.ENOSPC, "No space")):
            self.collect()
        self.assertEqual((self.home / ".game/s").read_text(), "save")
        self.assertFalse((self.home / ".game").is_symlink())
        self.assertEqual(os.listdir(self.saves), [])

    def test_a_file_that_is_open_waits(self) -> None:
        """A port kept behind the home goes on with its folder."""
        path = put(self.home / ".game/s", "save")
        put(self.home / ".other/s", "save")
        proc = subprocess.Popen([sys.executable, "-c", "import sys; f = open(sys.argv[1]); print(1, flush=True); sys.stdin.read()",
                                 str(path)], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        try:
            proc.stdout.readline()
            self.collect("start")
        finally:
            proc.communicate()
        self.assertFalse((self.home / ".game").is_symlink())
        self.assertTrue((self.home / ".other").is_symlink())
        self.collect("start")
        self.assertTrue((self.home / ".game").is_symlink())

    def test_the_end_waits_for_the_rest_of_the_port(self) -> None:
        put(self.home / ".game/s", "save")
        with mock.patch.object(self.tool, "port_runs", return_value=True), mock.patch.object(self.tool, "WAIT_S", 0.1):
            self.collect()
        self.assertFalse((self.home / ".game").is_symlink())
        with mock.patch.object(self.tool, "port_runs", side_effect=[True, False]):
            self.collect()
        self.assertTrue((self.home / ".game").is_symlink())

    def test_a_process_of_the_port_is_seen(self) -> None:
        code = ("import importlib.util as u, sys; s = u.spec_from_file_location('m', sys.argv[1]); "
                "m = u.module_from_spec(s); s.loader.exec_module(m); print(m.port_runs())")
        for more, answer in (("", "False"), ("sleep 20 & p=$!; ", "True")):
            r = subprocess.run(["bash", "-c", more + '"$0" -c "$1" "$2"; [ -z "$p" ] || kill $p', sys.executable, code, str(TOOL)],
                               capture_output=True, text=True, timeout=30, start_new_session=True)
            self.assertEqual(r.stdout.strip(), answer, r.stderr)


class Mover(Base):
    def setUp(self) -> None:
        super().setUp()
        self.image, self.ports, self.release = (self.root / n for n in ("image", "ports", "release"))
        for p in (self.image, self.ports, self.release):
            p.mkdir()

    def move(self, name: str = "image", key: str = "9:1") -> int:
        return self.tool.main(["move", str(self.image), str(self.ports), str(self.release), name, key])

    def names(self) -> list:
        return sorted(n for n in os.listdir(self.ports) if n != ".thimsy-move")

    def test_ports_with_their_lists_and_marks(self) -> None:
        put(self.image / "Game.sh", "#!/bin/bash\n").chmod(0o755)
        put(self.image / "game/data/a", "data")
        (self.image / "game/empty").mkdir()
        put(self.image / "gamelist.xml", "<gameList/>")
        put(self.image / ".thimsy-game", "")
        put(self.image / ".stfolder/x")
        put(self.image / ".thimsy-game.part/half")
        (self.image / "lost+found").mkdir()
        self.assertEqual(self.move(), 0)
        self.assertEqual(self.names(), [".stfolder", ".thimsy-game", "Game.sh", "game", "gamelist.xml"])
        self.assertEqual((self.ports / "game/data/a").read_text(), "data")
        self.assertTrue((self.ports / "game/empty").is_dir())
        self.assertTrue(os.access(self.ports / "Game.sh", os.X_OK))
        self.assertTrue((self.image / "game/data/a").exists())      # the session removes the image

    def test_an_empty_place(self) -> None:
        (self.image / "lost+found").mkdir()
        self.assertEqual(self.move(), 0)
        self.assertEqual(self.names(), [])

    def test_the_order_leaves_a_cut_move_harmless(self) -> None:
        """The removed game's mark before the game; a port's folder before the script that lists it."""
        for n in ("b/x", ".home/x", "PortMaster/config/x"):
            put(self.image / n)
        for n in ("A.sh", ".thimsy-game", ".stignore"):
            put(self.image / n)
        order = self.tool.Move(str(self.image), str(self.ports), str(self.release), "image", "k").items()
        self.assertEqual(order, [".thimsy-game", ".home", "PortMaster", "b", "A.sh", ".stignore"])

    def test_a_link_inside_a_port_becomes_its_file(self) -> None:
        put(self.image / "game/lib/libx.so.1.2", "lib")
        os.symlink("libx.so.1.2", self.image / "game/lib/libx.so.1")
        os.symlink("libx.so.1", self.image / "game/lib/libx.so")
        os.symlink("/roms/ports/game/lib/libx.so.1.2", self.image / "game/liby.so")
        self.assertEqual(self.move(), 0)
        for n in ("lib/libx.so.1", "lib/libx.so", "liby.so"):
            self.assertFalse((self.ports / "game" / n).is_symlink())
            self.assertEqual((self.ports / "game" / n).read_text(), "lib")

    def test_links_that_lead_elsewhere_are_not_followed(self) -> None:
        """A game could plant them. The rest moves, that port's other files too, and the image stays."""
        put(self.root / "secret", "secret")
        put(self.image / "other/data", "x")
        put(self.image / "ok/data", "x")
        put(self.image / "game/save", "save")
        for name, to in (("a", str(self.root / "secret")), ("b", "../../secret"), ("c", "../other/data"), ("d", "gone"), ("e", "e")):
            os.symlink(to, self.image / "game" / name)
        os.symlink("other", self.image / "whole")
        self.assertEqual(self.move(), 13)
        self.assertEqual(self.names(), ["game", "ok", "other"])
        self.assertEqual([(p.name, p.read_text()) for p in (self.ports / "game").iterdir()], [("save", "save")])
        note = (self.ports / ".thimsy-move/image/not-moved.txt").read_text().splitlines()
        self.assertEqual(note[0], "9:1")
        self.assertEqual(len(note), 7)
        # Not tried again until the image changes.
        put(self.image / "new/data", "x")
        self.assertEqual(self.move(), 13)
        self.assertFalse((self.ports / "new").exists())
        for n in "abcde":
            (self.image / "game" / n).unlink()
        (self.image / "whole").unlink()
        self.assertEqual(self.move(key="9:2"), 0)
        self.assertEqual(self.names(), ["game", "new", "ok", "other"])

    def test_a_folder_link_on_the_way_is_not_followed(self) -> None:
        put(self.root / "outside/f", "secret")
        (self.image / "game").mkdir()
        os.symlink(str(self.root / "outside"), self.image / "game/dir")
        os.symlink("dir/f", self.image / "game/f")
        self.assertEqual(self.move(), 13)
        self.assertEqual(os.listdir(self.ports / "game"), [])

    def test_a_link_to_a_folder_of_the_port_becomes_that_folder(self) -> None:
        put(self.image / "game/lib.1/a", "lib")
        os.symlink("a", self.image / "game/lib.1/b")
        os.symlink("lib.1", self.image / "game/lib")
        os.symlink("/roms/ports/game/lib.1", self.image / "game/lib64")
        self.assertEqual(self.move(), 0)
        for n in ("lib", "lib64", "lib.1"):
            self.assertFalse((self.ports / "game" / n).is_symlink())
            self.assertEqual([(self.ports / "game" / n / f).read_text() for f in "ab"], ["lib", "lib"])

    def test_links_that_go_round_in_a_circle(self) -> None:
        put(self.image / "game/a/f", "a")
        put(self.image / "game/b/f", "b")
        for name, to in (("self", "."), ("a/up", ".."), ("a/b", "../b"), ("b/a", "../a")):
            os.symlink(to, self.image / "game" / name)
        self.assertEqual(self.move(), 13)
        game = self.ports / "game"
        self.assertEqual(sorted(str(p.relative_to(game)) for p in game.rglob("*")), ["a", "a/f", "b", "b/f"])

    def unreadable(self, *names: str) -> None:
        """Reading these gives EIO: a worn card."""
        real, bad = self.tool.shutil.copyfileobj, [str(self.image / n) for n in names]

        def copy(f, out, chunk) -> None:
            if f.file.name in bad:
                out.write(b"half")
                f.file.close()
                f.file = mock.Mock(read=mock.Mock(side_effect=OSError(errno.EIO, "Input/output error")))
            real(f, out, chunk)
        patch = mock.patch.object(self.tool.shutil, "copyfileobj", copy)
        patch.start()
        self.addCleanup(patch.stop)

    def test_a_file_that_cannot_be_read_stops_nothing_else(self) -> None:
        for n in ("a/f", "a/save", "b/f", "b.sh", "c.sh"):
            put(self.image / n, n)
        self.unreadable("a/f", "c.sh")
        self.assertEqual(self.move(), 13)
        self.assertEqual(self.names(), ["a", "b", "b.sh"])
        self.assertEqual(os.listdir(self.ports / "a"), ["save"])
        note = (self.ports / ".thimsy-move/image/not-moved.txt").read_text()
        self.assertIn("a/f: it cannot be read: Input/output error", note)
        self.assertIn("c.sh: it cannot be read", note)

    def test_a_folder_that_cannot_be_read_stops_nothing_else(self) -> None:
        put(self.image / "a/deep/f", "f")
        put(self.image / "a/save", "save")
        real = os.listdir

        def listed(path="."):
            if str(path) == str(self.image / "a/deep"):
                raise OSError(errno.EIO, "Input/output error")
            return real(path)
        with mock.patch.object(self.tool.os, "listdir", listed):
            self.assertEqual(self.move(), 13)
        self.assertEqual((self.ports / "a/save").read_text(), "save")
        self.assertIn("a/deep: it cannot be read", (self.ports / ".thimsy-move/image/not-moved.txt").read_text())

    def test_a_cut_does_not_forget_what_could_not_be_moved(self) -> None:
        """Or the next run would say all is over, and the image would go."""
        put(self.image / "a/save", "a")
        os.symlink("gone", self.image / "a/link")
        put(self.image / "b/save", "b")
        real = self.tool.Move.port

        def cut(this, name) -> None:
            if name == "b":
                raise KeyboardInterrupt
            real(this, name)
        with mock.patch.object(self.tool.Move, "port", cut), self.assertRaises(KeyboardInterrupt):
            self.move()
        self.assertEqual(self.move(), 13)
        self.assertEqual(self.names(), ["a", "b"])      # and no second copy of a
        self.assertIn("a/link", (self.ports / ".thimsy-move/image/not-moved.txt").read_text())

    def test_names_the_card_cannot_hold(self) -> None:
        self.like_exfat()
        put(self.image / "one/what?", "1")
        put(self.image / "two/Save", "1")
        put(self.image / "two/save", "2")
        put(self.image / "three/s", "3")
        put(self.image / ".stfolder/x")
        self.assertEqual(self.move(), 13)
        self.assertEqual(self.names(), ["one", "three", "two"])     # and no mark of Syncthing's
        self.assertEqual((self.ports / "two/Save").read_text(), "1")
        self.assertEqual(os.listdir(self.ports / "one"), [])
        note = (self.ports / ".thimsy-move/image/not-moved.txt").read_text()
        self.assertIn("one/what?: the card's format does not take the name", note)
        self.assertIn("two/save: another name that differs only in capitals", note)

    def test_what_is_there_already(self) -> None:
        """The same: nothing to do. Another: it stays, and the image's goes beside it."""
        put(self.image / "game/s", "same")
        put(self.ports / "game/s", "same")
        put(self.image / "Game.sh", "image")
        put(self.ports / "Game.sh", "card")
        self.assertEqual(self.move(), 0)
        self.assertEqual((self.ports / "Game.sh").read_text(), "card")
        self.assertEqual((self.ports / "from-PortMaster.img/Game.sh").read_text(), "image")
        self.assertEqual(self.names(), ["Game.sh", "from-PortMaster.img", "game"])
        put(self.image / "Game.sh", "device")
        self.assertEqual(self.move("device", "k"), 0)
        self.assertEqual((self.ports / "from-the-device/Game.sh").read_text(), "device")

    def test_portmasters_own_folder(self) -> None:
        """Its settings, themes and runtimes; not its program, which another release's would be, and no links."""
        for n in ("control.txt", "pugwash", "pylibs/a.py", "exlibs/b.py", "pylibs.zip", "log.txt", ".thimsy-pin", "gptokeyb",
                  "config/config.json", "themes/mine/t.json", "libs/r.squashfs"):
            put(self.image / "PortMaster" / n, "image")
        for n in ("control.txt", "pugwash"):
            put(self.release / n, "release")
        put(self.ports / "PortMaster/config/config.json", "card")
        os.symlink("/usr/lib/x", self.image / "PortMaster/libinterpose.aarch64.so")
        os.symlink("/usr/lib/x", self.image / "PortMaster/other")
        self.assertEqual(self.move(), 0)
        pm = self.ports / "PortMaster"
        self.assertEqual(sorted(str(p.relative_to(pm)) for p in pm.rglob("*") if p.is_file()),
                         ["config/config.json", "libs/r.squashfs", "themes/mine/t.json"])
        self.assertEqual((pm / "config/config.json").read_text(), "card")
        self.assertFalse((pm / "pylibs").exists())

    def test_the_ports_home(self) -> None:
        """Saves of both places are merged; the one on the card stays where both have it, and the other is kept."""
        put(self.image / ".home/.local/share/a/s", "image")
        put(self.image / ".home/.local/share/b/s", "image")
        put(self.image / ".home/.cache/c", "image")
        put(self.image / ".home/.thimsy-copied", "")
        os.symlink("/roms/ports/x/conf", self.image / ".home/.config")      # the port makes it again
        put(self.ports / ".home/.local/share/a/s", "card")
        put(self.ports / ".home/.local/share/d/s", "card")
        self.assertEqual(self.move(), 0)
        home = self.ports / ".home"
        share = home / ".local/share"
        self.assertEqual([(share / n / "s").read_text() for n in "abd"], ["card", "image", "card"])
        self.assertEqual((home / "older-saves/from-PortMaster.img/.local/share/a/s").read_text(), "image")
        self.assertTrue((home / ".thimsy-copied").exists())
        self.assertFalse((home / ".cache").exists())
        self.assertFalse(os.path.lexists(home / ".config"))

    def test_too_little_room_moves_nothing(self) -> None:
        put(self.image / "game/data", "x" * 10000)
        real = os.statvfs(self.ports)
        room = lambda blocks: mock.patch.object(self.tool.os, "statvfs", return_value=mock.Mock(
            f_frsize=4096, f_bavail=blocks, wraps=real))
        with room((64 << 20) // 4096 + 3):          # a folder and three blocks are needed
            self.assertEqual(self.move(), 11)
        self.assertEqual(self.names(), [])
        with room((64 << 20) // 4096 + 4):
            self.assertEqual(self.move(), 0)
        with room(0):                               # nothing left to move needs no room
            self.assertEqual(self.move(), 0)

    def test_a_card_that_fills_up(self) -> None:
        put(self.image / "a/s", "a")
        put(self.image / "b/s", "b")
        real, calls = self.tool.shutil.copyfileobj, []

        def full(*a):
            calls.append(1)
            if len(calls) == 2:
                raise OSError(errno.ENOSPC, "No space")
            return real(*a)
        with mock.patch.object(self.tool.shutil, "copyfileobj", full), self.assertRaises(OSError):
            self.move()                             # the program's end turns it into 11
        self.assertEqual(self.names(), ["a"])
        self.assertEqual(self.move(), 0)
        self.assertEqual(self.names(), ["a", "b"])

    def test_a_cut_move_goes_on(self) -> None:
        """What was over is not compared again: the user may have played it since."""
        put(self.image / "a/s", "image")
        put(self.image / "b/s", "image")
        real = self.tool.Move.port

        def cut(this, name):
            if name == "b":
                put(Path(this.part) / "half")
                raise KeyboardInterrupt
            real(this, name)
        with mock.patch.object(self.tool.Move, "port", cut), self.assertRaises(KeyboardInterrupt):
            self.move()
        put(self.ports / "a/s", "played")
        self.assertEqual(self.move(), 0)
        self.assertEqual((self.ports / "a/s").read_text(), "played")
        self.assertEqual((self.ports / "b/s").read_text(), "image")
        self.assertEqual(self.names(), ["a", "b"])
        # Cut again before the image was deleted: nothing is done twice.
        self.assertEqual(self.move(), 0)
        self.assertEqual(self.names(), ["a", "b"])

    def test_a_save_made_without_the_card_between_two_tries(self) -> None:
        """The device's folder is in use while the card is away: what changed there is not over yet."""
        put(self.image / "a/save", "old")
        put(self.image / ".home/.config/g/s", "old")
        put(self.image / "b/save", "b")
        real = self.tool.Move.port

        def cut(this, name) -> None:
            if name == "b":
                raise KeyboardInterrupt
            real(this, name)
        with mock.patch.object(self.tool.Move, "port", cut), self.assertRaises(KeyboardInterrupt):
            self.move("device")
        put(self.image / "a/save", "NEW", 2_000_000_000)
        put(self.image / ".home/.config/g/s", "NEW", 2_000_000_000)
        self.assertEqual(self.move("device"), 0)
        self.assertEqual((self.ports / "a/save").read_text(), "old")
        self.assertEqual((self.ports / "from-the-device/a/save").read_text(), "NEW")
        self.assertEqual((self.ports / ".home/older-saves/from-the-device/.config/g/s").read_text(), "NEW")

    def test_a_copy_that_reads_back_wrong_is_no_copy(self) -> None:
        put(self.image / "a/s", "a")
        with mock.patch.object(self.tool, "same_file", return_value=False), self.assertRaises(OSError):
            self.move()
        self.assertEqual(self.names(), [])

    def test_the_programs_answers(self) -> None:
        put(self.image / "a/s", "a")
        run = lambda *a: subprocess.run([sys.executable, "-I", "-S", str(TOOL), *map(str, a)], capture_output=True, text=True,
                                        timeout=30).returncode
        self.assertEqual(run("move", self.image, self.ports, self.release, "image", "k"), 0)
        self.assertEqual(run("move", self.root / "none", self.ports, self.release, "image", "k"), 1)
        for bad in ((), ("move", "a"), ("move", "a", "b", "c", "other"), ("home", "now", "a", "b")):
            self.assertEqual(run(*bad), 1, bad)


if __name__ == "__main__":
    unittest.main()
