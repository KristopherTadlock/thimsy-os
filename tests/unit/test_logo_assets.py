"""The shipped logo assets are the Thimsy logo, not GammaOS's cube.

Covers what this repo can build: Android's boot animation (mods/bootanimation/bootanimation.zip),
the bootloader's boot picture (scripts/bootlogo.py), and the Settings app's vector icon. The
logo partition's charging pictures and the signed bootloader are not ours and not tested here.
"""
import gzip
import hashlib
import importlib.util
import io
import os
import re
import struct
import tarfile
import zipfile
import zlib

from tests import util
from tests.fixtures import bootlogo as logo

SVG = os.path.join(util.ROOT, "installer/app/tool/thimsy.svg")
ZIP = os.path.join(util.MODS, "bootanimation/bootanimation.zip")
MAKE_ANIMATION = os.path.join(util.ROOT, "tools/bootanimation/make_bootanimation.py")
MAKE_ICON = os.path.join(util.ROOT, "tools/branding/make_vector_icon.py")
# sha256 of GammaOS's bootanimation.tar (vendor/lineage/bootanimation, the 2880x2880 cube "G").
CUBE_TAR_SHA256 = "57be868f902aeb4a97d4a7505af439a3b03151d23169f289561282ba0ce2dc9c"
BACKGROUND = (0x1A, 0x1A, 0x2E)


def load(path, name):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def decode_png(data):
    """(width, height, bit depth, colour type, palette, raw filtered rows) of a PNG."""
    pos, palette, idat = 8, b"", b""
    while pos < len(data):
        n, = struct.unpack(">I", data[pos:pos + 4])
        kind, body = data[pos + 4:pos + 8], data[pos + 8:pos + 8 + n]
        pos += 12 + n
        if kind == b"IHDR":
            w, h, depth, ctype = struct.unpack(">IIBB", body[:10])
        elif kind == b"PLTE":
            palette = body
        elif kind == b"IDAT":
            idat += body
    return w, h, depth, ctype, palette, zlib.decompress(idat)


class BootAnimation(util.TestCase):
    def test_shipped_zip_layout(self):
        with zipfile.ZipFile(ZIP) as z:
            self.assertEqual(z.read("desc.txt").decode(),
                             "480 480 20\np 1 0 part0 #1a1a2e\np 0 0 part1 #1a1a2e\n")
            names = [i.filename for i in z.infolist()]
            self.assertEqual(sorted(n for n in names if n.startswith("part0/") and n.endswith(".png")),
                             ["part0/%09d.png" % i for i in range(1, 11)])
            self.assertEqual(sorted(n for n in names if n.startswith("part1/") and n.endswith(".png")),
                             ["part1/000000001.png"])
            # Android's player needs the frames stored, not compressed.
            self.assertTrue(all(i.compress_type == zipfile.ZIP_STORED for i in z.infolist()))
            for name in names:
                if name.endswith(".png"):
                    w, h, depth, ctype, palette, _ = decode_png(z.read(name))
                    self.assertEqual((w, h, depth, ctype), (960, 960, 8, 3), name)
                    self.assertEqual(tuple(palette[:3]), BACKGROUND)

    def test_shipped_zip_is_drawn_from_the_svg(self):
        out = self.path("anim.zip")
        self.assertOk(util.run([util.sys.executable, "-I", MAKE_ANIMATION, SVG, out]))
        with zipfile.ZipFile(out) as new, zipfile.ZipFile(ZIP) as old:
            self.assertEqual(new.namelist(), old.namelist())
            self.assertEqual(new.read("desc.txt"), old.read("desc.txt"))
            for name in new.namelist():
                if name.endswith(".png"):
                    # The PNG bytes depend on the zlib build; the pixels must be the same.
                    a, b = decode_png(new.read(name)), decode_png(old.read(name))
                    self.assertEqual(a, b, name)

    def test_generator_is_deterministic_and_not_the_cube(self):
        a, b = self.path("a"), self.path("b")
        os.makedirs(a)
        os.makedirs(b)
        for d in (a, b):
            self.assertOk(util.run([util.sys.executable, "-I", MAKE_ANIMATION, SVG,
                                    os.path.join(d, "x.zip"), d]))
        with open(os.path.join(a, "bootanimation.tar"), "rb") as f1, \
                open(os.path.join(b, "bootanimation.tar"), "rb") as f2:
            tar_a, tar_b = f1.read(), f2.read()
        self.assertEqual(tar_a, tar_b)
        self.assertNotEqual(hashlib.sha256(tar_a).hexdigest(), CUBE_TAR_SHA256)
        with tarfile.open(fileobj=io.BytesIO(tar_a)) as t:
            self.assertEqual(sum(m.isfile() for m in t.getmembers()), 11)


