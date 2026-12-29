"""Thimsy's border shader as the emulators' default (docs/linux/DECISIONS.md CU-BORDER-DEFAULT): the files in
mods/shaders are gen_shaders.py's output, all with the one encoder the pixel grid's reader is tested against; the
presets draw straight to the screen; and every rule that selects it names files the image installs. What the rules
do to an emulator's settings: tests/fixtures/nano_hotkeys/provision_test.cpp and NanoProvisionFile_test.cpp.
"""
import importlib.util
import json
import os
import re
import unittest

from tests import util

SHADERS = os.path.join(util.ROOT, "mods", "shaders")
HOTKEYS = os.path.join(util.ROOT, "mods", "hotkeys")


def generator():
    spec = importlib.util.spec_from_file_location("gen_shaders", os.path.join(SHADERS, "gen_shaders.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def read(*parts):
    with open(os.path.join(*parts), encoding="utf-8", newline="") as f:
        return f.read()


def rules(name):
    return json.loads(read(HOTKEYS, name)).get("provision", [])


class BorderShader(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.gen = generator()

    def test_the_files_are_the_generators(self):
        for rel, text in self.gen.FILES.items():
            self.assertEqual(read(SHADERS, rel).replace("\r\n", "\n"), text, rel + ": run mods/shaders/gen_shaders.py")
        have = {os.path.relpath(os.path.join(d, f), SHADERS).replace("\\", "/")
                for d, _, files in os.walk(SHADERS) for f in files if "border" in f}
        self.assertEqual(have, set(self.gen.FILES))

    def test_every_format_has_the_encoder_the_reader_is_tested_against(self):
        # The fixture is the encoder as C++ (a reference for the out parameter, no other change).
        fixture = read(util.TESTS, "fixtures", "pixel_grid", "border_encoder.inc").replace("\r\n", "\n")
        encoder = self.gen.ENCODER.replace("out vec4 color", "vec4& color").strip()
        self.assertIn(encoder, fixture)
        for rel, text in self.gen.FILES.items():
            if rel.endswith((".slang", ".glsl", ".fsh")):
                self.assertIn(self.gen.ENCODER.strip(), text, rel)

    def test_the_presets_draw_straight_to_the_screen(self):
        # With a scale of its own the last pass is drawn into an image and copied, and gl_FragCoord is not the
        # window's: no ring where the picture runs past the screen. One pass, linear, black outside.
        for ext in ("slangp", "glslp"):
            preset = read(SHADERS, "thimsy", "thimsy-border." + ext)
            self.assertNotIn("scale", preset)
            for line in ('shaders = "1"', 'shader0 = "shaders/thimsy-border.%s"' % ext[:-1], 'filter_linear0 = "true"',
                         'wrap_mode0 = "clamp_to_border"'):
                self.assertIn(line, preset.splitlines())

    def test_the_rules_name_shaders_the_images_install(self):
        """Every rule that selects the shader waits for a file of mods/shaders that its image installs."""
        folders = {"${sdcard}/GammaShader/thimsy/": "thimsy",
                   "/usr/share/retroarch/shaders/shaders_glsl/thimsy/": "thimsy"}
        android = read(util.ROOT, "mods", "54-shaders.sh")
        for name in ("retroarch.json", "yabasanshiro2.json", "linux/retroarch.json", "linux/yabasanshiro2.json"):
            chosen = [r for r in rules(name) if "border" in r.get("requires", {}).get("file", "")]
            self.assertTrue(chosen, name)
            for r in chosen:
                folder = next(f for f in folders if r["requires"]["file"].startswith(f))
                shader = r["requires"]["file"][len(folder):]
                text = read(SHADERS, folders[folder], shader)
                self.assertIn(r["requires"]["contains"], text, name)
                if not name.startswith("linux/"):
                    self.assertIn(shader, android, name)
            # What is written names the shader too, and nothing still names the one before.
            self.assertRegex(json.dumps([[r.get("values"), r.get("template")] for r in chosen]),
                             r"thimsy-border\.", name)
            self.assertNotIn("sharp-bilinear-simple", read(HOTKEYS, name), name)

    def test_the_shipped_core_presets_keep_their_picture(self):
        # The cropped 4:3 and 8:7 presets are one pass of their own; no ring is put in them or over them.
        presets = os.path.join(util.ROOT, "mods", "retroarch-shaders")
        for name in os.listdir(presets):
            self.assertIsNone(re.search(r"thimsy-border|tb_ring", read(presets, name)), name)


if __name__ == "__main__":
    unittest.main()
