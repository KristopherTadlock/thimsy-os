# SPDX-License-Identifier: MIT
"""PortMaster's Thimsy theme (package thimsy-portmaster/theme.py, run by start at every
PortMaster launch): the default theme's layout with the Background Colour and Colour chosen
in Theme Settings, read as Nano reads them; a theme the user chose in PortMaster is left
alone, and a failure never keeps PortMaster from starting.

    py -3.12 -I -m unittest discover -s linux/tests -t linux -p test_portmaster_theme.py
"""
from __future__ import annotations

import copy
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
PKG = HERE.parent / "package" / "thimsy-portmaster"

# The shape of the pinned release's default theme (2026.06.23-0015): schemes with pallets
# and a button tint, sections naming pallet colours. Not upstream's file.
DEFAULT = {
    "#info": {"version": 1, "name": "Default Theme", "creator": "Tekkenfede and Kloptops",
              "description": "The default PortMaster gui theme.", "default-scheme": "Light Mode"},
    "#schemes": {
        "#base": {"#resources": {"buttons.png": {"atlas": {"_A": [0, 0, 180, 180]}},
                                 "no-image.jpg": {"name": "NO_IMAGE"}}},
        "Light Mode": {"#pallet": {"background": [200, 200, 200, 255], "list_text": [0, 0, 0, 255],
                                   "list_selected": [200, 0, 0, 255], "panels": [230, 230, 230],
                                   "selection-fill": [153, 204, 255]},
                       "#resources": {"buttons.png": {"image-mod": [0, 0, 0]}}},
        "Dark Mode": {"#pallet": {"background": [85, 85, 85, 255], "list_text": [255, 255, 255, 255],
                                  "list_selected": [153, 180, 255, 255], "panels": [110, 110, 110],
                                  "selection-fill": [50, 80, 155]},
                      "#resources": {"buttons.png": {"image-mod": [255, 255, 255]}}},
    },
    "#base": {"font": "DejaVuSans.ttf"},
    "main_menu": {"background": {"area": [0, 0, 1, 1], "fill": "background"},
                  "option_list": {"area": [0.1, 0.1, 0.9, 0.9], "font-color": "list_text",
                                  "select-color": "list_selected", "select-fill": "selection-fill"}},
}


