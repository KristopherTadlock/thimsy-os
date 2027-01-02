# SPDX-License-Identifier: MIT
"""scripts/thimsy_theme.py, which makes the Thimsy ES-DE theme from Colorful (both builds).

Runs on a stand-in of the prepared Colorful tree. The grid's size is checked with the theme engine's own
column and row count (NanoThemeEngine.cpp's grid), on screens of each layout.

    py -3.12 -I -m unittest discover -s linux/tests -t linux -p test_thimsy_theme.py
"""
from __future__ import annotations

import math
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent.parent
SCRIPT = REPO / "scripts" / "thimsy_theme.py"

CAROUSEL = '<carousel name="\n         system-carousel\n         ">\n         <size>1 1</size>\n      </carousel>'
LAYOUT = '<theme>\n   <view name="system">\n      %s\n   </view>\n</theme>\n' % CAROUSEL
THEME = ('<theme>\n   <colorScheme name="colorful,colorful-dark">\n      <variables>\n'
         '         <colorSchemePath>./colors.xml</colorSchemePath>\n      </variables>\n'
         '   </colorScheme>\n   <include>${colorSchemePath}</include>\n'
         '   <view name="system">\n      %s\n   </view>\n'
         '   <aspectRatio name="4:3">\n      <include>./aspect-ratio-4-3.xml</include>\n   </aspectRatio>\n'
         '</theme>\n' % CAROUSEL)
CAPS = ("<themeCapabilities>\n   <themeName>Colorful (Simplified)</themeName>\n"
        "   <aspectRatio>4:3</aspectRatio>\n"
        '   <colorScheme name="colorful">\n      <label>Colorful</label>\n   </colorScheme>\n'
        '   <colorScheme name="colorful-dark">\n      <label>Colorful (Dark)</label>\n'
        "   </colorScheme>\n</themeCapabilities>\n")
COLORS = ("<theme>\n"
          '   <colorScheme name="colorful">\n      <variables>\n'
          "         <!-- Global -->\n         <backgroundColor>colorful-global</backgroundColor>\n"
          "         <!-- System View -->\n         <systemNameColor>colorful-system</systemNameColor>\n"
          "         <systemMetadataBackgroundColor>colorful-meta</systemMetadataBackgroundColor>\n"
          "         <systemNameBackgroundColor>colorful-banner</systemNameBackgroundColor>\n"
          "         <systemNameBackgroundShadeColor>colorful-shade</systemNameBackgroundShadeColor>\n"
          "         <!-- Gamelist View -->\n"
          "         <gamelistTextlistBackgroundColor>colorful-gamelist</gamelistTextlistBackgroundColor>\n"
          "         <gamelistTextlistSelectedColor>colorful-sel</gamelistTextlistSelectedColor>\n"
          "         <gamelistTextlistSelectorColor>colorful-selbg</gamelistTextlistSelectorColor>\n"
          "      </variables>\n   </colorScheme>\n"
          '   <colorScheme name="colorful-dark">\n      <variables>\n'
          "         <!-- Global -->\n         <backgroundColor>dark-global</backgroundColor>\n"
          "         <!-- System View -->\n         <systemMetadataBackgroundColor>dark-system</systemMetadataBackgroundColor>\n"
          "         <!-- Gamelist View -->\n"
          "         <gamelistTextlistBackgroundColor>dark-gamelist</gamelistTextlistBackgroundColor>\n"
          "         <gamelistTextlistSelectedColor>dark-sel</gamelistTextlistSelectedColor>\n"
          "         <gamelistTextlistSelectorColor>dark-selbg</gamelistTextlistSelectorColor>\n"
          "      </variables>\n   </colorScheme>\n</theme>\n")


def layout(screen_w, screen_h, text):
    """(columns, whole rows) the engine gets from a layout file's grid, and its band."""
    def pair(tag):
        m = re.search(r"<%s>([0-9.]+) ([0-9.]+)</%s>" % (tag, tag), text)
        return float(m.group(1)), float(m.group(2))
    pos, size, item = pair("pos"), pair("size"), pair("itemSize")
    scale, spacing = 1.06, 0.012
    w, h = size[0] * screen_w, size[1] * screen_h
    iw, ih = item[0] * screen_w, item[1] * screen_h
    sx, sy = spacing * screen_w, spacing * screen_h
    hm, vm = (iw * scale - iw) * 0.5, (ih * scale - ih) * 0.5
    columns, acc = 0, hm * 2
    while columns < 100:
        acc += iw + (sx if columns else 0)
        if acc > w:
            break
        columns += 1
    rows = h / (ih + sy)
    rows -= (vm / h) * rows * 2
    rows += (sy / h) * rows
    return columns, math.floor(rows), pos[1] + size[1]


