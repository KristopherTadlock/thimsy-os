#!/usr/bin/env python3
"""The two earths Nano draws, the music player's Globe and the time zone globe, checked without a device.

Both find the place on the map with atan(), which jumps by a whole turn along one meridian. The maps repeat
there, but between two pixels on either side of the jump the GPU sees the whole map go by, takes the smallest
mipmap and draws a line in the map's average colour. So that meridian must be out of sight. The formulas are
read from the shaders and worked out here."""

from __future__ import annotations

import math
import re
import unittest
from pathlib import Path
from typing import Callable, List, Sequence, Tuple

NANO = Path(__file__).resolve().parents[2] / "nano"
MUSIC = (NANO / "NanoMenuMusicGlobe.cpp").read_text(encoding="utf-8")
ZONES = (NANO / "NanoMenuPS3Globe.cpp").read_text(encoding="utf-8")

Vec = Sequence[float]


def formula(text: str, name: str) -> Callable[..., float]:
    """The shader's line `float <name> = ...;` as a function of what it names, `n.x` written n_x."""
    found = re.findall(r'"\s*float %s\s*=\s*([^;]*);' % name, text)
    if len(found) != 1:
        raise AssertionError("%d lines set %s" % (len(found), name))
    code = compile(re.sub(r"\b([A-Za-z]\w*)\.([xyz])\b", r"\1_\2", found[0]), name, "eval")
    return lambda **names: eval(code, {"atan": math.atan2, "__builtins__": {}}, names)


def dot(a: Vec, b: Vec) -> float:
    return sum(x * y for x, y in zip(a, b))


def unit(v: Vec) -> List[float]:
    n = math.sqrt(dot(v, v))
    return [x / n for x in v]


def cross(a: Vec, b: Vec) -> List[float]:
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def jumps(row: Sequence[Tuple[float, ...]]) -> int:
    """How often the longitude, in turns, jumps between neighbours of a row of pixels on the earth."""
    return sum(abs(a - b) > 0.5 for a, b in zip(row, row[1:]))


def scenes() -> List[List[List[float]]]:
    """The camera's keyframes, scene by scene: eye, forward, up, field of view."""
    text = (NANO / "NanoMenuMusicGlobeScenes.h").read_text(encoding="utf-8")
    table = text[text.index("kGlobeScenes["):text.index("kGlobeSceneDur")]
    out = []
    for scene in re.split(r"// played #", table)[1:]:
        frames = [[float(v.rstrip("f")) for v in m.split(",")] for m in re.findall(r"\{(-?\d[^{}]*)\}", scene)]
        out.append([f for f in frames if len(f) == 10])
    return out


class MusicGlobe(unittest.TestCase):

    def cut(self, eye: Vec) -> Tuple[float, float]:
        """uCut for an eye, by render()'s own two lines."""
        self.assertIn("const bool flip = eye[0] < 0.0f;", MUSIC)
        m = re.search(r"glUniform2f\(scCut, flip \? (\S+)f : (\S+)f, flip \? (\S+)f : (\S+)f\);", MUSIC)
        self.assertIsNotNone(m)
        a, b, c, d = map(float, m.groups())
        return (a, c) if eye[0] < 0.0 else (b, d)

    def pictures(self, aspect: float):
        """Each scene at six moments: (scene, eye, rows of points on the earth) for a coarse picture."""
        high, wide = 24, 96
        for number, frames in enumerate(scenes()):
            for k in (0, 6, 12, 18, 24, 31):
                f = frames[k]
                eye, forward = f[0:3], unit(f[3:6])
                right = unit(cross(forward, f[6:9]))
                up, half = cross(right, forward), math.tan(math.radians(f[9]) / 2)
                rows = []
                for y in range(high):
                    row = []
                    for x in range(wide):
                        sx, sy = ((2 * x + 1) / wide - 1) * aspect * half, ((2 * y + 1) / high - 1) * half
                        ray = unit([forward[i] + sx * right[i] + sy * up[i] for i in range(3)])
                        b = dot(eye, ray)
                        disc = b * b - dot(eye, eye) + 1.0
                        if disc > 0.0 and -b - math.sqrt(disc) > 0.0:
                            row.append([eye[i] + ray[i] * (-b - math.sqrt(disc)) for i in range(3)])
                    rows.append(row)
                yield number, eye, rows

    def test_no_line_runs_down_the_earth(self):
        """The fifth scene, 33 of the 135 seconds, showed it from top to bottom over the lit side."""
        self.assertEqual([len(s) for s in scenes()], [32] * 5)
        u = formula(MUSIC, "u")
        for aspect in (1.0, 4 / 3):
            before, after = [0] * 5, [0] * 5
            for number, eye, rows in self.pictures(aspect):
                cut = self.cut(eye)
                for row in rows:
                    before[number] += jumps([u(n_x=p[0], n_z=p[2], uCut_x=1.0, uCut_y=0.5) for p in row])
                    after[number] += jumps([u(n_x=p[0], n_z=p[2], uCut_x=cut[0], uCut_y=cut[1]) for p in row])
            with self.subTest(aspect=aspect):
                self.assertGreater(before[4], 40)   # the jump is found where it is in view
                self.assertEqual(after[:4], [0, 0, 0, 0])
                # Where a pole is in view, a short end of the meridian beyond it can be too.
                self.assertLess(after[4], 4)

    def test_the_map_stays_where_it_is(self):
        """Either way round, a place on the earth has the same place on the map, whole turns apart."""
        u = formula(MUSIC, "u")
        for degrees in range(-175, 180, 10):
            x, z = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
            for eye in ([-1.0, 0.0, 0.0], [1.0, 0.0, 0.0]):
                cut = self.cut(eye)
                turns = u(n_x=x, n_z=z, uCut_x=cut[0], uCut_y=cut[1]) - (degrees / 360.0 + 0.5)
                self.assertAlmostEqual(turns, round(turns), places=5)