def load_theme(props: Path):
    os.environ["THIMSY_PERSIST_PROPS"] = str(props)
    spec = importlib.util.spec_from_file_location("pm_theme", PKG / "theme.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class ThimsyTheme(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)
        self.control = self.root / "PortMaster"
        self.share = self.root / "share"
        default = self.share / "code" / "pylibs" / "default_theme"
        default.mkdir(parents=True)
        (default / "theme.json").write_text(json.dumps(DEFAULT))
        (default / "buttons.png").write_bytes(b"buttons")
        (default / "no-image.jpg").write_bytes(b"no image")
        (default / "screenshot.png").write_bytes(b"shot")
        self.props = self.root / "persist.props"
        self.set_props(bg="1a1a2e", color="0")
        self.theme = load_theme(self.props)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def set_props(self, bg=None, color=None, custom=None) -> None:
        lines = []
        if bg is not None:
            lines.append("persist.gammaos.nano.minima.bg=" + bg)
        if color is not None:
            lines.append("persist.gammaos.nano.ps3xmb.color=" + color)
        if custom is not None:
            lines.append("persist.gammaos.nano.ps3xmb.color_custom=" + custom)
        self.props.write_text("\n".join(lines) + "\n")

    def made(self) -> dict:
        self.theme.make(self.control, self.share)
        return json.loads((self.control / "themes" / "thimsy" / "theme.json").read_text())

    def pallet(self, made: dict, scheme="Light Mode") -> dict:
        return made["#schemes"][scheme]["#pallet"]

    def config(self) -> dict:
        return json.loads((self.control / "config" / "config.json").read_text())

    def write_config(self, config: dict) -> None:
        (self.control / "config").mkdir(parents=True, exist_ok=True)
        (self.control / "config" / "config.json").write_text(json.dumps(config))

    def test_the_shipped_defaults_are_thimsy_blue_and_red_with_white_text(self) -> None:
        made = self.made()
        for scheme in ("Light Mode", "Dark Mode"):
            pallet = self.pallet(made, scheme)
            self.assertEqual(pallet["background"], [26, 26, 46, 255], scheme)
            self.assertEqual(pallet["list_selected"], [202, 27, 34, 255], scheme)
            self.assertEqual(pallet["list_text"], [255, 255, 255, 255], scheme)
            self.assertEqual(pallet["general_font"], [255, 255, 255], scheme)
            self.assertEqual(made["#schemes"][scheme]["#resources"]["buttons.png"]["image-mod"],
                             [255, 255, 255], scheme)
        self.assertEqual(made["#info"]["name"], "Thimsy")
        self.assertEqual(self.config()["theme"], "thimsy")

    def test_only_info_and_colours_change(self) -> None:
        made = self.made()
        want = copy.deepcopy(DEFAULT)
        for scheme in want["#schemes"].values():
            scheme.pop("#pallet", None)
            for resource in (scheme.get("#resources") or {}).values():
                resource.pop("image-mod", None)
        got = copy.deepcopy(made)
        for scheme in got["#schemes"].values():
            scheme.pop("#pallet", None)
            for resource in (scheme.get("#resources") or {}).values():
                resource.pop("image-mod", None)
        got["#info"] = want["#info"]
        self.assertEqual(got, want)

    def test_the_default_themes_files_come_with_it(self) -> None:
        self.made()
        folder = self.control / "themes" / "thimsy"
        self.assertEqual((folder / "buttons.png").read_bytes(), b"buttons")
        self.assertEqual((folder / "no-image.jpg").read_bytes(), b"no image")
        self.assertFalse((folder / "screenshot.png").exists())

    def test_a_light_background_takes_dark_text(self) -> None:
        self.set_props(bg="ffffff", color="0")
        pallet = self.pallet(self.made())
        self.assertEqual(pallet["background"], [255, 255, 255, 255])
        self.assertEqual(pallet["list_text"], [0, 0, 0, 255])
        self.assertEqual(pallet["general_font"], [0, 0, 0])

    def test_black_and_none_are_the_black_canvas(self) -> None:
        for bg in ("none", "black", "0", "", "not-a-colour"):
            self.set_props(bg=bg, color="0")
            self.assertEqual(self.pallet(self.made())["background"], [0, 0, 0, 255], bg)
        self.props.unlink()
        self.assertEqual(self.pallet(self.made())["background"], [0, 0, 0, 255])

    def test_a_preset_and_a_custom_colour(self) -> None:
        self.set_props(bg="1a1a2e", color="15")          # Blue, saturated
        self.assertEqual(self.pallet(self.made())["list_selected"], [0, 59, 255, 255])
        self.set_props(bg="1a1a2e", color="21", custom="#A53225")
        self.assertEqual(self.pallet(self.made())["list_selected"], [165, 50, 37, 255])

    def test_an_unreadable_colour_is_thimsy_red(self) -> None:
        for color, custom in (("99", None), ("-1", None), ("red", None), ("21", "junk"), ("21", None)):
            self.set_props(bg="1a1a2e", color=color, custom=custom)
            self.assertEqual(self.pallet(self.made())["list_selected"], [202, 27, 34, 255], color)

    def test_a_theme_the_user_chose_is_left_alone(self) -> None:
        self.write_config({"theme": "jimmyhat999_grid_dark", "theme-scheme": None, "version": 2})
        self.made()
        self.assertEqual(self.config()["theme"], "jimmyhat999_grid_dark")
        # The folder is still remade, so choosing Thimsy shows the current colours.
        self.assertTrue((self.control / "themes" / "thimsy" / "theme.json").exists())

    def test_default_and_unset_are_pointed_at_thimsy(self) -> None:
        for config in ({"theme": "default_theme"}, {"theme": None}, {"version": 2}):
            self.write_config(config)
            self.made()
            self.assertEqual(self.config()["theme"], "thimsy", config)

    def test_the_control_folders_default_theme_wins(self) -> None:
        # PortMaster's own update unpacks its code in the control folder.
        updated = self.control / "pylibs" / "default_theme"
        updated.mkdir(parents=True)
        newer = copy.deepcopy(DEFAULT)
        newer["main_menu"]["option_list"]["area"] = [0, 0, 1, 1]
        (updated / "theme.json").write_text(json.dumps(newer))
        self.assertEqual(self.made()["main_menu"]["option_list"]["area"], [0, 0, 1, 1])

    def test_a_zipped_default_theme(self) -> None:
        shutil.rmtree(self.share / "code")
        archive = self.share / "PortMaster"
        archive.mkdir(parents=True)
        with zipfile.ZipFile(archive / "pylibs.zip", "w") as z:
            z.writestr("pylibs/default_theme/theme.json", json.dumps(DEFAULT))
            z.writestr("pylibs/default_theme/buttons.png", b"buttons")
        self.made()
        self.assertEqual((self.control / "themes" / "thimsy" / "buttons.png").read_bytes(), b"buttons")

    def run_theme(self) -> subprocess.CompletedProcess:
        env = dict(os.environ, THIMSY_PERSIST_PROPS=str(self.props))
        return subprocess.run([sys.executable, "-I", "-S", str(PKG / "theme.py"),
                               str(self.control), str(self.share)],
                              env=env, capture_output=True, text=True, timeout=30)

    def test_a_failure_falls_back_to_the_default_theme(self) -> None:
        shutil.rmtree(self.share / "code")
        self.write_config({"theme": "thimsy"})
        r = self.run_theme()
        self.assertEqual(r.returncode, 1)
        self.assertEqual(self.config()["theme"], "default_theme")

    def test_a_failure_leaves_a_chosen_theme_alone(self) -> None:
        shutil.rmtree(self.share / "code")
        self.write_config({"theme": "jimmyhat999_grid_dark"})
        r = self.run_theme()
        self.assertEqual(r.returncode, 1)
        self.assertEqual(self.config()["theme"], "jimmyhat999_grid_dark")


if __name__ == "__main__":
    unittest.main()
