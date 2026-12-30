"""The fonts' index and pack (nano/fontpack): the lists of characters, the program that makes the pack, run on
made fonts (tests/fixtures/fontpack), what goes into it and into which part, the same bytes twice, what it does
with a font it cannot use, its place in both images, and its license. The program needs g++, make and FreeType's
headers, and is skipped without. With THIMSY_FONTS and THIMSY_NANO_XMB naming an image's /system/fonts and
/system/etc/nano_xmb, the real pack is made too, and measured."""
import json
import os
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

from tests import util

FONTPACK = os.path.join(util.ROOT, "nano", "fontpack")
I18N = os.path.join(util.ROOT, "nano", "ps3xmb", "i18n")
KINDS = ["ja", "ko", "zh-cn", "zh-tw", "symbols"]
# What the image may grow by (the owner's limit).
AT_MOST = 4000000


def listed(name):
    text = util.slurp(os.path.join(FONTPACK, "lists", name + ".txt"), text=True)
    return {c for line in text.split("\n") if not line.startswith("#") for c in line}


def translated(name):
    """The characters beyond ASCII of one of Nano's translations."""
    return {c for c in json.dumps(json.loads(util.slurp(os.path.join(I18N, name + ".json"), text=True)),
                                  ensure_ascii=False) if ord(c) >= 0x80}


class Index:
    """nano-fonts.idx, read by its description (nano/NanoFontIndex.h), not by its own reader."""

    def __init__(self, data):
        self.at = 0
        self.data = data
        magic, version, size, crc, fonts, parts = self.u32(6)
        assert data[:4] == b"NFIX" and version == 1 and size == len(data)
        assert crc == zlib.crc32(data[16:])
        self.fonts, self.parts = {}, []
        names = []
        for _ in range(fonts):
            length, = self.u32()
            name = data[self.at:self.at + length].decode()
            self.at = (self.at + length + 3) // 4 * 4
            size, head_len, head_crc, mode, faces = self.u32(5)
            tables = []
            for _ in range(faces):
                number, upem, at, runs = self.u32(4)
                chars = set()
                for r in range(runs):
                    first, count, _ = struct.unpack_from("<IHh", data, at + 8 * r)
                    chars.update(range(first, first + count))
                ranges = []
                for _ in range(2):
                    n, = self.u32()
                    ranges.append([self.u32(2) for _ in range(n)])
                tables.append((number, upem, chars, ranges))
            names.append(name)
            self.fonts[name] = {"size": size, "head": (head_len, head_crc), "mode": mode, "faces": tables}
        for _ in range(parts):
            kind, font, faces, off, length, crc, count, pages = self.u32(8)
            chars = set()
            for p in range(pages):
                page, = struct.unpack_from("<H", data, self.at + 34 * p)
                bits = int.from_bytes(data[self.at + 34 * p + 2:self.at + 34 * p + 34], "little")
                chars.update(page << 8 | b for b in range(256) if bits >> b & 1)
            self.at = (self.at + 34 * pages + 3) // 4 * 4
            assert len(chars) == count
            self.parts.append({"kind": KINDS[kind], "font": names[font], "faces": faces, "off": off, "len": length,
                               "crc": crc, "chars": chars})

    def u32(self, n=1):
        out = struct.unpack_from("<%dI" % n, self.data, self.at)
        self.at += 4 * n
        return out

    def part(self, kind, font="NotoSansCJK-Regular.ttc"):
        (p,) = [p for p in self.parts if p["kind"] == kind and p["font"] == font]
        return p