class TimeZoneGlobe(unittest.TestCase):

    def longitudes(self, lon: float, lat: float, y: float) -> List[float]:
        """The longitude in turns along one line of the disc, y from -1 (bottom) to 1, with a zone in the middle."""
        self.assertIn("vec3 G=rotX(-uLat)*N;", ZONES)
        at, s, c = formula(ZONES, "lon"), math.sin(-lat), math.cos(-lat)
        out = []
        for i in range(-95, 96):
            x = i / 100.0
            if x * x + y * y < 1.0:
                z = math.sqrt(1.0 - x * x - y * y)
                out.append(at(G_x=x, G_z=s * y + c * z, uLon=lon) / (2 * math.pi))
        return out

    def test_no_line_through_the_zones_near_the_date_line(self):
        for name, lon, lat in (("Auckland", 174.8, -36.8), ("Honolulu", -157.9, 21.3)):
            for y in (-0.5, -0.25, 0.0, 0.25, 0.5):
                with self.subTest(zone=name, y=y):
                    self.assertEqual(jumps(self.longitudes(math.radians(lon), math.radians(lat), y)), 0)

    def test_the_zone_is_in_the_middle_and_east_is_right(self):
        for lon in (-157.9, 0.0, 174.8):
            row = self.longitudes(math.radians(lon), 0.0, 0.0)
            self.assertAlmostEqual(row[len(row) // 2] * 360.0, lon, places=5)
            self.assertGreater(row[-1], row[0])


def code(name: str) -> str:
    """A source file of Nano's without its // comments."""
    return re.sub(r"//[^\n]*", "", (NANO / name).read_text(encoding="utf-8"))


def function(text: str, signature: str) -> str:
    start = text.index("\n" + signature)
    return text[start:text.index("\n}\n", start)]


class TimeZonePage(unittest.TestCase):
    """The page around the globe: Settings > Date and Time > Time Zone, and a step of the first setup."""

    CANCEL = "cancelFullScreenPickers();"

    def test_every_way_out_leaves_the_page_as_back_does(self):
        """Back held 3 s, the menu hidden from outside, a game that ends under the page: the page stayed
        open over the menu, or went with a zone selected that was never set and a language never chosen."""
        menu = code("NanoMenuPS3Menu.cpp")
        cancel = function(menu, "void NanoMenu::cancelFullScreenPickers() {")
        self.assertIn("if (mPs3TzActive) closeTimezoneGlobe(false);", cancel)
        self.assertIn("if (mPs3LangActive) closeLanguagePicker(false);", cancel)
        for name, signature in (("NanoMenuInput.cpp", "void NanoMenu::functionHomeHeld() {"),
                                ("NanoMenuEsdeMenu.cpp", "void NanoMenu::esdeReturnHome() {"),
                                ("NanoMenuOverlay.cpp", "void NanoMenu::overlayGoToLauncher() {"),
                                ("NanoMenuOverlay.cpp", "void NanoMenu::overlayHide() {")):
            with self.subTest(way=signature):
                self.assertIn(self.CANCEL, function(code(name), signature))

    def test_only_its_own_close_takes_the_page_away(self):
        """A bare `mPs3TzActive = false` elsewhere skips the revert and keeps the globe's memory."""
        for flag, close in (("mPs3TzActive", "void NanoMenu::closeTimezoneGlobe(bool apply) {"),
                            ("mPs3LangActive", "void NanoMenu::closeLanguagePicker(bool apply) {")):
            found = []
            for path in sorted(NANO.glob("NanoMenu*.cpp")):
                text = code(path.name)
                if path.name == "NanoMenuPS3Menu.cpp":
                    own = function(text, close)
                    self.assertIn(flag + " = false;", own)
                    text = text.replace(own, "")
                found += [path.name for _ in re.findall(flag + r"\s*=(?!=)[^;]*\bfalse;", text)]
            with self.subTest(flag=flag):
                self.assertEqual(found, [])

    def test_the_globes_memory_goes_with_the_page(self):
        """In the setup it stayed for the installing step and until Nano's end: about 10 MB of 1 GB."""
        step = function(code("NanoMenuSetupWizard.cpp"), "void NanoMenu::updateSetupTransition() {")
        self.assertLess(step.index("if (mSetupStep == SETUP_TIMEZONE) ps3globe::shutdown();"),
                        step.index("mSetupStep = mSetupTransitionTarget;"))
        close = function(code("NanoMenuPS3Menu.cpp"), "void NanoMenu::closeTimezoneGlobe(bool apply) {")
        self.assertIn("\n    ps3globe::shutdown();", close)   # whether or not the globe could start

    def test_the_zone_list_shows_without_the_globe(self):
        """The first setup has this page too: with the globe's shader refused it stayed black for good."""
        page = function(code("NanoMenuPS3Menu.cpp"), "void NanoMenu::renderTimezoneGlobe() {")
        self.assertLess(page.index("ps3globe::init();"), page.index("if (++mTzGlobeWarmFrames >= 2) {"))
        self.assertNotIn("ps3globe::ready()", page)


if __name__ == "__main__":
    unittest.main()
