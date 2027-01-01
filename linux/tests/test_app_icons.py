# SPDX-License-Identifier: MIT
"""The apps' icons (CU-APP-ICONS): every program Nano's Applications lists ships its own.

  * every shipped definition Applications lists (kind app, a standalone with an "app" launch entry, or
    RetroArch itself) names an icon, and one package's recipe installs exactly that file from the program's own source;
  * tools/app_icon.py makes a 256 x 256 RGBA picture of every kind of PNG it takes, without the
    source's clear border and with its shape and colours, and refuses the rest;
  * its --check, which stops the image's build, finds a listed program without its icon.

Standard library only. Nothing here builds a package.

    py -3.12 -B -I -m unittest discover -s tests -t . -p test_app_icons.py   (from linux/)
"""
from __future__ import annotations

import contextlib
import importlib.util
import io
import json
import re
import struct
import tempfile
import unittest
import zlib
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
DEFS = LINUX.parent / "mods" / "emulators"
TOOL = LINUX / "tools" / "app_icon.py"

_spec = importlib.util.spec_from_file_location("app_icon_for_test", str(TOOL))
app_icon = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(app_icon)

INSTALL = re.compile(r"tools/app_icon\.py \\\n\t\t(\S+) \\\n\t\t\$\(TARGET_DIR\)(\S+)\n")


