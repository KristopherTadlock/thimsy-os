# SPDX-License-Identifier: MIT
"""The IMG package's pieces agree with each other (docs/linux/DECISIONS.md CU-IMG): AVIF through
libavif and dav1d (configs/fragments/features/img.fragment, thimsy-nano's deps.d/img.mk, Nano's
CMakeLists.txt and the host suite's compat.mk), HEIF through thimsy-ffmpeg (the decoder and demuxer
its recipe enables, the media switch nano_compat links it under), and the shim's own rules: every
format has its switch, decoding stays on the caller's thread, and the host tests are registered.

Nothing here builds anything (OA-36); the C++ is checked by the host suite and the image build.

    py -3.12 -B -I -m unittest discover -s tests -t . -p test_img.py   (from linux/)
"""
from __future__ import annotations

import re
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
REPO = LINUX.parent
NANO = REPO / "nano"
SHIM = NANO / "compat" / "src" / "imagedecoder.cpp"
COMPAT_MK = NANO / "test" / "host" / "compat" / "compat.mk"


def read(p: Path) -> str:
    return p.read_text(encoding="utf-8")


def code_lines(text: str) -> list:
    return [l.strip() for l in text.splitlines() if l.strip() and not l.strip().startswith("#")]


class Image(unittest.TestCase):
    def test_the_fragment_selects_libavif_in_every_tier(self):
        frag = read(LINUX / "configs" / "fragments" / "features" / "img.fragment")
        self.assertEqual(code_lines(frag), ["BR2_PACKAGE_LIBAVIF=y"])
        self.assertNotIn("# tiers:", frag)  # Android decodes AVIF on every device (A78)
        # HEIF needs no package of its own: no libheif or libde265 (OQ-HEIF).
        for name in ("LIBHEIF", "LIBDE265"):
            self.assertNotIn(name, frag)

    def test_deps_d_adds_libavif_only_when_selected(self):
        text = read(LINUX / "package" / "thimsy-nano" / "deps.d" / "img.mk")
        self.assertEqual(code_lines(text), [
            "ifeq ($(BR2_PACKAGE_LIBAVIF),y)",
            "THIMSY_NANO_DEPENDENCIES += libavif",
            "endif",
        ])

    def test_the_recipe_requires_the_image_libraries(self):
        mk = read(LINUX / "package" / "thimsy-nano" / "thimsy-nano.mk")
        self.assertIn("-DNANO_REQUIRE_IMAGE_LIBS=ON", mk)

    def test_thimsy_ffmpeg_has_what_heif_needs(self):
        mk = read(LINUX / "gpl" / "package" / "thimsy-ffmpeg" / "thimsy-ffmpeg.mk").replace("\\\n", " ")

        def words(var: str) -> list:
            m = re.search(r"^%s\s*=(.*)$" % var, mk, re.M)
            self.assertIsNotNone(m, var)
            return m.group(1).split()

        self.assertIn("hevc", words("THIMSY_FFMPEG_DECODERS"))
        self.assertIn("mov", words("THIMSY_FFMPEG_DEMUXERS"))
        self.assertIn("--enable-swscale", mk)
        # The media back end, which nano_compat's HEIF links under, is on in the image.
        media = read(LINUX / "package" / "thimsy-nano" / "deps.d" / "media.mk")
        self.assertIn("-DNANO_WITH_MEDIA=ON", media)


class Nano(unittest.TestCase):
    def test_cmake_probes_avif_and_links_ffmpeg_for_heif(self):
        cm = read(NANO / "CMakeLists.txt")
        self.assertIn("nano_image_format(AVIF avif/avif.h avif)", cm)
        self.assertIn("nano_dep(avif PKG libavif LIBS avif HEADER avif/avif.h)", cm)
        block = cm.split("if(NANO_WITH_MEDIA)\n    nano_dep(avformat", 1)
        self.assertEqual(len(block), 2, "the HEIF block under NANO_WITH_MEDIA")
        body = block[1].split("endif()", 1)[0]
        self.assertIn("target_link_libraries(nano_compat PUBLIC nano::avformat nano::avcodec nano::swscale "
                      "nano::avutil)", body)

    def test_compat_mk_probes_both_and_registers_the_test(self):
        mk = read(COMPAT_MK).replace("\\\n", " ")
        self.assertIn("$(call compat_has_header,avif/avif.h),-lavif", mk)
        self.assertIn("'libavformat >= 61.7.100'", mk)
        self.assertIn("-DNANOCOMPAT_WITH_HEIF_FFMPEG", mk)
        tests = re.search(r"^COMPAT_TESTS\s*:=(.*)$", mk, re.M).group(1).split()
        self.assertIn("imagedecoder_isobmff_test", tests)
        self.assertTrue((COMPAT_MK.parent / "imagedecoder_isobmff_test.cpp").is_file())

    def test_compat_mk_sets_variables_before_simple_ones_use_them(self):
        # A simple (:=) variable expands its references once, where it is set: one set later is
        # empty there (the HEIF flags were, so the HEIF tests compiled out without a word).
        lines = read(COMPAT_MK).replace("\\\n", " ").splitlines()
        defined_at = {}
        for i, line in enumerate(lines):
            m = re.match(r"^([A-Za-z_][A-Za-z0-9_]*)\s*(?::=|\?=|=)", line)
            if m:
                defined_at.setdefault(m.group(1), i)
        for i, line in enumerate(lines):
            m = re.match(r"^([A-Za-z_][A-Za-z0-9_]*)\s*:=(.*)$", line)
            if not m:
                continue
            for ref in re.findall(r"\$\(([A-Za-z_][A-Za-z0-9_]*)[):]", m.group(2)):
                if ref in defined_at:
                    self.assertLess(defined_at[ref], i, "%s uses %s before it is set" % (m.group(1), ref))
        self.assertLess(defined_at["COMPAT_HEIF_CPPFLAGS"], defined_at["COMPAT_SRC_CPPFLAGS"])

    def test_the_shim_has_a_switch_per_format_and_one_thread(self):
        src = read(SHIM)
        for fmt in ("PNG", "JPEG", "WEBP", "GIF", "AVIF", "HEIF"):
            self.assertIn("NANOCOMPAT_NO_%s" % fmt, src)
        # HEIF only where FFmpeg is the build's anyway: the image's media back end or the host tests.
        self.assertIn("defined(NANO_MEDIA_FFMPEG) || defined(NANOCOMPAT_WITH_HEIF_FFMPEG)", src)
        # Decoding runs on the caller's thread (Nano's image loader), never on threads of its own.
        self.assertIn("dec->maxThreads = 1;", src)
        self.assertIn("rgb.maxThreads = 1;", src)
        self.assertIn("mCtx->thread_count = 1;", src)
        self.assertNotIn("std::thread", src)
        # No library is called for a still image's header: createFromBuffer reads the meta box itself
        # (an image sequence opens its decoder there, through openAnimation, as GIF and WebP do).
        create = src.split('extern "C" int AImageDecoder_createFromBuffer', 1)[1].split("\n}\n", 1)[0]
        for call in ("avifDecoder", "avformat_open_input", "decodeHeif", "decodeAvif"):
            self.assertNotIn(call, create)


if __name__ == "__main__":
    unittest.main()