class BootPicture(util.TestCase):
    """scripts/bootlogo.py with a frame drawn from the Thimsy logo, as nano-bootlogo does."""

    def test_logo_frame_becomes_the_boot_picture(self):
        make = load(MAKE_ANIMATION, "make_bootanimation")
        make.SIZE = 720
        rows = make.coverage(make.read_polygons(SVG))
        frame = bytearray()
        for row in rows:
            for c in row:
                frame += bytes(round(b + (255 - b) * c) for b in BACKGROUND) + b"\xff"
        path = self.path("logo.img")
        pics = logo.build(path, size=720, padding=2000000)   # room for a picture with a real logo in it
        out = self.path("logo.new")
        self.assertOk(util.run_script("bootlogo", path, self.write("f.rgba", bytes(frame)), out))
        new = logo.read(out)
        self.assertEqual(new[:3], pics[:3])
        self.assertEqual(new[4], pics[4])
        bmp = gzip.decompress(new[3])
        self.assertEqual(bmp[:2], b"BM")
        w, h, planes, bits = struct.unpack_from("<iiHH", bmp, 18)
        self.assertEqual((w, h, bits), (720, 720, 24))
        # The logo is white on the background colour: both are there, nothing else is a cube.
        pixels = {bmp[54 + i * 3:57 + i * 3] for i in range(0, 720 * 720 * 3 // 3, 997)}
        self.assertIn(bytes(reversed(BACKGROUND)), pixels)
        self.assertIn(b"\xff\xff\xff", {bmp[54 + i * 3:57 + i * 3] for i in range(0, 720 * 720, 7)})


class SettingsIcon(util.TestCase):
    """The Settings > Handheld settings entry shows the Thimsy logo."""

    def test_generator_output_is_deterministic(self):
        a, b = self.path("a.xml"), self.path("b.xml")
        for out in (a, b):
            self.assertOk(util.run([util.sys.executable, "-I", MAKE_ICON, SVG, out]))
        data = open(a, encoding="utf-8").read()
        self.assertEqual(data, open(b, encoding="utf-8").read())
        self.assertNotIn("\r", data)
        self.assertIn('android:fillType="evenOdd"', data)
        self.assertIn('android:tint="?android:attr/colorControlNormal"', data)
        self.assertNotIn("rotation", data)
        self.assertNotIn("C ", re.search(r'pathData="([^"]*)"', data).group(1))   # straight lines only

    def test_points_stay_inside_the_viewport_and_follow_the_svg(self):
        make = load(MAKE_ICON, "make_vector_icon")
        polys = make.read_polygons(SVG)
        d = make.path_data(polys)
        pts = [tuple(map(float, p.split(","))) for p in re.findall(r"-?[\d.]+,-?[\d.]+", d)]
        self.assertGreater(len(pts), 100)
        self.assertTrue(all(1 - 0.01 <= x <= 23 + 0.01 and 1 - 0.01 <= y <= 23 + 0.01 for x, y in pts))
        # Same shape as the logo: one subpath per logo polygon, aspect ratio kept.
        self.assertEqual(d.count("M "), len(polys))
        xs = [p[0] for p in pts]
        ys = [p[1] for p in pts]
        sx = [x for p in polys for x, _ in p]
        sy = [y for p in polys for _, y in p]
        self.assertAlmostEqual((max(xs) - min(xs)) / (max(ys) - min(ys)),
                               (max(sx) - min(sx)) / (max(sy) - min(sy)), places=2)

    def test_patch_ships_the_thimsy_icon(self):
        """The Settings drawable in the patch is the generator's output, not the cube."""
        patch = os.path.join(util.ROOT, "patches/thimsy/0001-thimsy.patch")
        text = open(patch, encoding="utf-8", errors="replace").read()
        marker = "b/packages/apps/Settings/res/drawable/ic_gammaos_toolbox.xml\n"
        self.assertIn(marker, text)
        section = text[text.index(marker):]
        section = section[:section.find("\ndiff --git")] if "\ndiff --git" in section else section
        lines = section.splitlines()
        added = [l[1:] for l in lines if l.startswith("+") and not l.startswith("+++")]
        removed = [l[1:] for l in lines if l.startswith("-") and not l.startswith("---")]
        out = self.path("icon.xml")
        self.assertOk(util.run([util.sys.executable, "-I", MAKE_ICON, SVG, out]))
        want = open(out, encoding="utf-8").read()
        want_path = re.search(r'pathData="([^"]*)"', want).group(1)
        got = [re.search(r'pathData="([^"]*)"', l) for l in added]
        got = [m.group(1) for m in got if m]
        self.assertEqual(got, [want_path])
        # The cube's path is taken out.
        self.assertTrue(any("M 6.06,1.49" in l for l in removed))
        self.assertFalse(any("rotation" in l for l in added))
        self.assertFalse(any("GammaOS" in l for l in added))
