# SPDX-License-Identifier: MIT
"""Search by name in PortMaster's lists (docs/linux/DECISIONS.md CU-PM-SEARCH): pugsearch.py and
port-search.py of package thimsy-portmaster.

  * the matching rule, and the build change: made once, refused for another text, in a zip or a folder
    (these run without the release, with stand-ins for its texts);
  * the lists, the filters and the keyboard in the pinned release's own program, with a stand-in for the
    screen and the controller (pugwash_standin.py). These need THIMSY_PORTMASTER_ZIP, the release's
    PortMaster.zip, and are skipped without it.

    THIMSY_PORTMASTER_ZIP=.../PortMaster.zip python3 -m unittest tests.test_portmaster_search
"""
from __future__ import annotations

import gettext
import hashlib
import importlib.util
import io
import json
import os
import sys
import tempfile
import types
import unittest
import zipfile
from contextlib import redirect_stderr
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import pugwash_standin as standin  # noqa: E402

PKG = HERE.parent / "package" / "thimsy-portmaster"
RELEASE_ZIP = os.environ.get("THIMSY_PORTMASTER_ZIP", "")
port = standin.port


def load(file: str):
    spec = importlib.util.spec_from_file_location(file.replace("-", "_"), PKG / (file + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class Matching(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        with mock.patch.dict(sys.modules, {"sdl2": standin.Sdl("sdl2"),
                                           "pugscene": types.SimpleNamespace(BaseScene=object)}):
            cls.search = load("pugsearch")

    def found(self, text: str, *ports) -> list:
        """ports: titles, or (title, file name)."""
        pairs = [p if isinstance(p, tuple) else (p, "x%d.zip" % i) for i, p in enumerate(ports)]
        places = {name: self.search.searched(name, port(title)) for title, name in pairs}
        titles = {name: title for title, name in pairs}
        return [titles[name] for name in self.search.matching(places, text)]

    def test_every_word_in_any_order(self) -> None:
        ports = ("Star Wars: Dark Forces", "Dark Star", "Stardew Valley")
        self.assertEqual(self.found("dark star", *ports), ["Star Wars: Dark Forces", "Dark Star"])
        self.assertEqual(self.found("star dark wars", *ports), ["Star Wars: Dark Forces"])

    def test_a_part_of_a_word_is_enough(self) -> None:
        self.assertEqual(self.found("val dew", "Stardew Valley", "Valley"), ["Stardew Valley"])

    def test_capitals_do_not_matter(self) -> None:
        self.assertEqual(self.found("DOOM", "doom", "Doom 2"), ["doom", "Doom 2"])

    def test_accents_do_not_matter(self) -> None:
        self.assertEqual(self.found("pokemon", "Pokémon", "POKE\u0301MON"), ["Pokémon", "POKE\u0301MON"])
        self.assertEqual(self.found("pokémon", "Pokemon"), ["Pokemon"])
        self.assertEqual(self.found("smorgas", "Smørgås"), ["Smørgås"])

    def test_punctuation_does_not_matter(self) -> None:
        self.assertEqual(self.found("half life", "Half-Life"), ["Half-Life"])
        self.assertEqual(self.found("halflife", "Half-Life"), ["Half-Life"])
        self.assertEqual(self.found("half-life:", "Half Life", "Half-Life"), ["Half-Life"])
        self.assertEqual(self.found("dont", "Don't Starve"), ["Don't Starve"])

    def test_the_file_name_counts_and_its_ending_does_not(self) -> None:
        self.assertEqual(self.found("openjk", ("Jedi Academy", "openjk.zip")), ["Jedi Academy"])
        self.assertEqual(self.found("zip", ("Jedi Academy", "openjk.zip")), [])

    def test_no_word_runs_from_the_title_into_the_file_name(self) -> None:
        self.assertEqual(self.found("academyopen", ("Jedi Academy", "openjk.zip")), [])

    def test_no_words_find_everything_in_its_order(self) -> None:
        self.assertEqual(self.found(" -: ", "B", "A"), ["B", "A"])

    def test_a_port_without_a_title(self) -> None:
        self.assertEqual(self.search.searched("a.b.zip", None), "\nab")
        self.assertEqual(self.search.searched("a.zip", {"attr": {"title": None}}), "\na")

    def test_ascii_and_the_rest_are_read_alike(self) -> None:
        every = "".join(map(chr, range(32, 127)))
        self.assertEqual(self.search.plain(every + "é"), self.search.plain(every) + "e")


class BuildChange(unittest.TestCase):
    """port-search.py with short texts in place of the release's."""

    def setUp(self) -> None:
        self.tool = load("port-search")
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        start, end = self.tool.KEYBOARD
        keyboard = start + "    pass\n\n\n"
        self.tool.KEYBOARD_SHA256 = hashlib.sha256(keyboard.encode()).hexdigest()
        self.texts = {
            self.tool.SCENES: "first\n" + keyboard + end + "".join(
                was * times for was, times, _ in self.tool.CHANGES[self.tool.SCENES]),
            self.tool.THEME: "".join(was for was, _, _ in self.tool.CHANGES[self.tool.THEME]),
            "pylibs/other.txt": "kept"}

    def pack(self) -> Path:
        path = self.root / "pylibs.zip"
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
            for name, text in self.texts.items():
                z.writestr(name, text)
        return path

    def run_tool(self, path: Path) -> int:
        with redirect_stderr(io.StringIO()) as err:
            code = self.tool.main(str(path))
        self.assertEqual(bool(err.getvalue()), bool(code))
        return code

    def test_the_change_is_made_once(self) -> None:
        path = self.pack()
        self.assertEqual(self.run_tool(path), 0)
        first = path.read_bytes()
        with zipfile.ZipFile(path) as z:
            self.assertEqual(sorted(z.namelist()), sorted([*self.texts, self.tool.SEARCH]))
            self.assertEqual(z.read(self.tool.SEARCH), (PKG / "pugsearch.py").read_bytes())
            self.assertEqual(z.read("pylibs/other.txt"), b"kept")
            scenes = z.read(self.tool.SCENES).decode()
            self.assertNotIn(self.tool.KEYBOARD[0], scenes)
            for member, changes in self.tool.CHANGES.items():
                for _, times, ours in changes:
                    self.assertEqual(z.read(member).decode().count(ours), times)
        self.assertEqual(self.run_tool(path), 0)    # a build that runs again
        self.assertEqual(path.read_bytes(), first)

    def test_a_newer_search_replaces_the_older(self) -> None:
        path = self.pack()
        self.assertEqual(self.run_tool(path), 0)
        first = path.read_bytes()
        with zipfile.ZipFile(path) as z:
            self.texts = {n: z.read(n).decode() for n in z.namelist()}
        self.texts[self.tool.SEARCH] = "older"
        self.assertEqual(self.run_tool(self.pack()), 0)
        with zipfile.ZipFile(path) as z, zipfile.ZipFile(io.BytesIO(first)) as was:
            self.assertEqual({n: z.read(n) for n in z.namelist()}, {n: was.read(n) for n in was.namelist()})

    def test_a_folder_gets_the_same(self) -> None:
        path = self.pack()
        with zipfile.ZipFile(path) as z:
            z.extractall(self.root / "code")
        self.assertEqual(self.run_tool(path), 0)
        for _ in range(2):
            self.assertEqual(self.run_tool(self.root / "code"), 0)
        with zipfile.ZipFile(path) as z:
            for name in z.namelist():
                self.assertEqual((self.root / "code" / name).read_bytes(), z.read(name), name)

    def test_another_text_stops_the_build_and_changes_nothing(self) -> None:
        good = dict(self.texts)
        cases = [(self.tool.SCENES, "    pass\n", "    more\n"), (self.tool.SCENES, self.tool.KEYBOARD[1], "x\n")]
        cases += [(member, was, was[:-2]) for member, changes in self.tool.CHANGES.items() for was, _, _ in changes]
        for member, was, other in cases:
            with self.subTest(member=member, was=was):
                self.texts = {**good, member: good[member].replace(was, other, 1)}
                self.assertNotEqual(self.texts, good)
                path = self.pack()
                before = path.read_bytes()
                self.assertEqual(self.run_tool(path), 1)
                self.assertEqual(path.read_bytes(), before)
        del good[self.tool.THEME]
        self.texts = good
        self.assertEqual(self.run_tool(self.pack()), 1)
        self.assertEqual([p.name for p in self.root.iterdir()], ["pylibs.zip"])

    def test_the_package_runs_it_before_its_build_step(self) -> None:
        mk = (PKG / "thimsy-portmaster.mk").read_text(encoding="utf-8")
        self.assertIn("python3 -B -I $(THIMSY_PORTMASTER_PKGDIR)/port-search.py $(@D)/PortMaster/pylibs.zip", mk)
        self.assertIn("\nTHIMSY_PORTMASTER_PRE_BUILD_HOOKS += THIMSY_PORTMASTER_ADD_SEARCH\n", mk)
        # A device with the copy without it gets this one: the pin differs.
        self.assertNotIn("\nTHIMSY_PORTMASTER_CHANGES = -thimsy2\n", mk)


@unittest.skipUnless(RELEASE_ZIP, "THIMSY_PORTMASTER_ZIP (the pinned release's PortMaster.zip) is not set")
class InTheRelease(unittest.TestCase):
    """The release's program after port-search.py."""

    @classmethod
    def setUpClass(cls) -> None:
        tmp = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        cls.addClassCleanup(tmp.cleanup)
        cls.code = Path(tmp.name)
        with zipfile.ZipFile(RELEASE_ZIP) as z:
            (cls.code / "pylibs.zip").write_bytes(z.read("PortMaster/pylibs.zip"))
            cls.pugwash = z.read("PortMaster/pugwash").decode()
        if load("port-search").main(str(cls.code / "pylibs.zip")):
            raise AssertionError("port-search.py refused the pinned release")
        with zipfile.ZipFile(cls.code / "pylibs.zip") as z:
            z.extractall(cls.code)
        cls.theme = json.loads((cls.code / "pylibs/default_theme/theme.json").read_text(encoding="utf-8"))

        before = set(sys.modules)
        cls.addClassCleanup(standin.forget, before)
        # loguru asks for this on Windows only.
        clock = types.SimpleNamespace(SUPPORTED=False, setctime=None)
        for patch in (mock.patch.dict(sys.modules, {**standin.fake_sdl(), "win32_setctime": clock}),
                      mock.patch.object(sys, "path", [str(cls.code / "pylibs"), str(cls.code / "exlibs"), *sys.path]),
                      mock.patch.dict(os.environ, {"HM_TOOLS_DIR": tmp.name, "HM_PORTS_DIR": tmp.name,
                                                   "HM_SCRIPTS_DIR": tmp.name})):
            patch.start()
            cls.addClassCleanup(patch.stop)
        from loguru import logger
        logger.remove()
        import pugscene
        import sdl2
        cls.scenes, cls.sdl2 = pugscene, sdl2

    PORTS = {
        "darkforces.zip": port("Star Wars: Dark Forces", "fps", porter="Ann"),
        "pokemon.zip": port("Pokémon Star", "rpg", rtr=False, porter="Bob"),
        "stardew.valley.zip": port("Stardew Valley", "simulation", porter="Bob"),
        "half.life.zip": port("Half-Life", "fps", rtr=False, porter="Ann"),
    }

    def open(self, mode: str = "install", base=(), size=(640, 480), theme=None):
        self.sdl2.queue.clear()
        self.gui = standin.make_gui(self.code, self.pugwash, standin.Ports(self.PORTS, ["half.life.zip"]), size, theme)
        self.list = self.scenes.PortsListScene(self.gui, {"mode": mode, "base_filters": list(base)})
        self.gui.push_scene("ports", self.list)
        self.press()
        return self.list

    def press(self, *buttons: str) -> None:
        for button in buttons or ("",):
            standin.frame(self.gui, *filter(None, [button]))

    @property
    def top(self):
        return self.gui.scenes[-1][1][-1]

    def type(self, text: str) -> None:
        """Walks to each letter's key with the D-pad and presses A."""
        for letter in text:
            if letter == " ":
                self.press("Y")
                continue
            row = next(i for i, keys in enumerate(self.top.KEYS) if letter in keys)
            while self.top.row != row:
                self.press("DOWN")
            while self.top.keyboard.bar_selected() != self.top.KEYS[row].index(letter):
                self.press("RIGHT")
            self.press("A")

    def search(self, text: str) -> None:
        self.press("Y", "X")
        self.type(text)
        self.press("START")

    def help(self) -> list:
        """The button help, its pictures by their names."""
        pictures = {id(image): name for name, image in self.gui.images.images.items()}
        return [item if isinstance(item, str) else pictures[id(item)] for _, item in self.top.tags["button_bar"].bar]

    def shown(self) -> list:
        return self.list.tags["ports_list"].list

    # The lists.
    def test_the_help_names_the_button(self) -> None:
        self.open()
        self.assertEqual(self.help(), ["_A", "Show Info", "_B", "Back", "_X", "Filters", "_Y", "Search"])

    def test_the_help_follows_a_pad_with_its_letters_crossed(self) -> None:
        self.open()
        self.gui.SWAP_BUTTONS = True
        self.list.set_buttons({"A": "Show Info"})
        self.assertEqual(self.help(), ["_B", "Show Info", "_X", "Search"])

    def test_typed_with_the_d_pad(self) -> None:
        self.open()
        self.press("Y")
        self.assertIsInstance(self.top, self.scenes.OnScreenKeyboard)
        self.type("star wa")
        self.assertEqual(self.gui.get_data("keyboard.text"), "star wa_")
        self.assertEqual(self.gui.get_data("keyboard.hint"), "1 / 4")
        self.press("START")
        self.assertIs(self.top, self.list)
        self.assertEqual(self.shown(), ["Star Wars: Dark Forces"])
        self.press()
        self.assertEqual(self.gui.get_data("port_info.name"), "darkforces.zip")

    def test_the_list_says_that_a_search_is_on(self) -> None:
        self.open()
        self.search("star")
        self.assertEqual(self.help()[-4:], ["_Y", "Search", "_START", "Clear “star”"])
        self.assertEqual(self.gui.get_data("ports_list.filters"), "“star”")
        self.assertIn("Filters: “star”", self.list.tags["port_filters"].text)
        self.assertIn("3 / 4", self.list.tags["port_filters"].text)

    def test_a_search_that_every_port_matches_is_shown_too(self) -> None:
        self.open()
        self.search("a")     # the theme's line of filters is empty while nothing is left out
        self.assertEqual(len(self.shown()), 4)
        self.assertEqual(self.help()[-1], "Clear “a”")

    def help_is_whole(self) -> None:
        region = self.top.tags["button_bar"]
        self.assertGreaterEqual(region.bar[0][0].x, region.area.x)

    def test_a_long_search_leaves_the_help_whole(self) -> None:
        for size in ((640, 480), (480, 320), (720, 720)):
            with self.subTest(size=size):
                self.open(size=size)
                self.search("abcdefghijklmnopqrstuvwxyz")
                self.help_is_whole()
                self.assertIn("_START", self.help())

    def test_long_words_of_a_language_leave_the_help_whole(self) -> None:
        """The release's own translations: in Russian the help of a list with a search is too long."""
        was = gettext.textdomain(), gettext.bindtextdomain("messages")
        self.addCleanup(lambda: (gettext.bindtextdomain("messages", was[1]), gettext.textdomain(was[0])))
        gettext.bindtextdomain("messages", str(self.code / "pylibs" / "locales"))
        gettext.textdomain("messages")
        dropped = 0
        for language in ("de_DE", "es_ES", "ru_RU", "uk_UA"):
            for size in ((480, 320), (640, 480), (720, 720)):     # the tightest, and the RG ARC-D
                with self.subTest(language=language, size=size), mock.patch.dict(os.environ, LANGUAGE=language):
                    self.open(size=size)
                    self.help_is_whole()
                    self.search("half")
                    self.help_is_whole()
                    self.assertLessEqual({"_B", "_X", "_Y", "_START"}, set(self.help()))
                    dropped += "_A" not in self.help()
                    self.press("Y")
                    self.help_is_whole()
        self.assertGreater(dropped, 0)      # else this shows nothing

    def test_start_clears_and_stays_on_the_port(self) -> None:
        self.open()
        self.search("star")
        self.press("DOWN")
        self.assertEqual(self.list.selected_port(), "darkforces.zip")
        self.press("START")
        self.assertEqual(len(self.shown()), 4)
        self.assertEqual(self.list.selected_port(), "darkforces.zip")
        self.assertNotIn("_START", self.help())
        self.assertEqual(self.gui.get_data("ports_list.filters"), "")

    def test_start_after_no_match_goes_back_to_the_port(self) -> None:
        self.open()
        self.press("DOWN", "DOWN")
        chosen = self.list.selected_port()
        self.assertNotEqual(chosen, self.list.port_list[0])
        self.search("qqq")
        self.search("zzz")      # one mistake after the other
        self.assertEqual(self.shown(), ["NO PORTS"])
        self.press("START", "")
        self.assertEqual(self.gui.get_data("port_info.name"), chosen)
        self.assertEqual(self.list.selected_port(), chosen)

    def test_start_does_nothing_without_a_search(self) -> None:
        self.open()
        self.press("START")
        self.assertIs(self.top, self.list)
        self.assertEqual(len(self.shown()), 4)

    def test_no_match_says_so_and_goes_on(self) -> None:
        self.open()
        self.search("qqq")
        self.assertEqual(self.shown(), ["NO PORTS"])
        self.assertEqual(self.gui.get_data("port_info.description"), "No port has “qqq” in its name.")
        self.press("A", "UP", "DOWN", "L1", "R1", "X")
        self.assertIs(self.top, self.list)
        self.press("START")
        self.assertEqual(len(self.shown()), 4)

    def test_the_help_of_an_empty_list_has_only_what_works(self) -> None:
        self.open()
        self.search("qqq")
        self.assertEqual(self.help(), ["_B", "Back", "_Y", "Search", "_START", "Clear “qqq”"])
        self.press("START")
        self.assertEqual(self.help(), ["_A", "Show Info", "_B", "Back", "_X", "Filters", "_Y", "Search"])
        self.search("valley")
        self.list.options["filters"] = ["fps"]      # as the filters' screen does it
        self.list.update_ports()
        self.assertEqual(self.shown(), ["NO PORTS"])
        self.assertEqual(self.help()[:4], ["_B", "Back", "_X", "Filters"])
        self.press("X")
        self.assertIsInstance(self.top, self.scenes.FiltersScene)
        self.press("B")
        self.list.options["filters"] = []
        self.list.update_ports()
        self.assertEqual(self.help()[:2], ["_A", "Show Info"])

    def test_an_empty_list_of_installed_ports(self) -> None:
        self.PORTS, whole = {}, self.PORTS
        self.addCleanup(setattr, self, "PORTS", whole)
        self.open("uninstall", ["installed"])
        self.assertEqual(self.gui.get_data("port_info.description"), "Download ports first.")
        self.search("x")
        self.press("START")
        self.assertEqual(self.gui.get_data("port_info.description"), "Download ports first.")

    def test_b_still_leaves_the_list(self) -> None:
        self.open()
        self.search("star")
        self.press("B")
        self.assertEqual(self.gui.scene_list(), ["root"])

    def test_the_select_button_held_is_portmasters(self) -> None:
        self.open()
        self.gui.events.buttons["BACK"] = True      # Select + Y takes a picture of the screen
        self.press("Y")
        self.assertIs(self.top, self.list)

    # With the filters and the sorting.
    def test_filters_and_search_together(self) -> None:
        self.open(base=["rtr"])
        self.search("star")
        self.assertEqual(self.shown(), ["Star Wars: Dark Forces", "Stardew Valley"])
        self.press("X")
        filters = self.top
        self.assertIsInstance(filters, self.scenes.FiltersScene)
        region = filters.tags["filter_list"]
        rows = {option: text[-1].strip() for option, text in zip(region.options, region.list)
                if option and isinstance(text, list)}
        self.assertEqual((rows["fps"], rows["simulation"]), ("1", "1"))
        self.assertNotIn("rpg", rows)
        region.selected = region.options.index("fps")
        self.press("A")
        self.assertEqual(self.shown(), ["Star Wars: Dark Forces"])
        self.assertEqual(self.gui.get_data("ports_list.filters"), "“star”, fps")

    def test_no_match_under_a_filter_names_the_filters(self) -> None:
        self.open()
        self.list.options["filters"] = ["fps"]
        self.list.update_ports()
        self.search("valley")
        self.assertIn("Try removing some filters.", self.gui.get_data("port_info.description"))

    def test_a_filter_taken_away_under_a_search_counts_right(self) -> None:
        scene = self.open()
        scene.options["filters"] = ["fps"]
        scene.update_ports()
        scene.search_apply("star")
        self.assertEqual(self.shown(), ["Star Wars: Dark Forces"])
        self.assertEqual(sorted(scene.search_names([])), ["darkforces.zip", "pokemon.zip", "stardew.valley.zip"])

    def test_the_sorting_stays(self) -> None:
        self.open()
        self.list.options["sort_by"] = "alphabetical_rev"
        self.search("star")
        self.assertEqual(self.shown(), ["Stardew Valley", "Star Wars: Dark Forces", "Pokémon Star"])

    def test_the_installed_list_has_it_too(self) -> None:
        self.open("uninstall", ["installed"])
        self.assertIn("Search", self.help())
        self.search("half")
        self.assertEqual(self.shown(), ["Half-Life"])
        self.press("DOWN")
        self.assertEqual(self.help()[-1], "Clear “half”")

    def test_a_featured_list_has_it_too(self) -> None:
        self.open()
        scene = self.scenes.FeaturedPortsScene(self.gui, {
            "name": "Ours", "description": "", "image": "NO_IMAGE", "ports": dict(self.PORTS)})
        self.gui.push_scene("port-list", scene)
        self.list = scene
        self.search("star")
        self.assertEqual(self.shown(), ["Star Wars: Dark Forces", "Pokémon Star", "Stardew Valley"])
        self.search("qqq")
        self.assertEqual(self.shown(), ["NO PORTS"])
        self.press("A", "START")
        self.assertEqual(len(self.shown()), 4)

    # The keyboard.
    def test_cancel_keeps_the_search_as_it_was(self) -> None:
        self.open()
        self.search("half")
        self.press("Y")
        self.type("zz")
        self.press("BACK")
        self.assertIs(self.top, self.list)
        self.assertEqual(self.shown(), ["Half-Life"])

    def test_it_opens_with_the_last_text(self) -> None:
        self.open()
        self.search("half")
        self.press("Y")
        self.assertEqual(self.top.text, "half")
        self.press("BACK", "B")
        # Another list: not searched by itself, and its keyboard has the text.
        self.list = self.scenes.PortsListScene(self.gui, {"mode": "install", "base_filters": ["rtr"]})
        self.gui.push_scene("ports", self.list)
        self.press()
        self.assertEqual(len(self.shown()), 2)
        self.press("Y")
        self.assertEqual(self.top.text, "half")
        self.press("X", "START", "Y")
        self.assertEqual(self.top.text, "")

    def test_the_buttons_that_type(self) -> None:
        self.open()
        self.press("Y", "Y")
        self.assertEqual(self.top.text, "")         # no space first
        self.type("a  b")
        self.assertEqual(self.top.text, "a b")
        self.press("B", "B")
        self.assertEqual(self.top.text, "a")
        self.press("X")
        self.assertEqual(self.top.text, "")

    def test_b_goes_back_when_there_is_nothing_to_delete(self) -> None:
        self.open()
        self.search("half")
        self.press("Y")
        self.assertEqual(self.help()[2:4], ["_B", "Delete"])
        self.press("X")
        self.assertEqual(self.help()[2:5], ["_B", "_SELECT", "Cancel"])
        self.type("a")
        self.assertEqual(self.help()[2:4], ["_B", "Delete"])
        self.press("B")
        self.assertIsInstance(self.top, self.scenes.OnScreenKeyboard)
        self.press("B")
        self.assertIs(self.top, self.list)
        self.assertEqual(self.shown(), ["Half-Life"])       # as cancelled: the search is as it was

    def test_the_word_keys(self) -> None:
        self.open()
        for row, key, before, after in ((4, 0, "a", "a "), (4, 1, "ab", "a"), (4, 2, "ab", "")):
            self.press("Y")
            keyboard = self.top
            keyboard.text = before
            while keyboard.row != row:
                self.press("DOWN")
            while keyboard.keyboard.bar_selected() != key:
                self.press("RIGHT")
            self.press("A")
            self.assertEqual(keyboard.text, after)
            self.press("BACK")
        for key, shown in ((0, 4), (1, 1)):         # Cancel, Done
            self.press("Y")
            keyboard = self.top
            keyboard.text = "half"
            while keyboard.row != 5:
                self.press("UP")
            while keyboard.keyboard.bar_selected() != key:
                self.press("LEFT")
            self.press("A")
            self.assertIs(self.top, self.list)
            self.assertEqual(len(self.shown()), shown)

    def test_the_text_has_an_end(self) -> None:
        self.open()
        self.press("Y", *["A"] * 40)
        self.assertEqual(len(self.top.text), self.top.LENGTH)

    def test_moves_at_the_edges(self) -> None:
        self.open()
        self.press("Y")
        board = self.top

        def at():
            return board.row, board.keyboard.bar_selected()
        self.assertEqual(at(), (2, 4))              # g
        self.press("UP", "UP")
        self.assertEqual(at(), (0, 5))
        self.press("UP")                            # over the top to the last row
        self.assertEqual(at(), (5, 1))
        self.press("DOWN")
        self.assertEqual(at(), (0, 5))
        self.press(*["LEFT"] * 5)
        self.assertEqual(at(), (0, 0))
        self.press("LEFT")
        self.assertEqual(at(), (0, 9))
        self.press("DOWN", "DOWN", "DOWN")          # the right end of shorter rows
        self.assertEqual(at(), (3, 6))
        self.press("RIGHT")
        self.assertEqual(at(), (3, 0))
        self.press("L_LEFT")                        # the stick
        self.assertEqual(at(), (3, 6))
        self.press("UP", "UP", "UP")                # and back to the key it came from, or beside it
        self.assertEqual(at(), (0, 9))
        self.press("L1")
        self.press("R1")
        self.assertEqual(at()[0], 5)
        marked = [key for row in board.keyboard.list for key in row if "[" in key]
        self.assertEqual(len(marked), 1)

    def key(self, code, up: bool = False) -> None:
        """An event of a real keyboard in SDL's queue."""
        sdl2 = self.sdl2
        sym = types.SimpleNamespace(sym=code)
        sdl2.queue.append(sdl2.SDL_Event(type=sdl2.SDL_KEYUP if up else sdl2.SDL_KEYDOWN,
                                         key=types.SimpleNamespace(keysym=sym)))

    def test_a_real_keyboard(self) -> None:
        sdl2, key = self.sdl2, self.key

        def text(letters: str):
            sdl2.queue.append(sdl2.SDL_Event(type=sdl2.SDL_TEXTINPUT,
                                             text=types.SimpleNamespace(text=letters.encode())))
        self.open()
        self.press("Y")
        board = self.top
        for letter, code in (("H", sdl2.SDLK_h), ("a", sdl2.SDLK_a), ("x", sdl2.SDLK_x), ("é", sdl2.SDLK_e)):
            key(code)       # A, X and E are buttons to the release: none of them is pressed here
            text(letter)
            key(code, up=True)
        self.press()
        self.assertEqual(board.text, "Haxé")
        key(sdl2.SDLK_BACKSPACE)
        key(sdl2.SDLK_BACKSPACE)
        key(sdl2.SDLK_UP)
        self.press()
        self.assertEqual((board.text, board.row), ("Ha", 1))
        key(sdl2.SDLK_RETURN)
        key(sdl2.SDLK_RETURN, up=True)
        self.press()
        self.assertEqual(self.shown(), ["Half-Life"])
        self.press("Y")
        key(sdl2.SDLK_ESCAPE)
        key(sdl2.SDLK_ESCAPE, up=True)
        self.press()
        self.assertIs(self.top, self.list)
        self.assertTrue(self.gui.events.running)    # Escape closed the keyboard and not PortMaster
        # The release reads the keyboard itself again.
        self.assertNotIn("handle_events", vars(self.gui.events))
        key(sdl2.SDLK_s)
        self.press()
        self.assertIsNot(self.top, self.list)

    def test_a_real_keyboards_enter_and_escape_held_down(self) -> None:
        sdl2 = self.sdl2
        self.open()
        for code, text in ((sdl2.SDLK_RETURN, "half"), (sdl2.SDLK_KP_ENTER, "half"), (sdl2.SDLK_ESCAPE, "zz")):
            with self.subTest(text=text):
                self.press("Y", "X")
                self.type(text)
                for _ in range(3):      # the key's repeats
                    self.key(code)
                    self.press()
                self.assertIsInstance(self.top, self.scenes.OnScreenKeyboard)
                self.key(code, up=True)
                self.press()
                self.press()
                self.assertIs(self.top, self.list)
                self.assertEqual(self.shown(), ["Half-Life"])       # not cleared at once
                self.assertTrue(self.gui.events.running)

    def test_a_key_that_was_down_before_does_not_close_it(self) -> None:
        self.open()
        self.press("Y")
        self.key(self.sdl2.SDLK_RETURN, up=True)
        self.press()
        self.assertIsInstance(self.top, self.scenes.OnScreenKeyboard)

    # Themes.
    def keys_fit(self) -> None:
        board = self.top
        region, bar = board.keyboard, board.tags["button_bar"]
        line = int(self.gui.text.line_height(region.font, region.fontsize) * region.lineheight) + region.item_spacer
        self.assertLessEqual(region.area.y + line * len(region.list), bar.area.y)
        for row in region.list:
            if isinstance(row, list):
                keys = region._verify_bar(None, row, region.area, align="center")
                self.assertGreaterEqual(keys[0][0].x, region.area.x)
                self.assertLessEqual(keys[-1][0].right, region.area.right)
        self.assertGreaterEqual(bar.bar[0][0].x, bar.area.x)

    def test_the_keys_fit_every_size(self) -> None:
        for size in ((480, 320), (640, 480), (720, 480), (720, 720), (854, 480), (960, 544), (1024, 768),
                     (1280, 720), (1920, 1080), (1920, 1152)):
            with self.subTest(size=size):
                self.open(size=size)
                self.press("Y")
                self.keys_fit()

    def test_a_theme_with_the_releases_own_keyboard(self) -> None:
        theme = json.loads(json.dumps(self.theme))
        section = theme["on_screen_keyboard"]
        for name in ("keyboard_title", "keyboard_text", "keyboard_hint"):
            del section[name]
        section["keyboard"].update({"area": [0.1, 0.4, 0.9, 1.0]})
        self.open(theme=theme)
        self.press("Y")
        self.type("half")
        self.assertEqual(self.top.keyboard.list[0], "half_   (1 / 4)")
        self.keys_fit()
        self.press("UP", "UP", "UP", "UP", "START")
        self.assertEqual(self.shown(), ["Half-Life"])

    def test_a_theme_without_a_keyboard(self) -> None:
        theme = json.loads(json.dumps(self.theme))
        del theme["on_screen_keyboard"]
        self.open(theme=theme)
        self.press("Y")
        self.type("half")
        self.assertEqual(self.top.keyboard.list[0], "half_   (1 / 4)")
        self.keys_fit()
        self.press("START")
        self.assertEqual(self.shown(), ["Half-Life"])

    def test_a_theme_whose_keyboard_section_has_no_keys(self) -> None:
        for name, tag in (("letters", None), ("keyboard", "letters")):
            with self.subTest(name=name, tag=tag):
                theme = json.loads(json.dumps(self.theme))
                section = theme["on_screen_keyboard"]
                section[name] = {**section.pop("keyboard"), **({"tag": tag} if tag else {})}
                self.open(theme=theme)
                self.search("half")
                self.assertEqual(self.shown(), ["Half-Life"])
                self.press("Y")
                self.keys_fit()

    def test_a_theme_that_gives_its_keys_the_tag(self) -> None:
        theme = json.loads(json.dumps(self.theme))
        section = theme["on_screen_keyboard"]
        section["letters"] = {**section.pop("keyboard"), "tag": "keyboard"}
        self.open(theme=theme)
        self.press("Y")
        self.assertEqual(self.top.tags["keyboard"].name, "letters")

    def test_a_theme_without_button_help_and_filter_line(self) -> None:
        theme = json.loads(json.dumps(self.theme))
        for section in ("ports_list", "on_screen_keyboard"):
            del theme[section]["#element:button_bar"]
        del theme["ports_list"]["port_filters"]
        self.open(theme=theme)
        self.search("half")
        self.assertEqual(self.shown(), ["Half-Life"])
        self.press("START")
        self.assertEqual(len(self.shown()), 4)

    def test_the_debug_option_opens_it_alone(self) -> None:
        self.open()
        self.gui.push_scene("osk", self.scenes.OnScreenKeyboard(self.gui))
        self.type("a")
        self.press("START")
        self.assertIs(self.top, self.list)


if __name__ == "__main__":
    unittest.main()