def png(w, h, colour, depth, raw_rows, extra=(), interlace=0):
    """A PNG from its packed rows (filter 0 unless a row is (filter, bytes))."""
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    raw = b"".join(bytes([r[0]]) + r[1] if isinstance(r, tuple) else b"\0" + r for r in raw_rows)
    return (app_icon.SIGNATURE + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, depth, colour, 0, 0, interlace))
            + b"".join(chunk(k, v) for k, v in extra) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def quiet(argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = app_icon.main(argv)
    return code, out.getvalue(), err.getvalue()


class ShippedApps(unittest.TestCase):
    def test_every_listed_app_names_an_icon_that_its_package_installs(self):
        listed = {}
        for p in sorted(DEFS.glob("*.json")):
            d = json.loads(p.read_text(encoding="utf-8"))
            if app_icon.listed(d):
                self.assertIn("icon", d, "%s is listed in Applications and names no icon" % p.name)
                self.assertEqual(d["icon"], "/usr/share/thimsy/app-icons/%s.png" % d["id"])
                listed[d["icon"]] = d["id"]
        # The list a device shows today (PA-227): a new app is added here with its icon.
        self.assertEqual(sorted(listed.values()), ["cog", "flycast", "hakux", "joey64", "pocket-native",
                                                   "portmaster-gui", "ppsspp", "retroarch", "scummvm"])
        installed = {}
        for mk in sorted(LINUX.glob("package/*/*.mk")) + sorted(LINUX.glob("gpl/package/*/*.mk")):
            text = mk.read_text(encoding="utf-8")
            for source, target in INSTALL.findall(text):
                self.assertNotIn(target, installed)
                installed[target] = mk.parent.name
                # From the program's own source tree, by the build's Python.
                self.assertTrue(source.startswith("$(@D)/"), source)
                prefix = mk.stem.upper().replace("-", "_")
                self.assertIn("%s_POST_INSTALL_TARGET_HOOKS += %s_INSTALL_APP_ICON\n" % (prefix, prefix), text)
                self.assertRegex(text, r"(?m)^%s_DEPENDENCIES = .*\bhost-python3\b" % prefix)
        self.assertEqual(sorted(installed), sorted(listed))

    def test_retroarch_is_listed_once(self):
        """CU-ARCD-RA-MENU: RetroArch's own definition, not those of single cores, which start the same program."""
        ra = [json.loads(p.read_text(encoding="utf-8")) for p in sorted(DEFS.glob("*.json"))]
        ra = [d for d in ra if d["kind"] == "retroarch"]
        self.assertGreater(len(ra), 1)
        self.assertEqual([d["id"] for d in ra if app_icon.listed(d)], ["retroarch"])
        self.assertEqual([d["id"] for d in ra if "icon" in d], ["retroarch"])

    def test_every_icon_is_credited(self):
        section = (LINUX.parent / "ATTRIBUTION.md").read_text(encoding="utf-8").split("## Linux apps' icons\n", 1)[1]
        rows = {}
        for line in section.split("\n## ", 1)[0].splitlines():
            cells = [c.strip() for c in line.strip("|").split("|")]
            if line.startswith("| ") and len(cells) == 5:
                rows[cells[0]] = cells
        for p in sorted(DEFS.glob("*.json")):
            d = json.loads(p.read_text(encoding="utf-8"))
            if not app_icon.listed(d):
                continue
            with self.subTest(app=d["id"]):
                self.assertIn(d["name"], rows, "no row in ATTRIBUTION.md")
                _, picture, author, source, licence = rows[d["name"]]
                self.assertTrue(author and licence)
                self.assertTrue(source.startswith("https://"), source)
                # The picture credited is the one a recipe takes (Joey64's comes out of an archive).
                recipes = [mk for mk in list(LINUX.glob("package/*/*.mk")) + list(LINUX.glob("gpl/package/*/*.mk"))
                           if d["icon"] in mk.read_text(encoding="utf-8")]
                self.assertEqual(len(recipes), 1, recipes)
                self.assertIn("/" + picture.strip("`"), recipes[0].read_text(encoding="utf-8"))

    def test_the_linux_images_fonts_and_programs_are_credited(self):
        """ATTRIBUTION.md is for both images: a font thimsy-fonts installs, with its release, and the
        programs that come with art of their own, each app of the Applications list among them."""
        text = (LINUX.parent / "ATTRIBUTION.md").read_text(encoding="utf-8")
        section = text.split("## The Linux image's fonts and programs\n", 1)[1].split("\n## ", 1)[0]
        mk = (LINUX / "package/thimsy-fonts/thimsy-fonts.mk").read_text(encoding="utf-8")
        target = mk.split("define THIMSY_FONTS_INSTALL_TARGET_CMDS", 1)[1].split("endef", 1)[0]
        fonts = re.findall(r"INSTALL_ONE,[^,]*,([\w.-]+)\)", target)
        self.assertGreater(len(fonts), 4)
        for name in fonts:
            with self.subTest(font=name):
                self.assertIn("`%s`" % name, section)
        for version in re.findall(r"(?m)^THIMSY_FONTS_(?:NOTO_\w+_|DEJAVU_)?VERSION = ([\d.]+)$", mk):
            self.assertRegex(section, r"(?m)^\| [\w ]+ %s \|" % re.escape(version))
        for package in re.findall(r"(?m)^\|[^|]*\| `([\w-]+)` \| https://", section):
            self.assertTrue((LINUX / "package" / package).is_dir(), package)
        apps = [p.parent.name for p in LINUX.glob("package/*/*.mk") if INSTALL.search(p.read_text(encoding="utf-8"))]
        self.assertGreater(len(apps), 4)
        for package in apps:
            # RetroArch's art is a package of its own.
            package = "retroarch-assets" if package == "retroarch" else package
            self.assertIn("| `%s` |" % package, section)

    def test_nano_asks_one_place_for_an_apps_icon(self):
        # A view that builds Android's path itself shows no icon on Linux (NanoAppIcons.h's Source knows it).
        nano = LINUX.parent / "nano"
        for f in sorted(nano.glob("*.cpp")) + sorted(nano.glob("*.h")):
            if f.name != "NanoAppIcons.h":
                self.assertNotIn('"/data/system/nano_app_icons', f.read_text(encoding="utf-8", errors="replace"), f.name)

    def test_the_build_checks_the_finished_image(self):
        mk = (LINUX / "package/thimsy-emulators/thimsy-emulators.mk").read_text(encoding="utf-8")
        self.assertIn("tools/app_icon.py --check $(TARGET_DIR)", mk)
        self.assertIn("THIMSY_EMULATORS_TARGET_FINALIZE_HOOKS += THIMSY_EMULATORS_CHECK_APP_ICONS\n", mk)
        self.assertRegex(mk, r"(?m)^THIMSY_EMULATORS_DEPENDENCIES = host-python3$")


class Convert(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="thimsy-app-icon-")
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)

    def run_on(self, data):
        (self.dir / "in.png").write_bytes(data)
        out = self.dir / "sub" / "out.png"
        code, _, err = quiet([str(self.dir / "in.png"), str(out)])
        return code, err, app_icon.read_png(out.read_bytes(), "out") if code == 0 else None

    def pixel(self, picture, x, y):
        return tuple(picture[2][y][4 * x:4 * x + 4])

    def test_the_clear_border_goes_and_the_shape_stays(self):
        # 100 x 60: a red 40 x 20 block at (50, 5), clear blue around it.
        rows = [b"".join(b"\xff\0\0\xff" if 50 <= x < 90 and 5 <= y < 25 else b"\0\0\xff\0" for x in range(100))
                for y in range(60)]
        code, err, p = self.run_on(png(100, 60, 6, 8, rows))
        self.assertEqual(code, 0, err)
        self.assertEqual(p[:2], (256, 256))
        self.assertEqual(self.pixel(p, 128, 128), (255, 0, 0, 255))
        self.assertEqual(self.pixel(p, 4, 128), (255, 0, 0, 255))   # as wide as it may be, 4 clear each side
        self.assertEqual(self.pixel(p, 3, 128)[3], 0)
        self.assertEqual(self.pixel(p, 128, 66), (255, 0, 0, 255))   # 2:1 kept: 124 high, from 66
        self.assertEqual(self.pixel(p, 128, 65)[3], 0)
        # No blue fringe from the clear pixels' own colour.
        self.assertEqual({px[2] for y in range(256) for px in [self.pixel(p, 251, y)] if px[3]}, {0})

    def test_clear_pixels_take_the_colour_beside_them(self):
        # Red on the left, green on the right, clear between: drawn small, no black mixes in at the edges.
        row = b"\xff\0\0\xff" * 20 + b"\0\0\0\0" * 60 + b"\0\xff\0\xff" * 20
        code, err, p = self.run_on(png(100, 100, 6, 8, [row] * 100))
        self.assertEqual(code, 0, err)
        self.assertEqual(self.pixel(p, 60, 128), (255, 0, 0, 0))
        self.assertEqual(self.pixel(p, 195, 128), (0, 255, 0, 0))
        self.assertEqual({px for r in p[2] for px in (bytes(r[i:i + 3]) for i in range(0, 1024, 4)) if px == b"\0\0\0"},
                         set())

    def test_a_large_picture_is_averaged(self):
        # One-pixel black and white columns, 1024 wide: grey, not one or the other.
        rows = [b"\0\xff" * 512] * 1024
        code, err, p = self.run_on(png(1024, 1024, 0, 8, rows))
        self.assertEqual(code, 0, err)
        r, g, b, a = self.pixel(p, 128, 128)
        self.assertEqual((g, b, a), (r, r, 255))
        self.assertTrue(100 < r < 156, r)

    def test_every_colour_type_it_takes(self):
        want = (10, 200, 30, 255)
        cases = {
            "rgb": png(8, 8, 2, 8, [bytes(want[:3]) * 8] * 8),
            "rgb with a clear colour": png(8, 8, 2, 8, [b"\1\2\3" + bytes(want[:3]) * 7] * 8,
                                           [(b"tRNS", struct.pack(">3H", 1, 2, 3))]),
            "palette": png(8, 8, 3, 8, [b"\1" * 8] * 8, [(b"PLTE", b"\0\0\0" + bytes(want[:3]))]),
            "palette of 2 bits": png(8, 8, 3, 2, [b"\x55\x55"] * 8, [(b"PLTE", b"\0\0\0" + bytes(want[:3])),
                                                                    (b"tRNS", b"\0")]),
        }
        for name, data in cases.items():
            with self.subTest(png=name):
                code, err, p = self.run_on(data)
                self.assertEqual(code, 0, err)
                self.assertEqual(self.pixel(p, 128, 128), want)
        code, err, p = self.run_on(png(8, 8, 4, 8, [b"\x50\xff" * 8] * 8))
        self.assertEqual((code, self.pixel(p, 128, 128)), (0, (0x50, 0x50, 0x50, 255)), err)

    def test_every_row_filter(self):
        # A gradient written with each filter reads back as the same picture.
        plain = [bytes((x * 3 + y * 5 + c * 7) & 255 if c < 3 else 255 for x in range(9) for c in range(4))
                 for y in range(5)]
        coded, prev = [], bytes(36)
        for kind, row in enumerate(plain):
            line = bytearray()
            for i, v in enumerate(row):
                a = row[i - 4] if i >= 4 else 0
                b, c = prev[i], prev[i - 4] if i >= 4 else 0
                q = a + b - c
                near = min((abs(q - a), 0, a), (abs(q - b), 1, b), (abs(q - c), 2, c))[2]
                line.append((v - (0, a, b, (a + b) // 2, near)[kind]) & 255)
            coded.append((kind, bytes(line)))
            prev = row
        _, _, rows = app_icon.read_png(png(9, 5, 6, 8, coded), "gradient")
        self.assertEqual([bytes(r) for r in rows], plain)

    def test_what_it_refuses(self):
        row = b"\xff" * 32
        for name, data in {
                "not a png": b"GIF89a" + b"\0" * 40,
                "interlaced": png(8, 8, 6, 8, [row] * 8, interlace=1),
                "16 bits": png(4, 4, 6, 16, [row] * 4),
                "all clear": png(8, 8, 6, 8, [b"\0" * 32] * 8),
                "cut short": png(8, 8, 6, 8, [row] * 3),
                "a palette index with no colour": png(8, 8, 3, 8, [b"\7" * 8] * 8, [(b"PLTE", b"\0\0\0")]),
                "far too large": png(5000, 1, 0, 8, [b"\0" * 5000])}.items():
            with self.subTest(png=name):
                code, err, _ = self.run_on(data)
                self.assertEqual(code, 1)
                self.assertIn("app_icon: ", err)
        self.assertEqual(quiet([str(self.dir / "none.png"), str(self.dir / "o.png")])[0], 1)
        self.assertEqual(quiet(["--help"])[0], 2)


class Check(unittest.TestCase):
    """--check on a target folder with the shipped definitions."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="thimsy-app-icons-")
        self.addCleanup(tmp.cleanup)
        self.target = Path(tmp.name)
        self.icon = png(256, 256, 6, 8, [b"\xff" * 1024] * 256)
        self.defs = {}
        for p in DEFS.glob("*.json"):
            d = json.loads(p.read_text(encoding="utf-8"))
            self.defs[d["id"]] = d
            self.define(d)
            if app_icon.listed(d):
                self.put(d["launch"]["linux"][0]["argv"][0], b"program")
                self.put(d["icon"], self.icon)

    def put(self, path, data):
        f = self.target / path.lstrip("/")
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(data)

    def define(self, d):
        self.put("/usr/share/thimsy/emulators/%s.json" % d["id"], json.dumps(d).encode())

    def check(self):
        return quiet(["--check", str(self.target)])

    def test_an_image_with_every_icon_passes(self):
        code, out, err = self.check()
        self.assertEqual(code, 0, err)
        self.assertIn("9 apps have their icon", out)

    def test_retroarch_without_its_icon_stops_the_build(self):
        (self.target / "usr/share/thimsy/app-icons/retroarch.png").unlink()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("retroarch: /usr/share/thimsy/app-icons/retroarch.png is not in the image", err)
        self.assertNotIn("bsnes", err)   # the same program, and not an app of its own

    def test_an_icon_that_is_not_installed_stops_the_build(self):
        (self.target / "usr/share/thimsy/app-icons/scummvm.png").unlink()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("scummvm: /usr/share/thimsy/app-icons/scummvm.png is not in the image", err)

    def test_a_new_app_without_an_icon_stops_the_build(self):
        d = json.loads(json.dumps(self.defs["portmaster-gui"]))
        d["id"] = "newapp"
        del d["icon"]
        self.define(d)
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("newapp: the definition names no icon", err)

    def test_an_icon_of_another_size_stops_the_build(self):
        self.put(self.defs["cog"]["icon"], png(64, 64, 6, 8, [b"\xff" * 256] * 64))
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("is 64x64, not 256x256", err)

    def test_a_program_a_tier_leaves_out_needs_none(self):
        (self.target / "usr/libexec/thimsy/cog-start").unlink()
        (self.target / "usr/share/thimsy/app-icons/cog.png").unlink()
        code, out, err = self.check()
        self.assertEqual(code, 0, err)
        self.assertIn("8 apps have their icon", out)


if __name__ == "__main__":
    unittest.main()
