"""Every GL object Nano keeps is dropped when the Android app's window needs a new GL context (AL-05,
nano/platform/android/WindowMenu.cpp). A name kept by mistake would name another object in the new context,
and Nano would draw the wrong picture. Fork-only; reads files, builds nothing.

  py -3.12 -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_window_gl.py
"""
from __future__ import annotations

import os
import re
import sys
import unittest

TOOL_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(TOOL_DIR))
NANO = os.path.join(ROOT, "nano")
sys.path.insert(0, TOOL_DIR)

import features  # noqa: E402

GL_WORD = r"(?:Tex|Fbo|FBO|Vbo|VBO|IBO|Nmap|Prog|Program|Texture)"

# Fields of small structs, and the member that holds the structs, which windowGlDrop() or a function it calls
# goes through: {field: how}.
FIELDS = {
    "iconTex": "rows' icons: WindowRows, made again by windowGlMake",
    "nmapTex": "rows' icons: WindowRows, made again by windowGlMake",
    "tex": "PdfTex, EsdeSvg, NdsBannerTexEntry, BoxTex: mPdfTex, mEsdeSvgCache, ndsBannerFreeAll, scraperFreeBoxart",
    "frames": "EsdeAnim: mEsdeAnimCache",
    "thumbTex": "a chapter's picture: vidFreeChapterThumbs",
}
# Objects kept by a file itself, and the function windowGlDrop() calls for them.
FILES = {
    "NanoMenuMusicCanyon.cpp": "ps3canyon::shutdown()",
    "NanoMenuMusicGlobe.cpp": "ps3mpglobe::shutdown()",
    "NanoMenuPS3Bg.cpp": "ps3bg::shutdown()",
    "NanoMenuPS3Globe.cpp": "ps3globe::shutdown()",
    "NanoMenuPS3Particles.cpp": "ps3part::shutdown()",
    "NanoMenuPS3Icons.cpp": "glassScratchFree()",
    "NanoMenuRender.cpp": "dropDsiDialogTex()",
    "NanoThemeEngine.cpp": "esdeDropWhiteTex()",
    "NanoMenuButtonMap.cpp": "bmapDropTex()",
}


def _read(*path):
    with open(os.path.join(NANO, *path), encoding="utf-8") as f:
        return f.read()


def _code(text):
    """The text without its comments and preprocessor lines."""
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    return re.sub(r"^\s*#[^\n]*", "", text, flags=re.M)


def _body(text, head):
    """The braces after the first `head`."""
    i = text.index("{", text.index(head))
    depth = 0
    for j in range(i, len(text)):
        depth += {"{": 1, "}": -1}.get(text[j], 0)
        if depth == 0:
            return text[i:j + 1]
    raise AssertionError("no end of " + head)


def gl_names(text):
    """The variables of `text` that hold GL names: declared GLuint, or unsigned and called so."""
    found = []
    for statement in re.split(r"[;{}]", re.sub(r"\{[^{};]*\}", "", _code(text))):
        s = " ".join(statement.split())
        if "(" in s.split("=")[0]:
            continue   # a function
        s = s.split("=")[0] + "".join("," + x.split("=")[0] for x in s.split("=", 1)[1].split(",")[1:]) if "=" in s else s
        m = re.match(r"(?:static |mutable |thread_local )*(.*\b(?:GLuint|unsigned int|unsigned)\b[ >]*)(.+)$", s)
        if not m or "const" in m.group(1).split():
            continue
        for one in re.split(r",(?![^<]*>)", m.group(2)):
            n = re.match(r"\s*([A-Za-z_]\w*)", one)
            if n and ("GLuint" in m.group(1) or re.search(GL_WORD, n.group(1))):
                found.append(n.group(1))
    return found


class WindowGl(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.menu = _read("platform", "android", "WindowMenu.cpp")
        cls.drop = _body(cls.menu, "NanoMenu::windowGlDrop()")

    def test_the_reader_finds_what_it_should(self):
        self.assertEqual(gl_names("GLuint a = 0, b[2] = {0, 0}; int c; unsigned dTex = 0, d = 1;"), ["a", "b", "dTex"])
        self.assertEqual(gl_names("std::map<std::string, GLuint> m; std::vector<GLuint> v; GLuint f(GLuint x);"),
                         ["m", "v"])
        self.assertEqual(gl_names("std::map<int, std::pair<GLuint, GLuint>> p; // GLuint no;"), ["p"])

    def test_every_object_of_the_menu_is_dropped(self):
        names = gl_names(_read("NanoMenu.h"))
        self.assertGreater(len(names), 100, "the reader no longer sees the menu's objects")
        missing = [n for n in names if n not in FIELDS and not re.search(r"\b%s\b" % n, self.drop)]
        self.assertEqual(missing, [], "GL objects windowGlDrop() does not name: delete them there, or call the "
                                      "function that does and name them beside the call")

    def test_every_object_of_a_file_is_dropped(self):
        off = {p for f in features.load() if not features.is_on(f, "android") for p in f.get("sources", [])}
        for name in sorted(os.listdir(NANO)):
            if not name.endswith(".cpp") or name in off:
                continue
            text = _code(_read(name))
            statics = [n for line in re.findall(r"\bstatic\s[^;{}()]*(?:\{[^{}]*\})?[^;{}()]*;", text) for n in gl_names(line)]
            if not statics:
                continue
            with self.subTest(file=name):
                self.assertIn(name, FILES, "%s keeps GL objects %s that windowGlDrop() does not know" % (name, statics))
                self.assertIn(FILES[name], self.drop)

    def test_the_modules_forget_what_they_delete(self):
        """Each static of the files above is set again (to 0) or deleted by the function named for it."""
        for name, call in FILES.items():
            text = _code(_read(name))
            function = call[:-2].split("::")[-1]
            m = re.search(r"\b(?:void|bool)\s+(?:NanoMenu::)?%s\(\)\s*\{" % function, text)
            self.assertIsNotNone(m, "%s has no %s" % (name, function))
            body = _body(text[m.start():], function)
            statics = [n for line in re.findall(r"^static\s[^;{}()]*;", text, flags=re.M) for n in gl_names(line)]
            for n in statics:
                with self.subTest(file=name, object=n):
                    self.assertRegex(body, r"\b%s\b" % n)

    def test_the_videos_objects(self):
        text = _read("NanoVideo.cpp")
        body = _body(text, "void NanoVideo::glDrop()")
        for n in gl_names(_read("NanoVideo.h")):
            if n == "mTexId":
                continue   # the firmware's own way to a video's picture (feature decoder-textures)
            self.assertRegex(body, r"\b%s\b" % n)


if __name__ == "__main__":
    unittest.main()
