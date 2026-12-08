# SPDX-License-Identifier: MIT
"""The ARCHIVE package's build pieces agree with each other (docs/linux/DECISIONS.md CU-ARCHIVE):
the two Buildroot packages (thimsy-ziparchive, lzma-sdk), their shared build files, the libbase and
liblog stand-ins, thimsy-nano's deps.d/archive.mk, the features fragment, Nano's
cmake/features.d/archive.cmake and the host suite's nano/test/host/archive/archive.mk.

Nothing here builds anything (OA-36); the C++ is checked by the host suite and the image build.
"""
from __future__ import annotations

import re
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
REPO = LINUX.parent
ZIP = LINUX / "package" / "thimsy-ziparchive"
LZMA = LINUX / "package" / "lzma-sdk"
NANO = REPO / "nano"

# Android's liblzma srcs (AOSP external/lzma/C/Android.bp at android-14.0.0_r1), Windows-only files
# left out.
ANDROID_LZMA_SRCS = [
    "7zAlloc.c", "7zArcIn.c", "7zBuf2.c", "7zBuf.c", "7zCrc.c", "7zCrcOpt.c", "7zDec.c", "7zFile.c",
    "7zStream.c", "Aes.c", "AesOpt.c", "Alloc.c", "Bcj2.c", "Bra86.c", "Bra.c", "BraIA64.c", "CpuArch.c",
    "Delta.c", "LzFind.c", "Lzma2Dec.c", "Lzma2Enc.c", "Lzma86Dec.c", "Lzma86Enc.c", "LzmaDec.c",
    "LzmaEnc.c", "LzmaLib.c", "Ppmd7.c", "Ppmd7Dec.c", "Ppmd7Enc.c", "Sha256.c", "Sort.c", "Xz.c",
    "XzCrc64.c", "XzCrc64Opt.c", "XzDec.c", "XzEnc.c", "XzIn.c",
]
WINDOWS_ONLY = ["Bcj2Enc.c", "DllSecur.c", "LzFindMt.c", "Lzma2DecMt.c", "MtCoder.c", "MtDec.c", "Threads.c"]
# libziparchive's Android.bp: libziparchive_defaults' srcs.
ANDROID_ZIP_SRCS = ["zip_archive.cc", "zip_archive_stream_entry.cc", "zip_cd_entry_map.cc", "zip_error.cpp",
                    "zip_writer.cc"]
# What libziparchive's three public headers include from libbase and GoogleTest.
PUBLIC_SHIMS = ["android-base/macros.h", "android-base/off64_t.h", "gtest/gtest_prod.h"]


def read(p: Path) -> str:
    return p.read_text(encoding="utf-8")


def make_list(text: str, name: str) -> list:
    """The words of a make variable set with := or = (continuation lines joined)."""
    text = text.replace("\\\n", " ")
    m = re.search(r"^%s\s*:?=\s*(.*)$" % re.escape(name), text, re.M)
    if not m:
        raise AssertionError("%s is not set" % name)
    return m.group(1).split()