class ThimsyTheme(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="thimsy-tiles-"))
        self.addCleanup(shutil.rmtree, str(self.tmp), True)
        self.source = self.tmp / "colorful"
        (self.source / "_inc").mkdir(parents=True)
        files = {"theme.xml": THEME, "capabilities.xml": CAPS, "colors.xml": COLORS,
                 "README.md": "# Colorful\n", "_inc/a.webp": "art"}
        for base in ("4-3", "1-1", "16-10", "16-9"):
            files["aspect-ratio-%s.xml" % base] = LAYOUT
        for name, body in files.items():
            (self.source / name).write_text(body, encoding="utf-8")
        self.out = self.tmp / "tiles"

    def run_script(self):
        return subprocess.run([sys.executable, "-I", str(SCRIPT), str(self.source), str(self.out)],
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, universal_newlines=True)

    def read(self, name):
        return (self.out / name).read_text(encoding="utf-8")

    def test_each_screen_gets_its_grid(self):
        r = self.run_script()
        self.assertEqual(r.returncode, 0, r.stderr)
        for aspect, screens, want in (
                ("4-3", ((640, 480), (1024, 768), (1280, 960)), (3, 2)),
                ("3-2", ((480, 320), (720, 480)), (3, 2)),
                ("1-1", ((720, 720), (480, 480)), (2, 3)),
                ("16-10", ((1280, 800), (1920, 1200)), (4, 2)),
                ("16-9", ((1280, 720), (1920, 1080), (854, 480)), (4, 2))):
            text = self.read("aspect-ratio-%s.xml" % aspect)
            self.assertNotIn("carousel", text)
            for w, h in screens:
                columns, rows, bottom = layout(w, h, text)
                self.assertEqual((columns, rows), want, "%s at %dx%d" % (aspect, w, h))
                self.assertLess(bottom, 0.92, "the grid reaches into the help bar")

    def test_the_theme_is_named_and_declares_3_2(self):
        self.assertEqual(self.run_script().returncode, 0)
        self.assertIn("<themeName>Thimsy</themeName>", self.read("capabilities.xml"))
        self.assertIn("<aspectRatio>3:2</aspectRatio>", self.read("capabilities.xml"))
        theme = self.read("theme.xml")
        self.assertIn('<aspectRatio name="3:2">', theme)
        self.assertNotIn("carousel", theme)
        self.assertIn("<staticImage>./_inc/systems/images/${system.theme}.webp</staticImage>", theme)
        # Thimsy Blue tiles, a Thimsy Red highlight, art fitted into 90% of the tile (owner, 2027-01-01).
        self.assertIn("<backgroundColor>1a1a2e</backgroundColor>", theme)
        self.assertIn("<selectorColor>ca1b22</selectorColor>", theme)
        self.assertIn("<imageRelativeScale>0.9</imageRelativeScale>", theme)

    def test_thimsy_default_scheme(self):
        # Thimsy Default (owner, 2027-01-01): Colorful's platform view, Colorful (Dark)'s gamelist.
        self.assertEqual(self.run_script().returncode, 0)
        caps = self.read("capabilities.xml")
        self.assertIn('<colorScheme name="thimsy-default">\n      <label>Thimsy Default</label>', caps)
        self.assertLess(caps.index("thimsy-default"), caps.index('name="colorful"'))
        colors = self.read("colors.xml")
        scheme = re.search(r'<colorScheme name="thimsy-default">(.*?)</colorScheme>', colors, re.S).group(1)
        self.assertIn("colorful-global", scheme)
        # Platform banner transparent, white text; gamelist on Thimsy Blue, red selected row
        # (owner, 2027-01-01). Nano draws the selected Background Colour/Colour over these.
        self.assertIn("<systemMetadataBackgroundColor>00000000</systemMetadataBackgroundColor>", scheme)
        self.assertIn("<systemNameBackgroundColor>00000000</systemNameBackgroundColor>", scheme)
        self.assertIn("<systemNameBackgroundShadeColor>00000000</systemNameBackgroundShadeColor>", scheme)
        self.assertIn("<systemNameColor>ffffff</systemNameColor>", scheme)
        self.assertIn("<gamelistTextlistBackgroundColor>1a1a2e</gamelistTextlistBackgroundColor>", scheme)
        self.assertIn("<gamelistTextlistSelectedColor>ffffff</gamelistTextlistSelectedColor>", scheme)
        self.assertIn("<gamelistTextlistSelectorColor>ca1b22</gamelistTextlistSelectorColor>", scheme)
        self.assertNotIn("dark-gamelist", scheme)
        self.assertNotIn("colorful-gamelist", scheme)
        self.assertNotIn("dark-system", scheme)
        self.assertLess(colors.index("thimsy-default"), colors.index('name="colorful"'))
        # theme.xml must name thimsy-default where it defines colorSchemePath, or selecting
        # the scheme loads no colours at all and scheme-coloured elements render white.
        self.assertIn('<colorScheme name="thimsy-default,colorful,colorful-dark">',
                      self.read("theme.xml"))

    def test_colorful_stays_as_it_was(self):
        before = {p: p.read_bytes() for p in self.source.rglob("*") if p.is_file()}
        self.assertEqual(self.run_script().returncode, 0)
        self.assertEqual({p: p.read_bytes() for p in self.source.rglob("*") if p.is_file()}, before)
        self.assertEqual(self.read("_inc/a.webp"), "art")

    def test_a_layout_without_the_carousel_stops_it(self):
        (self.source / "aspect-ratio-4-3.xml").write_text("<theme/>\n", encoding="utf-8")
        self.assertNotEqual(self.run_script().returncode, 0)


if __name__ == "__main__":
    unittest.main()
