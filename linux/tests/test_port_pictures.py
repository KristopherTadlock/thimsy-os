# SPDX-License-Identifier: MIT
"""The picture gamelist-merge.py lists for each PortMaster port, which Nano shows by it (nano/NanoPlatformArt.h)."""
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MERGE = ROOT / "linux" / "package" / "thimsy-portmaster" / "gamelist-merge.py"


class PortPictures(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.ports = Path(tmp.name) / "ports"
        self.port("Celeste", "celeste")

    def port(self, script: str, folder: str) -> None:
        (self.ports / folder).mkdir(parents=True)
        (self.ports / (script + ".sh")).write_text("#!/bin/bash\n")

    def picture(self, name: str) -> None:
        (self.ports / name).write_text("picture")

    def image(self, gameinfo: str, script: str = "Celeste", folder: str = "celeste"):
        (self.ports / folder / "gameinfo.xml").write_text(gameinfo)
        r = subprocess.run([sys.executable, str(MERGE), str(self.ports)], capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        root = ET.parse(self.ports / "gamelist.xml").getroot()
        return {g.findtext("path"): g for g in root.findall("game")}["./%s.sh" % script].findtext("image")

    def test_the_picture_the_port_names_stays(self) -> None:
        self.picture("celeste/title.png")
        self.picture("celeste/cover.png")
        self.assertEqual(self.image("<game><image>./celeste/title.png</image></game>"), "./celeste/title.png")

    def test_a_port_that_names_none_or_a_missing_one_gets_its_own(self) -> None:
        for named in ("", "<image/>", "<image>./celeste/gone.png</image>", "<image>/etc/passwd</image>"):
            with self.subTest(named):
                self.picture("celeste/screenshot.jpg")
                self.assertEqual(self.image("<game>%s</game>" % named), "./celeste/screenshot.jpg")
                (self.ports / "gamelist.xml").unlink()
                self.picture("celeste/cover.png")
                self.assertEqual(self.image("<game>%s</game>" % named), "./celeste/cover.png")
                (self.ports / "gamelist.xml").unlink()
                (self.ports / "celeste/cover.png").unlink()

    def test_a_folder_with_another_name_is_found_by_its_script(self) -> None:
        self.port("A Link to the Past", "zelda3")
        self.picture("zelda3/screenshot.png")
        self.assertEqual(self.image("<game><path>./A Link to the Past.sh</path></game>", "A Link to the Past", "zelda3"),
                         "./zelda3/screenshot.png")

    def test_a_picture_the_player_wrote_in_the_list_stays(self) -> None:
        self.picture("celeste/cover.png")
        self.picture("mine.png")
        (self.ports / "gamelist.xml").write_text(
            "<gameList><game><path>./Celeste.sh</path><image>./mine.png</image></game></gameList>")
        self.assertEqual(self.image("<game><name>Celeste</name></game>"), "./mine.png")
        (self.ports / "mine.png").unlink()
        self.assertEqual(self.image("<game><name>Celeste</name></game>"), "./celeste/cover.png")

    def test_a_picture_of_the_players_outside_the_ports_folder_stays_too(self) -> None:
        self.picture("celeste/cover.png")
        mine = self.ports.parent / "mine.png"
        for spelled in (mine.as_posix(), "../mine.png"):
            with self.subTest(spelled):
                mine.write_text("picture")
                (self.ports / "gamelist.xml").write_text(
                    "<gameList><game><path>./Celeste.sh</path><image>%s</image></game></gameList>" % spelled)
                self.assertEqual(self.image("<game><name>Celeste</name></game>"), spelled)
                mine.unlink()
                self.assertEqual(self.image("<game><name>Celeste</name></game>"), "./celeste/cover.png")

    def test_a_port_without_any_keeps_what_it_names(self) -> None:
        self.assertEqual(self.image("<game><image>./celeste/later.png</image></game>"), "./celeste/later.png")
        self.assertIsNone(self.image("<game><image>/etc/passwd</image></game>"))

    @unittest.skipUnless(sys.platform == "linux", "needs symbolic links")
    def test_a_link_out_of_the_ports_folder_is_no_picture(self) -> None:
        outside = self.ports.parent / "cover.png"
        outside.write_text("private")
        os.symlink(outside, self.ports / "celeste/cover.png")
        self.assertIsNone(self.image("<game><name>Celeste</name></game>"))

    def test_the_merge_changes_only_the_list(self) -> None:
        self.picture("celeste/cover.png")
        self.picture("celeste/screenshot.png")
        self.image("<game><name>Celeste</name></game>")
        def files():
            return {p.relative_to(self.ports).as_posix(): (p.read_bytes(), p.stat().st_mtime_ns)
                    for p in self.ports.rglob("*") if p.is_file()}
        before = files()
        self.image((self.ports / "celeste/gameinfo.xml").read_text())
        after = files()
        for name in before:
            if name != "celeste/gameinfo.xml":   # this test's own write; the list was right already
                self.assertEqual(after[name], before[name], name)
        self.assertEqual(sorted(after), sorted(before))


class NanoOnlyReads(unittest.TestCase):
    """scrapeEntryFor hands out the port's own file: what deletes or resets a cover asks the index instead."""

    def test_nothing_deletes_the_entry_a_port_is_shown_by(self) -> None:
        for file, name in (("NanoMenuXmb.cpp", "gameDelete"), ("NanoMenuScraper.cpp", "resetBoxart"),
                           ("NanoMenuScraper.cpp", "romBoxartResettable")):
            with self.subTest(name):
                text = re.sub(r"//[^\n]*", "", (ROOT / "nano" / file).read_text(encoding="utf-8"))
                body = re.search(r"^\w+ NanoMenu::%s\(.*?^\}" % name, text, re.M | re.S)
                self.assertIsNotNone(body)
                self.assertNotIn("scrapeEntryFor", body.group(0))


class DefaultPicture(unittest.TestCase):
    def test_a_port_without_a_picture_has_portmasters_icon(self) -> None:
        port, gui = (json.loads((ROOT / "mods" / "emulators" / name).read_text(encoding="utf-8"))
                     for name in ("portmaster.json", "portmaster-gui.json"))
        self.assertEqual(port["icon"], gui["icon"])   # the one its package installs (test_app_icons.py)


if __name__ == "__main__":
    unittest.main()