class BuildFiles(unittest.TestCase):
    def test_lzma_sources_are_androids(self):
        srcs = make_list(read(LZMA / "build" / "Makefile"), "LZMA_SDK_SRCS")
        self.assertEqual(sorted(srcs), sorted(ANDROID_LZMA_SRCS))
        for f in WINDOWS_ONLY:
            self.assertNotIn(f, srcs)
        self.assertIn("-D_7ZIP_ST", read(LZMA / "build" / "Makefile"))

    def test_ziparchive_sources_and_flags_are_androids(self):
        mk = read(ZIP / "build" / "Makefile")
        self.assertEqual(make_list(mk, "ZIP_SRCS"), ANDROID_ZIP_SRCS)
        for flag in ("-DZLIB_CONST", "-D_FILE_OFFSET_BITS=64", "-DINCFS_SUPPORT_DISABLED=1", "-DNDEBUG",
                     "-std=gnu++2a"):
            self.assertIn(flag, mk)

    def test_libraries_and_pkgconfig_names(self):
        # lzma-sdk never takes xz's liblzma name; archive.cmake asks pkg-config for the modules the
        # build files write, and links the libraries they make.
        lz = read(LZMA / "build" / "Makefile")
        self.assertIn("LIB := liblzmasdk", lz)
        self.assertIn("lzma-sdk.pc", lz)
        self.assertIn("-llzmasdk", lz)
        self.assertNotRegex(lz, r"-llzma\b")
        zp = read(ZIP / "build" / "Makefile")
        self.assertIn("LIB := libziparchive", zp)
        self.assertIn("ziparchive.pc", zp)
        self.assertIn("-I$${includedir}/thimsy-ziparchive", zp)
        cm = read(NANO / "cmake" / "features.d" / "archive.cmake")
        self.assertIn("nano_dep(ziparchive REQUIRED PKG ziparchive LIBS ziparchive", cm)
        self.assertIn("nano_dep(lzma_sdk REQUIRED PKG lzma-sdk LIBS lzmasdk HEADER 7z.h PATH_SUFFIXES lzma-sdk)", cm)
        self.assertNotIn("NanoOtaCheck.cpp", cm.split("NANO_FEATURE_FILES_ARCHIVE", 1)[1].splitlines()[0])

    def test_build_files_take_build_dir_not_o(self):
        # Buildroot and the host suite are often run with O= on the command line, which a sub-make
        # inherits through MAKEFLAGS: the build files' output folder has a name of its own.
        for mk in (ZIP / "build" / "Makefile", LZMA / "build" / "Makefile"):
            text = read(mk)
            self.assertIn("BUILD_DIR ?= build", text)
            self.assertNotRegex(text, r"\$\(O\)")
        for recipe in (ZIP / "thimsy-ziparchive.mk", LZMA / "lzma-sdk.mk",
                       NANO / "test" / "host" / "archive" / "archive.mk"):
            self.assertNotRegex(read(recipe), r"\s\bO=\$", recipe.name)

    def test_no_extra_mk_at_the_package_top(self):
        # external.mk includes package/*/*.mk: only the recipe may match.
        for d, recipe in ((ZIP, "thimsy-ziparchive.mk"), (LZMA, "lzma-sdk.mk")):
            self.assertEqual(sorted(p.name for p in d.glob("*.mk")), [recipe])


class Stand_ins(unittest.TestCase):
    def test_public_stand_ins_are_exactly_what_the_headers_include(self):
        public = sorted(str(p.relative_to(ZIP / "shim" / "public")).replace("\\", "/")
                        for p in (ZIP / "shim" / "public").rglob("*.h"))
        self.assertEqual(public, sorted(PUBLIC_SHIMS))
        self.assertEqual(make_list(read(ZIP / "build" / "Makefile"), "PUBLIC_SHIMS"), PUBLIC_SHIMS)

    def test_public_stand_ins_do_not_shadow_nanos_compat(self):
        # On Nano's include path the compat folder comes first; a compat header of the same name
        # would hide the stand-in (and the other way round on the host suite's path).
        for rel in PUBLIC_SHIMS:
            self.assertFalse((NANO / "compat" / "include" / rel).exists(), rel)

    def test_public_stand_ins_only_define_what_is_not_defined(self):
        for rel in PUBLIC_SHIMS:
            text = read(ZIP / "shim" / "public" / rel)
            defines = re.findall(r"^#define\s+(\w+)", text, re.M)
            for name in defines:
                if name.startswith("THIMSY_"):
                    continue
                self.assertRegex(text, r"#ifndef\s+%s\b" % name, "%s: %s" % (rel, name))

    def test_private_definitions_live_in_thimsys_namespaces(self):
        # Nano's compat layer defines android::base functions too; the stand-ins' names carry an
        # inline namespace of their own, so one program can link both.
        for p in sorted((ZIP / "shim" / "private" / "android-base").glob("*.h")):
            text = read(p)
            if "namespace android" in text:
                self.assertIn("inline namespace thimsy_zipshim_v1", text, p.name)
        cpp = read(ZIP / "shim" / "zipshim.cpp")
        self.assertIn("inline namespace thimsy_zipshim_v1", cpp)
        self.assertIn("namespace thimsy_zipshim {", cpp)
        # Names outside those namespaces carry a prefix of their own: the extern "C" log functions
        # and arraysize's helper.
        for p in sorted((ZIP / "shim").rglob("*")):
            if not (p.is_file() and p.suffix in (".h", ".cpp")):
                continue
            text = read(p)
            for m in re.finditer(r'extern "C"\s+(?!\{)[\w\s*]*?\b(\w+)\s*\(', text):
                self.assertTrue(m.group(1).startswith("thimsy_zipshim_"), (p.name, m.group(1)))
            for block in re.findall(r'extern "C" \{(.*?)\n\}', text, re.S):
                for line in block.splitlines():
                    m = re.match(r'[\w\s*]*?\b(\w+)\s*\(', line)
                    if m and not line.lstrip().startswith(("//", "#")):
                        self.assertTrue(m.group(1).startswith("thimsy_zipshim_"), (p.name, m.group(1)))
        self.assertIn("ThimsyZipshimArraySizeHelper(", read(ZIP / "shim" / "public" / "android-base" / "macros.h"))

    def test_every_stand_in_is_mit(self):
        for p in sorted((ZIP / "shim").rglob("*")) + [ZIP / "build" / "Makefile", LZMA / "build" / "Makefile"]:
            if p.is_file():
                self.assertIn("SPDX-License-Identifier: MIT", read(p).splitlines()[0], p.name)

    def test_logging_keeps_errno(self):
        # NanoArchive reads errno after a ZipWriter failure; a log line in between must not change it.
        cpp = read(ZIP / "shim" / "zipshim.cpp")
        for fn in ("thimsy_zipshim_log", "LogMessage::~LogMessage", "MappedFile::~MappedFile"):
            body = cpp.split(fn, 1)[1].split("\n}\n", 1)[0]
            self.assertIn("savedErrno = errno", body, fn)
            self.assertIn("errno = savedErrno", body, fn)