class Lists(util.TestCase):
    def test_they_are_what_the_script_writes(self):
        self.assertOk(util.run([sys.executable, "-B", os.path.join(FONTPACK, "make_lists.py"), "--check"]))

    def test_they_have_the_character_sets(self):
        """Counted from the sets' own tables: a codec that answered less would shorten a list unseen."""
        han = {k: sum(0x4E00 <= ord(c) <= 0x9FFF for c in listed(k)) for k in KINDS}
        self.assertEqual((han["ja"], han["zh-cn"], han["zh-tw"]), (2965 + 1, 3755, 5401 + 10))   # level 1, and those among the marks
        self.assertEqual(sum(0xAC00 <= ord(c) <= 0xD7A3 for c in listed("ko")), 2350)
        for name in ("ja", "zh-cn", "zh-tw"):
            self.assertLessEqual({chr(c) for c in range(0x3041, 0x3097)} | set("、。「」ー（）！？"), listed(name), name)

    def test_the_symbols_nano_draws_and_the_languages_names(self):
        self.assertLessEqual(set("★☆▲▼○□△→←↑↓⇧⇪♪日本語简体中文繁體한국어"), listed("symbols"))
        self.assertLess(len(listed("symbols")), 400)


class Pack(util.TestCase):
    """The program on made fonts."""

    @classmethod
    def setUpClass(cls):
        cls.work = None
        cls.why = None
        if not all(shutil.which(t) for t in ("g++", "make", "sh")):
            cls.why = "g++, make or sh isn't on PATH"
            return
        flags = os.environ.get("THIMSY_FREETYPE_CFLAGS", "-I/usr/include/freetype2")
        libs = os.environ.get("THIMSY_FREETYPE_LIBS", "-lfreetype")
        cls.work = tempfile.mkdtemp(prefix="thimsy-fontpack-")
        have = subprocess.run(["g++", "-xc++", "-E", "-"] + shlex.split(flags), input=b"#include <ft2build.h>\n",
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if have.returncode != 0:
            cls.why = "FreeType's headers aren't installed"
            return
        cls.build = util.run(["make", "-s", "-f", os.path.join(FONTPACK, "fontpack.mk"), "O=" + cls.work + "/o",
                              "CXXFLAGS=-O1 -Wextra -Werror", "FREETYPE_CFLAGS=" + flags, "FREETYPE_LIBS=" + libs,
                              "NANO_FFI=" + util.nano_rust()[0]],
                             timeout=900)
        cls.tool = cls.work + "/o/nano-fontpack"
        cls.fonts, cls.xmb = cls.work + "/fonts", cls.work + "/xmb"
        for d in (cls.fonts, cls.xmb + "/fonts", cls.xmb + "/nds"):
            os.makedirs(d)
        maker = cls.work + "/make_test_fonts"
        cls.made = util.run(["g++", "-std=gnu++17", "-O1", "-Wall", "-Wextra", "-Werror", "-I", util.ROOT + "/nano",
                             util.TESTS + "/fixtures/fontpack/make_test_fonts.cpp", "-o", maker], timeout=600)
        if cls.made.returncode == 0:
            cls.made = util.run([maker, cls.fonts, cls.xmb])

    @classmethod
    def tearDownClass(cls):
        if cls.work:
            util.rmtree(cls.work)

    def setUp(self):
        if self.why:
            self.skipTest(self.why)
        self.assertOk(self.build)
        self.assertOk(self.made)

    def make(self, out, fonts=None, xmb=None):
        return util.run(["sh", FONTPACK + "/make_pack.sh", self.tool, fonts or self.fonts, xmb or self.xmb,
                         self.work + "/" + out], timeout=600)

    def read(self, out):
        folder = self.work + "/" + out
        return Index(util.slurp(folder + "/nano-fonts.idx")), util.slurp(folder + "/nano-fonts.pack")

    def test_the_same_bytes_twice(self):
        self.assertOk(self.make("a"))
        self.assertOk(self.make("b"))
        self.assertEqual(sorted(os.listdir(self.work + "/a")), ["OFL.txt", "nano-fonts.idx", "nano-fonts.pack"])
        for name in os.listdir(self.work + "/a"):
            self.assertEqual(util.slurp(f"{self.work}/a/{name}"), util.slurp(f"{self.work}/b/{name}"), name)

    def test_what_is_in_it(self):
        self.assertOk(self.make("c"))
        index, pack = self.read("c")
        for p in index.parts:
            self.assertEqual(zlib.crc32(pack[p["off"]:p["off"] + p["len"]]), p["crc"], p["kind"])
        cjk = index.fonts["NotoSansCJK-Regular.ttc"]
        self.assertEqual([f[0] for f in cjk["faces"]], [0, 1, 2, 3])
        data = util.slurp(self.fonts + "/NotoSansCJK-Regular.ttc")
        self.assertEqual((cjk["size"], cjk["head"][1]), (len(data), zlib.crc32(data[:cjk["head"][0]])))
        has = {chr(c) for c in cjk["faces"][0][2]}
        self.assertIn("一", has)
        early = {chr(c) for c in list(range(0xA0, 0x100)) + [0x2013, 0x2014]}   # the made Roboto's
        for kind, faces in (("ja", 1), ("ko", 0xF), ("zh-cn", 4), ("zh-tw", 8)):
            part = index.part(kind)
            self.assertEqual(part["faces"], faces, kind)
            want = ((listed(kind) | translated(kind)) & has) - early
            self.assertEqual({chr(c) for c in part["chars"]}, want, kind)
            # Every letter of the language's own menu is there, whatever the list has.
            self.assertGreater(len(translated(kind) & want), 100, kind)
        self.assertEqual(index.part("symbols")["faces"], 0xF)
        self.assertNotIn(0x2014, index.part("symbols")["chars"])
        self.assertIn(ord("★"), index.part("symbols")["chars"])
        # The large TrueType font has only the arrow it is opened for; the Thai one is read whole.
        self.assertEqual(index.fonts["dsvecnum.ttf"]["mode"], 0)   # U+21EA is in the made CJK font, which is asked first
        self.assertEqual(index.fonts["NotoSansThai-Regular.ttf"]["mode"], 0)
        self.assertEqual(cjk["mode"], 1)
        # Nothing of a font but its ranges: far less than the font.
        self.assertLess(len(pack), len(data))

    def test_the_emoji_font_with_pictures(self):
        """Android has two; the one with the usual name holds none that FreeType draws (nanofont::emojiFile)."""
        two = self.work + "/two"
        shutil.copytree(self.fonts, two)
        for name in ("NotoColorEmoji.ttf", "NotoColorEmojiLegacy.ttf"):
            shutil.copyfile(two + "/NotoSansThai-Regular.ttf", two + "/" + name)
            self.assertOk(self.make("h", fonts=two))
            index, _ = self.read("h")
            self.assertEqual([f for f in index.fonts if "Emoji" in f], [name])

    def test_a_character_only_a_translation_has(self):
        """A rare character in a translation comes into the language's part by itself."""
        rare = "龘"
        self.assertNotIn(rare, listed("ja"))
        i18n = self.work + "/i18n"
        shutil.copytree(I18N, i18n)
        with open(i18n + "/ja.json", encoding="utf-8") as f:
            texts = json.load(f)
        texts["A made text"] = rare
        with open(i18n + "/ja.json", "w", encoding="utf-8") as f:
            json.dump(texts, f)   # as \\u escapes: read too
        os.makedirs(self.work + "/d")
        self.assertOk(util.run([self.tool, "--font", self.fonts + "/NotoSansCJK-Regular.ttc", "--lists", FONTPACK + "/lists",
                                "--i18n", i18n, "--out", self.work + "/d"], timeout=600))
        index, _ = self.read("d")
        self.assertIn(ord(rare), index.part("ja")["chars"])
        self.assertNotIn(ord(rare), index.part("zh-cn")["chars"])

    def test_a_symbol_of_a_large_truetype_font(self):
        """Without the CJK font's own U+21EA, the DSi theme's font gives it, and is recorded for it alone."""
        os.makedirs(self.work + "/e")
        self.assertOk(util.run([self.tool, "--font", self.xmb + "/nds/dsvecnum.ttf", "--lists", FONTPACK + "/lists",
                                "--i18n", I18N, "--out", self.work + "/e"], timeout=600))
        index, pack = self.read("e")
        self.assertEqual(index.fonts["dsvecnum.ttf"]["mode"], 2)
        self.assertEqual(index.part("symbols", "dsvecnum.ttf")["chars"], {0x21EA})
        self.assertLess(len(pack), 100000)

    def test_a_font_it_cannot_use_stops_the_build(self):
        """No pack is left behind, so the image cannot carry half of one."""
        broken = self.work + "/broken"
        shutil.copytree(self.fonts, broken)
        path = broken + "/NotoSansCJK-Regular.ttc"
        data = util.slurp(path)
        for what, content in (("cut short", data[:len(data) // 2]), ("not a font", b"x" * 5000)):
            with open(path, "wb") as f:
                f.write(content)
            proc = self.make("f", fonts=broken)
            self.assertNotEqual(proc.returncode, 0, what)
            self.assertIn("nano-fontpack: ", proc.stderr, what)
            self.assertEqual(os.listdir(self.work + "/f"), [], what)
        os.remove(path)
        proc = self.make("f", fonts=broken)
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("no " + path, proc.stderr)

    def test_a_missing_list_stops_the_build(self):
        os.makedirs(self.work + "/g")
        proc = util.run([self.tool, "--font", self.fonts + "/NotoSansCJK-Regular.ttc", "--lists", self.work, "--i18n", I18N,
                         "--out", self.work + "/g"])
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("ja.txt", proc.stderr)

    def test_the_real_pack(self):
        """An image's own fonts, where they are named: the size the image grows by, and every translated letter."""
        fonts, xmb = os.environ.get("THIMSY_FONTS"), os.environ.get("THIMSY_NANO_XMB")
        if not fonts or not xmb:
            self.skipTest("set THIMSY_FONTS and THIMSY_NANO_XMB to an image's fonts")
        proc = self.make("real", fonts=fonts, xmb=xmb)
        self.assertOk(proc)
        print(proc.stdout)
        index, pack = self.read("real")
        self.assertLess(len(index.data) + len(pack), AT_MOST)
        self.assertEqual(index.fonts["dsvecnum.ttf"]["mode"], 2)
        has = index.fonts["NotoSansCJK-Regular.ttc"]["faces"][0][2]
        for kind in KINDS[:4]:
            want = {ord(c) for c in translated(kind) if "\u3000" <= c <= "\u9fff" or "\uac00" <= c <= "\ud7a3"} & has
            self.assertLessEqual(want, index.part(kind)["chars"], kind)


class InTheImages(util.TestCase):
    def test_the_fonts_and_their_order_are_nanos(self):
        """make_pack.sh's fonts, in the order openFontFaces has them: which font a character comes from depends on it."""
        nano = util.slurp(os.path.join(util.ROOT, "nano", "NanoMenuRender.cpp"), text=True)
        cjk = re.search(r'kCjkFont = "/system/fonts/([^"]+)"', nano).group(1)
        body = nano[nano.index('"/data/system/nano_xmb/fonts/ps3-rodin-regular.ttf",'):]
        body = body[:body.index("akrobat-regular.ttf")].replace("kCjkFont,", '"/system/fonts/%s",' % cjk)
        order = []
        for name in re.findall(r'"/system/(?:fonts|etc/nano_xmb/(?:fonts|nds))/([\w-]+\.tt[fc])"', body):
            if name not in order and name not in ("DroidSans.ttf", "dsvec.ttf"):   # Roboto again; Latin letters
                order.append(name)
        script = util.slurp(os.path.join(FONTPACK, "make_pack.sh"), text=True)
        script = script[script.index("set --\n"):]
        self.assertEqual(re.findall(r'"\$(?:fonts|xmb)[\w/]*/([\w-]+\.tt[fc])"', script), order)

    def test_androids_image(self):
        mod = util.slurp(os.path.join(util.MODS, "50-nano.sh"), text=True)
        block = mod[mod.index("if command -v nano-fontpack"):]
        # After Akrobat's file has become Barlow's, which is the one indexed.
        self.assertGreater(mod.index("if command -v nano-fontpack"), mod.index("replaced Nano's Akrobat"))
        self.assertIn('nano/fontpack/make_pack.sh" nano-fontpack "$SYSTEM/fonts" "$ETC/nano_xmb"', block)
        for f in ("nano-fonts.idx", "nano-fonts.pack", "OFL.txt"):
            self.assertIn(f, block[:block.index("done")])
        header = util.slurp(os.path.join(util.ROOT, "nano", "NanoFontIndex.h"), text=True)
        self.assertIn('kPackFolder = "nano_xmb/fontpack"', header)
        self.assertIn('"$ETC/nano_xmb/fontpack/$f"', block)
        bp = util.slurp(os.path.join(util.ROOT, "nano", "Android.bp"), text=True)
        self.assertRegex(bp, r'cc_binary_host \{\n    name: "nano-fontpack"')

    def test_the_exported_tools_run_beside_their_libraries(self):
        """scripts/aosp/system.sh's wrappers: each starts its own program, with the exported libraries first."""
        bash = util.find_bash()
        if not bash:
            self.skipTest("no bash")
        text = util.slurp(os.path.join(util.SCRIPTS, "aosp", "system.sh"), text=True)
        block = text[text.index("for name in nano-bootlogo nano-fontpack; do"):text.index('cp "$svg" "$EXPORT/thimsy.svg"')]
        work = tempfile.mkdtemp(prefix="thimsy-export-")
        try:
            for d in ("host/bin", "e/bin", "e/lib64"):
                os.makedirs(os.path.join(work, d))
            for name in ("nano-bootlogo", "nano-fontpack"):
                with open(os.path.join(work, "host/bin", name), "w", newline="\n") as f:
                    f.write('#!/bin/sh\necho "%s $LD_LIBRARY_PATH" "$@"\n' % name)
            env = {"host": "host", "EXPORT": "e", "AOSP": "/none"}
            stub = 'ldd() { echo "	not a dynamic executable"; }\n'
            proc = util.run([bash, "-c", "set -eu\nunset LD_LIBRARY_PATH\n" + stub + block +
                             'e/bin/nano-bootlogo "a b"\nLD_LIBRARY_PATH=/x e/bin/nano-fontpack c\n'], cwd=work,
                            env=env)
            self.assertOk(proc)
            first, second = proc.stdout.split("\n")[:2]
            self.assertRegex(first, r"^nano-bootlogo \S+/e/bin/\.\./lib64 a b$")
            self.assertRegex(second, r"^nano-fontpack \S+/e/bin/\.\./lib64:/x c$")
        finally:
            util.rmtree(work)


class License(util.TestCase):
    def test_the_license_goes_with_it_and_is_recorded(self):
        text = util.slurp(os.path.join(FONTPACK, "OFL.txt"), text=True)
        for part in ("Copyright 2014-2021 Adobe", "Copyright 2016 The Rounded M+ Project Authors",
                     "SIL OPEN FONT LICENSE Version 1.1", "PERMISSION & CONDITIONS", "TERMINATION", "DISCLAIMER"):
            self.assertIn(part, text)
        for doc in ("ATTRIBUTION.md", "ASSETS.md"):
            self.assertIn("nano-fonts.pack", util.slurp(os.path.join(util.ROOT, doc), text=True), doc)

    def test_no_pack_is_in_the_repository(self):
        found = [f for _, _, files in os.walk(os.path.join(util.ROOT, "nano")) for f in files if f.startswith("nano-fonts.")]
        self.assertEqual(found, [])