class Image(unittest.TestCase):
    def test_the_fragment_selects_both_packages(self):
        frag = read(LINUX / "configs" / "fragments" / "features" / "archive.fragment")
        self.assertIn("BR2_PACKAGE_THIMSY_ZIPARCHIVE=y", frag)
        self.assertIn("BR2_PACKAGE_LZMA_SDK=y", frag)
        self.assertNotIn("# tiers:", frag)   # every tier (OA-16)
        self.assertIn("config BR2_PACKAGE_THIMSY_ZIPARCHIVE", read(ZIP / "Config.in"))
        self.assertIn("config BR2_PACKAGE_LZMA_SDK", read(LZMA / "Config.in"))

    def test_deps_d_turns_the_switch_on_only_with_both(self):
        text = read(LINUX / "package" / "thimsy-nano" / "deps.d" / "archive.mk")
        lines = [l.strip() for l in text.splitlines() if l.strip() and not l.strip().startswith("#")]
        self.assertEqual(lines, [
            "ifeq ($(BR2_PACKAGE_THIMSY_ZIPARCHIVE)$(BR2_PACKAGE_LZMA_SDK),yy)",
            "THIMSY_NANO_DEPENDENCIES += thimsy-ziparchive lzma-sdk",
            "THIMSY_NANO_CONF_OPTS += -DNANO_WITH_ARCHIVE=ON",
            "endif",
        ])

    def test_the_package_menu_sources_both(self):
        menu = read(LINUX / "package" / "Config.in")
        self.assertIn('source "$BR2_EXTERNAL_THIMSY_PATH/package/thimsy-ziparchive/Config.in"', menu)
        self.assertIn('source "$BR2_EXTERNAL_THIMSY_PATH/package/lzma-sdk/Config.in"', menu)


class HostSuite(unittest.TestCase):
    def test_the_host_makefile_includes_archive_mk(self):
        mk = read(NANO / "test" / "host" / "Makefile")
        self.assertIn("include $(HOST_DIR)/archive/archive.mk", mk)
        # After the flags and helpers it uses.
        self.assertLess(mk.index("HL_DRM_UAPI ?="), mk.index("include $(HOST_DIR)/archive/archive.mk"))
        self.assertLess(mk.index("UNIT_CPPFLAGS :="), mk.index("include $(HOST_DIR)/archive/archive.mk"))

    def test_archive_mk_builds_androids_test_and_fuzzer_sources(self):
        mk = read(NANO / "test" / "host" / "archive" / "archive.mk")
        for f in ("test/archive/NanoArchive_test.cpp", "NanoArchive.cpp", "NanoManual.cpp",
                  "test/fuzz/archive_fuzzer.cpp", "test/host/archive/fuzz_replay.cpp",
                  "test/host/archive/archive_caps_test.cpp", "-DNANO_FEATURE_ARCHIVE"):
            self.assertIn(f, mk)
            if f.endswith(".cpp"):
                self.assertTrue((NANO / f).is_file(), f)
        # Android's test program lists the same production files.
        bp = read(NANO / "Android.bp")
        block = bp.split('name: "gammaos_nano_archive_tests"', 1)[1].split("}", 1)[0]
        for f in ("test/archive/NanoArchive_test.cpp", "NanoArchive.cpp", "NanoManual.cpp"):
            self.assertIn('"%s"' % f, block)
        # It runs the same build files as the image.
        self.assertIn("$(ARC_ZIP_PKG)/build/Makefile", mk)
        self.assertIn("$(ARC_LZMA_PKG)/build/Makefile", mk)
        self.assertIn("--target check-unit", mk)


if __name__ == "__main__":
    unittest.main()
