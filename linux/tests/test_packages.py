"""Tests of the package recipes, linux/tools/lint_packages.py, linux/tools/assets_allowlist.py,
thimsy-gpu-pack's gpu_pack.py and linux/tools/bt_pack.py with post-build.d/40-bt-pack.sh
(IMPLEMENTATION.md D.4, test_packages; step G2d; decision OA-15).

Nothing here runs Buildroot. THIMSY_BUILDROOT=<a Buildroot tree at the pinned version>
adds Buildroot's own utils/check-package over every recipe.
"""
from __future__ import annotations

import contextlib
import hashlib
import importlib.util
import io
import json
import os
import re
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import textwrap
import unittest
import unittest.mock
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
REPO = LINUX.parent
sys.path.insert(0, str(LINUX / "tools"))

import assets_allowlist as aa  # noqa: E402
import bt_pack  # noqa: E402
import check_rcs  # noqa: E402
import lint_packages as lp  # noqa: E402
import pin_hashes  # noqa: E402

E3_PACKAGES = ["libthimsy", "thimsy-nano", "thimsy-data", "thimsy-session", "thimsy-padd",
               "thimsy-fonts", "thimsy-gpu-pack", "retroarch", "ppsspp", "scummvm"]


def load(path: Path, name: str):
    spec = importlib.util.spec_from_file_location(name, str(path))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def quiet(fn, *args, **kw):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = fn(*args, **kw)
    return code, out.getvalue(), err.getvalue()


def hard_coded_build_dir(mk: Path) -> list:
    """The lines of recipe MK that name Buildroot's out-of-source build folder
    (buildroot-build) outside a comment, unless the recipe asks for that folder with
    <PKG>_SUPPORTS_IN_SOURCE_BUILD = NO. Each as "<package>/<file>:<line>: <text>"."""
    lines = mk.read_text(encoding="utf-8").splitlines()
    if any(re.match(r"^[A-Z0-9_]+_SUPPORTS_IN_SOURCE_BUILD\s*:?=\s*NO\s*$", line) for line in lines):
        return []
    return ["%s/%s:%d: %s" % (mk.parent.name, mk.name, n, line.strip())
            for n, line in enumerate(lines, 1)
            if "buildroot-build" in line.split("#", 1)[0]]


# The packages that still wait for a hash or a commit. Take a name out when it is pinned; a new
# package comes with its hashes.
PENDING = {"libretro-" + core for core in """
    a5200 bluemsx bsnes doublecherrygb fake08 fbneo fceumm flycast gearcoleco genesis-plus-gx gpsp
    mame2003-plus mamearcade mednafen-lynx mednafen-ngp mednafen-pce-fast mednafen-psx-hw
    mednafen-saturn mednafen-vb mednafen-wswan melondsds mesen mgba mupen64plus-next opera
    pcsx-rearmed picodrive prosystem sameboy snes9x stella swanstation yabasanshiro""".split()} | set("""
    flycast glslang lzma-sdk mupen64plus ppsspp retroarch retroarch-assets
    retroarch-joypad-autoconfig scummvm spirv-cross syncthing thimsy-ffmpeg thimsy-fonts
    thimsy-gptokeyb thimsy-gptokeyb2 thimsy-portmaster thimsy-sdl2-image thimsy-sdl2-mixer
    thimsy-sdl2-ttf thimsy-ziparchive""".split())


class CommittedRecipes(unittest.TestCase):
    """The real tree."""

    @classmethod
    def setUpClass(cls):
        cls.report = lp.lint(LINUX, REPO)

    def test_lint_has_no_errors(self):
        self.assertEqual(self.report.errors, [])

    def test_nothing_new_is_pending(self):
        self.assertEqual({p.split(":")[0] for p in self.report.pending} - PENDING, set())

    def test_every_package_has_a_recipe(self):
        dirs = [d.name for d in lp.package_dirs(LINUX)]
        for name in E3_PACKAGES:
            self.assertIn(name, dirs)
        for d in lp.package_dirs(LINUX):
            self.assertTrue((d / (d.name + ".mk")).is_file(), d.name)
        self.assertEqual(len([d for d in dirs if d.startswith("libretro-")]), 33)

    def test_the_source_lock_is_read(self):
        # Without it every core would only be pending (ScratchLint has that case).
        self.assertGreater(len(lp.read_src_lock(REPO / "mods" / "retroarch-cores.src.lock")), 25)
        self.assertNotIn("does not exist yet", "\n".join(self.report.pending))

    def test_strict_fails_on_pending(self):
        report = lp.Report()
        report.wait("x")
        with unittest.mock.patch.object(lp, "lint", return_value=report):
            self.assertEqual(quiet(lp.main, ["-q"])[0], 0)
            self.assertEqual(quiet(lp.main, ["-q", "--strict"])[0], 1)

    def test_core_versions_are_todo_or_full_commits(self):
        for d in lp.package_dirs(LINUX):
            if d.name.startswith("libretro-"):
                v = lp.Recipe(d / (d.name + ".mk")).vars[lp.prefix_of(d.name) + "_VERSION"]
                self.assertTrue(v == "TODO" or re.match(r"^[0-9a-f]{40}$", v), (d.name, v))

    def test_versions_follow_the_android_build(self):
        # RetroArch and PPSSPP from mods/10-update-emulators.sh, ScummVM from mods/added-apps.txt.
        upd = REPO / "mods" / "10-update-emulators.sh"
        apps = REPO / "mods" / "added-apps.txt"
        text = upd.read_text(encoding="utf-8")
        ra = re.search(r'"RetroArch ([0-9.]+)\|', text).group(1)
        pp = re.search(r'"PPSSPP ([0-9.]+)\|', text).group(1)
        sv = re.search(r"scummvm-([0-9.]+)\.apk", apps.read_text(encoding="utf-8")).group(1)

        def version(pkg):
            return lp.Recipe(LINUX / "package" / pkg / (pkg + ".mk")).vars[lp.prefix_of(pkg) + "_VERSION"]
        self.assertEqual(version("retroarch"), ra)
        # PPSSPP is pinned to the peeled commit of the Android version's
        # tag (a movable tag would build whatever it later points at):
        # the exact commit `git ls-remote` recorded for v2.0^{} (read
        # 2026-12-20), so a wrong 40-hex pin fails; the recipe names the
        # tag it came from. Re-record both when the Android version moves.
        self.assertEqual(pp, "2.0")
        self.assertEqual(version("ppsspp"), "30ac244e064748164c2ea4a135a597761aa1ab63")
        mk = (LINUX / "package/ppsspp/ppsspp.mk").read_text(encoding="utf-8")
        self.assertIn("v" + pp + " tag's peeled commit", mk)
        self.assertEqual(version("scummvm"), sv)

    def test_recipes_that_copy_a_build_directory_leave_its_bookkeeping_out(self):
        """The first image had Buildroot's .stamp_* and .files-list* in /usr/lib/joey64, and the
        PPSSPP debugger's .git and source maps: each goes after the copy that brings it."""
        for pkg, copy, drops in (
                ("joey64", "cp -a $(@D)/. $(TARGET_DIR)/usr/lib/joey64/",
                 ("rm -rf $(addprefix $(TARGET_DIR)/usr/lib/joey64/,"
                  ".stamp_* .files-list* .applied_patches_list thimsy-seed)",)),
                ("ppsspp", "cp -R $(PPSSPP_BUILDDIR)/assets/. $(TARGET_DIR)/usr/share/ppsspp/assets/",
                 ("rm -rf $(TARGET_DIR)/usr/share/ppsspp/assets/debugger/.git",
                  "find $(TARGET_DIR)/usr/share/ppsspp/assets/ -name '*.map' -type f -delete"))):
            mk = (LINUX / "package" / pkg / (pkg + ".mk")).read_text(encoding="utf-8")
            for drop in drops:
                self.assertIn("\t" + drop + "\n", mk)
                self.assertLess(mk.index(copy), mk.index(drop))

    def test_ppsspp_holds_the_sharp_bilinear_upscaler(self):
        # SYNC56 (owner54-6, CU-SYNC56-7): PPSSPP's UpscaleSharpBilinear was the default the Linux hotkey
        # rule set, and stays the way back; the recipe fails the build when the installed assets lose
        # that shader, rather than leave a setting naming one PPSSPP does not have.
        mk = (LINUX / "package/ppsspp/ppsspp.mk").read_text(encoding="utf-8")
        hook = re.search(r"(?ms)^define PPSSPP_CHECK_SHARP_BILINEAR\n(.*?)^endef", mk)
        self.assertIsNotNone(hook)
        self.assertIn("grep -q '^\\[UpscaleSharpBilinear\\]' "
                      "$(TARGET_DIR)/usr/share/ppsspp/assets/shaders/defaultshaders.ini", hook.group(1))
        self.assertIn("exit 1", hook.group(1))
        self.assertRegex(mk, r"(?m)^PPSSPP_POST_INSTALL_TARGET_HOOKS \+= PPSSPP_CHECK_SHARP_BILINEAR$")

    def test_ppsspp_ships_the_border_shader_its_rule_selects(self):
        # CU-BORDER-DEFAULT: the three files, from the repository's tarball, into the folder PPSSPP lists;
        # the .ini's section is the name the rule sets.
        mk = (LINUX / "package/ppsspp/ppsspp.mk").read_text(encoding="utf-8")
        self.assertIn("/ppsspp-shaders-$(THIMSY_GIT_SHA).tar.gz\n", mk)
        hook = re.search(r"(?ms)^define PPSSPP_INSTALL_BORDER_SHADER\n(.*?)^endef", mk).group(1)
        files = re.search(r"for f in ([^;]+);", hook).group(1).split()
        self.assertEqual(sorted(files), sorted(f.name for f in (REPO / "mods/shaders/ppsspp").iterdir()))
        self.assertIn("$(TARGET_DIR)/usr/share/ppsspp/assets/shaders/$$f", hook)
        self.assertRegex(mk, r"(?m)^PPSSPP_POST_INSTALL_TARGET_HOOKS \+= PPSSPP_INSTALL_BORDER_SHADER$")
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        self.assertRegex(build, r"(?m)^archive - ppsspp-shaders mods/shaders/ppsspp$")
        rule = json.loads((REPO / "mods/hotkeys/linux/ppsspp.json").read_text(encoding="utf-8"))["provision"]
        self.assertIn({"PostShader1": "ThimsyBorder"}, [r.get("values") for r in rule])
        ini = (REPO / "mods/shaders/ppsspp/thimsy_border.ini").read_text(encoding="utf-8")
        self.assertIn("[ThimsyBorder]", ini.splitlines())

    def test_core_repositories_match_core_sources(self):
        cs = load(REPO / "scripts" / "core_sources.py", "core_sources_for_test")
        recipes = {}
        for d in lp.package_dirs(LINUX):
            if d.name.startswith("libretro-"):
                r = lp.Recipe(d / (d.name + ".mk"))
                recipes[lp.core_name(d.name, r)] = lp.site_repository(r.vars[lp.prefix_of(d.name) + "_SITE"])
        self.assertEqual(recipes, {k: v[0] for k, v in cs.LINUX_CORES.items()})
        # The cores pinned outside the source lock are the same in both tools (CU-PARITY03-4).
        self.assertEqual(set(cs.LINUX_PINNED), lp.LINUX_PINNED_CORES)

    def test_every_core_a_target_selects_is_pinned(self):
        # BUILD-2: a core a target builds needs a real commit (TODO stops the download) and a
        # hash file with a line for that commit's tarball. Since parity-03 every tier builds the
        # light set (features/emulators-light.fragment): 29 cores. A Linux-pinned core
        # (LINUX_PINNED_CORES, CU-PARITY03-4) has no lock line; its commit is checked alone.
        sys.path.insert(0, str(LINUX / "tools"))
        try:
            import defconfig
        finally:
            sys.path.pop(0)
        tree = defconfig.Tree(LINUX)
        selected = set()
        for name in tree.targets:
            m = tree.build_merge(name)
            selected |= {s[len("BR2_PACKAGE_"):] for s in m.settings
                         if s.startswith("BR2_PACKAGE_LIBRETRO_") and m.is_y(s)}
        self.assertEqual(len(selected), 29, sorted(selected))
        lock = lp.read_src_lock(REPO / "mods" / "retroarch-cores.src.lock")
        for d in lp.package_dirs(LINUX):
            if not d.name.startswith("libretro-") or lp.prefix_of(d.name) not in selected:
                continue
            with self.subTest(core=d.name):
                r = lp.Recipe(d / (d.name + ".mk"))
                v = r.vars[lp.prefix_of(d.name) + "_VERSION"]
                self.assertRegex(v, r"^[0-9a-f]{40}$")
                if lp.core_name(d.name, r) not in lp.LINUX_PINNED_CORES:
                    self.assertEqual(lock[lp.core_name(d.name, r)][1], v)
                git = r.vars.get(lp.prefix_of(d.name) + "_SITE_METHOD") == "git"
                want = "%s-%s%s.tar.gz" % (d.name, v, "-git4" if git else "")
                self.assertIn(want, (d / (d.name + ".hash")).read_text(encoding="utf-8"))
        # GLideN64, Mupen64Plus' video plugin, is pinned the same way, and its file is in the
        # hash file; the ui-console's licence is LICENSES (it has no COPYING at 2.6.0).
        m = lp.Recipe(LINUX / "package/mupen64plus/mupen64plus.mk").vars
        g = m["MUPEN64PLUS_GLIDEN64_VERSION"]
        self.assertRegex(g, r"^[0-9a-f]{40}$")
        h = (LINUX / "package/mupen64plus/mupen64plus.hash").read_text(encoding="utf-8")
        self.assertIn("GLideN64-%s.tar.gz" % g, h)
        self.assertNotIn("<commit>", h)
        self.assertIn("ui-console/LICENSES", m["MUPEN64PLUS_LICENSE_FILES"].split())
        self.assertIn("ui-console/LICENSES", h)

    def test_every_pinned_core_has_its_build_files_recorded(self):
        # lint_packages.py holds each recipe to package/libretro/build-files.tsv; this keeps the file
        # itself whole: one line per pinned core, at the recipe's commit.
        known = lp.read_build_files(LINUX / lp.CORE_BUILD_FILES)
        pinned = {}
        for d in lp.package_dirs(LINUX):
            if d.name.startswith("libretro-"):
                r = lp.Recipe(d / (d.name + ".mk"))
                v = r.vars[lp.prefix_of(d.name) + "_VERSION"]
                if v != "TODO":
                    pinned[lp.core_name(d.name, r)] = v
        self.assertEqual({c: k[0] for c, k in known.items()}, pinned)

    def test_mgba_and_bsnes_build_as_libretro_builds_them(self):
        m = lp.Recipe(LINUX / "package/libretro-mgba/libretro-mgba.mk")
        self.assertEqual(m.evals, ["libretro-cmake-core-package"])
        self.assertEqual(m.vars["LIBRETRO_MGBA_CONF_OPTS"], "-DLIBMGBA_ONLY=ON -DBUILD_LIBRETRO=ON")
        b = lp.Recipe(LINUX / "package/libretro-bsnes/libretro-bsnes.mk").vars
        self.assertEqual(b["LIBRETRO_BSNES_MAKEFILE"], "GNUmakefile")
        # nall's compiler is the build machine's g++ unless its own variable names another.
        self.assertIn('compiler="$(TARGET_CXX)"', b["LIBRETRO_BSNES_MAKE_OPTS"])
        # No OpenMP in Buildroot's toolchain (nor in Android's core): off, and off the link line.
        self.assertIn("openmp=false", b["LIBRETRO_BSNES_MAKE_OPTS"])
        patch, = (LINUX / "gpl/patches/libretro-bsnes").glob("*.patch")
        text = patch.read_text(encoding="utf-8")
        self.assertEqual([("-lgomp" in line) for line in re.findall(r"(?m)^[-+]\t.*", text)], [True, False])

    def test_sameboy_gets_its_prebuilt_boot_roms(self):
        """CU-FIRST-IMAGE-9: with BOOTROMS_DIR unset its Makefile looks for /agb_boot.bin and stops."""
        s = lp.Recipe(LINUX / "package/libretro-sameboy/libretro-sameboy.mk").vars
        self.assertIn('BOOTROMS_DIR="$(@D)/BootROMs/prebuilt"', s["LIBRETRO_SAMEBOY_MAKE_OPTS"])
        # The core is linked beside libretro/, not in it.
        self.assertEqual((s["LIBRETRO_SAMEBOY_SUBDIR"], s["LIBRETRO_SAMEBOY_SO"]),
                         ("libretro", "../sameboy_libretro.so"))
        # hexdump, which makes C of them, is in the build container.
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        self.assertRegex(build, r"apt-get -qq install -y[^>]*\bbsdextrautils\b")

    def test_picodrive_opens_mp3_through_the_vfs(self):
        """CU-FIRST-IMAGE-9: Buildroot's large-file flags made dr_mp3 put a FILE in an RFILE."""
        patch, = (LINUX / "gpl/patches/libretro-picodrive").glob("*.patch")
        text = patch.read_text(encoding="utf-8")
        self.assertIn("\n+#if defined(WEBOS) || defined(USE_LIBRETRO_VFS)\n #define fopen64 fopen\n", text)

    def test_bsnes_and_sameboy_come_from_androids_sources(self):
        # BUILD-3: libretro-super's Android recipe builds bsnes from libretro/bsnes-libretro, and
        # the buildbot's SameBoy names a commit of LIJI32/SameBoy's libretro branch.
        b = lp.Recipe(LINUX / "package/libretro-bsnes/libretro-bsnes.mk").vars["LIBRETRO_BSNES_SITE"]
        s = lp.Recipe(LINUX / "package/libretro-sameboy/libretro-sameboy.mk").vars["LIBRETRO_SAMEBOY_SITE"]
        self.assertEqual(lp.site_repository(b), "https://github.com/libretro/bsnes-libretro")
        self.assertEqual(lp.site_repository(s), "https://github.com/LIJI32/SameBoy")

    def test_buildroot_names_the_new_check_found(self):
        # BUILD-10: Buildroot 2026.08.2's package is webp, not libwebp, and it has no 7zip
        # package: PortMaster's 7zzs is p7zip's 7za.
        nano_cfg = (LINUX / "package/thimsy-nano/Config.in").read_text(encoding="utf-8")
        self.assertIn("select BR2_PACKAGE_WEBP ", nano_cfg)
        self.assertIn("select BR2_PACKAGE_WEBP_DEMUX ", nano_cfg)
        self.assertNotIn("LIBWEBP", nano_cfg)
        deps = lp.Recipe(LINUX / "package/thimsy-nano/thimsy-nano.mk").vars["THIMSY_NANO_DEPENDENCIES"].split()
        self.assertIn("webp", deps)
        self.assertNotIn("libwebp", deps)
        pm_cfg = (LINUX / "package/thimsy-portmaster/Config.in").read_text(encoding="utf-8")
        self.assertIn("select BR2_PACKAGE_P7ZIP ", pm_cfg)
        self.assertNotIn("BR2_PACKAGE_7ZIP", pm_cfg)
        frag = (LINUX / "configs/fragments/features/portmaster.fragment").read_text(encoding="utf-8")
        self.assertIn("BR2_PACKAGE_P7ZIP_7ZA=y", frag.splitlines())
        tool = (LINUX / "package/thimsy-portmaster/7zzs").read_text(encoding="utf-8")
        self.assertIn('exec /usr/bin/7za "$@"\n', tool)

    def test_core_recipes_use_the_shared_macro(self):
        for d in lp.package_dirs(LINUX):
            if d.name.startswith("libretro-"):
                r = lp.Recipe(d / (d.name + ".mk"))
                self.assertIn(r.evals[0], ("libretro-core-package", "libretro-cmake-core-package"), d.name)

    def test_yabasanshiro_and_mupen64plus_build_options(self):
        # Plan 6.2: platform=arm64_cortex_a53_gles3 and GLES3=1.
        y = lp.Recipe(LINUX / "package/libretro-yabasanshiro/libretro-yabasanshiro.mk").vars
        self.assertEqual(y["LIBRETRO_YABASANSHIRO_PLATFORM"], "arm64_cortex_a53_gles3")
        m = lp.Recipe(LINUX / "package/libretro-mupen64plus-next/libretro-mupen64plus-next.mk").vars
        self.assertIn("GLES3=1", m["LIBRETRO_MUPEN64PLUS_NEXT_MAKE_OPTS"])

    def test_yabasanshiro2_standalone_recipe(self):
        # CU-YABA2-LINUX-1: the Android fork's version and build, its patch series
        # and Linux frontend from build.sh's archive, libchdr pinned offline.
        d = LINUX / "package/yabasanshiro2"
        v = lp.Recipe(d / "yabasanshiro2.mk").vars
        self.assertEqual(v["YABASANSHIRO2_VERSION"], "1.20.55")
        self.assertEqual(v["YABASANSHIRO2_SOURCE"], "yabasanshiro-src-$(YABASANSHIRO2_VERSION).tar.gz")
        self.assertEqual(v["YABASANSHIRO2_SUBDIR"], "yabause")
        for opt in ("-DYAB_PORTS=thimsy", "-DUSE_EGL=ON", "-DYAB_WANT_DYNAREC_DEVMIYAX=TRUE",
                    "-DSH2_DYNAREC=OFF", "-DYAB_WANT_VULKAN=OFF"):
            self.assertIn(opt, v["YABASANSHIRO2_CONF_OPTS"])
        # The patch scripts run python3; libchdr (and its vendored deps) is
        # linked, so its licence is named with its texts.
        self.assertIn("host-python3", v["YABASANSHIRO2_DEPENDENCIES"].split())
        self.assertIn("BSD-3-Clause (libchdr)", v["YABASANSHIRO2_LICENSE"])
        for f in ("libchdr-src/LICENSE.txt", "libchdr-src/deps/lzma-24.05/LICENSE",
                  "libchdr-src/deps/zlib-1.3.1/LICENSE",
                  "libchdr-src/deps/zstd-1.5.6/LICENSE"):
            self.assertIn(f, v["YABASANSHIRO2_LICENSE_FILES"].split())
        # The third-party code in yabause/src that the build compiles in is named too, with the
        # source that carries each notice (CU-YABA8-LINUX-4).
        for name, f in (("MIT (Musashi)", "yabause/src/musashi/readme.txt"),
                        ("Zlib (NanoVG, fontstash)", "yabause/src/nanovg/nanovg.h"),
                        ("Zlib (NanoVG, fontstash)", "yabause/src/nanovg/fontstash.h"),
                        ("public domain (stb_image, stb_truetype, in NanoVG)", "yabause/src/nanovg/stb_image.h"),
                        ("public domain (stb_image, stb_truetype, in NanoVG)", "yabause/src/nanovg/stb_truetype.h"),
                        ("Apache-2.0 (Roboto fonts)", "thimsy-tools/linux/Roboto-LICENSE.txt"),
                        ("MIT or public domain (JsonCpp)", "yabause/src/json/json-forwards.h"),
                        ("Zlib (base64.h)", "yabause/src/base64.h"),
                        ("public domain or MIT-0 (dr_flac, in libchdr)", "libchdr-src/include/dr_libs/dr_flac.h"),
                        ("MIT (crt-hyllian, NewPixie shaders)", "yabause/src/crt/README.md"),
                        ("BSD-3-Clause (FXAA shader)", "yabause/src/shaders/FXAA_DefaultES.h"),
                        ("(profile.c)", "yabause/src/profile.h")):
            self.assertIn(name, v["YABASANSHIRO2_LICENSE"])
            self.assertIn(f, v["YABASANSHIRO2_LICENSE_FILES"].split())
        roboto = (REPO / "tools/yabasanshiro2/linux/Roboto-LICENSE.txt").read_bytes().replace(b"\r\n", b"\n")
        self.assertIn("%s  thimsy-tools/linux/Roboto-LICENSE.txt\n" % hashlib.sha256(roboto).hexdigest(),
                      (d / "extra-downloads.hash").read_text(encoding="utf-8"))
        mk = (d / "yabasanshiro2.mk").read_text(encoding="utf-8")
        self.assertIn("patches/series", mk)
        # Series entries are run, so the hook validates each name the
        # way tools/yabasanshiro2/build.sh does: NNNN-slug.sh in the
        # patches folder, a regular file, never a path out of it.
        self.assertIn("[0-9][0-9][0-9][0-9]-[a-z0-9]*.sh", mk)
        self.assertIn("*[!a-z0-9_-]*", mk)
        self.assertIn("yabasanshiro2-$(THIMSY_GIT_SHA).tar.gz", v["YABASANSHIRO2_EXTRA_DOWNLOADS"])
        # The fork tarball is an extra download, so legal-info saves it as
        # corresponding source; build.sh writes the hash file, so the pinned
        # lines live in extra-downloads.hash and there is no .hash here.
        # "file+": dl-wrapper gives an extra download with no method to wget,
        # which has no file:// (the first Buildroot build stopped there).
        self.assertIn("file+file://", v["YABASANSHIRO2_EXTRA_DOWNLOADS"])
        self.assertFalse((d / "yabasanshiro2.hash").exists())
        hashes = (d / "extra-downloads.hash").read_text(encoding="utf-8")
        self.assertIn("94915a227d9f770b1a3bd1cf3dc739df1e28a7f19343c796b2726f4a3ae4523f", hashes)
        for f in v["YABASANSHIRO2_LICENSE_FILES"].split():
            self.assertIn("  " + f + "\n", hashes)
        # Offline: libchdr redirected to the pinned archive, the
        # unconditional external_zlib kept out of `all` (it would
        # git-clone), and a guard if libpng/curl ever join this build.
        # The TRUE is load-bearing: a bare EXCLUDE_FROM_ALL in
        # ExternalProject_Add takes the next token as its value and
        # is false, so both the sed and its guard must name it.
        self.assertIn("EXCLUDE_FROM_ALL TRUE|", mk)
        self.assertIn("grep -Eq 'EXCLUDE_FROM_ALL[[:space:]]+TRUE'", mk)
        self.assertIn("external_(libpng|curl)", mk)
        # What GCC 14, glibc and an image without desktop OpenGL need, and
        # libchdr built for the target (CU-YABA8-LINUX-2). Each source edit
        # has a guard, so a version bump cannot lose it silently.
        for opt in ("-DBUILD_SHARED_LIBS=OFF", "$(TARGET_CFLAGS) -D_XOPEN_SOURCE=700",
                    "-Wno-error=incompatible-pointer-types", "$(TARGET_CXXFLAGS) -fno-strict-aliasing"):
            self.assertIn(opt, mk)
        for guard in ("defined(ANDROID) || defined(ARCH_IS_LINUX)", "sa.sa_handler = dummy_sighandler;",
                      "if (OPENGL_FOUND OR USE_EGL)", "ARGS -DCMAKE_TOOLCHAIN_FILE="):
            self.assertRegex(mk, "@grep -q '[^']*" + re.escape(guard))
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        self.assertIn("archive yabasanshiro2 yabasanshiro2 tools/yabasanshiro2", build)
        frag = (LINUX / "configs/fragments/features/yabasanshiro2.fragment").read_text(encoding="utf-8")
        self.assertIn("BR2_PACKAGE_YABASANSHIRO2=y", frag)

    def test_mupen64plus_ships_thimsy_autocfg_ahead_of_upstream(self):
        # CU-PARITY-11 Part D: the install step prepends the Thimsy Gamepad section to
        # upstream's InputAutoCfg.ini in /usr/share/mupen64plus, not a separate file.
        mk = (LINUX / "package/mupen64plus/mupen64plus.mk").read_text(encoding="utf-8")
        ini = LINUX / "package/mupen64plus/InputAutoCfg-thimsy.ini"
        self.assertIn("[Thimsy Gamepad]\n[Thimsy Player]\n", ini.read_text(encoding="utf-8"))   # players 1, and 2 to 4
        self.assertIn("$(MUPEN64PLUS_PKGDIR)/InputAutoCfg-thimsy.ini", mk)
        self.assertIn("$(TARGET_DIR)/usr/share/mupen64plus/InputAutoCfg.ini", mk)
        cat = mk.index("InputAutoCfg-thimsy.ini")
        self.assertLess(cat, mk.index("InputAutoCfg.ini.thimsy"))

    def test_cores_extra_build_options(self):
        # CU-CORES: gpSP's arm64 dynarec, Beetle PSX HW's name and GLES renderer without Vulkan,
        # DoubleCherryGB's library name with the buildbot's capitals, bsnes' nall platform.
        g = lp.Recipe(LINUX / "package/libretro-gpsp/libretro-gpsp.mk").vars
        self.assertEqual(g["LIBRETRO_GPSP_PLATFORM"], "arm64")
        p = lp.Recipe(LINUX / "package/libretro-mednafen-psx-hw/libretro-mednafen-psx-hw.mk").vars
        for opt in ("HAVE_HW=1", "HAVE_VULKAN=0", "GLES3=1"):
            self.assertIn(opt, p["LIBRETRO_MEDNAFEN_PSX_HW_MAKE_OPTS"])
        d = LINUX / "package/libretro-doublecherrygb/libretro-doublecherrygb.mk"
        self.assertEqual(lp.core_name("libretro-doublecherrygb", lp.Recipe(d)), "DoubleCherryGB")
        b = lp.Recipe(LINUX / "package/libretro-bsnes/libretro-bsnes.mk").vars
        self.assertEqual(b["LIBRETRO_BSNES_PLATFORM"], "linux")
        self.assertIn("target=libretro", b["LIBRETRO_BSNES_MAKE_OPTS"])

    def test_repository_tarball_packages(self):
        # E.1 and I41: libthimsy, Nano and the assets come from build.sh's tarballs with a
        # file site, so legal-info saves them; their hashes come from build.sh.
        for pkg, src in (("libthimsy", "libthimsy"), ("thimsy-nano", "nano"), ("thimsy-data", "nano-assets")):
            v = lp.Recipe(LINUX / "package" / pkg / (pkg + ".mk")).vars
            p = lp.prefix_of(pkg)
            self.assertEqual(v[p + "_SITE_METHOD"], "file")
            self.assertEqual(v[p + "_VERSION"], "$(THIMSY_GIT_SHA)")
            self.assertEqual(v[p + "_SOURCE"], "%s-$(%s_VERSION).tar.gz" % (src, p))
            self.assertFalse((LINUX / "package" / pkg / (pkg + ".hash")).exists())
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        for pkg in ("libthimsy", "thimsy-nano", "thimsy-data"):
            self.assertIn(pkg, build)

    def test_nano_licence_names_the_kanji_table(self):
        v = lp.Recipe(LINUX / "package/thimsy-nano/thimsy-nano.mk").vars
        self.assertIn("GPL-2.0+ (NanoOskKanji.h", v["THIMSY_NANO_LICENSE"])
        self.assertIn("NanoOskKanji.h", v["THIMSY_NANO_LICENSE_FILES"].split())

    def test_nano_license_and_notice(self):
        """I41: nano/LICENSE (Apache-2.0) and nano/NOTICE exist, are listed, are fork-only (the
        Android patch does not carry them) and are no longer reported as pending (gfix)."""
        v = lp.Recipe(LINUX / "package/thimsy-nano/thimsy-nano.mk").vars
        files = v["THIMSY_NANO_LICENSE_FILES"].split()
        for f in ("LICENSE", "NOTICE"):
            self.assertIn(f, files)
            self.assertTrue((REPO / "nano" / f).is_file(), f)
        self.assertIn("Apache License", (REPO / "nano/LICENSE").read_text(encoding="utf-8")[:200])
        notice = (REPO / "nano/NOTICE").read_text(encoding="utf-8")
        for part in ("NanoOskKanji.h", "liba52/", "NanoAc3", "nanosvg/"):
            self.assertIn(part, notice)
        upstream = json.loads((REPO / "tools/nano-tree/upstream.json").read_text(encoding="utf-8"))
        self.assertIn("LICENSE", upstream["fork_only"])
        self.assertIn("NOTICE", upstream["fork_only"])
        self.assertFalse([w for w in self.report.pending if "NOTICE" in w or "nano/LICENSE" in w])

    def test_padd_licence_covers_the_nano_headers(self):
        """thimsy-padd compiles Nano's shared rule headers (OA-73), so its licence names
        Apache-2.0 and legal-info saves nano/LICENSE, unpacked with the headers."""
        mk = LINUX / "package/thimsy-padd/thimsy-padd.mk"
        v = lp.Recipe(mk).vars
        self.assertIn("MIT", v["THIMSY_PADD_LICENSE"])
        self.assertIn("Apache-2.0", v["THIMSY_PADD_LICENSE"])
        self.assertEqual(v["THIMSY_PADD_LICENSE_FILES"].split(), ["LICENSE", "nano-shared/LICENSE"])
        self.assertTrue((LINUX / "src/thimsy-padd/LICENSE").is_file())
        text = mk.read_text(encoding="utf-8")
        self.assertIn("$(THIMSY_PADD_NANO_HEADERS) LICENSE)", text)
        for h in v["THIMSY_PADD_NANO_HEADERS"].split():
            self.assertTrue((REPO / "nano" / h).is_file(), h)

    def test_start_system_takes_nanos_files_from_the_tarball(self):
        """thimsy-start is compiled with Nano's boot screen code. build.sh mounts a copy of linux/ alone in the
        container, so the files come from the nano tarball, with all of Nano's headers they include."""
        mk = LINUX / "package/thimsy-update/thimsy-update.mk"
        v = lp.Recipe(mk).vars
        self.assertIn("Apache-2.0", v["THIMSY_UPDATE_LICENSE"])
        self.assertEqual(v["THIMSY_UPDATE_LICENSE_FILES"].split(), ["LICENSE", "nano-shared/LICENSE"])
        self.assertIn("-DTHIMSY_NANO_SOURCE_DIR=$(@D)/nano-shared", v["THIMSY_UPDATE_CONF_OPTS"])
        self.assertIn("$(THIMSY_UPDATE_NANO_FILES) LICENSE)", mk.read_text(encoding="utf-8"))
        files = v["THIMSY_UPDATE_NANO_FILES"].split()
        cmake = (LINUX / "src/thimsy-update/CMakeLists.txt").read_text(encoding="utf-8")
        for f in re.findall(r"\$\{THIMSY_NANO_SOURCE_DIR\}/([\w/]+\.cpp)", cmake):
            self.assertIn(f, files)
        sources = [REPO / "nano" / f for f in files] + [LINUX / "src/thimsy-update/src/start_main.cpp"]
        for src in sources:
            for inc in re.findall(r'(?m)^#include "([^"]+)"', src.read_text(encoding="utf-8")):
                if (src.parent / inc).is_file() and src.name == "start_main.cpp":
                    continue   # thimsy-update's own
                for root in ("", "platform/linux/"):   # CMakeLists.txt's include folders
                    if (REPO / "nano" / (root + inc)).is_file():
                        self.assertIn(root + inc, files, src.name)

    def test_no_recipe_leaves_the_external_tree(self):
        """In the container the external tree is /thimsy, with nothing of the repository beside it."""
        found = [p.relative_to(LINUX).as_posix() for g in ("package/*/*.mk", "gpl/package/*/*.mk", "external.mk")
                 for p in LINUX.glob(g) if "$(BR2_EXTERNAL_THIMSY_PATH)/.." in p.read_text(encoding="utf-8")]
        self.assertEqual(found, [])

    def test_padd_gets_androids_players_table(self):
        """How many players each emulator gets is one file for both builds (OA-85): build.sh packs mods/gammapad
        and the recipe installs its players.txt with Linux's own rows after it, where padd reads it."""
        mk = (LINUX / "package/thimsy-padd/thimsy-padd.mk").read_text(encoding="utf-8")
        self.assertIn("gammapad-$(THIMSY_GIT_SHA).tar.gz", mk)
        self.assertIn("players-linux.txt", mk)
        self.assertIn("$(TARGET_DIR)/usr/share/thimsy/padd/players.txt", mk)
        self.assertIn("THIMSY_PADD_POST_INSTALL_TARGET_HOOKS += THIMSY_PADD_INSTALL_PLAYERS", mk)
        self.assertRegex((LINUX / "build.sh").read_text(encoding="utf-8"), r"(?m)^archive - gammapad mods/gammapad$")
        header = (REPO / "libthimsy/include/thimsy/padd_protocol.h").read_text(encoding="utf-8")
        self.assertIn('kPlayersFile = "/usr/share/thimsy/padd/players.txt"', header)
        android, linux = self.player_rows()
        for rows in (android, linux):
            self.assertEqual(len({r[0] for r in rows}), len(rows))
            self.assertTrue(all(1 <= int(r[1]) <= 16 for r in rows))
        # Linux's rows replace Android's in padd, but Nano's playersRowIsMenu stops at the first row of a name:
        # an app is in the menu context on both builds or on neither.
        menu = {r[0]: "menu" in r[2:] for r in android}
        for r in linux:
            self.assertEqual("menu" in self.uncommented(r)[2:], menu.get(r[0], "menu" in self.uncommented(r)[2:]), r[0])

    @staticmethod
    def uncommented(row):
        return row[:row.index("#")] if "#" in row else row

    @staticmethod
    def player_rows():
        return tuple([l.split() for l in f.read_text(encoding="utf-8").splitlines()
                      if l.strip() and not l.startswith("#")]
                     for f in (REPO / "mods/gammapad/players.txt", LINUX / "package/thimsy-padd/players-linux.txt"))

    def test_every_linux_emulator_has_its_player_count(self):
        """OA-86: each definition the image ships, by every name a launch gives it (its packages, or
        "emu:<id>": nano/platform/linux/Launcher.cpp definitionId), and how many players it gets. A new
        definition must say here what it is."""
        table = {}
        for rows in self.player_rows():
            for r in map(self.uncommented, rows):
                table[r[0]] = (int(r[1]), r[2:])
        want = {"retroarch": (16, []), "flycast": (4, ["standby=4"]), "mupen64plus": (4, []),
                "joey64": (4, ["standby=4"]), "yabasanshiro2": (2, []),
                "hakux": (4, []),   # reads each pad's player number from its phys, so none has to stand by
                "ppsspp": (1, []), "scummvm": (1, []), "seedlessds": (1, []), "cog": (1, ["menu"]),
                "portmaster-gui": (1, ["menu"]), "pocket-native": (1, []),
                # RetroArch's cores with a definition of their own, and PortMaster's games: no row, 16.
                "bsnes": None, "doublecherrygb": None, "gpsp": None, "mednafen-psx-hw": None,
                "mednafen-saturn": None, "swanstation": None, "portmaster": None}
        have = {}
        for f in sorted((REPO / "mods/emulators").glob("*.json")):
            d = json.loads(f.read_text(encoding="utf-8"))
            names = d.get("packages") or ["emu:" + d["id"]]
            rows = [table.get(n) for n in names]
            self.assertEqual(rows, [rows[0]] * len(rows), d["id"])   # the same under each name
            have[d["id"]] = rows[0]
        self.assertEqual(have, want)

    def test_nano_gets_androids_multitap_table(self):
        """RetroArch's per-game multitap table is one file for both builds (OA-86): build.sh packs it and
        thimsy-hotkeys installs it where Nano reads it, through the image's /system/etc link."""
        mk = (LINUX / "package/thimsy-hotkeys/thimsy-hotkeys.mk").read_text(encoding="utf-8")
        self.assertIn("retroarch-multitap-$(THIMSY_GIT_SHA).tar.gz", mk)
        self.assertIn("THIMSY_HOTKEYS_POST_INSTALL_TARGET_HOOKS += THIMSY_HOTKEYS_INSTALL_MULTITAP", mk)
        self.assertRegex((LINUX / "build.sh").read_text(encoding="utf-8"),
                         r"(?m)^archive - retroarch-multitap mods/retroarch-multitap$")
        header = (REPO / "nano/NanoRaConfig.h").read_text(encoding="utf-8")
        table = re.search(r'kMultitapTable = "(/system/etc/[^"]+)"', header).group(1)
        self.assertIn("$(TARGET_DIR)/usr/share/thimsy" + table, mk)
        data = (LINUX / "package/thimsy-data/thimsy-data.mk").read_text(encoding="utf-8")
        self.assertIn("THIMSY_DATA_ETC = /usr/share/thimsy/system/etc", data)
        self.assertTrue((REPO / "mods/retroarch-multitap/games.json").is_file())

    def test_padd_unpacks_every_nano_header_it_includes(self):
        """The image build gives padd only the Nano headers the recipe lists (its unpack), and
        CMakeLists.txt checks the same list, so a Nano header padd's sources include and the list
        leaves out breaks the image only (NanoBackHold.h was such a one until W40-D3d)."""
        mk = LINUX / "package/thimsy-padd/thimsy-padd.mk"
        listed = set(lp.Recipe(mk).vars["THIMSY_PADD_NANO_HEADERS"].split())
        src = LINUX / "src/thimsy-padd"
        included = set()
        for f in list((src / "src").rglob("*.cpp")) + list((src / "src").rglob("*.h")):
            included |= set(re.findall(r'^#include "(Nano\w+\.h)"', f.read_text(encoding="utf-8"), re.M))
        self.assertTrue(included)
        self.assertEqual(sorted(included - listed), [])
        cmake = (src / "CMakeLists.txt").read_text(encoding="utf-8")
        checked = set(re.findall(r"Nano\w+\.h", cmake[cmake.index("foreach(_h"):cmake.index("endforeach()")]))
        self.assertEqual(sorted(listed ^ checked), [])

    def test_gpl_package_menu_is_sourced(self):
        top = (LINUX / "Config.in").read_text(encoding="utf-8")
        self.assertIn('source "$BR2_EXTERNAL_THIMSY_PATH/gpl/package/Config.in"', top)
        self.assertTrue((LINUX / "gpl" / "package" / "Config.in").is_file())

    def test_ffmpeg_is_lgpl_with_the_request_api(self):
        # OA-24 and OA-64 (A59; docs/linux/video-decode.md): an LGPL FFmpeg with the V4L2 request
        # API hwaccels, from Karlman's series as ROCKNIX carries it, at a pinned ROCKNIX commit.
        d = LINUX / "gpl" / "package" / "thimsy-ffmpeg"
        recipe = lp.Recipe(d / "thimsy-ffmpeg.mk")
        # The recipe's code, its comments left out.
        text = "\n".join(l for l in (d / "thimsy-ffmpeg.mk").read_text(encoding="utf-8").splitlines()
                         if not l.lstrip().startswith("#"))
        self.assertEqual(recipe.vars["THIMSY_FFMPEG_LICENSE"], "LGPL-2.1+, libjpeg license")
        for opt in ("--disable-gpl", "--disable-nonfree", "--disable-version3", "--enable-v4l2-request",
                    "--enable-libudev", "--enable-libdrm", "--enable-protocol=file"):
            self.assertIn(opt, text)
        for bad in ("--enable-gpl", "--enable-nonfree", "--enable-version3", "--enable-rkmpp"):
            self.assertNotIn(bad, text)
        hwaccels = recipe.vars["THIMSY_FFMPEG_HWACCELS"].split()
        for codec in ("h264", "hevc", "vp9"):
            self.assertIn(codec + "_v4l2request", hwaccels)
        self.assertIn("$(addprefix --enable-hwaccel=,$(THIMSY_FFMPEG_HWACCELS))", text)
        for name in ("DECODERS", "DEMUXERS", "PARSERS", "HWACCELS"):
            self.assertNotIn(",", recipe.vars["THIMSY_FFMPEG_" + name], name)
        for dep in ("libdrm", "libudev"):
            self.assertIn(dep, recipe.vars["THIMSY_FFMPEG_DEPENDENCIES"].split())
        # CU-FIRST-IMAGE-9: not _PATCH, which takes no fuzz; the hook applies it.
        self.assertNotIn("THIMSY_FFMPEG_PATCH", recipe.vars)
        self.assertEqual(recipe.vars["THIMSY_FFMPEG_EXTRA_DOWNLOADS"], "$(THIMSY_FFMPEG_REQUEST_PATCH)")
        self.assertIn("THIMSY_FFMPEG_POST_PATCH_HOOKS += THIMSY_FFMPEG_APPLY_REQUEST_PATCH", text)
        self.assertRegex(text, r"\tpatch -d \$\(@D\) -p1 -F2 ")
        patch = recipe.vars["THIMSY_FFMPEG_REQUEST_PATCH"]
        # The exact recorded commit, not any 40 hex digits: a patch from
        # another ROCKNIX commit is a different patch.
        self.assertEqual(patch, "https://raw.githubusercontent.com/ROCKNIX/distribution/"
                                "1958e9c97f57e6873c31fbc3518d64843832d270/packages/multimedia/"
                                "ffmpeg/patches/v4l2-request/0001-v4l2-request.patch")
        cfg = (d / "Config.in").read_text(encoding="utf-8")
        self.assertIn("depends on !BR2_PACKAGE_FFMPEG", cfg)
        self.assertIn("depends on BR2_PACKAGE_HAS_LIBUDEV", cfg)
        self.assertIn("config BR2_PACKAGE_THIMSY_FFMPEG_TOOLS", cfg)
        self.assertFalse([w for w in self.report.pending if w.startswith("thimsy-ffmpeg:")])
        hashes = (d / "thimsy-ffmpeg.hash").read_text(encoding="utf-8")
        for f in ("ffmpeg-9.0.tar.xz", "0001-v4l2-request.patch", "LICENSE.md", "COPYING.LGPLv2.1"):
            self.assertIn(f, hashes)

    def test_ffmpeg_decodes_every_type_nano_knows(self):
        """AV1 had a MIME type and no decoder, so an AV1 video did not play; AMR sound neither, so an old
        phone's .3gp was silent."""
        d = LINUX / "gpl" / "package" / "thimsy-ffmpeg"
        recipe = lp.Recipe(d / "thimsy-ffmpeg.mk")
        table = (LINUX.parent / "nano/platform/linux/media/MediaMime.cpp").read_text(encoding="utf-8")
        codecs = re.findall(r'\{"(\w+)", "(?:video|audio)/', table[table.index("kMimes[]"):table.index("};", table.index("kMimes[]"))])
        self.assertIn("av1", codecs)
        self.assertIn("amr_nb", codecs)
        codecs.remove("mp1")  # MPEG audio layer I: no Android decoder either
        decoders = recipe.vars["THIMSY_FFMPEG_DECODERS"].split()
        # FFmpeg's configure: mpeg4_decoder selects h263_decoder. Its av1 decoder is for hardware only.
        by = {"h263": "mpeg4", "av1": "libdav1d", "amr_nb": "amrnb", "amr_wb": "amrwb"}
        self.assertEqual([c for c in codecs if by.get(c, c) not in decoders], [])
        self.assertIn("--enable-libdav1d", recipe.vars["THIMSY_FFMPEG_CONF_OPTS"].split())
        self.assertIn("dav1d", recipe.vars["THIMSY_FFMPEG_DEPENDENCIES"].split())
        self.assertIn("select BR2_PACKAGE_DAV1D", (d / "Config.in").read_text(encoding="utf-8"))

    def test_the_first_builds_faults_stay_fixed(self):
        """CU-FIRST-IMAGE-9: each of these stopped the package's first build."""
        def var(pkg, name):
            return lp.Recipe(LINUX / "package" / pkg / (pkg + ".mk")).vars[lp.prefix_of(pkg) + "_" + name].split()
        # ScummVM's configure stops at an option it does not know; there is no --enable-opengl.
        self.assertNotIn("--enable-opengl", var("scummvm", "CONF_OPTS"))
        self.assertIn("--opengl-mode=gles2", var("scummvm", "CONF_OPTS"))
        # "install -s" is the build machine's strip.
        self.assertIn("INSTALL_STRIP_FLAG=", var("mupen64plus", "MAKE_OPTS"))
        # The toolchain file hides the source's own CMake modules.
        for pkg in ("thimsy-gptokeyb", "thimsy-gptokeyb2"):
            self.assertIn("-DLIBEVDEV_DIR=$(@D)/cmake/modules", var(pkg, "CONF_OPTS"))
        # RetroArch's configure takes --enable-glslang as the system's glslang and stops without it.
        ra = (LINUX / "package/retroarch/retroarch.mk").read_text(encoding="utf-8")
        self.assertNotRegex(ra, r"(?m)^\s*--enable-glslang\b")
        self.assertRegex(ra, r"(?m)^\s*--enable-builtinglslang\b")
        # Beetle PSX's unix platform links desktop GL, which the image does not have.
        self.assertIn("GL_LIB=-lGLESv2", var("libretro-mednafen-psx-hw", "MAKE_OPTS"))
        # SwanStation writes its library at the top of the build: the default name, no folder.
        self.assertNotIn("LIBRETRO_SWANSTATION_SO",
                         lp.Recipe(LINUX / "package/libretro-swanstation/libretro-swanstation.mk").vars)
        # Both stop configuring without these.
        self.assertIn("libcurl", var("flycast", "DEPENDENCIES"))
        self.assertEqual(var("flycast", "SUPPORTS_IN_SOURCE_BUILD"), ["NO"])
        # libinterpose defines open and open64, one name under _FILE_OFFSET_BITS=64.
        self.assertIn("-U_FILE_OFFSET_BITS", " ".join(var("thimsy-gptokeyb2", "CONF_OPTS")))
        # gptokeyb2 needs libinterpose.so: its run path is where both are installed, not the build folder.
        self.assertIn("-DCMAKE_BUILD_WITH_INSTALL_RPATH=ON", var("thimsy-gptokeyb2", "CONF_OPTS"))
        self.assertIn("-DCMAKE_INSTALL_RPATH=/usr/lib/thimsy/portmaster", var("thimsy-gptokeyb2", "CONF_OPTS"))
        self.assertLessEqual({"thimsy-sdl3", "thimsy-sdl3-ttf"}, set(var("ppsspp", "DEPENDENCIES")))
        self.assertNotIn("thimsy-sdl2", var("ppsspp", "DEPENDENCIES"))

    def test_no_patch_is_applied_twice(self):
        """CU-FIRST-IMAGE-9: Buildroot applies BR2_GLOBAL_PATCH_DIR's <package>/ and <package>/<version>/
        itself, and apply-patches.sh stops at a patch it has applied: a recipe with a hook for the same
        folder never gets past its patch step (thimsy-cog's first build)."""
        patches = LINUX / "gpl" / "patches"
        for mk in sorted(LINUX.glob("*/package/*/*.mk")) + sorted(LINUX.glob("package/*/*.mk")):
            if "$(APPLY_PATCHES)" in mk.read_text(encoding="utf-8"):
                self.assertFalse((patches / mk.parent.name).is_dir(), mk.parent.name)

    def test_gnu_patch_takes_every_hunk(self):
        """CU-FIRST-IMAGE-9: Buildroot applies patches with GNU patch and no fuzz. That reads a hunk with
        fewer lines of context after its change than before as one at the end of the file, where git does
        not mind; nine hunks of Cog's tabs patch, edited by hand, were refused. Only a file's last hunk
        can be there, and only one that starts at line 1 can have less context before."""
        seen = 0
        for patch in sorted(LINUX.glob("gpl/patches/**/*.patch")) + sorted(LINUX.glob("package/**/*.patch")):
            lines = patch.read_text(encoding="utf-8", errors="replace").split("\n")
            hunks, i = [], 0        # (line, file's number, old start, context before, context after)
            files = 0
            while i < len(lines):
                files += lines[i].startswith("--- ") and lines[i + 1].startswith("+++ ")
                m = re.match(r"@@ -(\d+)(?:,(\d+))? \+\d+(?:,(\d+))? @@", lines[i])
                i += 1
                if not m:
                    continue
                at, body = i, []
                old, new = int(m[2] or 1), int(m[3] or 1)
                while old > 0 or new > 0:
                    c = lines[i][:1] or " "
                    old -= c in " -"
                    new -= c in " +"
                    body += [c] if c != "\\" else []
                    i += 1
                text = "".join(body)
                hunks.append((at, files, int(m[1]), len(text) - len(text.lstrip(" ")), len(text) - len(text.rstrip(" "))))
            for n, (at, f, start, before, after) in enumerate(hunks):
                seen += 1
                where = "%s:%d" % (patch.relative_to(LINUX), at)
                if after < before:
                    self.assertTrue(n + 1 == len(hunks) or hunks[n + 1][1] != f, where)
                if before < after:
                    self.assertLessEqual(start, 1, where)
        self.assertGreater(seen, 50)

    def test_the_browsers_gstreamer_has_libavfilter(self):
        # gst-libav 1.24's meson.build requires it, and thimsy-ffmpeg leaves it out otherwise.
        mk = (LINUX / "gpl/package/thimsy-ffmpeg/thimsy-ffmpeg.mk").read_text(encoding="utf-8")
        branch = mk.split("else ifeq ($(BR2_PACKAGE_THIMSY_GST1_LIBAV),y)", 1)[1].split("\nelse", 1)[0]
        self.assertIn("--enable-avfilter", branch)
        # FFmpeg 9.0 (libavcodec 63) has no V308, V408 or V410.
        self.assertIn("THIMSY_FFMPEG_VERSION = 9.0\n", mk)
        patch, = (LINUX / "gpl/patches/thimsy-gst1-libav").glob("*.patch")
        self.assertIn("+#if LIBAVCODEC_VERSION_MAJOR < 63\n", patch.read_text(encoding="utf-8"))

    def test_the_browser_selects_what_its_options_need(self):
        # CU-FIRST-IMAGE-9: USE_GSTREAMER_GL stops configure without GStreamer's GL library, and libsoup
        # without its TLS module builds a browser that loads no https page.
        pkg = LINUX / "gpl/package/thimsy-wpewebkit"
        self.assertIn("-DUSE_GSTREAMER_GL=ON", (pkg / "thimsy-wpewebkit.mk").read_text(encoding="utf-8"))
        cfg = (pkg / "Config.in").read_text(encoding="utf-8")
        for sym in ("GST1_PLUGINS_BASE_LIB_OPENGL", "LIBSOUP3_SSL"):
            self.assertRegex(cfg, r"(?m)^\tselect BR2_PACKAGE_" + sym + r"\b")

    # What WebKit 2.50.5 makes by name with the recipe's options, that GStreamer's core does not have: the
    # Kconfig symbol that builds it and the plugin's file (CU-IMAGE-MEDIA-2; the table in parity-18's design).
    WEBKIT_ELEMENTS = {
        "giostreamsrc": ("BASE_PLUGIN_GIO", "gio"),
        "deinterleave": ("GOOD_PLUGIN_INTERLEAVE", "interleave"),
        "decodebin": ("BASE_PLUGIN_PLAYBACK", "playback"),
        "appsink": ("BASE_PLUGIN_APP", "app"),
        "audioconvert": ("BASE_PLUGIN_AUDIOCONVERT", "audioconvert"),
        "audioresample": ("BASE_PLUGIN_AUDIORESAMPLE", "audioresample"),
        "volume": ("BASE_PLUGIN_VOLUME", "volume"),
        "videoconvertscale": ("BASE_PLUGIN_VIDEOCONVERTSCALE", "videoconvertscale"),
        "glupload": ("BASE_LIB_OPENGL", "opengl"),
        "oggparse": ("BASE_PLUGIN_OGG", "ogg"),
        "vorbisparse": ("BASE_PLUGIN_VORBIS", "vorbis"),
        "opusenc": ("BASE_PLUGIN_OPUS", "opus"),
        "opusparse": ("BAD_PLUGIN_OPUS", "opusparse"),
        "autoaudiosink": ("GOOD_PLUGIN_AUTODETECT", "autodetect"),
        "alsasink": ("BASE_PLUGIN_ALSA", "alsa"),
        "scaletempo": ("GOOD_PLUGIN_AUDIOFX", "audiofx"),
        "aacparse": ("GOOD_PLUGIN_AUDIOPARSERS", "audioparsers"),
        "icydemux": ("GOOD_PLUGIN_ICYDEMUX", "icydemux"),   # by type: WebKitWebSrc names it application/x-icy
        "id3demux": ("GOOD_PLUGIN_ID3DEMUX", "id3demux"),
        "qtdemux": ("GOOD_PLUGIN_ISOMP4", "isomp4"),
        "matroskademux": ("GOOD_PLUGIN_MATROSKA", "matroska"),
        "vp9enc": ("GOOD_PLUGIN_VPX", "vpx"),
        "fakevideosink": ("BAD_PLUGIN_DEBUGUTILS", "debugutilsbad"),
        "webvttenc": ("BAD_PLUGIN_SUBENC", "subenc"),
        "h264parse": ("BAD_PLUGIN_VIDEOPARSERS", "videoparsersbad"),
        "tsdemux": ("BAD_PLUGIN_MPEGTSDEMUX", "mpegtsdemux"),
    }

    def test_the_browser_has_the_gstreamer_elements_webkit_asks_for(self):
        # WebKit only logs a missing element: decodeAudioData then never answers, Opus is reported unsupported.
        pkg = LINUX / "gpl/package/thimsy-wpewebkit"
        cfg = (pkg / "Config.in").read_text(encoding="utf-8")
        checked = lp.Recipe(pkg / "thimsy-wpewebkit.mk").vars["THIMSY_WPEWEBKIT_GST_PLUGINS"].split()
        self.assertEqual(checked, sorted(set(checked)))
        for element, (sym, plugin) in self.WEBKIT_ELEMENTS.items():
            with self.subTest(element=element):
                self.assertRegex(cfg, r"(?m)^\tselect BR2_PACKAGE_GST1_PLUGINS_" + sym + r"(?: #.*)?$")
                self.assertIn(plugin, checked)
        # Every plugin the recipe selects is checked: the plugins, and those that come with the rest.
        selected = re.findall(r"(?m)^\tselect BR2_PACKAGE_GST1_PLUGINS_((?:BASE|GOOD|BAD)_PLUGIN_\w+)", cfg)
        self.assertEqual(set(selected) - {s for s, _ in self.WEBKIT_ELEMENTS.values()}, set())
        self.assertEqual(set(checked) - {p for _, p in self.WEBKIT_ELEMENTS.values()},
                         {"coreelements", "libav", "typefindfunctions",
                          "v4l2codecs"})   # external.mk builds it (CU-BROWSER-H264)

    @unittest.skipUnless(shutil.which("sh"), "needs sh")
    def test_a_missing_gstreamer_plugin_stops_the_build(self):
        mk = (LINUX / "gpl/package/thimsy-wpewebkit/thimsy-wpewebkit.mk").read_text(encoding="utf-8")
        self.assertIn("THIMSY_WPEWEBKIT_TARGET_FINALIZE_HOOKS += THIMSY_WPEWEBKIT_CHECK_GST_PLUGINS\n", mk)
        body = mk.split("define THIMSY_WPEWEBKIT_CHECK_GST_PLUGINS\n", 1)[1].split("\nendef", 1)[0]
        with tempfile.TemporaryDirectory(prefix="thimsy-gst-") as d:
            plugins = Path(d) / "usr/lib/gstreamer-1.0"
            plugins.mkdir(parents=True)
            script = body.replace("$(THIMSY_WPEWEBKIT_GST_PLUGINS)", "gio ogg opus").replace("$(TARGET_DIR)", ".")
            script = script.replace("$$", "$")
            self.assertNotIn("$(", script)
            for name in ("gio", "ogg", "opusparse"):
                (plugins / ("libgst%s.so" % name)).write_bytes(b"")
            r = subprocess.run([shutil.which("sh"), "-c", script], cwd=d, capture_output=True, text=True)
            self.assertEqual(r.returncode, 1, r.stderr)
            self.assertEqual(r.stdout, "thimsy-wpewebkit: GStreamer plugins missing from the image: opus\n")
            (plugins / "libgstopus.so").write_bytes(b"")
            r = subprocess.run([shutil.which("sh"), "-c", script], cwd=d, capture_output=True, text=True)
            self.assertEqual((r.returncode, r.stdout), (0, ""), r.stderr)

    def test_no_core_or_emulator_needs_its_own_parts_as_libraries(self):
        """CU-FIRST-IMAGE-9: Buildroot's cmake-package builds shared libraries. SwanStation's first
        build needed libcore.so and five more that nothing installs, so it could never load."""
        macro = (LINUX / "package/libretro/libretro.mk").read_text(encoding="utf-8")
        body = macro.split("define inner-libretro-cmake-core-package", 1)[1].split("\nendef\n\n", 1)[0]
        self.assertIn("$(2)_CONF_OPTS += -DBUILD_SHARED_LIBS=OFF", body)
        install = macro.split("define libretro-install-core", 1)[1].split("endef", 1)[0]
        self.assertIn("(NEEDED)", install)
        self.assertIn("exit 1", install)
        for pkg in ("ppsspp", "flycast"):
            opts = lp.Recipe(LINUX / "package" / pkg / (pkg + ".mk")).vars[pkg.upper() + "_CONF_OPTS"].split()
            self.assertIn("-DBUILD_SHARED_LIBS=OFF", opts, pkg)

    def test_ppsspp_leaves_the_context_and_the_swap_to_sdl(self):
        # Its own EGL code takes X11 or Wayland windows only, and Thimsy's SDL turns and hooks the
        # picture in SDL's swap (CU-FIRST-IMAGE-10).
        opts = lp.Recipe(LINUX / "package/ppsspp/ppsspp.mk").vars["PPSSPP_CONF_OPTS"].split()
        self.assertIn("-DUSING_EGL=OFF", opts)
        self.assertIn("-DUSING_FBDEV=ON", opts)
        self.assertIn("-DUSING_GLES2=ON", opts)

    # ---- The first image's apps (CU-IMAGE-APPS) ----

    def selects(self, pkg):
        text = (LINUX / "package" / pkg / "Config.in").read_text(encoding="utf-8")
        return set(re.findall(r"(?m)^\tselect BR2_PACKAGE_(\w+)", text))

    def recipe(self, pkg):
        mk = LINUX / "package" / pkg / (pkg + ".mk")
        r = lp.Recipe(mk).vars
        return r, set(r.get(lp.prefix_of(pkg) + "_DEPENDENCIES", "").split()), mk.read_text(encoding="utf-8")

    def hook(self, text, name, point):
        """The body of define `name`, which must hang on `point` and be able to stop the build."""
        self.assertRegex(text, r"(?m)^\w+_" + point + r"_HOOKS \+= " + name + "$")
        body = re.search(r"(?ms)^define " + name + r"\n(.*?)^endef", text).group(1)
        self.assertIn("exit 1", body)
        return body

    def test_scummvm_keeps_every_default_engine(self):
        """CU-IMAGE-APPS-1: 17 engines were left out for want of libraries, and configure said so and went on."""
        libs = {"faad2", "flac", "fluidsynth", "giflib", "jpeg", "libcurl", "libfribidi", "libmad", "libmpeg2",
                "libogg", "libopenmpt", "libtheora", "libvorbis", "libvpx"}
        variables, deps, mk = self.recipe("scummvm")
        self.assertLessEqual(libs, deps)
        self.assertLessEqual({x.upper() for x in libs}, self.selects("scummvm"))
        body = self.hook(mk, "SCUMMVM_CHECK_CONFIG", "POST_CONFIGURE")
        self.assertIn("grep 'Disabling engine' $(@D)/thimsy-configure.log", body)
        self.assertIn("$(SCUMMVM_LIBRARIES)", body)
        self.assertIn("> thimsy-configure.log 2>&1", mk)
        # Every library's name in config.mk, and what the engines need beside them.
        self.assertEqual(set(variables["SCUMMVM_LIBRARIES"].split()), {
            "CLOUD", "FAAD", "FLAC", "FLUIDSYNTH", "FREETYPE2", "FRIBIDI", "GIF", "JPEG", "LIBCURL", "MAD", "MPEG2",
            "OGG", "OPENGL_SHADERS", "OPENMPT", "PNG", "THEORADEC", "VORBIS", "VPX", "ZLIB"})
        # An --enable of a library would skip configure's own test of it; no engine is turned off.
        self.assertNotRegex(variables["SCUMMVM_CONF_OPTS"], r"--enable-(?!release)|--disable-(engine|all)")

    def test_cbios_is_androids_and_the_msx_core_brings_it(self):
        """CU-IMAGE-APPS-2: without a BIOS in the image no MSX cartridge started."""
        variables, _deps, mk = self.recipe("cbios")
        upd = REPO / "mods" / "10-update-emulators.sh"
        if upd.is_file():
            text = upd.read_text(encoding="utf-8")
            self.assertIn("/cbios-" + variables["CBIOS_VERSION"] + '.zip"', text)
            sha = re.search(r'(?m)^CBIOS_SHA256="([0-9a-f]{64})"', text).group(1)
            self.assertIn("sha256  " + sha + "  cbios-" + variables["CBIOS_VERSION"] + ".zip",
                          (LINUX / "package/cbios/cbios.hash").read_text(encoding="utf-8"))
        self.assertIn("CBIOS", self.selects("libretro-bluemsx"))
        self.assertIn("cbios", self.recipe("libretro-bluemsx")[1])
        # Nano copies <shippedSystemDir>/<core>/ into RetroArch's system folder.
        header = (REPO / "nano/platform/linux/Launcher.h").read_text(encoding="utf-8")
        shipped = re.search(r'shippedSystemDir = "([^"]+)"', header).group(1)
        self.assertEqual(variables["CBIOS_MACHINES_DIR"], shipped + "/bluemsx/Machines")
        for machine, roms in (("MSX", "main_msx1 logo_msx1"), ("MSX2", "main_msx2 logo_msx2 sub"),
                              ("MSX2+", "main_msx2+ logo_msx2+ sub music")):
            self.assertIn("$(call CBIOS_INSTALL_MACHINE," + machine + "," + roms + ")", mk)

    def test_ppsspp_finds_fonts_for_what_its_own_lack(self):
        """CU-IMAGE-APPS-3: its CMake looks for both quietly and builds without them."""
        _vars, deps, mk = self.recipe("ppsspp")
        self.assertLessEqual({"fontconfig", "libfribidi"}, deps)
        self.assertLessEqual({"FONTCONFIG", "LIBFRIBIDI"}, self.selects("ppsspp"))
        body = self.hook(mk, "PPSSPP_CHECK_TEXT_LIBRARIES", "POST_CONFIGURE")
        for entry in ("Fontconfig_INCLUDE_DIR:PATH=/", "Fontconfig_LIBRARY:FILEPATH=/", "FRIBIDI_FOUND:INTERNAL=1"):
            self.assertIn(entry, body)

    def test_ppsspp_and_flycast_know_their_versions(self):
        """CU-IMAGE-APPS-4: both ask git, and a tarball has none. The tag moves with the commit's pin."""
        variables, _deps, mk = self.recipe("ppsspp")
        self.assertEqual(variables["PPSSPP_GIT_TAG"], "v2.0")
        self.assertIn(variables["PPSSPP_GIT_TAG"] + " tag's peeled commit", mk)
        self.assertRegex(mk, r"(?m)^PPSSPP_PRE_CONFIGURE_HOOKS \+= PPSSPP_SET_VERSION$")
        self.assertIn("#define PPSSPP_GIT_VERSION_NO_UPDATE 1", mk)
        self.assertIn("$(PPSSPP_GIT_TAG)", self.hook(mk, "PPSSPP_CHECK_VERSION", "POST_BUILD"))
        variables, _deps, mk = self.recipe("flycast")
        self.assertEqual((variables["FLYCAST_GIT_TAG"], variables["FLYCAST_VERSION"]),
                         ("v2.7", "5aa091fde632fb332c8d8c34e280d62dc951954c"))
        self.assertRegex(mk, r"(?m)^FLYCAST_POST_PATCH_HOOKS \+= FLYCAST_SET_VERSION$")
        self.assertIn("$(FLYCAST_GIT_TAG)", self.hook(mk, "FLYCAST_CHECK_VERSION", "POST_CONFIGURE"))

    def test_the_pdf_viewer_has_popplers_encodings(self):
        """CU-IMAGE-APPS-5: Buildroot's poppler comes without them."""
        self.assertIn("POPPLER_DATA", self.selects("thimsy-pdf-render"))
        self.assertIn("poppler-data", self.recipe("thimsy-pdf-render")[1])
        body = self.hook(self.recipe("poppler-data")[2], "POPPLER_DATA_CHECK_INSTALL", "POST_INSTALL_TARGET")
        self.assertIn("cMap/Adobe-Japan1/90ms-RKSJ-H", body)

    def test_melondsds_fetches_nothing_while_it_configures(self):
        """CU-FIRST-IMAGE-9: every source its CMake would clone is a hashed download at a full commit."""
        r = lp.Recipe(LINUX / "package/libretro-melondsds/libretro-melondsds.mk").vars
        deps = [d.split("=") for d in r["LIBRETRO_MELONDSDS_DEPS"].split()]
        # cmake/FetchDependencies.cmake's fetch_dependency lines at the pin, in FetchContent's lower case.
        self.assertEqual({d[0] for d in deps},
                         {"melonds", "libretro-common", "embed-binaries", "glm", "libslirp", "pntr", "fmt",
                          "yamc", "span-lite", "date", "zlib"})
        hashes = (LINUX / "package/libretro-melondsds/libretro-melondsds.hash").read_text(encoding="utf-8")
        for name, repo, commit in deps:
            self.assertRegex(commit, r"\A[0-9a-f]{40}\Z", name)
            self.assertRegex(repo, r"\A[^/]+/[^/]+\Z", name)
            self.assertIn("  %s-%s.tar.gz\n" % (name, commit), hashes)
        opts = r["LIBRETRO_MELONDSDS_CONF_OPTS"].split()
        for opt in ("-DFETCHCONTENT_BASE_DIR=$(@D)/thimsy-deps", "-DFETCHCONTENT_FULLY_DISCONNECTED=ON"):
            self.assertIn(opt, opts)
        self.assertEqual(r["LIBRETRO_MELONDSDS_SUPPORTS_IN_SOURCE_BUILD"], "NO")

    def test_spirv_cross_builds_outside_its_source_folder(self):
        """CU-FIRST-IMAGE-9: its CMakeLists.txt stops an in-source build, Buildroot's default."""
        v = lp.Recipe(LINUX / "package/spirv-cross/spirv-cross.mk").vars
        self.assertEqual(v["SPIRV_CROSS_SUPPORTS_IN_SOURCE_BUILD"], "NO")

    def test_a_package_that_selects_bash_selects_its_visibility_symbol(self):
        # Buildroot's bash depends on BR2_PACKAGE_BUSYBOX_SHOW_OTHERS (package/bash/Config.in), which
        # is off while BusyBox is in the image. A select does not turn its target's dependencies on,
        # so a package that selects bash alone gets "unmet direct dependencies" in every config
        # run; Buildroot's own packages select both.
        seen = 0
        for cfg in sorted(LINUX.glob("package/*/Config.in")) + sorted(LINUX.glob("gpl/package/*/Config.in")):
            selects = re.findall(r"^\tselect (BR2_[A-Z0-9_]+)", cfg.read_text(encoding="utf-8"), re.M)
            if "BR2_PACKAGE_BASH" not in selects:
                continue
            seen += 1
            with self.subTest(package=cfg.parent.name):
                self.assertIn("BR2_PACKAGE_BUSYBOX_SHOW_OTHERS", selects)
        self.assertTrue(seen, "thimsy-portmaster selects bash: the test checks nothing")

    def test_libretro_macro_is_included_first(self):
        mk = (LINUX / "external.mk").read_text(encoding="utf-8")
        self.assertLess(mk.index("package/libretro/libretro.mk"), mk.index("package/*/*.mk"))
        macro = (LINUX / "package/libretro/libretro.mk").read_text(encoding="utf-8")
        for name in ("libretro-core-package =", "libretro-cmake-core-package =", "LIBRETRO_CORE_NAMES +="):
            self.assertIn(name, macro)

    def test_no_recipe_names_the_out_of_source_folder_without_asking_for_it(self):
        # Buildroot's cmake-package builds in $(@D) unless <PKG>_SUPPORTS_IN_SOURCE_BUILD = NO;
        # only then is there a $(@D)/buildroot-build. $(<PKG>_BUILDDIR) names the folder either way.
        self.assertEqual([e for mk in sorted(LINUX.glob("package/*/*.mk")) + sorted(LINUX.glob("gpl/package/*/*.mk"))
                          for e in hard_coded_build_dir(mk)], [])

    def test_tag_pins_name_their_tag(self):
        # The packages pinned from a movable git tag to its commit (flycast
        # and PPSSPP have their own tests): the exact commit `git ls-remote`
        # recorded for the tag (peeled, read 2026-12-20), so a wrong 40-hex
        # pin fails, and the recipe names the tag it came from.
        for pkg, tag, commit in (
                ("thimsy-gptokeyb2", "2026.02.28-2309",
                 "7100d030fe10a7cd5f3053cd9922249498ab3a8d"),
                ("lzma-sdk", "android-14.0.0_r1",
                 "91e14e92397f14056d597b9a4e3ce81759d7b827"),
                ("thimsy-ziparchive", "android-14.0.0_r1",
                 "f3ee062b6f56f0bfb1add915a17f245376bd7155")):
            version = lp.Recipe(LINUX / "package" / pkg / (pkg + ".mk")).vars[lp.prefix_of(pkg) + "_VERSION"]
            self.assertEqual(version, commit, pkg)
            mk = (LINUX / "package" / pkg / (pkg + ".mk")).read_text(encoding="utf-8")
            self.assertIn(tag + " tag's commit", mk, pkg)

    def test_sdl2_builds_outside_its_source(self):
        # SDL 2's CMakeLists.txt stops an in-tree build, Buildroot's default for a CMake package (the
        # first real build of the recipe, GitHub Actions, 2026-12-22).
        r = lp.Recipe(LINUX / "package/thimsy-sdl2/thimsy-sdl2.mk")
        self.assertEqual(r.vars["THIMSY_SDL2_SUPPORTS_IN_SOURCE_BUILD"], "NO")

    def test_seedlessds_recipe(self):
        # parity-17 (CU-SEEDLESS-LINUX): the app fork's linux/ frontend, its submodules (the core fork
        # with Lua, Dear ImGui, rcheevos) in the git tarball, the core's third-party archives as pinned
        # downloads with the core's own SHA-256 pins, the Linux platform layer and no PGO.
        r = lp.Recipe(LINUX / "package/seedlessds/seedlessds.mk").vars
        self.assertEqual(r["SEEDLESSDS_SITE"], "https://github.com/KristopherTadlock/SeedlessDS.git")
        self.assertEqual(r["SEEDLESSDS_SITE_METHOD"], "git")
        self.assertEqual(r["SEEDLESSDS_GIT_SUBMODULES"], "YES")
        self.assertEqual(r["SEEDLESSDS_SUBDIR"], "linux")
        # Pinned (CU-SEEDLESS-PIN-1): a full commit, the core's named beside it, every hash filled,
        # and every licence file hashed, so neither the build nor legal-info stops at one.
        self.assertRegex(r["SEEDLESSDS_VERSION"], r"^[0-9a-f]{40}$")
        self.assertFalse([w for w in self.report.pending if w.startswith("seedlessds:")])
        mk = (LINUX / "package/seedlessds/seedlessds.mk").read_text(encoding="utf-8")
        core = re.search(r"\(SEEDLESS_PLATFORM=linux\): core\n# ([0-9a-f]{40}) ", mk).group(1)
        for dep in ("host-pkgconf", "host-python3", "thimsy-sdl2", "libegl", "libgles", "libcurl", "zlib"):
            self.assertIn(dep, r["SEEDLESSDS_DEPENDENCIES"].split())
        for opt in ("-DSEEDLESS_PLATFORM=linux", "-DSEEDLESS_THIRD_PARTY_DIR=$(@D)/third-party-dl", "-DSEEDLESS_PGO=OFF"):
            self.assertIn(opt, r["SEEDLESSDS_CONF_OPTS"])
        for name in ("GPL-3.0-or-later", "GPL-2.0-or-later", "LGPL-3.0", "MIT", "BSD-2-Clause", "BSD-3-Clause",
                     "Apache-2.0", "OFL-1.1", "Zlib", "Public Domain"):
            self.assertIn(name + " (", r["SEEDLESSDS_LICENSE"])
        hashes = (LINUX / "package/seedlessds/seedlessds.hash").read_text(encoding="utf-8")
        self.assertIn("SeedlessDS-Core " + core, hashes)
        files = r["SEEDLESSDS_LICENSE_FILES"].split()
        self.assertEqual(len(files), len(set(files)))
        for sub in ("core", "core/third_party/lua", "linux/third_party/imgui", "app/src/main/cpp/rcheevos"):
            self.assertTrue([f for f in files if f.startswith(sub + "/")], sub)   # each submodule's own text
        # A hash file line for a commit or a licence the recipe no longer names is a leftover.
        self.assertEqual(sorted(re.findall(r"(?m)^sha256  \S+  (\S+)$", hashes)),
                         sorted(files + ["seedlessds-%s-git4.tar.gz" % r["SEEDLESSDS_VERSION"]] +
                                [u.rsplit("/", 1)[1] for u in r["SEEDLESSDS_EXTRA_DOWNLOADS"].split()]))
        for f in files + ["seedlessds-%s-git4.tar.gz" % r["SEEDLESSDS_VERSION"]]:
            self.assertRegex(hashes, r"(?m)^sha256  [0-9a-f]{64}  %s$" % re.escape(f))
        for url, sha in (("https://www.libarchive.org/downloads/libarchive-3.8.9.tar.xz",
                          "888c934f9d95648ecb9163dc8e23ab80a476ecb81a8f1154704a227b5b676dde"),
                         ("https://github.com/selmf/unarr/releases/download/v1.1.1/unarr-1.1.1.tar.xz",
                          "328efa04ea996dd38916b1247a8cf176ac29b85caf92174e34d31998de4174d2"),
                         ("https://www.7-zip.org/a/lzma920.tar.bz2",
                          "8ac221acdca8b6f6dd110120763af42b3707363752fc04e63c7bbff76774a445")):
            self.assertIn(url, r["SEEDLESSDS_EXTRA_DOWNLOADS"])
            self.assertRegex(hashes, r"(?m)^sha256  %s  %s$" % (sha, re.escape(url.rsplit("/", 1)[1])))
        cfg = (LINUX / "package/Config.in").read_text(encoding="utf-8")
        self.assertIn('source "$BR2_EXTERNAL_THIMSY_PATH/package/seedlessds/Config.in"', cfg)
        config = (LINUX / "package/seedlessds/Config.in").read_text(encoding="utf-8")
        self.assertIn("depends on BR2_PACKAGE_THIMSY_SDL2", config)
        # RetroAchievements needs libcurl with TLS and the certificates; Chinese and Japanese text needs
        # thimsy-fonts' font under the name the program is built with.
        for sym in ("LIBCURL", "CA_CERTIFICATES", "THIMSY_FONTS", "ZLIB"):
            self.assertRegex(config, r"(?m)^\tselect BR2_PACKAGE_%s\b" % sym)
        self.assertRegex((LINUX / "configs/fragments/userland.fragment").read_text(encoding="utf-8"),
                         r"(?m)^BR2_PACKAGE_LIBCURL_OPENSSL=y$")
        fonts = (LINUX / "package/thimsy-fonts/thimsy-fonts.mk").read_text(encoding="utf-8")
        folder = re.search(r"(?m)^THIMSY_FONTS_INSTALL_DIR = (\S+)$", fonts).group(1)
        self.assertIn(",NotoSansCJK-Regular.ttc)", fonts)
        self.assertIn("-DSEEDLESS_CJK_FONT=%s/NotoSansCJK-Regular.ttc" % folder, r["SEEDLESSDS_CONF_OPTS"].split())
        frag = (LINUX / "configs/fragments/features/seedlessds.fragment").read_text(encoding="utf-8")
        self.assertRegex(frag, r"(?m)^BR2_PACKAGE_SEEDLESSDS=y$")
        self.assertNotRegex(frag, r"(?m)^# tiers:")
        self.assertFalse((REPO / "tools" / "seedlessds").exists())   # no SeedlessDS source in thimsy-os

    @staticmethod
    def dependency_words(mk: Path) -> list:
        """Every word of every value the recipe gives its _DEPENDENCIES: later += lines and each
        branch of an ifeq too, which Recipe.vars (the first value) leaves out."""
        values = lp.Recipe(mk).values.get(lp.prefix_of(mk.stem) + "_DEPENDENCIES", [])
        return [w for v in values for w in re.split(r"[\s,()]+", v) if w]

    def test_dependency_words_reads_every_assignment(self):
        with tempfile.TemporaryDirectory() as tmp:
            mk = Path(tmp) / "thimsy-foo.mk"
            mk.write_text("THIMSY_FOO_DEPENDENCIES = one $(if $(BR2_PACKAGE_X),two)\n"
                          "ifeq ($(BR2_PACKAGE_Y),y)\nTHIMSY_FOO_DEPENDENCIES += \\\n\tthree \\\n\tudev\n"
                          "else\nTHIMSY_FOO_DEPENDENCIES += four\nendif\n", encoding="utf-8")
            words = self.dependency_words(mk)
        for w in ("one", "two", "three", "udev", "four"):
            self.assertIn(w, words)

    def test_no_recipe_waits_for_a_udev_daemon(self):
        # The image has libudev-zero, which gives Buildroot's HAS_LIBUDEV and the libudev virtual
        # package. HAS_UDEV and udev are eudev's and systemd's: a package that asks for them is
        # dropped from the .config, and SDL built without libudev finds no keyboard, mouse or touch
        # screen (CU-SEEDLESS-PIN-3).
        self.assertIn("BR2_PACKAGE_LIBUDEV_ZERO=y",
                      (LINUX / "configs/fragments/common.fragment").read_text(encoding="utf-8"))
        for d in (LINUX / "package", LINUX / "gpl" / "package"):
            for f in sorted(d.glob("*/Config.in")) + sorted(d.glob("*/*.mk")):
                code = re.sub(r"(?m)#.*$", "", f.read_text(encoding="utf-8"))
                self.assertNotIn("BR2_PACKAGE_HAS_UDEV", code, str(f))
                if f.suffix == ".mk":
                    self.assertNotIn("udev", self.dependency_words(f), str(f))
        for pkg in ("thimsy-sdl2", "thimsy-sdl3"):
            mk = (LINUX / "package" / pkg / (pkg + ".mk")).read_text(encoding="utf-8")
            self.assertIn("$(if $(BR2_PACKAGE_HAS_LIBUDEV),libudev)", mk)
            self.assertIn("-DSDL_LIBUDEV=$(if $(BR2_PACKAGE_HAS_LIBUDEV),ON,OFF)", mk)
        self.assertIn("libudev", lp.Recipe(LINUX / "package/retroarch/retroarch.mk").vars["RETROARCH_DEPENDENCIES"].split())

    def test_only_the_browser_brings_icu_into_a_program(self):
        # Buildroot gives ICU to libxml2 (libarchive) and libpsl (libcurl) because the browser selects it;
        # external.mk takes it out of both, after Buildroot's recipes and with the option that wins, the last.
        text = re.sub(r"(?m)^[ \t]*#.*$", "", (LINUX / "external.mk").read_text(encoding="utf-8"))
        self.assertRegex(text, r"(?m)^LIBXML2_CONF_OPTS \+= --without-icu$")
        self.assertRegex(text, r"(?m)^LIBPSL_CONF_OPTS \+= -Druntime=no$")
        # Their dependencies stay Buildroot's, and the browser names ICU itself.
        self.assertNotRegex(text, r"(LIBXML2|LIBPSL)_DEPENDENCIES")
        wpe = (LINUX / "gpl/package/thimsy-wpewebkit/thimsy-wpewebkit.mk").read_text(encoding="utf-8")
        self.assertRegex(wpe, r"\bicu\b")

    def test_the_fonts_pack_is_made_from_the_images_fonts(self):
        """nano/fontpack: made after thimsy-fonts and thimsy-data have installed the fonts, by a program for the
        build machine, into the folder Nano reads; its license is OFL-1.1, as the fonts' own."""
        mk = (LINUX / "package/thimsy-nano/thimsy-nano.mk").read_text(encoding="utf-8")
        both = "ifeq ($(BR2_PACKAGE_THIMSY_FONTS)$(BR2_PACKAGE_THIMSY_DATA),yy)"
        self.assertIn(both, mk)
        deps = (LINUX / "package/thimsy-nano/deps.d/fonts.mk").read_text(encoding="utf-8")
        self.assertIn(both + "\nTHIMSY_NANO_DEPENDENCIES += host-freetype thimsy-fonts thimsy-data\nendif", deps)
        self.assertIn("THIMSY_NANO_POST_INSTALL_TARGET_HOOKS += THIMSY_NANO_INSTALL_FONTPACK", mk)
        body = mk[mk.index("define THIMSY_NANO_INSTALL_FONTPACK"):]
        body = body[:body.index("endef")]
        self.assertIn('CXX="$(HOSTCXX)"', body)
        header = (REPO / "nano/NanoFontIndex.h").read_text(encoding="utf-8")
        folder = re.search(r'kPackFolder = "([^"]+)"', header).group(1)
        self.assertIn("$(@D)/fontpack-host/out/* $(TARGET_DIR)/usr/share/thimsy/system/etc/%s/" % folder, body)
        fonts = (LINUX / "package/thimsy-fonts/thimsy-fonts.mk").read_text(encoding="utf-8")
        self.assertIn("$(TARGET_DIR)" + re.search(r"^THIMSY_FONTS_INSTALL_DIR = (\S+)$", fonts, re.M).group(1) + " ", body)
        v = lp.Recipe(LINUX / "package/thimsy-nano/thimsy-nano.mk").vars
        self.assertIn("OFL-1.1", v["THIMSY_NANO_LICENSE"])
        self.assertIn("fontpack/OFL.txt", v["THIMSY_NANO_LICENSE_FILES"].split())
        self.assertIn("noto-cjk/LICENSE", fonts[fonts.index("THIMSY_FONTS_LICENSE_FILES"):].split("\n")[0])

    def test_a_font_that_is_not_there_has_a_stand_in(self):
        """FONTS-19, FONTS-20: each family etc/fonts/local.conf names is a font thimsy-fonts installs, Roboto stands
        last for all others (YouTube ended the browser without it), and the monospaced ones are bound "same"."""
        import xml.etree.ElementTree as ET
        root = ET.parse(LINUX / "board/common/rootfs-overlay/etc/fonts/local.conf").getroot()
        fonts = (LINUX / "package/thimsy-fonts/thimsy-fonts.mk").read_text(encoding="utf-8")
        target = fonts[fonts.index("define THIMSY_FONTS_INSTALL_TARGET_CMDS"):]
        files = {"Roboto": "Roboto-Regular.ttf", "DejaVu Sans Mono": "DejaVuSansMono.ttf"}
        stands = {}
        for m in root.findall("match"):
            test, edit = m.find("test/string"), m.find("edit")
            stands[test.text if test is not None else None] = (
                edit.find("string").text, edit.get("mode"), edit.get("binding"))
        self.assertEqual(stands, {"monospace": ("DejaVu Sans Mono", "prepend", "same"),
                                  "Noto Sans Mono": ("DejaVu Sans Mono", "prepend", "same"),
                                  None: ("Roboto", "append_last", "weak")})
        for family, _, _ in stands.values():
            self.assertIn(",%s)" % files[family], target)

    def test_the_libraries_nano_loads_later_are_checked_in_the_image(self):
        mk = (LINUX / "package/thimsy-nano/thimsy-nano.mk").read_text(encoding="utf-8")
        self.assertIn("THIMSY_NANO_POST_INSTALL_TARGET_HOOKS += THIMSY_NANO_CHECK_LAZY_LIBS", mk)
        body = mk[mk.index("define THIMSY_NANO_CHECK_LAZY_LIBS"):]
        body = body[:body.index("endef")].split("\n", 1)[1].replace("\t@", "").replace("$$", "\0")
        sh = shutil.which("sh")
        if sh is None:
            self.skipTest("no sh")
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "b/lazy").mkdir(parents=True)
            (root / "t/usr/lib").mkdir(parents=True)
            script = body.replace("$(@D)", "b").replace("$(TARGET_DIR)", "t").replace("\0", "$")

            def run(header):
                (root / "b/lazy/NanoLazySonames.gen.h").write_text(header, encoding="utf-8", newline="\n")
                r = subprocess.run([sh, "-c", script], cwd=d, stdout=subprocess.PIPE, universal_newlines=True)
                return r.returncode, r.stdout
            two = '#define NANO_LAZY_SONAME_CURL "libcurl.so.4"\n#define NANO_LAZY_SONAME_GIF "libgif.so.7"\n'
            (root / "t/usr/lib/libcurl.so.4").write_text("")
            code, out = run(two)
            self.assertEqual(code, 1)
            self.assertIn("libgif.so.7", out)
            (root / "t/usr/lib/libgif.so.7").write_text("")
            self.assertEqual(run(two), (0, ""))
            self.assertEqual(run("// none\n")[0], 1)

    def test_the_gptokeyb_recipes_install_from_their_build_folder(self):
        # gptokeyb (v1) is pinned to the commit PortMaster's tree pointed
        # at (its recipe says which and when), not to a tag: the exact
        # recorded commit, so a silent pin change fails here.
        version = lp.Recipe(LINUX / "package/thimsy-gptokeyb/thimsy-gptokeyb.mk").vars["THIMSY_GPTOKEYB_VERSION"]
        self.assertEqual(version, "5b1284e1502548d476aa38e5979b0a8f48cb7b94")
        for pkg in ("thimsy-gptokeyb", "thimsy-gptokeyb2"):
            prefix = lp.prefix_of(pkg)
            text = (LINUX / "package" / pkg / (pkg + ".mk")).read_text(encoding="utf-8")
            install = text[text.index("define %s_INSTALL_TARGET_CMDS" % prefix):]
            install = install[:install.index("endef")]
            sources = re.findall(r"\$\(INSTALL\) -D -m 0755 (\S+)", install)
            self.assertTrue(sources, pkg)
            for src in sources:
                self.assertTrue(src.startswith("$(%s_BUILDDIR)/" % prefix), (pkg, src))

    @unittest.skipUnless(os.environ.get("THIMSY_BUILDROOT"), "THIMSY_BUILDROOT is not set")
    def test_buildroot_check_package(self):
        rep = lp.Report()
        lp.check_package_tool(rep, LINUX, Path(os.environ["THIMSY_BUILDROOT"]))
        self.assertEqual(rep.errors, [])

    def test_retroarch_asks_for_the_libudev_the_image_has(self):
        # libudev-zero sets HAS_LIBUDEV, not HAS_UDEV: with the latter, make
        # defconfig dropped RetroArch and every core from each tier.
        d = LINUX / "package" / "retroarch"
        cfg = (d / "Config.in").read_text(encoding="utf-8")
        self.assertIn("depends on BR2_PACKAGE_HAS_LIBUDEV", cfg)
        self.assertNotIn("BR2_PACKAGE_HAS_UDEV", cfg)
        deps = re.search(r"RETROARCH_DEPENDENCIES = ((?:.*\\\n)*.*)", (d / "retroarch.mk").read_text(encoding="utf-8"))
        self.assertIn("libudev", deps.group(1).split())
        self.assertNotIn("udev", deps.group(1).split())


class BuildDirRule(unittest.TestCase):
    """hard_coded_build_dir on scratch recipes."""

    def recipe(self, text: str) -> list:
        with tempfile.TemporaryDirectory() as tmp:
            mk = Path(tmp) / "foo" / "foo.mk"
            mk.parent.mkdir()
            mk.write_text(textwrap.dedent(text), encoding="utf-8")
            return hard_coded_build_dir(mk)

    def test_a_hard_coded_folder_is_reported(self):
        found = self.recipe("""\
            FOO_VERSION = 1
            define FOO_INSTALL_TARGET_CMDS
            \t$(INSTALL) -D -m 0755 $(@D)/buildroot-build/foo $(TARGET_DIR)/usr/bin/foo
            endef
            $(eval $(cmake-package))
            """)
        self.assertEqual(len(found), 1, found)
        self.assertTrue(found[0].startswith("foo/foo.mk:3: "), found)

    def test_the_build_folder_variable_and_comments_pass(self):
        self.assertEqual(self.recipe("""\
            # not $(@D)/buildroot-build: cmake-package builds in the source folder
            define FOO_INSTALL_TARGET_CMDS
            \t$(INSTALL) -D -m 0755 $(FOO_BUILDDIR)/foo $(TARGET_DIR)/usr/bin/foo
            endef
            """), [])

    def test_a_recipe_that_asks_for_the_folder_may_name_it(self):
        self.assertEqual(self.recipe("""\
            FOO_SUPPORTS_IN_SOURCE_BUILD = NO
            define FOO_INSTALL_TARGET_CMDS
            \t$(INSTALL) -D -m 0755 $(@D)/buildroot-build/foo $(TARGET_DIR)/usr/bin/foo
            endef
            """), [])


class ScratchLint(unittest.TestCase):
    """Lint rules on a small tree written for each test."""

    MK = textwrap.dedent("""\
        ################################################################################
        #
        # {name}
        #
        ################################################################################

        {P}_VERSION = 1.0
        {P}_SITE = https://example.org
        {P}_LICENSE = MIT
        {P}_LICENSE_FILES = COPYING

        $(eval $(generic-package))
        """)

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="thimsy-lint-"))
        self.addCleanup(shutil.rmtree, str(self.dir), True)
        self.linux = self.dir / "linux"
        self.write("linux/Config.in", 'source "$BR2_EXTERNAL_THIMSY_PATH/package/Config.in"\n'
                                      'source "$BR2_EXTERNAL_THIMSY_PATH/gpl/package/Config.in"\n')
        self.write("linux/gpl/package/Config.in", 'menu "x"\nendmenu\n')
        self.write("linux/package/libretro/libretro.mk", "# macro\n")
        self.pkgs = []
        self.add("thimsy-foo")

    def write(self, rel, text):
        p = self.dir / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        with open(str(p), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)

    def add(self, name, mk=None, hash_text="sha256  %s  foo-1.0.tar.gz\n" % ("0" * 64), config=None):
        P = lp.prefix_of(name)
        self.pkgs.append(name)
        self.write("linux/package/Config.in", "".join(
            'source "$BR2_EXTERNAL_THIMSY_PATH/package/%s/Config.in"\n' % n for n in self.pkgs))
        self.write("linux/package/%s/Config.in" % name,
                   config if config is not None else 'config BR2_PACKAGE_%s\n\tbool "%s"\n' % (P, name))
        self.write("linux/package/%s/%s.mk" % (name, name), mk or self.MK.format(name=name, P=P))
        if hash_text is not None:
            self.write("linux/package/%s/%s.hash" % (name, name), hash_text)

    def lint(self):
        return lp.lint(self.linux, self.dir)

    def test_clean(self):
        rep = self.lint()
        self.assertEqual(rep.errors, [])
        self.assertEqual(rep.pending, [])

    def test_missing_fields_and_bad_prefix(self):
        self.add("thimsy-bar", mk=textwrap.dedent("""\
            ################################################################################
            #
            # thimsy-bar
            #
            ################################################################################

            THIMSY_BAR_VERSION = 1.0
            FOO_SITE = x

            $(eval $(generic-package))
            """))
        errors = "\n".join(self.lint().errors)
        self.assertIn("THIMSY_BAR_SITE is not set", errors)
        self.assertIn("THIMSY_BAR_LICENSE_FILES is not set", errors)
        self.assertIn("FOO_SITE is not THIMSY_BAR_...", errors)

    def test_a_variable_set_twice_is_an_error(self):
        # make takes the last value; the lint and the tests of the real recipes read the first.
        self.add("thimsy-bar", mk=self.MK.format(name="thimsy-bar", P="THIMSY_BAR").replace(
            "$(eval", "THIMSY_BAR_SITE = http://example.net\nTHIMSY_BAR_LICENSE_FILES += NOTICE\n\n$(eval"))
        self.assertEqual(self.lint().errors, ["package/thimsy-bar/thimsy-bar.mk:12: THIMSY_BAR_SITE is set a second "
                                              "time; make takes this value, not the first"])
        # The branches of an ifeq are apart.
        self.add("thimsy-bar", mk=self.MK.format(name="thimsy-bar", P="THIMSY_BAR").replace(
            "$(eval", "ifeq ($(BR2_X),y)\nTHIMSY_BAR_CONF_OPTS = a\nelse\nTHIMSY_BAR_CONF_OPTS = b\nendif\n\n$(eval"))
        self.assertEqual(self.lint().errors, [])

    def test_a_recipe_without_a_menu_entry_is_an_error(self):
        for base in ("package", "gpl/package"):
            self.write("linux/%s/thimsy-bar/thimsy-bar.mk" % base, self.MK.format(name="thimsy-bar", P="THIMSY_BAR"))
        self.assertEqual(self.lint().errors, [
            "%s/thimsy-bar/thimsy-bar.mk: no Config.in beside it, so no menu has the package" % base
            for base in ("package", "gpl/package")])

    def test_a_file_outside_the_package_is_an_error(self):
        self.add("thimsy-bar", mk=self.MK.format(name="thimsy-bar", P="THIMSY_BAR").replace(
            "= COPYING", "= COPYING ../../etc/passwd"),
            hash_text="sha256  %s  bar-1.0.tar.gz\nsha256  %s  ../../x\n# sha256  <hash>  /etc/hostname\n"
                      % ("0" * 64, "1" * 64))
        errors = "\n".join(self.lint().errors)
        self.assertIn("thimsy-bar.mk: licence file ../../etc/passwd is outside the source", errors)
        self.assertIn("thimsy-bar.hash:2: ../../x is outside the package's folders", errors)
        self.assertIn("thimsy-bar.hash: /etc/hostname is outside the package's folders", errors)

    def test_two_hashes_for_one_file_are_an_error(self):
        line = "sha256  %s  bar-1.0.tar.gz\n"
        self.add("thimsy-bar", hash_text=line % ("0" * 64) + line % ("0" * 64) + "md5  %s  bar-1.0.tar.gz\n" % ("2" * 32))
        self.assertEqual(self.lint().errors, [])
        self.add("thimsy-bar", hash_text=line % ("0" * 64) + line % ("1" * 64))
        self.assertIn("thimsy-bar.hash:2: a second, different sha256 for bar-1.0.tar.gz", "\n".join(self.lint().errors))

    def test_a_name_buildroot_sets_itself_is_an_error(self):
        # thimsy-fonts and retroarch-joypad-autoconfig kept their install folder in <PKG>_DIR, which
        # Buildroot sets to the build folder: both installed under it and the first build stopped.
        self.add("thimsy-bar", mk=self.MK.format(name="thimsy-bar", P="THIMSY_BAR").replace(
            "$(eval", "THIMSY_BAR_DIR = /usr/share/bar\nTHIMSY_BAR_INSTALL_DIR = /usr/share/bar\n\n$(eval"))
        errors = self.lint().errors
        self.assertEqual(len([e for e in errors if "is Buildroot's own" in e]), 1, errors)
        self.assertIn("THIMSY_BAR_DIR is Buildroot's own", "\n".join(errors))

    def test_an_included_makefile_is_an_error(self):
        # BUILD-14 review: generic-package takes the package's name and folder from the last
        # makefile read, so thimsy-firmware's include of generated/rk3566/firmware.mk defined a
        # package "rk3566"; $(eval $(file <...)) reads a file without that.
        self.add("thimsy-bar", mk=textwrap.dedent("""\
            ################################################################################
            #
            # thimsy-bar
            #
            ################################################################################

            include $(BR2_EXTERNAL_THIMSY_PATH)/generated/rk3566/firmware.mk
            -include $(BR2_EXTERNAL_THIMSY_PATH)/package/thimsy-bar/deps.d/x.mk
            THIMSY_BAR_VERSION = 1.0
            THIMSY_BAR_SITE = https://example.org
            THIMSY_BAR_LICENSE = MIT
            THIMSY_BAR_LICENSE_FILES = COPYING

            $(eval $(generic-package))
            """))
        self.add("thimsy-baz", mk=textwrap.dedent("""\
            ################################################################################
            #
            # thimsy-baz
            #
            ################################################################################

            $(eval $(file <$(BR2_EXTERNAL_THIMSY_PATH)/generated/rk3566/firmware.mk))
            $(foreach f,$(sort $(wildcard $(BR2_EXTERNAL_THIMSY_PATH)/x/*.mk)),$(eval $(file <$(f))))
            THIMSY_BAZ_VERSION = 1.0
            THIMSY_BAZ_SITE = https://example.org
            THIMSY_BAZ_LICENSE = MIT
            THIMSY_BAZ_LICENSE_FILES = COPYING

            $(eval $(generic-package))
            """))
        errors = self.lint().errors
        self.assertEqual(len([e for e in errors if "thimsy-bar.mk:7: includes a makefile" in e]), 1, errors)
        self.assertEqual(len([e for e in errors if "thimsy-bar.mk:8: includes a makefile" in e]), 1, errors)
        self.assertEqual([e for e in errors if "thimsy-baz" in e], [])

    def test_an_apostrophe_in_the_licence_is_an_error(self):
        # legal-info echoes the licence inside single quotes (pkg-utils.mk's legal-manifest)
        self.add("thimsy-bar", mk=self.MK.format(name="thimsy-bar", P="THIMSY_BAR").replace(
            "THIMSY_BAR_LICENSE = MIT", "THIMSY_BAR_LICENSE = MIT (Nano's headers)"))
        errors = self.lint().errors
        self.assertEqual([e for e in errors if "apostrophe" in e],
                         ["package/thimsy-bar/thimsy-bar.mk: THIMSY_BAR_LICENSE has an apostrophe, "
                          "which ends legal-info's single-quoted echo (pkg-utils.mk's legal-manifest)"])

    def test_the_tree_has_no_include_and_no_apostrophe_in_a_licence(self):
        rep = lp.lint(LINUX, None)
        self.assertEqual([e for e in rep.errors if "includes a makefile" in e or "apostrophe" in e], [])

    def test_header_eval_and_sourcing(self):
        P = "THIMSY_BAR"
        self.add("thimsy-bar", mk=self.MK.format(name="wrong", P=P).replace(
            "$(eval $(generic-package))", "$(eval $(made-up-package))"))
        self.write("linux/package/thimsy-baz/Config.in", 'config BR2_PACKAGE_THIMSY_BAZ\n\tbool "baz"\n')
        errors = "\n".join(self.lint().errors)
        self.assertIn("header block naming thimsy-bar", errors)
        self.assertIn("exactly one $(eval", errors)
        self.assertIn("package/thimsy-baz/Config.in is not sourced", errors)
        self.assertIn("thimsy-baz.mk is missing", errors)

    def test_symbol_must_exist(self):
        self.add("thimsy-bar", config='config BR2_PACKAGE_THIMSY_OTHER\n\tbool "x"\n')
        self.assertIn("does not define BR2_PACKAGE_THIMSY_BAR", "\n".join(self.lint().errors))

    def test_hash_files(self):
        self.add("thimsy-bar", hash_text=None)
        self.add("thimsy-baz", hash_text="sha256  abc  foo.tar.gz\n")
        self.add("thimsy-qux", hash_text="# nothing yet\n")
        rep = self.lint()
        errors = "\n".join(rep.errors)
        self.assertIn("thimsy-bar/thimsy-bar.hash is missing", errors)
        self.assertIn("sha256 hash must be 64", errors)
        self.assertIn("thimsy-qux: thimsy-qux.hash has no hash yet", "\n".join(rep.pending))

    def test_version_folders_hash_files(self):
        """A recipe with two versions keeps a hash file per version (CU-W40-A4-2)."""
        mk = self.MK.format(name="thimsy-bar", P="THIMSY_BAR").replace(
            "THIMSY_BAR_VERSION = 1.0\n",
            "ifeq ($(BR2_X),y)\nTHIMSY_BAR_VERSION = 1.0\nelse\nTHIMSY_BAR_VERSION = 2.0\nendif\n")
        self.add("thimsy-bar", mk=mk, hash_text=None)
        good = "sha256  %s  bar.tar.gz\n" % ("1" * 64)
        self.write("linux/package/thimsy-bar/1.0/thimsy-bar.hash", good)
        self.write("linux/package/thimsy-bar/2.0/thimsy-bar.hash", good + "# sha256  <hash>  COPYING\n")
        rep = self.lint()
        self.assertEqual(rep.errors, [])
        self.assertEqual(rep.pending, ["thimsy-bar: 2.0/thimsy-bar.hash has no hash yet for COPYING "
                                       "(needs the first download)"])
        self.write("linux/package/thimsy-bar/3.0/thimsy-bar.hash", good)
        self.write("linux/package/thimsy-bar/thimsy-bar.hash", good)
        errors = "\n".join(self.lint().errors)
        self.assertIn("3.0 is not a THIMSY_BAR_VERSION", errors)
        self.assertIn("does not read it beside version folders", errors)

    def test_local_and_tarball_sites_take_no_hash(self):
        mk = self.MK.format(name="thimsy-bar", P="THIMSY_BAR").replace(
            "THIMSY_BAR_SITE = https://example.org",
            "THIMSY_BAR_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/x\nTHIMSY_BAR_SITE_METHOD = local").replace(
            "THIMSY_BAR_VERSION = 1.0", "THIMSY_BAR_VERSION = $(or $(THIMSY_GIT_SHA),dev)")
        self.add("thimsy-bar", mk=mk, hash_text=None)
        mk = self.MK.format(name="thimsy-baz", P="THIMSY_BAZ").replace(
            "THIMSY_BAZ_SITE = https://example.org", "THIMSY_BAZ_SITE = $(THIMSY_SRC_DIR)").replace(
            "THIMSY_BAZ_VERSION = 1.0", "THIMSY_BAZ_VERSION = 1.0\nTHIMSY_BAZ_SITE_METHOD = local")
        self.add("thimsy-baz", mk=mk, hash_text="# x\n")
        errors = "\n".join(self.lint().errors)
        self.assertNotIn("thimsy-bar", errors)
        self.assertIn("thimsy-baz.mk: a build.sh tarball package's _VERSION must be $(THIMSY_GIT_SHA)", errors)
        self.assertIn("needs _SITE_METHOD = file", errors)
        self.assertIn("takes no .hash file", errors)

    def test_buildsh_extra_download_takes_extra_downloads_hash(self):
        # yabasanshiro2's shape: an upstream site, plus build.sh's tarball as
        # an extra download. build.sh writes the hash file, so no .hash here
        # and the pinned lines go in extra-downloads.hash (required).
        mk = self.MK.format(name="thimsy-bar", P="THIMSY_BAR").replace(
            "$(eval $(generic-package))",
            "THIMSY_BAR_EXTRA_DOWNLOADS = file://$(THIMSY_SRC_DIR)/bar-$(THIMSY_GIT_SHA).tar.gz\n\n"
            "$(eval $(generic-package))")
        self.add("thimsy-bar", mk=mk, hash_text=None)
        errors = "\n".join(self.lint().errors)
        self.assertIn("extra-downloads.hash is missing", errors)
        self.assertNotIn("thimsy-bar.hash is missing", errors)
        self.write("linux/package/thimsy-bar/extra-downloads.hash",
                   "sha256  %s  bar-1.0.tar.gz\n" % ("0" * 64))
        self.assertEqual(self.lint().errors, [])
        self.write("linux/package/thimsy-bar/thimsy-bar.hash",
                   "sha256  %s  bar-1.0.tar.gz\n" % ("0" * 64))
        self.assertIn("takes no .hash file here", "\n".join(self.lint().errors))

    def test_local_site_is_versioned_by_the_commit(self):
        """build-integration-3: a fixed version would keep a local site's first rsync forever."""
        mk = self.MK.format(name="thimsy-bar", P="THIMSY_BAR").replace(
            "THIMSY_BAR_SITE = https://example.org",
            "THIMSY_BAR_SITE = $(BR2_EXTERNAL_THIMSY_PATH)/src/x\nTHIMSY_BAR_SITE_METHOD = local")
        self.add("thimsy-bar", mk=mk, hash_text=None)
        errors = "\n".join(self.lint().errors)
        self.assertIn("thimsy-bar.mk: a local site in this tree needs a _VERSION of $(THIMSY_GIT_SHA)", errors)

    def core_mk(self, version, site="$(call github,libretro,snes9x,$(LIBRETRO_SNES9X_VERSION))"):
        return textwrap.dedent("""\
            ################################################################################
            #
            # libretro-snes9x
            #
            ################################################################################

            LIBRETRO_SNES9X_VERSION = {v}
            LIBRETRO_SNES9X_SITE = {s}
            LIBRETRO_SNES9X_LICENSE = Snes9x
            LIBRETRO_SNES9X_LICENSE_FILES = LICENSE

            $(eval $(libretro-core-package))
            """).format(v=version, s=site)

    def test_core_without_source_lock_is_pending(self):
        self.add("libretro-snes9x", mk=self.core_mk("TODO"), hash_text=None)
        rep = self.lint()
        self.assertEqual(rep.errors, [])
        self.assertIn("mods/retroarch-cores.src.lock does not exist yet (decision I10): 1 cores have no commit: "
                      "snes9x", rep.pending)

    def test_a_source_lock_it_cannot_read_is_an_error(self):
        self.add("libretro-snes9x", mk=self.core_mk("TODO"), hash_text=None)
        line = "snes9x  https://github.com/libretro/snes9x  %s  s@0\n"
        for text, why in ((line % ("a" * 40) + line % ("b" * 40), ":2: a second line for snes9x"),
                          ("snes9x  %s\n" % ("a" * 40), ":1: not '<core> <repository> <commit> ...'")):
            self.write("mods/retroarch-cores.src.lock", text)
            self.assertIn("mods/retroarch-cores.src.lock" + why, self.lint().errors)
            code, _, err = quiet(lp.sync_cores, self.linux, self.dir)
            self.assertEqual(code, 1)
            self.assertIn(why, err)

    def test_sync_cores_reads_any_spacing(self):
        full = "a" * 40
        self.write("mods/retroarch-cores.src.lock", "snes9x  https://github.com/libretro/snes9x  %s  s@0\n" % full)
        self.add("libretro-snes9x", mk=self.core_mk("TODO").replace("_VERSION = TODO", "_VERSION\t:=TODO"), hash_text=None)
        self.assertEqual(quiet(lp.sync_cores, self.linux, self.dir)[0], 0)
        self.assertIn("\nLIBRETRO_SNES9X_VERSION = %s\n" % full,
                      (self.linux / "package/libretro-snes9x/libretro-snes9x.mk").read_text(encoding="utf-8"))

    def test_core_against_source_lock(self):
        full = "a" * 40
        self.write("mods/retroarch-cores.src.lock",
                   "# x\nsnes9x  https://github.com/libretro/snes9x  %s  snes9x.zip@00\n" % full)
        self.add("libretro-snes9x", mk=self.core_mk("TODO"), hash_text=None)
        self.assertIn("_VERSION is TODO; the lock has", "\n".join(self.lint().pending))
        # --sync-cores writes the commit; the core then passes.
        code, _, _ = quiet(lp.sync_cores, self.linux, self.dir)
        self.assertEqual(code, 0)
        self.write("linux/package/libretro-snes9x/libretro-snes9x.hash",
                   "sha256  %s  libretro-snes9x-%s.tar.gz\n" % ("1" * 64, full))
        rep = self.lint()
        self.assertEqual((rep.errors, rep.pending), ([], []))
        # A different commit or repository is an error.
        self.add("libretro-snes9x", mk=self.core_mk("b" * 40, "https://github.com/someone/snes9x.git"))
        errors = "\n".join(self.lint().errors)
        self.assertIn("is not the source lock's", errors)
        self.assertIn("but the source lock says", errors)

    def test_a_github_site_asks_for_the_recipes_version(self):
        # The download is named after _VERSION, so nothing later sees that it holds another commit.
        full = "a" * 40
        self.write("mods/retroarch-cores.src.lock", "snes9x  https://github.com/libretro/snes9x  %s  s@0\n" % full)
        line = "sha256  %s  libretro-snes9x-%s.tar.gz\n" % ("1" * 64, full)
        for ref, wrong in (("$(LIBRETRO_SNES9X_VERSION)", False), ("v$(LIBRETRO_SNES9X_VERSION)", False),
                           ("b" * 40, True), ("$(LIBRETRO_MGBA_VERSION)", True)):
            with self.subTest(ref):
                self.add("libretro-snes9x", mk=self.core_mk(full, "$(call github,libretro,snes9x,%s)" % ref),
                         hash_text=line)
                self.assertEqual(self.lint().errors, [
                    "package/libretro-snes9x/libretro-snes9x.mk: _SITE's $(call github,...) must ask for "
                    "$(LIBRETRO_SNES9X_VERSION), the version the download is named after"] if wrong else [])

    def test_a_check_package_that_fails_is_an_error(self):
        for body, want in (
                ("", []),
                ("print('package/x/x.mk:3: bad'); sys.exit(1)", ["check-package: package/x/x.mk:3: bad"]),
                ("sys.exit(3)", ["check-package: exit status 3: it said nothing"]),
                ("print('it broke'); sys.exit(1)", ["check-package: exit status 1: it broke"])):
            with self.subTest(body):
                self.write("br/utils/check-package", "import sys\n%s\n" % body)
                rep = lp.Report()
                lp.check_package_tool(rep, self.linux, self.dir / "br")
                self.assertEqual(rep.errors, want)

    def test_short_commit_in_lock_is_pending(self):
        self.write("mods/retroarch-cores.src.lock",
                   "snes9x  https://github.com/libretro/snes9x  short:abc1234  s@0\n")
        self.add("libretro-snes9x", mk=self.core_mk("TODO"), hash_text=None)
        rep = self.lint()
        self.assertEqual(rep.errors, [])
        self.assertIn("short:abc1234, not a full commit", "\n".join(rep.pending))

    def test_pinned_core_needs_a_line_for_its_download(self):
        # BUILD-2: pin_hashes.py fills only lines that exist, so a pinned core's hash file must
        # name the tarball Buildroot makes of that commit: -git4 for a git site.
        full = "c" * 40
        self.write("mods/retroarch-cores.src.lock",
                   "snes9x  https://github.com/libretro/snes9x  %s  s@0\n" % full)
        self.add("libretro-snes9x", mk=self.core_mk(full),
                 hash_text="# sha256  <hash>  libretro-snes9x-%s-git4.tar.gz\n# sha256  <hash>  LICENSE\n" % full)
        self.assertIn("libretro-snes9x.hash has no line for libretro-snes9x-%s.tar.gz, the download of "
                      "_VERSION %s" % (full, full), "\n".join(self.lint().errors))
        self.add("libretro-snes9x", mk=self.core_mk(full),
                 hash_text="# sha256  <hash>  libretro-snes9x-%s.tar.gz\n# sha256  <hash>  LICENSE\n" % full)
        rep = self.lint()
        self.assertEqual(rep.errors, [])
        self.assertIn("libretro-snes9x.hash has no hash yet", "\n".join(rep.pending))
        git_mk = self.core_mk(full, "https://github.com/libretro/snes9x.git").replace(
            "LIBRETRO_SNES9X_LICENSE =", "LIBRETRO_SNES9X_SITE_METHOD = git\nLIBRETRO_SNES9X_LICENSE =")
        self.add("libretro-snes9x", mk=git_mk,
                 hash_text="sha256  %s  libretro-snes9x-%s-git4.tar.gz\n" % ("2" * 64, full))
        self.assertEqual(self.lint().errors, [])

    def with_build_files(self, line, mk):
        """The errors of a snes9x recipe MK beside a build-files.tsv holding LINE."""
        full = "c" * 40
        self.write("mods/retroarch-cores.src.lock",
                   "snes9x  https://github.com/libretro/snes9x  %s  s@0\n" % full)
        self.write("linux/package/libretro/build-files.tsv", "# x\n" + line.replace("COMMIT", full))
        self.add("libretro-snes9x", mk=mk,
                 hash_text="# sha256  <hash>  libretro-snes9x-%s.tar.gz\n" % full)
        return self.lint().errors

    def test_a_makefile_the_pinned_commit_lacks(self):
        # bsnes: the recipe ran Makefile where the source has only GNUmakefile.
        mk = self.core_mk("c" * 40).replace("_LICENSE =", "_SUBDIR = bsnes\nLIBRETRO_SNES9X_LICENSE =", 1)
        line = "snes9x\tCOMMIT\tbsnes\tGNUmakefile\tLICENSE\n"
        self.assertEqual(self.with_build_files(line, mk), [
            "package/libretro-snes9x/libretro-snes9x.mk: bsnes has no Makefile at %s (it has: GNUmakefile)" % ("c" * 40)])
        named = mk.replace("_LICENSE =", "_MAKEFILE = GNUmakefile\nLIBRETRO_SNES9X_LICENSE =", 1)
        self.assertEqual(self.with_build_files(line, named), [])

    def test_a_core_that_moved_to_cmake(self):
        # mGBA: Makefile.libretro is gone from the pinned commit, CMakeLists.txt is there.
        mk = self.core_mk("c" * 40).replace("_LICENSE =", "_MAKEFILE = Makefile.libretro\nLIBRETRO_SNES9X_LICENSE =", 1)
        line = "snes9x\tCOMMIT\t.\tCMakeLists.txt\tLICENSE\n"
        self.assertIn(". has no Makefile.libretro at", "\n".join(self.with_build_files(line, mk)))
        cmake = self.core_mk("c" * 40).replace("$(libretro-core-package)", "$(libretro-cmake-core-package)")
        self.assertEqual(self.with_build_files(line, cmake), [])
        # And the other way round: a CMake recipe of a source with a makefile only.
        self.assertIn(". has no CMakeLists.txt at",
                      "\n".join(self.with_build_files(line.replace("CMakeLists.txt", "Makefile"), cmake)))

    def test_a_folder_the_pinned_commit_lacks(self):
        # FBNeo: the pin was a commit of upstream's, which has no libretro folder.
        mk = self.core_mk("c" * 40).replace("_LICENSE =", "_SUBDIR = src/burner/libretro\nLIBRETRO_SNES9X_LICENSE =", 1)
        self.assertIn("src/burner/libretro has no Makefile at %s (it has: no build file)" % ("c" * 40), "\n".join(
            self.with_build_files("snes9x\tCOMMIT\tsrc/burner/libretro\t-\tLICENSE\n", mk)))

    def test_a_moved_pin_needs_its_build_files_read_again(self):
        mk = self.core_mk("c" * 40)
        self.assertIn("run tools/core_build_files.py", "\n".join(
            self.with_build_files("snes9x\t%s\t.\tMakefile\tLICENSE\n" % ("d" * 40), mk)))
        self.assertIn("core snes9x has no line in package/libretro/build-files.tsv", "\n".join(
            self.with_build_files("mgba\tCOMMIT\t.\tMakefile\tLICENSE\n", mk)))

    def test_a_licence_file_the_pinned_commit_lacks(self):
        self.assertEqual(self.with_build_files("snes9x\tCOMMIT\t.\tMakefile\t-\n", self.core_mk("c" * 40)), [
            "package/libretro-snes9x/libretro-snes9x.mk: licence file LICENSE is not in the source at %s" % ("c" * 40)])

    def melondsds_mk(self, version):
        return textwrap.dedent("""\
            ################################################################################
            #
            # libretro-melondsds
            #
            ################################################################################

            LIBRETRO_MELONDSDS_VERSION = {v}
            LIBRETRO_MELONDSDS_SITE = https://github.com/JesseTG/melonds-ds.git
            LIBRETRO_MELONDSDS_SITE_METHOD = git
            LIBRETRO_MELONDSDS_LICENSE = GPL-3.0
            LIBRETRO_MELONDSDS_LICENSE_FILES = LICENSE

            $(eval $(libretro-cmake-core-package))
            """).format(v=version)

    def test_a_linux_pinned_core_needs_no_lock_line(self):
        # CU-PARITY03-4: melonDS DS is pinned to an upstream release tag's commit in its recipe; a
        # source lock without it is no error, and the core is never pending once pinned.
        full = "c" * 40
        self.write("mods/retroarch-cores.src.lock",
                   "# x\nsnes9x  https://github.com/libretro/snes9x  %s  snes9x.zip@00\n" % ("a" * 40))
        self.add("libretro-melondsds", mk=self.melondsds_mk(full),
                 hash_text="sha256  %s  libretro-melondsds-%s-git4.tar.gz\n" % ("1" * 64, full))
        rep = self.lint()
        self.assertEqual((rep.errors, rep.pending), ([], []))
        # --sync-cores leaves it alone.
        code, _, _ = quiet(lp.sync_cores, self.linux, self.dir)
        self.assertEqual(code, 0)
        self.assertIn("_VERSION = %s" % full,
                      (self.linux / "package/libretro-melondsds/libretro-melondsds.mk").read_text(encoding="utf-8"))

    def test_a_linux_pinned_core_waits_while_todo(self):
        for lock in (None, "# x\n"):
            if lock is not None:
                self.write("mods/retroarch-cores.src.lock", lock)
            self.add("libretro-melondsds", mk=self.melondsds_mk("TODO"), hash_text=None)
            rep = self.lint()
            self.assertEqual(rep.errors, [], lock)
            self.assertIn("libretro-melondsds: _VERSION is TODO (Linux-pinned, CU-PARITY03-4)", rep.pending, lock)
            self.assertNotIn("cores have no commit", "\n".join(rep.pending), lock)

    def test_a_linux_pinned_core_needs_a_full_commit(self):
        self.add("libretro-melondsds", mk=self.melondsds_mk("1.2.0"), hash_text=None)
        self.assertIn("is not a full commit", "\n".join(self.lint().errors))

    def test_core_missing_from_lock(self):
        self.write("mods/retroarch-cores.src.lock", "# empty\n")
        self.add("libretro-snes9x", mk=self.core_mk("TODO"), hash_text=None)
        self.assertIn("core snes9x has no line", "\n".join(self.lint().errors))


class PinHashes(unittest.TestCase):
    """linux/tools/pin_hashes.py fills the hash files' placeholders from a download (W40-A4)."""

    MK = ScratchLint.MK

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="thimsy-pin-"))
        self.addCleanup(shutil.rmtree, str(self.dir), True)
        self.linux = self.dir / "linux"
        self.dl = self.dir / "dl"
        self.build = self.dir / "build"
        self.dl.mkdir()

    def write(self, rel, text):
        p = self.dir / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding="utf-8")
        return p

    def package(self, name, hash_text, folder=""):
        P = lp.prefix_of(name)
        self.write("linux/package/%s/Config.in" % name, 'config BR2_PACKAGE_%s\n\tbool "x"\n' % P)
        self.write("linux/package/%s/%s.mk" % (name, name), self.MK.format(name=name, P=P))
        return self.write("linux/package/%s/%s%s.hash" % (name, folder, name), hash_text)

    def unversioned(self, name):
        """The package's recipe with a version only make can tell (thimsy-firmware's)."""
        mk = self.linux / "package" / name / (name + ".mk")
        mk.write_text(mk.read_text(encoding="utf-8").replace("_VERSION = 1.0", "_VERSION = $(SOME_PIN)"),
                      encoding="utf-8")

    def run_tool(self, *extra):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            rc = pin_hashes.main(["--dl", str(self.dl), "--build", str(self.build),
                                  "--linux", str(self.linux)] + list(extra))
        return rc, out.getvalue()

    @staticmethod
    def digest(text):
        import hashlib
        return hashlib.sha256(text.encode()).hexdigest()

    def test_fills_downloads_and_licence_files(self):
        h = self.package("thimsy-foo", "# TODO(G10): wait for the download.\n"
                         "# One line per file:\n"
                         "# sha256  <hash>  foo-1.0.tar.gz\n"
                         "# sha256  <hash>  sub/COPYING\n")
        self.write("dl/thimsy-foo/foo-1.0.tar.gz", "archive")
        self.write("build/thimsy-foo-1.0/sub/COPYING", "licence")
        rc, out = self.run_tool()
        self.assertEqual(rc, 0, out)
        lines = h.read_text(encoding="utf-8").splitlines()
        self.assertTrue(lines[0].startswith("# Hashed from the downloads on "), lines)
        self.assertNotIn("TODO(G10)", h.read_text(encoding="utf-8"))
        self.assertIn("sha256  %s  foo-1.0.tar.gz" % self.digest("archive"), lines)
        self.assertIn("sha256  %s  sub/COPYING" % self.digest("licence"), lines)
        self.assertEqual(lp.lint(self.linux, None).pending, [])

    def test_a_missing_file_stays_and_the_todo_with_it(self):
        h = self.package("thimsy-foo", "# TODO(G10): wait.\n# sha256  <hash>  foo-1.0.tar.gz\n"
                         "# sha256  <hash>  COPYING\n")
        self.write("dl/thimsy-foo/foo-1.0.tar.gz", "archive")
        rc, out = self.run_tool()
        self.assertEqual(rc, 0)
        text = h.read_text(encoding="utf-8")
        self.assertIn("TODO(G10)", text)
        self.assertIn("# sha256  <hash>  COPYING", text)
        self.assertIn("still waiting: COPYING", out)
        self.assertIn("check its wording", out)

    def test_version_folder_takes_its_own_build_folder(self):
        h = self.package("thimsy-foo", "# sha256  <hash>  COPYING\n", folder="1.0/")
        self.write("build/thimsy-foo-1.0/COPYING", "one")
        self.write("build/thimsy-foo-2.0/COPYING", "two")
        self.assertEqual(self.run_tool()[0], 0)
        self.assertEqual(h.read_text(encoding="utf-8").strip(),
                         "sha256  %s  COPYING" % self.digest("one"))

    def test_a_longer_named_packages_build_folders_are_not_this_ones(self):
        # retroarch beside retroarch-assets and retroarch-joypad-autoconfig: "retroarch-*" takes all
        # three packages' folders, and retroarch's COPYING was never found.
        h = self.package("thimsy-foo", "# TODO(G10): wait.\n# sha256  <hash>  COPYING\n")
        other = self.package("thimsy-foo-assets", "# sha256  <hash>  COPYING\n")
        self.write("build/thimsy-foo-1.0/COPYING", "foo's")
        self.unversioned("thimsy-foo")
        self.unversioned("thimsy-foo-assets")
        self.write("build/thimsy-foo-assets-1.2/COPYING", "the assets'")
        self.write("build/thimsy-foo-assets-extra-3/COPYING", "no package of this tree")
        rc, out = self.run_tool()
        self.assertEqual(rc, 0, out)
        self.assertEqual(h.read_text(encoding="utf-8").splitlines()[1:],
                         ["sha256  %s  COPYING" % self.digest("foo's")])
        self.assertNotIn("TODO(G10)", h.read_text(encoding="utf-8"))
        # thimsy-foo-assets has two folders of its own pattern left, so it still waits.
        self.assertEqual(other.read_text(encoding="utf-8"), "# sha256  <hash>  COPYING\n")

    def test_two_build_folders_of_one_package_stay_ambiguous(self):
        h = self.package("thimsy-foo", "# sha256  <hash>  COPYING\n")
        self.unversioned("thimsy-foo")
        self.package("thimsy-foo-assets", "# sha256  <hash>  NOTHING\n")
        self.write("build/thimsy-foo-1.0/COPYING", "one")
        self.write("build/thimsy-foo-2.0/COPYING", "two")
        rc, out = self.run_tool()
        self.assertEqual(rc, 0)
        self.assertEqual(h.read_text(encoding="utf-8"), "# sha256  <hash>  COPYING\n")
        # Nothing was pinned, and the run still says what waits, why, and what helps.
        self.assertIn("thimsy-foo.hash: still waiting: COPYING (several build folders, thimsy-foo-1.0, "
                      "thimsy-foo-2.0: linux/build.sh --fetch --clean leaves one)", out)
        self.assertIn("thimsy-foo-assets.hash: still waiting: NOTHING\n", out)

    def test_a_raised_version_takes_its_own_folder_beside_the_old_one(self):
        # `make source` leaves build/<package>-<version> for every enabled package, so after a version
        # change a second --fetch found two folders and the licence line stayed a placeholder.
        h = self.package("thimsy-foo", "# sha256  <hash>  COPYING\n")
        self.write("build/thimsy-foo-0.9/COPYING", "the old one")
        self.write("build/thimsy-foo-1.0/COPYING", "the recipe's")
        self.assertEqual(self.run_tool()[0], 0)
        self.assertEqual(h.read_text(encoding="utf-8").strip(),
                         "sha256  %s  COPYING" % self.digest("the recipe's"))
        self.assertEqual(self.run_tool("--check")[0], 0)

    def test_only_the_old_versions_folder_is_neither_pinned_nor_a_mismatch(self):
        # This target no longer enables the package, and an earlier fetch extracted its old version.
        h = self.package("thimsy-foo", "# sha256  <hash>  COPYING\nsha256  %s  LICENSE\n" % self.digest("new"))
        before = h.read_text(encoding="utf-8")
        self.write("build/thimsy-foo-0.9/COPYING", "old")
        self.write("build/thimsy-foo-0.9/LICENSE", "old")
        rc, out = self.run_tool("--check")
        self.assertEqual(rc, 0, out)
        self.assertIn("not checked, no file here: LICENSE\n", out)
        self.assertIn("still waiting: COPYING\n", out)
        self.assertEqual(h.read_text(encoding="utf-8"), before)

    def placeholders(self, *extra):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            rc = pin_hashes.main(["--placeholders", "--linux", str(self.linux)] + list(extra))
        return rc, out.getvalue()

    def test_placeholders_for_the_fetch_run(self):
        # BUILD-4: build.sh --fetch puts the downloads in BR_NO_CHECK_HASH_FOR and extracts the
        # packages with a licence file waiting, of the packages the .config enables.
        self.package("thimsy-foo", "# sha256  <hash>  foo-1.0-git4.tar.gz\n# sha256  <hash>  LICENSE\n"
                     "# sha256  <hash>  sub/COPYING\nsha256  %s  pinned-1.0.tar.gz\n" % ("0" * 64))
        self.package("thimsy-bar", "# sha256  <hash>  bar-2.0.tar.xz\n")
        self.package("thimsy-gone", "# sha256  <hash>  gone-3.0.zip\n")
        self.package("thimsy-host", "# sha256  <hash>  host-4.0.tar.bz2\n# sha256  <hash>  COPYING\n")
        rc, out = self.placeholders()
        self.assertEqual(rc, 0, out)
        rows = [line.split() for line in out.splitlines()]
        self.assertIn(["thimsy-foo", "download", "foo-1.0-git4.tar.gz"], rows)
        self.assertIn(["thimsy-foo", "either", "LICENSE"], rows)
        self.assertIn(["thimsy-foo", "file", "sub/COPYING"], rows)
        self.assertIn(["thimsy-gone", "download", "gone-3.0.zip"], rows)
        self.assertNotIn("pinned-1.0.tar.gz", out)
        config = self.write("output/.config", "BR2_PACKAGE_THIMSY_FOO=y\nBR2_PACKAGE_THIMSY_BAR=y\n"
                            "# BR2_PACKAGE_THIMSY_GONE is not set\nBR2_PACKAGE_HOST_THIMSY_HOST=y\n")
        rc, out = self.placeholders("--config", str(config))
        self.assertEqual(rc, 0, out)
        self.assertEqual(sorted(tuple(line.split()) for line in out.splitlines()), [
            ("thimsy-bar", "download", "bar-2.0.tar.xz"),
            ("thimsy-foo", "download", "foo-1.0-git4.tar.gz"),
            ("thimsy-foo", "either", "LICENSE"),
            ("thimsy-foo", "file", "sub/COPYING"),
            ("thimsy-host", "download", "host-4.0.tar.bz2"),
            ("thimsy-host", "either", "COPYING"),
        ])
        self.assertEqual(self.placeholders("--config", str(self.dir / "none"))[0], 2)

    @unittest.skipUnless(shutil.which("sh"), "needs a POSIX sh")
    def test_a_download_that_is_no_archive_is_fetched_without_its_hash(self):
        # A moved PortMaster list, a firmware file, a font or a patch with its hash line waiting: the
        # fetch run did not exempt it, so Buildroot ended with "No hash found" before the tool ran.
        names = ["ports-2026-12-01.json", "rtl_fw.bin", "Barlow.ttf", "0001-v4l2.patch"]
        h = self.package("thimsy-foo", "".join("# sha256  <hash>  %s\n" % n for n in names))
        self.package("thimsy-bar", "# sha256  <hash>  bar-2.0.tar.xz\n")
        self.package("thimsy-lic", "# sha256  <hash>  docs/COPYING\n# sha256  <hash>  LICENSE\n")
        build_sh = (LINUX / "build.sh").read_text(encoding="utf-8")
        loop = build_sh[build_sh.index('    nocheck="" extract=""\n'):]
        loop = loop[:loop.index("    done </tmp/placeholders\n")] + "    done\n"
        run = subprocess.run([shutil.which("sh"), "-euc", loop + 'echo "$nocheck"; echo "$extract"'],
                             input=self.placeholders()[1].encode(), stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, timeout=60)
        out = run.stdout.decode()
        self.assertEqual(run.returncode, 0, out)
        nocheck, extract = (line.split() for line in out.splitlines())
        self.assertEqual(sorted(nocheck), sorted(names + ["bar-2.0.tar.xz", "LICENSE"]))
        self.assertEqual(extract, ["thimsy-foo-extract", "thimsy-lic-extract"])
        for n in names:
            self.write("dl/thimsy-foo/" + n, n)
        self.assertEqual(self.run_tool("--check")[0], 0)
        self.assertEqual(h.read_text(encoding="utf-8").splitlines(),
                         ["sha256  %s  %s" % (self.digest(n), n) for n in names])

    def test_dl_is_required_without_placeholders(self):
        with contextlib.redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit):
                pin_hashes.main(["--linux", str(self.linux)])
            with self.assertRaises(SystemExit):
                pin_hashes.main(["--dl", str(self.dl), "--config", "x"])

    def test_an_unknown_package_is_an_error(self):
        self.package("thimsy-foo", "sha256  %s  a\n" % ("0" * 64))
        with contextlib.redirect_stderr(io.StringIO()) as err:
            rc = pin_hashes.main(["--linux", str(self.linux), "--dl", str(self.dl), "--check",
                                  "--package", "thimsy-foo", "--package", "thimsy-fooo"])
        self.assertEqual(rc, 2)
        self.assertIn("no package thimsy-fooo", err.getvalue())

    def test_check_finds_a_mismatch_and_dry_run_writes_nothing(self):
        h = self.package("thimsy-foo", "sha256  %s  foo-1.0.tar.gz\n# sha256  <hash>  COPYING\n"
                         % ("0" * 64))
        self.write("dl/foo-1.0.tar.gz", "archive")
        self.write("build/thimsy-foo-1.0/COPYING", "licence")
        before = h.read_text(encoding="utf-8")
        rc, out = self.run_tool("--check", "-n")
        self.assertEqual(rc, 1)
        self.assertIn("foo-1.0.tar.gz does not match", out)
        self.assertEqual(h.read_text(encoding="utf-8"), before)

    def test_check_names_the_files_it_did_not_find(self):
        self.package("thimsy-foo", "sha256  %s  foo-1.0.tar.gz\n" % ("0" * 64))
        rc, out = self.run_tool("--check")
        self.assertEqual(rc, 0)
        self.assertIn("thimsy-foo.hash: not checked, no file here: foo-1.0.tar.gz", out)
        self.assertNotIn("not checked", self.run_tool()[1])

    def test_a_placeholder_outside_the_folders_is_not_read(self):
        h = self.package("thimsy-foo", "# sha256  <hash>  ../secret\n")
        self.write("build/secret", "x")
        (self.build / "thimsy-foo-1.0").mkdir()
        self.assertEqual(self.run_tool()[0], 0)
        self.assertEqual(h.read_text(encoding="utf-8"), "# sha256  <hash>  ../secret\n")


class AssetAllowlist(unittest.TestCase):
    """OA-64 A45 (replacing decision I38's KEEP-only list): thimsy-data installs everything
    committed, except an original ASSETS.md records a replacement for, which the replacement
    takes the place of."""

    @classmethod
    def setUpClass(cls):
        cls.list_path = LINUX / "package" / "thimsy-data" / "assets.list"
        cls.entries = aa.read_list(cls.list_path)
        cls.allow = aa.Allowlist(cls.entries)

    def test_committed_list_is_fresh(self):
        code, _, err = quiet(aa.main, ["--check"])
        self.assertEqual(code, 0, err)

    def test_replaced_originals_are_denied(self):
        # ASSETS.md's recorded replacements: Akrobat (Barlow Semi Condensed), and the Colorful
        # files scripts/colorful_theme.sh replaces (OA-1): Gilroy (Urbanist), Akrobat Bold, quake.webp.
        for path in ("nano_xmb/fonts/akrobat-regular.ttf", "nano_xmb/fonts/akrobat-semibold.ttf",
                     "nano_esde_themes/colorful-simplified-es-de/_inc/systems/images/quake.webp",
                     "nano_esde_themes/colorful-simplified-es-de/_inc/fonts/Gilroy-Bold.ttf",
                     "nano_esde_themes/colorful-simplified-es-de/_inc/fonts/Gilroy-Light.ttf",
                     "nano_esde_themes/colorful-simplified-es-de/_inc/fonts/Akrobat-Bold.ttf"):
            ok, why = self.allow.decide(path)
            self.assertFalse(ok, path)
            self.assertTrue(why.startswith("denied"), (path, why))
            self.assertIn("replaced by", why)

    def test_assets_not_replaced_yet_ship(self):
        # No licence gate (OA-64 A45): REPLACE and ASK rows with no replacement yet ship as they
        # are until replaced (TODO.md): the Rodin fonts, the XMB icons with the PSN logo, the wave
        # captures, the DSi sprites and sounds, the Mirsany font, the boot logo.
        for path in ("nano_xmb/fonts/ps3-rodin-regular.ttf", "nano_xmb/fonts/ps3-rodin-bold.ttf",
                     "nano_xmb/icons/xmb_icon_psn.png", "nano_xmb/icons/xmb_icon_000.png",
                     "nano_xmb/icons/xmb_icon_070.png", "nano_xmb/normalmaps/nmap_069.png",
                     "nano_xmb/wave/wave_geo.bin", "nano_xmb/wave/wave_seq2.bin",
                     "nano_xmb/nds/nds_frame.png", "nano_xmb/nds/nds_ring_35.png",
                     "nano_xmb/nds/dialog_box_blue.png", "nano_xmb/audio/nav_blip.wav",
                     "nano_xmb/audio/menu_ambiance.wav", "nano_xmb/audio/SE02_Cursor.wav",
                     "nano_xmb/nds/dsvec.ttf", "nano_xmb/assets/icon_amb.png", "nano_xmb/boot/logo.svg"):
            ok, why = self.allow.decide(path)
            self.assertTrue(ok, (path, why))

    def test_keep_assets_and_data_are_allowed(self):
        for path in ("nano_xmb/fonts/fontawesome-webfont.ttf", "nano_xmb/icons_retroarch/Nintendo_-_SNES.png",
                     "nano_xmb/icons_ui/wifi.png", "nano_xmb/nds/dsvecnum.ttf", "nano_xmb/globe/earth_day.png",
                     "nano_xmb/audio/minima_ok.wav", "nano_xmb/audio/preview.wav",
                     "nano_esde_assets/help/button_a.svg", "nano_xmb/systemstatus/battery.svg",
                     "gammaos-nano/i18n/fr.json", "nano_xmb/controllers/LICENSE",
                     "nano_xmb/controllers/svg/x.svg", "nano_xmb/daijishou/apf.json"):
            ok, why = self.allow.decide(path)
            self.assertTrue(ok, (path, why))

    def test_the_projects_own_quake_picture_ships(self):
        # keep-sha256: at a denied original's path, exactly this project's picture passes.
        rel = "nano_esde_themes/colorful-simplified-es-de/_inc/systems/images/quake.webp"
        ok, why = self.allow.decide(rel, REPO / "mods/console-pictures/images/quake.webp")
        self.assertTrue(ok, why)
        self.assertFalse(self.allow.decide(rel, REPO / "ASSETS.md")[0])

    def test_anything_else_ships(self):
        # Everything committed ships (OA-64 A45), files ASSETS.md does not list included.
        for path in ("nano_xmb/unknown/x.png", "nano_xmb/icons_retroarch/sub/x.png", "x.png"):
            self.assertTrue(self.allow.decide(path)[0], path)

    def test_lint_keeps_everything_and_denies_every_replaced_original(self):
        rep = lp.Report()
        lp.check_assets(rep, LINUX, REPO, self.list_path)
        self.assertEqual(rep.errors, [])

    def test_install_on_a_fake_export(self):
        tmp = Path(tempfile.mkdtemp(prefix="thimsy-assets-"))
        self.addCleanup(shutil.rmtree, str(tmp), True)
        src, dest = tmp / "src", tmp / "dest"
        files = ["nano_xmb/fonts/ps3-rodin-regular.ttf", "nano_xmb/fonts/fontawesome-webfont.ttf",
                 "nano_xmb/fonts/akrobat-semibold.ttf", "nano_xmb/icons/xmb_icon_psn.png",
                 "nano_xmb/wave/wave_geo.bin", "gammaos-nano/i18n/de.json", "nano_xmb/nds/nds_tile.png",
                 "nano_xmb/nds/nds_sb_wifi.png", "nano_xmb/unlisted.bin", ".stamp_extracted",
                 # What Buildroot keeps in a build directory while it installs (the first image had them).
                 ".applied_patches_list", ".files-list.txt", ".files-list.before", ".files-list-host.before",
                 ".files-list-staging.before", ".files-list-images.before"]
        for f in files:
            p = src / f
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(b"x")
        report = tmp / "report.txt"
        code, _, err = quiet(aa.main, ["install", "--list", str(self.list_path), "--report", str(report),
                                       str(src), str(dest)])
        self.assertEqual(code, 0, err)
        got = sorted(p.relative_to(dest).as_posix() for p in dest.rglob("*") if p.is_file())
        self.assertEqual(got, ["gammaos-nano/i18n/de.json", "nano_xmb/fonts/fontawesome-webfont.ttf",
                               "nano_xmb/fonts/ps3-rodin-regular.ttf", "nano_xmb/icons/xmb_icon_psn.png",
                               "nano_xmb/nds/nds_sb_wifi.png", "nano_xmb/nds/nds_tile.png",
                               "nano_xmb/unlisted.bin", "nano_xmb/wave/wave_geo.bin"])
        text = report.read_text(encoding="utf-8")
        self.assertIn("left out\tnano_xmb/fonts/akrobat-semibold.ttf\tdenied", text)
        self.assertNotIn("left out\tnano_xmb/fonts/ps3-rodin-regular.ttf", text)
        self.assertNotIn("left out\tnano_xmb/unlisted.bin", text)
        self.assertNotIn(".stamp_extracted", text)
        self.assertNotIn(".files-list", text)
        self.assertNotIn(".applied_patches_list", text)


    def fake_export(self, tmp: Path, files) -> Path:
        src = tmp / "src"
        for f in files:
            q = src / f
            q.parent.mkdir(parents=True, exist_ok=True)
            q.write_bytes(b"x")
        return src

    def test_install_replaces_akrobat_with_barlow(self):
        """As mods/50-nano.sh on Android: a denied Akrobat file of the export is installed
        under its name from Barlow, with Barlow's OFL text beside it (gfix)."""
        tmp = Path(tempfile.mkdtemp(prefix="thimsy-assets-"))
        self.addCleanup(shutil.rmtree, str(tmp), True)
        src = self.fake_export(tmp, ["nano_xmb/fonts/akrobat-semibold.ttf",
                                     "nano_xmb/fonts/fontawesome-webfont.ttf"])
        rep = tmp / "barlow"
        rep.mkdir()
        for name in ("BarlowSemiCondensed-Medium.ttf", "BarlowSemiCondensed-SemiBold.ttf", "OFL.txt"):
            (rep / name).write_bytes(name.encode())
        dest, report = tmp / "dest", tmp / "report.txt"
        code, _, err = quiet(aa.main, ["install", "--list", str(self.list_path), "--report", str(report),
                                       "--replacements", str(rep), str(src), str(dest)])
        self.assertEqual(code, 0, err)
        got = {q.relative_to(dest).as_posix(): q.read_bytes() for q in dest.rglob("*") if q.is_file()}
        self.assertEqual(got, {"nano_xmb/fonts/fontawesome-webfont.ttf": b"x",
                               "nano_xmb/fonts/akrobat-semibold.ttf": b"BarlowSemiCondensed-SemiBold.ttf",
                               "nano_xmb/fonts/Barlow-OFL.txt": b"OFL.txt"})
        text = report.read_text(encoding="utf-8")
        self.assertIn("left out\tnano_xmb/fonts/akrobat-semibold.ttf\tdenied", text)
        self.assertIn("replaced\tnano_xmb/fonts/akrobat-semibold.ttf\tBarlowSemiCondensed-SemiBold.ttf", text)
        # Nothing to replace: no Barlow at all, not even its licence.
        src2 = self.fake_export(tmp / "b", ["nano_xmb/fonts/fontawesome-webfont.ttf"])
        code, _, err = quiet(aa.main, ["install", "--list", str(self.list_path), "--replacements", str(rep),
                                       str(src2), str(tmp / "dest2")])
        self.assertEqual(code, 0, err)
        self.assertFalse((tmp / "dest2/nano_xmb/fonts/Barlow-OFL.txt").exists())
        # A replacement that is missing fails the install.
        (rep / "OFL.txt").unlink()
        code, _, err = quiet(aa.main, ["install", "--list", str(self.list_path), "--replacements", str(rep),
                                       str(src), str(tmp / "dest3")])
        self.assertEqual(code, 1)
        self.assertIn("no replacement OFL.txt", err)

    def test_filter_leaves_no_denied_file_and_install_still_replaces(self):
        """security-1: build.sh filters the export before it packs thimsy-data's source tarball,
        which legal-info publishes; the filtered tree has no replaced original, only its name,
        and installing it gives what installing the full export gives. Since OA-64 A45 the rest
        is kept, REPLACE and ASK assets not replaced yet included."""
        tmp = Path(tempfile.mkdtemp(prefix="thimsy-assets-"))
        self.addCleanup(shutil.rmtree, str(tmp), True)
        src = self.fake_export(tmp, ["nano_xmb/fonts/akrobat-semibold.ttf", "nano_xmb/fonts/ps3-rodin-regular.ttf",
                                     "nano_xmb/fonts/fontawesome-webfont.ttf", "nano_xmb/icons/xmb_icon_psn.png",
                                     "nano_xmb/controllers/LICENSE", "nano_xmb/unlisted.bin"])
        filtered = tmp / "filtered"
        code, _, err = quiet(aa.main, ["filter", "--list", str(self.list_path), str(src), str(filtered)])
        self.assertEqual(code, 0, err)
        got = sorted(p.relative_to(filtered).as_posix() for p in filtered.rglob("*") if p.is_file())
        self.assertEqual(got, [aa.LEFT_OUT, "nano_xmb/controllers/LICENSE", "nano_xmb/fonts/fontawesome-webfont.ttf",
                               "nano_xmb/fonts/ps3-rodin-regular.ttf", "nano_xmb/icons/xmb_icon_psn.png",
                               "nano_xmb/unlisted.bin"])
        for rel in got:
            if rel != aa.LEFT_OUT:
                self.assertTrue(self.allow.decide(rel)[0], rel)
        names = (filtered / aa.LEFT_OUT).read_text(encoding="utf-8")
        self.assertIn("nano_xmb/fonts/akrobat-semibold.ttf\tdenied", names)
        # A second filter into the same place is refused, so nothing stale is packed.
        code, _, err = quiet(aa.main, ["filter", "--list", str(self.list_path), str(src), str(filtered)])
        self.assertEqual(code, 1)
        rep = tmp / "barlow"
        rep.mkdir()
        for name in ("BarlowSemiCondensed-Medium.ttf", "BarlowSemiCondensed-SemiBold.ttf", "OFL.txt"):
            (rep / name).write_bytes(name.encode())
        want = {}
        for name, tree in (("full", src), ("filtered", filtered)):
            dest = tmp / ("dest-" + name)
            code, _, err = quiet(aa.main, ["install", "--list", str(self.list_path), "--replacements", str(rep),
                                           str(tree), str(dest)])
            self.assertEqual(code, 0, err)
            want[name] = {q.relative_to(dest).as_posix(): q.read_bytes() for q in dest.rglob("*") if q.is_file()}
        self.assertEqual(want["filtered"], want["full"])
        self.assertEqual(want["filtered"]["nano_xmb/fonts/akrobat-semibold.ttf"], b"BarlowSemiCondensed-SemiBold.ttf")

    def test_build_sh_packs_the_filtered_export(self):
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        export = build.index("export-assets")
        filt = build.index("assets_allowlist.py\" filter")
        pack = build.index('gzip -9n >"$SRC/nano-assets-$SHA.tar.gz"')
        self.assertLess(export, filt)
        self.assertLess(filt, pack)

    def test_build_sh_adds_the_arcade_tables(self):
        """W37-arcade: the Linux image ships Android's arcade tables (arcade_controls_plan.md's
        parity line): build.sh copies mods/buttonmap-arcade's tables and FinalBurn Neo's licence
        into the export's nano_xmb/buttonmap/arcade/ (where /system/etc links) before the filter,
        and refuses fbneo.tsv without its licence (D4)."""
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        export = build.index("export-assets \"$assets/export\"")
        copy = build.index('arcade="$assets/export/nano_xmb/buttonmap/arcade"')
        filt = build.index("assets_allowlist.py\" filter")
        self.assertLess(export, copy)
        self.assertLess(copy, filt)
        self.assertIn("ls-tree --name-only HEAD mods/buttonmap-arcade/", build)
        self.assertIn("*.tsv | LICENSE.*.txt)", build)
        self.assertIn("fbneo.tsv without LICENSE.fbneo.txt", build)
        tables = sorted(p.name for p in (REPO / "mods/buttonmap-arcade").iterdir())
        self.assertIn("fbneo.tsv", tables)
        self.assertIn("LICENSE.fbneo.txt", tables)
        self.assertTrue(self.allow.decide("nano_xmb/buttonmap/arcade/fbneo.tsv")[0])

    def test_build_sh_checks_the_button_maps_files(self):
        """A lost or empty drawing, pad table or arcade table stops the build, as scripts/build.sh does for
        Android's image: HEAD's checker, on the filtered assets, before they are packed."""
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        call = ('  "$PY" -I "$assets/theme-src/scripts/check_buttonmap_assets.py" --arcade "$assets/nano-assets-$SHA" ||\n'
                '    die 1 ')
        self.assertEqual(build.count(call), 1)
        at = build.index(call)
        # Its folder is unpacked from HEAD, with the arcade tables the checker compares with.
        took = re.search(r'archive -o "\$assets/theme-src\.tar" HEAD((?:[^\n\\]|\\\n)*)\n', build).group(1)
        self.assertIn("scripts/check_buttonmap_assets.py mods/buttonmap-arcade", took)
        self.assertLess(build.index('assets_allowlist.py" filter'), at)
        self.assertLess(at, build.index('rm -rf "$assets/export" "$assets/theme-src"'))
        self.assertLess(at, build.index('gzip -9n >"$SRC/nano-assets-$SHA.tar.gz"'))

    def test_source_tarball_carries_the_licence_texts(self):
        """gfix2: thimsy-data's source tarball, which legal-info saves, carries the repository's
        ATTRIBUTION.md, NOTICE and the texts of mods/licenses (at HEAD), and LICENSE_FILES names them there."""
        texts = ["ATTRIBUTION.md", "NOTICE"] + sorted(
            "mods/licenses/" + p.name for p in (REPO / "mods/licenses").iterdir())
        self.assertIn("mods/licenses/FontAwesome-OFL.txt", texts)
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        filt = build.index("assets_allowlist.py\" filter")
        pack = build.index('gzip -9n >"$SRC/nano-assets-$SHA.tar.gz"')
        self.assertIn('for f in ATTRIBUTION.md NOTICE mods/licenses/', build)
        self.assertLess(build.index('git -C "$REPO" show "HEAD:$f"'), filt)
        call = build[filt:pack]
        for f in texts:
            self.assertIn(f, build)
            self.assertIn('--licence "$assets/licences/%s"' % Path(f).name, call)
            self.assertTrue((REPO / f).is_file(), f)
        mk = lp.Recipe(LINUX / "package/thimsy-data/thimsy-data.mk").vars
        files = mk["THIMSY_DATA_LICENSE_FILES"].split()
        for f in texts:
            self.assertIn(aa.LICENCES + "/" + Path(f).name, files)

        tmp = Path(tempfile.mkdtemp(prefix="thimsy-assets-"))
        self.addCleanup(shutil.rmtree, str(tmp), True)
        theme = [f for f in files if f.startswith("nano_esde_themes/")]   # the prepared theme's (OA-1)
        self.assertTrue(theme)
        arcade = [f for f in files if f.startswith("nano_xmb/buttonmap/arcade/")]   # build.sh's (W37-arcade)
        self.assertEqual(arcade, ["nano_xmb/buttonmap/arcade/LICENSE.fbneo.txt"])
        src = self.fake_export(tmp, ["nano_xmb/controllers/LICENSE",
                                     "nano_xmb/fonts/fontawesome-webfont.ttf"] + theme + arcade)
        lic = tmp / "licences"
        lic.mkdir()
        for f in texts:
            (lic / Path(f).name).write_bytes((REPO / f).read_bytes())
        filtered = tmp / "filtered"
        code, _, err = quiet(aa.main, ["filter", "--list", str(self.list_path),
                                       *[a for f in texts for a in ("--licence", str(lic / Path(f).name))],
                                       str(src), str(filtered)])
        self.assertEqual(code, 0, err)
        for f in texts:
            self.assertEqual((filtered / aa.LICENCES / Path(f).name).read_bytes(), (REPO / f).read_bytes())
        # Buildroot's legal-info copies each LICENSE_FILES entry from the extracted source.
        for f in files:
            if not f.startswith(".thimsy-barlow/"):   # copied in at post-extract
                self.assertTrue((filtered / f).is_file(), f)
        # The install leaves them out of the image.
        dest = tmp / "dest"
        code, _, err = quiet(aa.main, ["install", "--list", str(self.list_path), str(filtered), str(dest)])
        self.assertEqual(code, 0, err)
        self.assertFalse(any(aa.LICENCES in p.as_posix() for p in dest.rglob("*")))
        # A missing licence file fails the filter.
        code, _, err = quiet(aa.main, ["filter", "--list", str(self.list_path), "--licence",
                                       str(lic / "MISSING"), str(src), str(tmp / "f2")])
        self.assertEqual(code, 1)
        self.assertIn("no licence file", err)

    def test_replacements_follow_android(self):
        """thimsy-data's Barlow is mods/50-nano.sh's: the same file for each Akrobat path, the
        same commit and the same hashes (scripts/colorful_theme.sh's pins, which 50-nano.sh
        sources); build.sh writes them into thimsy-data's hash file."""
        mod = (REPO / "mods/50-nano.sh").read_text(encoding="utf-8")
        pins = (REPO / "scripts/colorful_theme.sh").read_text(encoding="utf-8")
        self.assertIn('source "$MODS/../scripts/colorful_theme.sh"', mod)
        pairs = re.search(r'for pair in ((?:"[^"]+" ?)+); do', mod).group(1)
        android = {}
        for pair in re.findall(r'"([^"]+)"', pairs):
            old, new = pair.split()
            android["nano_xmb/fonts/" + old] = new
        self.assertEqual(dict(aa.REPLACEMENTS), android)
        self.assertIn('"$xmb_fonts/Barlow-OFL.txt"', mod)
        self.assertEqual(dict(aa.REPLACEMENT_EXTRAS), {"nano_xmb/fonts/Barlow-OFL.txt": "OFL.txt"})
        commit = re.search(r'BARLOW_URL="https://raw\.githubusercontent\.com/jpt/barlow/([0-9a-f]{40})"', pins).group(1)
        android_sha = {os.path.basename(m.group(1)): m.group(2)
                       for m in re.finditer(r'^  "(\S+) ([0-9a-f]{64})"$', pins, re.M)}
        mk = lp.Recipe(LINUX / "package/thimsy-data/thimsy-data.mk").vars
        self.assertEqual(mk["THIMSY_DATA_BARLOW_COMMIT"], commit)
        downloads = [os.path.basename(u) for u in mk["THIMSY_DATA_EXTRA_DOWNLOADS"].split()]
        wanted = sorted({f for _, f in aa.REPLACEMENTS + aa.REPLACEMENT_EXTRAS})
        self.assertEqual(sorted(downloads), wanted)
        hashes = {}
        for line in (LINUX / "package/thimsy-data/extra-downloads.hash").read_text(encoding="utf-8").splitlines():
            if line.strip() and not line.startswith("#"):
                algo, h, name = line.split()
                hashes[name] = h
        for name in wanted:
            self.assertEqual(hashes[name], android_sha[name], name)
        self.assertIn(".thimsy-barlow/OFL.txt", mk["THIMSY_DATA_LICENSE_FILES"].split())
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        self.assertIn('extra-downloads.hash" >>"$SRC/hash/$1/$1.hash"', build)


class AllowlistParsing(unittest.TestCase):
    """assets_allowlist.py's reading of ASSETS.md, on a small table."""

    TABLE = textwrap.dedent("""\
        # Assets

        ## Changes since the audit

        - **Foo is not OFL.** Foo counts as REPLACE.

        ## 1. Theme

        | path | what | verdict |
        |---|---|---|
        | `ps3xmb/fonts/rodin-regular.ttf`, `-bold.ttf` | font | REPLACE |
        | `ps3xmb/fonts/foo-regular.ttf`, `bar.ttf` | fonts | KEEP (verify) |
        | `ps3xmb/icons/i_00..02.png`, `logo.img` | icons | ASK (upstream) |
        | `nano/x/{a,b}/*.svg` | glyphs | KEEP |
        | `nano/t/theme.zip`: `core/fonts/*.otf` | fonts in a zip | KEEP |
        | `theme.zip`: `*/logo.svg` | logos in a zip | ASK |
        | `colorful/_inc/q.webp` | art | REPLACE |
        | `/system/etc/nano_xmb/audio/boot.mp3` | sound | KEEP |
        | `/system/etc/res/charger.png` | not Nano's | KEEP |
        | `ps3xmb/old/x.png` | gone | not installed |
        | `ps3xmb/fonts`, `icons` | overrides | n/a |
        | `colorful/_inc/fonts/Gilroy-Bold.ttf` | font | REPLACE |
        """)

    def test_generate(self):
        mapper = aa.Mapper({"bootscreen/l.svg": "nano_xmb/boot/logo.svg"},
                           {"ps3xmb/fonts": "nano_xmb/fonts", "ps3xmb/i18n": "gammaos-nano/i18n"})
        entries, unmapped = aa.generate(self.TABLE, mapper)
        got = {(e.action, e.pattern) for e in entries}
        # OA-64 A45: REPLACE and ASK rows ship until replaced; only a path REPLACED names is
        # denied ("Foo counts as REPLACE" denies nothing: Foo has no recorded replacement).
        for want in (("keep", aa.EVERYTHING[0]),
                     ("keep", "nano_xmb/fonts/rodin-regular.ttf"), ("keep", "nano_xmb/fonts/rodin-bold.ttf"),
                     ("keep", "nano_xmb/fonts/foo-regular.ttf"), ("keep", "nano_xmb/fonts/bar.ttf"),
                     ("keep", "nano_xmb/icons/i_00.png"), ("keep", "nano_xmb/icons/i_02.png"),
                     ("keep", "x/a/*.svg"), ("keep", "x/b/*.svg"), ("keep", "t/theme.zip"),
                     ("keep", "nano_esde_themes/colorful-simplified-es-de/_inc/q.webp"),
                     ("deny", "nano_esde_themes/colorful-simplified-es-de/_inc/fonts/Gilroy-Bold.ttf"),
                     ("deny", "nano_esde_themes/colorful-simplified-es-de/_inc/fonts/Gilroy-*.ttf"),
                     ("deny", "nano_xmb/fonts/akrobat-*.ttf"),
                     ("keep", "nano_xmb/audio/boot.mp3"), ("keep", "gammaos-nano/i18n/*.json")):
            self.assertIn(want, got)
        # Nothing else is denied, whatever its verdict (every file not denied ships).
        theme = "nano_esde_themes/colorful-simplified-es-de/_inc/"
        self.assertEqual({p for action, p in got if action == "deny"},
                         {theme + "fonts/Gilroy-Bold.ttf", theme + "fonts/Gilroy-*.ttf", theme + "fonts/Akrobat-*.ttf",
                          theme + "systems/images/quake.webp", "nano_xmb/fonts/akrobat-*.ttf"})
        self.assertFalse(any("logo.img" in p for _, p in got))
        self.assertFalse(any("old/x.png" in p for _, p in got))
        self.assertIn("/system/etc/res/charger.png (ASSETS.md:19 KEEP)", unmapped)
        al = aa.Allowlist(entries)
        self.assertTrue(al.decide("nano_xmb/fonts/foo-regular.ttf")[0])
        self.assertTrue(al.decide("nano_xmb/fonts/bar.ttf")[0])
        self.assertTrue(al.decide("nano_xmb/never/listed.png")[0])
        self.assertFalse(al.decide("nano_esde_themes/colorful-simplified-es-de/_inc/fonts/Gilroy-Bold.ttf")[0])

    def test_expand(self):
        self.assertEqual(aa.expand("a_{x,y}_0..2.png"),
                         ["a_x_0.png", "a_x_1.png", "a_x_2.png", "a_y_0.png", "a_y_1.png", "a_y_2.png"])
        self.assertEqual(aa.expand("i_008..010"), ["i_008", "i_009", "i_010"])

    def test_a_file_denied_since_the_last_install_goes(self):
        tmp = Path(tempfile.mkdtemp(prefix="thimsy-assets-"))
        self.addCleanup(shutil.rmtree, str(tmp), True)
        (tmp / "src").mkdir()
        for name in ("a.ttf", "b.ttf"):
            (tmp / "src" / name).write_text(name, encoding="utf-8")
        for text, want in (("keep\t*\tx\n", ["a.ttf", "b.ttf"]), ("keep\t*\tx\ndeny\ta.ttf\ty\n", ["b.ttf"])):
            (tmp / "list").write_text(text, encoding="utf-8")
            code, _, err = quiet(aa.main, ["install", "--list", str(tmp / "list"), str(tmp / "src"), str(tmp / "d")])
            self.assertEqual((code, sorted(p.name for p in (tmp / "d").iterdir())), (0, want), err)

    def test_no_assets_is_an_error(self):
        """A SRC that is missing or empty must stop the build, not make an image without Nano's assets."""
        tmp = Path(tempfile.mkdtemp(prefix="thimsy-assets-"))
        self.addCleanup(shutil.rmtree, str(tmp), True)
        (tmp / "list").write_text("keep\t**/*\tx\n", encoding="utf-8")
        (tmp / "empty" / ".thimsy-licences").mkdir(parents=True)
        (tmp / "empty" / ".thimsy-licences" / "NOTICE").write_text("x", encoding="utf-8")
        for cmd in ("install", "filter"):
            for src in ("missing", "empty"):
                code, _, err = quiet(aa.main, [cmd, "--list", str(tmp / "list"), str(tmp / src),
                                               str(tmp / (cmd + src))])
                self.assertEqual(code, 1, (cmd, src))
                self.assertIn("no assets in", err)

    def test_buildroots_own_files_stay_out_of_the_image(self):
        """SRC is the package's build folder: Buildroot keeps its stamps there and, while the install
        runs, .files-list.before, a list of the whole image with times and inode numbers."""
        tmp = Path(tempfile.mkdtemp(prefix="thimsy-assets-"))
        self.addCleanup(shutil.rmtree, str(tmp), True)
        (tmp / "list").write_text("keep\t**/*\tx\n", encoding="utf-8")
        for name in (".stamp_built", ".files-list.before", ".files-list.txt", "nano_xmb/a.png", "theme/.keep"):
            p = tmp / "src" / name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(name, encoding="utf-8")
        code, _, err = quiet(aa.main, ["install", "--list", str(tmp / "list"), str(tmp / "src"), str(tmp / "d")])
        self.assertEqual(code, 0, err)
        self.assertEqual(sorted(p.relative_to(tmp / "d").as_posix() for p in (tmp / "d").rglob("*") if p.is_file()),
                         ["nano_xmb/a.png", "theme/.keep"])

    def test_install_refuses_symlinks(self):
        tmp = Path(tempfile.mkdtemp(prefix="thimsy-assets-"))
        self.addCleanup(shutil.rmtree, str(tmp), True)
        (tmp / "src").mkdir()
        (tmp / "list").write_text("keep\t*\tx\n", encoding="utf-8")
        try:
            os.symlink(str(tmp / "list"), str(tmp / "src" / "link"))
        except (OSError, NotImplementedError):
            self.skipTest("no symlinks here")
        code, _, err = quiet(aa.main, ["install", "--list", str(tmp / "list"), str(tmp / "src"), str(tmp / "d")])
        self.assertEqual(code, 1)
        self.assertIn("refusing the symlink", err)


class GpuPack(unittest.TestCase):
    """thimsy-gpu-pack's gpu_pack.py on a fake tier root."""

    @classmethod
    def setUpClass(cls):
        cls.gp = load(LINUX / "package" / "thimsy-gpu-pack" / "src" / "gpu_pack.py", "gpu_pack_for_test")

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="thimsy-gpu-"))
        self.addCleanup(shutil.rmtree, str(self.dir), True)
        self.target = self.dir / "target"
        for f in ("usr/lib/dri/panfrost_dri.so", "usr/lib/libgallium-25.1.so", "usr/lib/libEGL.so.1.0.0",
                  "usr/lib/libGLESv2.so.2.0.0", "usr/lib/libgbm.so.1.0.0", "usr/lib/gbm/dri_gbm.so",
                  "usr/share/drirc.d/00-mesa-defaults.conf", "usr/lib/libdrm.so.2", "usr/bin/thimsy-nano",
                  "usr/lib/libEGLfoo/keep.txt"):
            p = self.target / f
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(b"x")
        self.links = False
        try:
            os.symlink("libEGL.so.1.0.0", str(self.target / "usr/lib/libEGL.so.1"))
            self.links = True
        except (OSError, NotImplementedError):
            if os.name != "nt":   # Windows makes them for administrators only
                raise

    def run_pack(self, *args):
        return quiet(self.gp.main, ["--target", str(self.target), "--work", str(self.dir / "work")] + list(args))

    def test_moves_mesa_into_each_pack(self):
        code, out, err = self.run_pack("--driver", "panfrost", "--driver", "swrast")
        self.assertEqual(code, 0, err)
        for d in ("panfrost", "swrast"):
            tree = self.dir / "work" / ("gpu-" + d)
            m = json.loads((tree / "usr/share/thimsy/gpu.json").read_text(encoding="utf-8"))
            self.assertEqual(m["driver"], d)
            self.assertIn("usr/lib/libgallium-25.1.so", m["files"])
            self.assertTrue((tree / "usr/lib/gbm/dri_gbm.so").is_file())
            if self.links:
                self.assertTrue(os.path.islink(str(tree / "usr/lib/libEGL.so.1")))
        swrast = json.loads((self.dir / "work/gpu-swrast/usr/share/thimsy/gpu.json").read_text(encoding="utf-8"))
        self.assertEqual(swrast["env"], {"GALLIUM_DRIVER": "softpipe", "LIBGL_ALWAYS_SOFTWARE": "1"})
        # Gone from the root, with the folders that only held them; the rest stays.
        self.assertFalse((self.target / "usr/lib/dri").exists())
        self.assertFalse((self.target / "usr/lib/libgbm.so.1.0.0").exists())
        self.assertFalse((self.target / "usr/share/drirc.d").exists())
        self.assertTrue((self.target / "usr/lib/libdrm.so.2").is_file())
        self.assertTrue((self.target / "usr/bin/thimsy-nano").is_file())
        self.assertTrue((self.target / "usr/lib/libEGLfoo/keep.txt").is_file())
        # A rebuild that finds the files gone reuses the packs.
        code, out, err = self.run_pack("--driver", "panfrost")
        self.assertEqual(code, 0, err)
        self.assertIn("reusing", out)

    def test_a_reused_pack_gets_this_scripts_environment(self):
        code, _, err = self.run_pack("--driver", "swrast")
        self.assertEqual(code, 0, err)
        path = self.dir / "work/gpu-swrast/usr/share/thimsy/gpu.json"
        now = json.loads(path.read_text(encoding="utf-8"))
        path.write_text(json.dumps(dict(now, env={"GALLIUM_DRIVER": "softpipe"})), encoding="utf-8")
        code, out, err = self.run_pack("--driver", "swrast")
        self.assertEqual(code, 0, err)
        self.assertIn("reusing", out)
        self.assertEqual(json.loads(path.read_text(encoding="utf-8")), now)

    def test_panvk_goes_into_the_pack_and_the_loader_stays(self):
        # D11's amendment (CU-JOEY64-LINUX-9, D25): Mesa's Vulkan driver and its ICD file are the pack's, with no
        # pattern change; the Khronos loader (no underscore in its name) stays in the tier root for every program.
        for f in ("usr/lib/libvulkan_panfrost.so", "usr/share/vulkan/icd.d/panfrost_icd.aarch64.json",
                  "usr/lib/libvulkan.so.1.4.304"):
            p = self.target / f
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(b"x")
        code, _, err = self.run_pack("--driver", "panfrost")
        self.assertEqual(code, 0, err)
        tree = self.dir / "work" / "gpu-panfrost"
        self.assertTrue((tree / "usr/lib/libvulkan_panfrost.so").is_file())
        self.assertTrue((tree / "usr/share/vulkan/icd.d/panfrost_icd.aarch64.json").is_file())
        self.assertFalse((self.target / "usr/lib/libvulkan_panfrost.so").exists())
        self.assertFalse((self.target / "usr/share/vulkan").exists())
        self.assertTrue((self.target / "usr/lib/libvulkan.so.1.4.304").is_file())
        self.assertFalse((tree / "usr/lib/libvulkan.so.1.4.304").exists())
        # No program is told to use it: the pack's environment is unchanged (only joey64-run opts in).
        m = json.loads((tree / "usr/share/thimsy/gpu.json").read_text(encoding="utf-8"))
        self.assertEqual(m["env"], {})

    def test_the_vulkan_registry_is_no_part_of_a_card(self):
        # vulkan-headers installs 14 MB of XML and scripts beside the ICD's folder: not in the pack, and the
        # recipe takes them out of the tier root before it runs the script.
        for f in ("registry/vk.xml", "registry/validusage.json", "registry/reg.py", "icd.d/panfrost_icd.json"):
            p = self.target / "usr/share/vulkan" / f
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(b"x")
        code, _, err = self.run_pack("--driver", "panfrost")
        self.assertEqual(code, 0, err)
        vulkan = self.dir / "work/gpu-panfrost/usr/share/vulkan"
        self.assertEqual([p.name for p in vulkan.iterdir()], ["icd.d"])
        mk = (LINUX / "package/thimsy-gpu-pack/thimsy-gpu-pack.mk").read_text(encoding="utf-8")
        hook = mk[mk.index("define THIMSY_GPU_PACK_FINALIZE"):]
        self.assertLess(hook.index("rm -rf $(TARGET_DIR)/usr/share/vulkan/registry\n"), hook.index("gpu_pack.py"))

    def test_the_packs_libraries_are_stripped(self):
        # Buildroot strips the target after its finalize hooks, when these files have left it.
        lib = self.target / "usr/lib/libgallium-25.1.so"
        lib.write_bytes(b"\x7fELF and symbols")
        calls = []

        def fake_run(cmd, check):
            calls.append(cmd)
            self.assertTrue(check)
            Path(cmd[-1]).write_bytes(b"\x7fELF")
        orig = self.gp.subprocess.run
        self.gp.subprocess.run = fake_run
        try:
            code, _, err = self.run_pack("--driver", "panfrost", "--driver", "swrast", "--strip",
                                         "aarch64-strip --remove-section=.comment")
        finally:
            self.gp.subprocess.run = orig
        self.assertEqual(code, 0, err)
        # ELF files only (every other file of the fake root is text), once per pack, and links are left alone.
        packed = [self.dir / "work" / ("gpu-" + d) / "usr/lib/libgallium-25.1.so" for d in ("panfrost", "swrast")]
        self.assertEqual([c[:-1] for c in calls], [["aarch64-strip", "--remove-section=.comment"]] * 2)
        self.assertEqual([Path(c[-1]) for c in calls], packed)
        for p in packed:
            self.assertEqual(p.read_bytes(), b"\x7fELF")
        mk = (LINUX / "package/thimsy-gpu-pack/thimsy-gpu-pack.mk").read_text(encoding="utf-8")
        self.assertIn('--strip "$(STRIPCMD)" \\\n', mk)

    def test_a_failed_strip_fails_the_build(self):
        (self.target / "usr/lib/libgallium-25.1.so").write_bytes(b"\x7fELF")
        code, _, err = self.run_pack("--driver", "panfrost", "--strip", str(self.dir / "no-such-strip"))
        self.assertEqual(code, 1)
        self.assertIn("stripping gpu-panfrost failed", err)
        self.assertTrue((self.target / "usr/lib/libgallium-25.1.so").is_file())  # nothing was moved

    def test_keep_and_errors(self):
        code, _, err = self.run_pack("--driver", "panfrost", "--keep")
        self.assertEqual(code, 0, err)
        self.assertTrue((self.target / "usr/lib/dri/panfrost_dri.so").is_file())
        self.assertEqual(self.run_pack()[0], 2)
        self.assertEqual(self.run_pack("--driver", "Bad/Name")[0], 2)
        self.assertEqual(self.run_pack("--driver", "x", "--mkfs", "mkfs.erofs")[0], 2)
        shutil.rmtree(str(self.target / "usr/lib"))
        shutil.rmtree(str(self.target / "usr/share"))
        code, _, err = self.run_pack("--driver", "other")
        self.assertEqual(code, 1)
        self.assertIn("no Mesa files", err)

    def test_mkfs_is_called_per_driver(self):
        # subprocess.run stands in for mkfs.erofs and records its arguments.
        calls = []

        def fake_run(cmd, check):
            calls.append(cmd)
            Path(cmd[-2]).write_text("img", encoding="utf-8")
        orig = self.gp.subprocess.run
        self.gp.subprocess.run = fake_run
        try:
            code, _, err = self.run_pack("--driver", "panfrost", "--driver", "swrast", "--out",
                                         str(self.dir / "images"), "--mkfs", "mkfs.erofs", "--epoch", "1700000000")
        finally:
            self.gp.subprocess.run = orig
        self.assertEqual(code, 0, err)
        self.assertEqual(len(calls), 2)
        for call, driver in zip(calls, ("panfrost", "swrast")):
            self.assertIn("-T1700000000", call)
            self.assertIn("--all-root", call)
            self.assertEqual(Path(call[-1]), self.dir / "work" / ("gpu-" + driver))
        self.assertTrue((self.dir / "images/gpu-swrast.erofs").is_file())


    def test_pack_is_unpacked_into_each_card_not_mounted(self):
        """Config.in, gpu_pack.py and card assembly agree: 10-erofs.sh unpacks the family's
        gpu-<driver>.erofs into each card's root; nothing mounts it at boot (gfix)."""
        texts = {p: (LINUX / p).read_text(encoding="utf-8") for p in (
            "package/thimsy-gpu-pack/Config.in", "package/thimsy-gpu-pack/src/gpu_pack.py")}
        for p, text in texts.items():
            flat = " ".join(text.split())
            self.assertNotIn("mounted over", flat, p)
            self.assertIn("10-erofs.sh", flat, p)
        erofs = (LINUX / "board/common/post-image.d/10-erofs.sh").read_text(encoding="utf-8")
        self.assertRegex(erofs, r'fsck\.erofs --extract="\$stage" --overwrite "\$pack"')
        initd = LINUX / "board/common/rootfs-overlay/etc/init.d"
        for f in sorted(initd.rglob("*")):
            if f.is_file():
                self.assertNotIn("gpu-", f.read_text(encoding="utf-8", errors="replace"), f)


def elf64(needed):
    """A minimal little-endian ELF64 shared object whose dynamic section lists NEEDED."""
    strtab = b"\0"
    offs = []
    for n in needed:
        offs.append(len(strtab))
        strtab += n.encode() + b"\0"
    str_off = 64 + 2 * 56
    dyn_off = (str_off + len(strtab) + 7) & ~7
    dyn = b"".join(struct.pack("<qQ", 1, o) for o in offs) + struct.pack("<qQ", 5, str_off) \
        + struct.pack("<qQ", 0, 0)
    total = dyn_off + len(dyn)
    ehdr = struct.pack("<16sHHIQQQIHHHHHH", b"\x7fELF\x02\x01\x01" + b"\0" * 9, 3, 183, 1, 0, 64, 0, 0,
                       64, 56, 2, 0, 0, 0)
    load = struct.pack("<IIQQQQQQ", 1, 5, 0, 0, 0, total, total, 0x1000)
    dynamic = struct.pack("<IIQQQQQQ", 2, 6, dyn_off, dyn_off, dyn_off, len(dyn), len(dyn), 8)
    body = ehdr + load + dynamic + strtab
    return body + b"\0" * (dyn_off - len(body)) + dyn


SHELLS = check_rcs.find_shells()
SH = SHELLS[0] if SHELLS else None

# A tier root as Buildroot leaves it, by package (packages-file-list.txt's "pkg,./path").
BT_TREE = {
    "dbus": {"usr/bin/dbus-daemon": None, "usr/bin/dbus-uuidgen": None, "usr/bin/dbus-send": None,
             "usr/lib/libdbus-1.so.3": None, "etc/dbus-1/system.conf": "conf",
             "usr/share/dbus-1/system.conf": "conf", "usr/libexec/dbus-daemon-launch-helper": None,
             "etc/init.d/S30dbus": "sh"},
    "bluez5_utils": {"usr/libexec/bluetooth/bluetoothd": None, "usr/bin/bluetoothctl": None,
                     "usr/lib/libbluetooth.so.3": None, "etc/dbus-1/system.d/bluetooth.conf": "conf",
                     "etc/bluetooth/main.conf": "conf", "etc/init.d/S40bluetoothd": "sh"},
    "thimsy-btagent": {"usr/bin/thimsy-btagent": None},
    # Bluetooth audio (AUDIO-BT): bluez-alsa with its alsa-lib plugins and ALSA and D-Bus files, its
    # codec libraries, and libthimsy-audioroute, whose thimsy-btaudio goes into the pack (EXTRA)
    # while its routing plugin stays in the root.
    "bluez-alsa": {"usr/bin/bluealsa": None, "usr/bin/bluealsa-aplay": None, "usr/bin/bluealsa-cli": None,
                   "usr/lib/alsa-lib/libasound_module_pcm_bluealsa.so": None,
                   "usr/lib/alsa-lib/libasound_module_ctl_bluealsa.so": None,
                   "etc/alsa/conf.d/20-bluealsa.conf": "conf", "etc/dbus-1/system.d/bluealsa.conf": "conf"},
    "sbc": {"usr/lib/libsbc.so.1": None},
    "libopenaptx": {"usr/lib/libopenaptx.so.0": None},
    "ldacbt": {"usr/lib/libldacBT_enc.so.2": None, "usr/lib/libldacBT_abr.so.2": None},
    "libthimsy-audioroute": {"usr/lib/alsa-lib/libasound_module_pcm_thimsy_route.so": None,
                             "usr/bin/thimsy-btaudio": None},
    "libglib2": {"usr/lib/libglib-2.0.so.0": None},
    "thimsy-nano": {"usr/bin/thimsy-nano": None},
}
NEEDS = {"usr/bin/dbus-daemon": ["libdbus-1.so.3", "libc.so.6"],
         "usr/libexec/bluetooth/bluetoothd": ["libdbus-1.so.3", "libglib-2.0.so.0"],
         "usr/bin/bluetoothctl": ["libglib-2.0.so.0", "libreadline.so.8"],
         "usr/bin/thimsy-btagent": ["libdbus-1.so.3", "libstdc++.so.6", "libc.so.6"],
         "usr/bin/bluealsa": ["libdbus-1.so.3", "libglib-2.0.so.0", "libsbc.so.1", "libopenaptx.so.0",
                              "libldacBT_enc.so.2", "libldacBT_abr.so.2", "libc.so.6"],
         "usr/lib/alsa-lib/libasound_module_pcm_bluealsa.so": ["libdbus-1.so.3", "libasound.so.2"],
         "usr/lib/alsa-lib/libasound_module_ctl_bluealsa.so": ["libdbus-1.so.3", "libasound.so.2"],
         "usr/lib/alsa-lib/libasound_module_pcm_thimsy_route.so": ["libasound.so.2", "libc.so.6"],
         "usr/bin/thimsy-btaudio": ["libasound.so.2", "libc.so.6"],
         "usr/bin/thimsy-nano": ["libdrm.so.2", "libc.so.6"],
         "usr/libexec/dbus-daemon-launch-helper": ["libdbus-1.so.3", "libexpat.so.1"]}
# Listed but not packed: the helper Buildroot's permissions table names stays in the root (makedevs
# fails without it); the recipes' BusyBox boot scripts leave the root and the pack.
BT_KEPT = ("usr/libexec/dbus-daemon-launch-helper",)
BT_BOOT = ("etc/init.d/S30dbus", "etc/init.d/S40bluetoothd")


def bt_packed(pkg):
    return [r for r in BT_TREE[pkg] if r not in BT_KEPT and r not in BT_BOOT]


OTHER = ("etc/init.d/deferred/D35bluetooth", "etc/init.d/deferred/D30net", "var/lib/bluetooth",
         "etc/alsa/conf.d/25-bluealsa.conf", "etc/alsa/conf.d/10-thimsy-default.conf",
         "usr/share/thimsy/features/bluetooth-audio", "usr/share/thimsy/features/factory-reset",
         "etc/dbus-1/system.d/thimsy-nano.conf")
# EXTRA's files in the fixture: the overlay's and the link (OTHER), thimsy-btaudio (BT_TREE).
BT_EXTRA = ["etc/init.d/deferred/D35bluetooth", "var/lib/bluetooth", "etc/alsa/conf.d/25-bluealsa.conf",
            "usr/bin/thimsy-btaudio", "usr/share/thimsy/features/bluetooth-audio",
            "etc/dbus-1/system.d/thimsy-nano.conf"]
BT_PACKAGES = ["dbus", "bluez5_utils", "thimsy-btagent", "bluez-alsa", "sbc", "libopenaptx", "ldacbt"]


def elf64v(needed, needs=(), defs=()):
    """A minimal ELF64 like elf64(), with version needs ((library, name), ...) and version definitions (names)."""
    strtab = b"\0"
    names = {}

    def s(n):
        nonlocal strtab
        if n not in names:
            names[n] = len(strtab)
            strtab += n.encode() + b"\0"
        return names[n]
    for n in needed:
        s(n)
    by_lib = {}
    for lib, ver in needs:
        by_lib.setdefault(lib, []).append(ver)
        s(lib), s(ver)
    for d in defs:
        s(d)
    verneed = b""
    libs = list(by_lib)
    for i, lib in enumerate(libs):
        vers = by_lib[lib]
        nxt = 16 + 16 * len(vers) if i + 1 < len(libs) else 0
        verneed += struct.pack("<HHIII", 1, len(vers), s(lib), 16, nxt)
        for j, v in enumerate(vers):
            verneed += struct.pack("<IHHII", 0, 0, j + 2, s(v), 16 if j + 1 < len(vers) else 0)
    verdef = b""
    for i, d in enumerate(defs):
        verdef += struct.pack("<HHHHIII", 1, 0, i + 1, 1, 0, 20, 28 if i + 1 < len(defs) else 0)
        verdef += struct.pack("<II", s(d), 0)
    str_off = 64 + 2 * 56
    vn_off = (str_off + len(strtab) + 7) & ~7
    vd_off = (vn_off + len(verneed) + 7) & ~7
    dyn_off = (vd_off + len(verdef) + 7) & ~7
    dyn = b"".join(struct.pack("<qQ", 1, names[n]) for n in needed) + struct.pack("<qQ", 5, str_off)
    if needs:
        dyn += struct.pack("<qQ", 0x6FFFFFFE, vn_off) + struct.pack("<qQ", 0x6FFFFFFF, len(libs))
    if defs:
        dyn += struct.pack("<qQ", 0x6FFFFFFC, vd_off) + struct.pack("<qQ", 0x6FFFFFFD, len(defs))
    dyn += struct.pack("<qQ", 0, 0)
    total = dyn_off + len(dyn)
    ehdr = struct.pack("<16sHHIQQQIHHHHHH", b"\x7fELF\x02\x01\x01" + b"\0" * 9, 3, 183, 1, 0, 64, 0, 0,
                       64, 56, 2, 0, 0, 0)
    load = struct.pack("<IIQQQQQQ", 1, 5, 0, 0, 0, total, total, 0x1000)
    dynamic = struct.pack("<IIQQQQQQ", 2, 6, dyn_off, dyn_off, dyn_off, len(dyn), len(dyn), 8)
    out = bytearray(ehdr + load + dynamic + strtab)
    out += b"\0" * (vn_off - len(out)) + verneed
    out += b"\0" * (vd_off - len(out)) + verdef
    out += b"\0" * (dyn_off - len(out)) + dyn
    return bytes(out)


class PortMasterLibraries(unittest.TestCase):
    """thimsy-portmaster: what the release's own binaries take from the image (CU-IMAGE-MEDIA-1)."""

    PKG = LINUX / "package/thimsy-portmaster"
    # liblove-11.5.so's DT_NEEDED at 2026.06.23-0015, less the C library's and the runtime's own three.
    LOVE = ["libSDL2-2.0.so.0", "libfreetype.so.6", "libopenal.so.1", "libz.so.1", "libvorbisfile.so.3",
            "libtheoradec.so.1", "libmpg123.so.0"]

    def test_the_love_runtimes_libraries_are_selected_and_seen_by_the_check(self):
        cfg = (self.PKG / "Config.in").read_text(encoding="utf-8")
        deps = lp.Recipe(self.PKG / "thimsy-portmaster.mk").vars["THIMSY_PORTMASTER_DEPENDENCIES"].split()
        for sym, pkg in (("FREETYPE", "freetype"), ("OPENAL", "openal"), ("ZLIB", "zlib"), ("LIBVORBIS", "libvorbis"),
                         ("LIBTHEORA", "libtheora"), ("MPG123", "mpg123"), ("ALSA_LIB", "alsa-lib"),
                         ("THIMSY_SDL2_IMAGE", "thimsy-sdl2-image"), ("THIMSY_SDL2_TTF", "thimsy-sdl2-ttf")):
            self.assertRegex(cfg, r"(?m)^\tselect BR2_PACKAGE_" + sym + r"(?: #.*)?$")
            self.assertIn(pkg, deps)
        self.assertIn("thimsy-sdl2", deps)
        self.assertIn("host-python3", deps)
        # The downloaded runtimes' (Weston's Xwayland, rlvm, Solarus): selected, and their file names checked.
        libs = lp.Recipe(self.PKG / "thimsy-portmaster.mk").vars["THIMSY_PORTMASTER_RUNTIME_LIBS"].split()
        for pkg, lib in (("bzip2", "libbz2.so.1.0"), ("libmodplug", "libmodplug.so.1"), ("openal", "libopenal.so.1"),
                         ("physfs", "libphysfs.so.1"), ("libsndfile", "libsndfile.so.1"),
                         ("libvorbis", "libvorbis.so.0"), ("libvorbis", "libvorbisfile.so.3")):
            self.assertRegex(cfg, r"(?m)^\tselect BR2_PACKAGE_" + pkg.upper() + r"(?: #.*)?$")
            self.assertIn(pkg, deps)
            self.assertIn(lib, libs)
        for dep in ("BR2_TOOLCHAIN_USES_GLIBC", "BR2_PACKAGE_OPENAL_ARCH_SUPPORTS"):
            self.assertIn("\tdepends on " + dep, cfg)

    def test_the_install_checks_the_release_after_leaving_things_out(self):
        mk = (self.PKG / "thimsy-portmaster.mk").read_text(encoding="utf-8")
        install = mk.split("define THIMSY_PORTMASTER_INSTALL_TARGET_CMDS", 1)[1].split("\nendef", 1)[0]
        link = install.index("ln -sfn libtheoradec.so.2 $(TARGET_DIR)/usr/lib/libtheoradec.so.1")
        check = install.index("tools/elf_deps.py")
        self.assertLess(install.index("THIMSY_PORTMASTER_LEAVE_OUT"), check)
        self.assertLess(install.index("test -e $(TARGET_DIR)/usr/lib/libtheoradec.so.2 ||"), link)
        self.assertLess(link, check)
        self.assertIn("--tree $(TARGET_DIR)/usr/share/thimsy/portmaster/PortMaster --target $(TARGET_DIR)",
                      install[check:])

    def test_a_library_the_love_runtime_needs_and_the_image_lacks_fails(self):
        ed = load(LINUX / "tools" / "elf_deps.py", "elf_deps_for_portmaster_test")
        with tempfile.TemporaryDirectory(prefix="thimsy-love-") as d:
            target = Path(d)
            tree = target / "usr/share/thimsy/portmaster/PortMaster"
            love = tree / "runtimes/love_11.5/libs.aarch64"
            love.mkdir(parents=True)
            (target / "lib").mkdir()
            (target / "usr/lib").mkdir(parents=True)
            (target / "lib/libc.so.6").write_bytes(elf64v([], defs=["libc.so.6", "GLIBC_2.17", "GLIBC_2.44"]))
            (love / "liblove-11.5.so").write_bytes(
                elf64v(self.LOVE + ["libogg.so.0", "libc.so.6"], [("libtheoradec.so.1", "libtheoradec_1.0")]))
            (love / "libogg.so.0").write_bytes(elf64v(["libc.so.6"]))
            for lib in self.LOVE:
                defs = ["libtheoradec.so.2", "libtheoradec_1.0"] if "theora" in lib else []
                (target / "usr/lib" / lib).write_bytes(elf64v(["libc.so.6"], defs=defs))
            args = ["--tree", str(tree), "--target", str(target)]
            code, out, err = quiet(ed.main, args)
            self.assertEqual(code, 0, err)
            for lib in self.LOVE:
                with self.subTest(lib=lib):
                    path = target / "usr/lib" / lib
                    data = path.read_bytes()
                    path.unlink()
                    code, _, err = quiet(ed.main, args)
                    path.write_bytes(data)
                    self.assertEqual(code, 1)
                    self.assertIn("liblove-11.5.so needs %s, which is neither" % lib, err)


class Joey64Package(unittest.TestCase):
    """linux/package/joey64 (CU-JOEY64-LINUX-1, -8) and tools/elf_deps.py, its install's ELF check."""

    @classmethod
    def setUpClass(cls):
        cls.ed = load(LINUX / "tools" / "elf_deps.py", "elf_deps_for_test")

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="thimsy-joey64-"))
        self.addCleanup(shutil.rmtree, str(self.dir), True)
        self.target = self.dir / "target"
        self.tree = self.target / "usr/lib/joey64"
        self.put(self.target / "lib/libc.so.6",
                 elf64v([], defs=["libc.so.6", "GLIBC_2.17", "GLIBC_2.34", "GLIBC_2.40", "GLIBC_PRIVATE"]))
        for lib in ("libm.so.6", "libdl.so.2", "libpthread.so.0"):
            self.put(self.target / "lib" / lib, elf64v(["libc.so.6"]))
        self.put(self.target / "usr/lib/libSDL2-2.0.so.0", elf64v(["libc.so.6"]))
        self.put(self.tree / "jre/lib/libjava.so", elf64v(["libc.so.6", "libjvm.so"], [("libc.so.6", "GLIBC_2.34")]))
        self.put(self.tree / "jre/lib/server/libjvm.so", elf64v(["libc.so.6", "libm.so.6"], [("libc.so.6", "GLIBC_2.17")]))
        self.put(self.tree / "lib/native/libjoey64host.so",
                 elf64v(["libSDL2-2.0.so.0", "libc.so.6"], [("libc.so.6", "GLIBC_2.17"), ("libc.so.6", "GLIBC_2.40")]))
        self.put(self.tree / "share/joey64/VERSION", b"0.2.18\n")

    def put(self, path, data):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def run_check(self):
        return quiet(self.ed.main, ["--tree", str(self.tree), "--target", str(self.target)])

    def test_a_tree_built_for_the_image_passes(self):
        code, out, err = self.run_check()
        self.assertEqual(code, 0, err)
        self.assertIn("3 ELF files checked", out)
        self.assertEqual(self.ed.newest_glibc(str(self.target / "lib/libc.so.6")), (2, 40))
        e = self.ed.parse(str(self.tree / "lib/native/libjoey64host.so"))
        self.assertEqual(e.needed, ["libSDL2-2.0.so.0", "libc.so.6"])
        self.assertEqual(e.version_needs, [("libc.so.6", "GLIBC_2.17"), ("libc.so.6", "GLIBC_2.40")])

    def test_a_library_cut_short_fails(self):
        whole = elf64v(["libc.so.6"], [("libc.so.6", "GLIBC_2.17")])
        self.put(self.tree / "lib/core/mupen64plus_next_libretro.so", whole[:100])
        code, _, err = self.run_check()
        self.assertEqual(code, 2)
        self.assertIn("cut short", err)

    def test_a_newer_glibc_version_fails(self):
        # The tarball built against a newer glibc than the image's: refused at install, not at the first start.
        self.put(self.tree / "lib/core/mupen64plus_next_libretro.so",
                 elf64v(["libc.so.6"], [("libc.so.6", "GLIBC_2.41"), ("libc.so.6", "GLIBC_PRIVATE")]))
        code, _, err = self.run_check()
        self.assertEqual(code, 1)
        self.assertIn("lib/core/mupen64plus_next_libretro.so needs GLIBC_2.41 (from libc.so.6), newer than the "
                      "target's C library (GLIBC_2.40)", err)
        self.assertNotIn("GLIBC_PRIVATE", err)

    def test_a_newer_cxx_library_fails(self):
        self.put(self.target / "usr/lib/libstdc++.so.6",
                 elf64v(["libc.so.6"], defs=["libstdc++.so.6", "GLIBCXX_3.4", "GLIBCXX_3.4.9", "GLIBCXX_3.4.32",
                                             "CXXABI_1.3.14", "CXXABI_TM_1"]))
        lib = self.tree / "lib/native/libskiko.so"
        self.put(lib, elf64v(["libstdc++.so.6"], [("libstdc++.so.6", "GLIBCXX_3.4.9"),
                                                  ("libstdc++.so.6", "CXXABI_1.3.14"),
                                                  ("libstdc++.so.6", "CXXABI_TM_1")]))
        self.assertEqual(self.run_check()[0], 0)
        self.put(lib, elf64v(["libstdc++.so.6"], [("libstdc++.so.6", "GLIBCXX_3.4.33")]))
        code, _, err = self.run_check()
        self.assertEqual(code, 1)
        self.assertIn("lib/native/libskiko.so needs GLIBCXX_3.4.33 (from libstdc++.so.6), newer than the image's "
                      "C++ library (GLIBCXX_3.4.32)", err)
        self.assertEqual(err.count("GLIBCXX_3.4.33"), 1)   # one fault, one line
        # A libstdc++ the tree brings itself counts too.
        self.put(self.tree / "lib/native/libstdc++.so.6", elf64v([], defs=["GLIBCXX_3.4.33"]))
        self.assertEqual(self.run_check()[0], 0)

    def test_a_missing_library_fails(self):
        self.put(self.tree / "lib/native/libvosk.so", elf64v(["libc.so.6", "libatomic.so.1"]))
        code, _, err = self.run_check()
        self.assertEqual(code, 1)
        self.assertIn("lib/native/libvosk.so needs libatomic.so.1, which is neither in the tree nor in the target", err)

    def test_a_library_without_the_needed_version_fails(self):
        # The loader's "version `X' not found". A library that defines no versions is accepted, as the loader does.
        self.put(self.tree / "lib/native/libvideo.so",
                 elf64v(["libtheoradec.so.1", "libc.so.6"], [("libtheoradec.so.1", "libtheoradec_1.0")]))
        self.put(self.target / "usr/lib/libtheoradec.so.1", elf64v([], defs=["libtheoradec.so.2", "libtheoradec_2.0"]))
        code, _, err = self.run_check()
        self.assertEqual(code, 1)
        self.assertIn("lib/native/libvideo.so needs version libtheoradec_1.0 of libtheoradec.so.1", err)
        for defs in (["libtheoradec.so.2", "libtheoradec_1.0"], []):
            self.put(self.target / "usr/lib/libtheoradec.so.1", elf64v(["libc.so.6"], defs=defs))
            self.assertEqual(self.run_check()[0], 0, defs)

    def test_no_c_library_is_a_usage_error(self):
        (self.target / "lib/libc.so.6").unlink()
        code, _, err = self.run_check()
        self.assertEqual(code, 2)

    def test_glibc_version_names(self):
        self.assertEqual(self.ed.glibc_version("GLIBC_2.34"), (2, 34))
        self.assertEqual(self.ed.glibc_version("GLIBC_2.2.5"), (2, 2, 5))
        self.assertIsNone(self.ed.glibc_version("GLIBC_PRIVATE"))
        self.assertIsNone(self.ed.glibc_version("GCC_3.0"))

    def test_recipe(self):
        mk = (LINUX / "package/joey64/joey64.mk").read_text(encoding="utf-8")
        self.assertRegex(mk, r"(?m)^JOEY64_VERSION = [0-9]+\.[0-9]+\.[0-9]+-linux[0-9]+$")
        self.assertIn("JOEY64_SOURCE = joey64-$(JOEY64_VERSION)-linux-aarch64.tar.gz", mk)
        self.assertIn("JOEY64_SITE = https://github.com/KristopherTadlock/Joey64/releases/download/v$(JOEY64_VERSION)", mk)
        self.assertIn("JOEY64_ACTUAL_SOURCE_TARBALL = ", mk)
        self.assertIn("JOEY64_ACTUAL_SOURCE_SITE = $(call github,KristopherTadlock,Joey64,v$(JOEY64_VERSION))", mk)
        self.assertIn("GPL-3.0+ (Joey64)", mk)
        self.assertIn("share/joey64/licenses/joey64.txt", mk)
        self.assertIn("tools/elf_deps.py", mk)
        self.assertIn("ln -sfn ../lib/joey64/bin/joey64 $(TARGET_DIR)/usr/bin/joey64", mk)
        self.assertIn("/usr/share/thimsy/joey64/joey64-run", mk)
        self.assertIn("joey64-seed-$(THIMSY_GIT_SHA).tar.gz", mk)
        self.assertNotRegex(mk, r"(?m)^JOEY64_DEPENDENCIES = .*openjdk")   # the tarball's own trimmed JRE (open question 4)
        # Joey64's own update check stays on in the image (item 12's open question 3): no marker, no flag.
        install = mk.split("define JOEY64_INSTALL_TARGET_CMDS", 1)[1].split("endef", 1)[0]
        self.assertNotIn("update", install.lower())
        # The core's source comes from the same release, for legal-info.
        self.assertRegex(mk, r"(?m)^JOEY64_CORE_VERSION = [0-9a-f]{40}$")
        # So does the trimmed runtime's (GPL-2.0), from the project that built it: the release attaches none.
        extra = mk.split("JOEY64_EXTRA_DOWNLOADS = \\\n", 1)[1].split("\nJOEY64_", 1)[0].replace("\\\n", " ").split()
        self.assertEqual(extra, [
            "joey64-core-$(JOEY64_CORE_VERSION)-source.tar.gz",
            "https://github.com/adoptium/temurin21-binaries/releases/download/"
            "jdk-$(JOEY64_JDK_VERSION)%2B$(JOEY64_JDK_BUILD)/"
            "OpenJDK21U-jdk-sources_$(JOEY64_JDK_VERSION)_$(JOEY64_JDK_BUILD).tar.gz",
            # The fork's own source: its icon is not in the release tarball (CU-APP-ICONS).
            "$(JOEY64_ACTUAL_SOURCE_SITE)/$(JOEY64_ACTUAL_SOURCE_TARBALL)"])
        self.assertNotIn("'", mk.split("JOEY64_LICENSE = ", 1)[1].split("\n#", 1)[0])   # legal-info echoes it in quotes
        cfg = (LINUX / "package/joey64/Config.in").read_text(encoding="utf-8")
        for dep in ("BR2_aarch64", "BR2_TOOLCHAIN_USES_GLIBC", "BR2_INSTALL_LIBSTDCPP", "BR2_PACKAGE_THIMSY_SDL2"):
            self.assertIn("depends on " + dep, cfg)
        self.assertIn('source "$BR2_EXTERNAL_THIMSY_PATH/package/joey64/Config.in"',
                      (LINUX / "package/Config.in").read_text(encoding="utf-8"))
        build = (LINUX / "build.sh").read_text(encoding="utf-8")
        self.assertRegex(build, r"(?m)^archive - joey64-seed mods/joey64$")

    def test_every_file_is_pinned(self):
        # joey64.hash holds the tarball, its three source archives and exactly the licence files the recipe names, one
        # SHA-256 each: a text added on one side only would stop legal-info, or go out unchecked.
        mk = (LINUX / "package/joey64/joey64.mk").read_text(encoding="utf-8")
        version = re.search(r"(?m)^JOEY64_VERSION = (\S+)$", mk).group(1)
        core = re.search(r"(?m)^JOEY64_CORE_VERSION = (\S+)$", mk).group(1)
        jdk = [re.search(r"(?m)^JOEY64_JDK_%s = (\S+)$" % part, mk).group(1) for part in ("VERSION", "BUILD")]
        listed = mk.split("JOEY64_LICENSE_FILES = \\\n", 1)[1].split("\nJOEY64_", 1)[0].replace("\\\n", " ").split()
        pinned = {}
        for line in (LINUX / "package/joey64/joey64.hash").read_text(encoding="utf-8").splitlines():
            if line.startswith("#"):
                self.assertNotIn("<hash>", line)
                continue
            m = re.fullmatch(r"sha256  ([0-9a-f]{64})  (\S+)", line)
            self.assertIsNotNone(m, line)
            self.assertNotIn(m.group(2), pinned)
            pinned[m.group(2)] = m.group(1)
        archives = ["joey64-%s-linux-aarch64.tar.gz" % version, "joey64-%s-source.tar.gz" % version,
                    "joey64-core-%s-source.tar.gz" % core, "OpenJDK21U-jdk-sources_%s_%s.tar.gz" % tuple(jdk)]
        self.assertEqual(len(listed), len(set(listed)))
        self.assertEqual(sorted(pinned), sorted(archives + listed))
        self.assertIn("share/joey64/SOURCE.txt", listed)

    def test_the_wrapper(self):
        run = (LINUX / "package/joey64/joey64-run").read_text(encoding="utf-8")
        self.assertTrue(run.startswith("#!/bin/sh\n# SPDX-License-Identifier: MIT\n"))
        self.assertIn('exec "$ROOT/usr/bin/joey64" "$@"', run)
        self.assertIn("ROOT=${THIMSY_ROOT:-}\n", run)   # the tests' seam; empty on a device
        # PanVK's opt-in on RK3566 only, never in the GPU pack's driver environment.
        self.assertRegex(run, r"rk3566\) PAN_I_WANT_A_BROKEN_VULKAN_DRIVER=1")
        gp = (LINUX / "package/thimsy-gpu-pack/src/gpu_pack.py").read_text(encoding="utf-8")
        self.assertNotIn("PAN_I_WANT", gp)
        # Executable in git (100755), as every launch script.
        out = subprocess.run(["git", "-C", str(REPO), "ls-files", "-s", "linux/package/joey64/joey64-run"],
                             capture_output=True, text=True)
        if (REPO / ".git").exists():   # not in an archive of the tree
            self.assertEqual((out.returncode, out.stdout[:6]), (0, "100755"), out.stderr)


class HakuxPackage(unittest.TestCase):
    """linux/package/hakux (CU-HAKUX-LINUX-1); its ELF check is Joey64Package's elf_deps.py."""

    def test_recipe(self):
        pkg = LINUX / "package/hakux"
        mk = (pkg / "hakux.mk").read_text(encoding="utf-8")
        self.assertRegex(mk, r"(?m)^HAKUX_VERSION = [0-9]+\.[0-9]+\.[0-9]+(-[0-9]+)?$")
        self.assertIn("HAKUX_SITE = https://github.com/KristopherTadlock/hakuX/releases/download/", mk)
        self.assertIn("tools/elf_deps.py", mk)
        self.assertIn("ln -sfn ../lib/hakux/bin/hakux $(TARGET_DIR)/usr/bin/hakux", mk)
        self.assertRegex(mk, r"(?m)^HAKUX_DEPENDENCIES = .*\bvulkan-loader\b")
        self.assertNotRegex(mk, r"(?m)^HAKUX_DEPENDENCIES = .*openjdk")
        # Buildroot's own notes in the build directory stay out of the image, and so does the icon's source.
        self.assertIn(".stamp_* .files-list* .applied_patches_list thimsy-icon.png)", mk)
        # The runtime's source (GPL-2.0) beside the fork's, which has the icon (CU-APP-ICONS).
        extra = mk.split("HAKUX_EXTRA_DOWNLOADS = \\\n", 1)[1].split("\nHAKUX_", 1)[0].replace("\\\n", " ").split()
        self.assertEqual(extra, [
            "https://github.com/adoptium/temurin21-binaries/releases/download/"
            "jdk-$(HAKUX_JDK_VERSION)%2B$(HAKUX_JDK_BUILD)/"
            "OpenJDK21U-jdk-sources_$(HAKUX_JDK_VERSION)_$(HAKUX_JDK_BUILD).tar.gz",
            "$(HAKUX_ACTUAL_SOURCE_SITE)/$(HAKUX_ACTUAL_SOURCE_TARBALL)"])
        self.assertNotIn("'", mk.split("HAKUX_LICENSE = ", 1)[1].split("\nHAKUX_", 1)[0])   # legal-info echoes it in quotes
        cfg = (pkg / "Config.in").read_text(encoding="utf-8")
        for dep in ("BR2_aarch64", "BR2_TOOLCHAIN_USES_GLIBC", "BR2_PACKAGE_THIMSY_SDL2", "BR2_PACKAGE_VULKAN_LOADER"):
            self.assertIn("depends on " + dep, cfg)

    def test_every_file_is_pinned(self):
        # hakux.hash holds the tarball, both source archives and exactly the licence files the recipe names.
        mk = (LINUX / "package/hakux/hakux.mk").read_text(encoding="utf-8")
        version, jdk, build = (re.search(r"(?m)^HAKUX_%s = (\S+)$" % v, mk).group(1)
                               for v in ("VERSION", "JDK_VERSION", "JDK_BUILD"))
        listed = mk.split("HAKUX_LICENSE_FILES = \\\n", 1)[1].split("\nHAKUX_", 1)[0].replace("\\\n", " ").split()
        pinned = {}
        for line in (LINUX / "package/hakux/hakux.hash").read_text(encoding="utf-8").splitlines():
            if line.startswith("#"):
                continue
            m = re.fullmatch(r"sha256  ([0-9a-f]{64})  (\S+)", line)
            self.assertIsNotNone(m, line)
            self.assertNotIn(m.group(2), pinned)
            pinned[m.group(2)] = m.group(1)
        jdk = "OpenJDK21U-jdk-sources_%s_%s.tar.gz" % (jdk, build)
        self.assertEqual(sorted(pinned), sorted(["hakux-%s-linux-aarch64.tar.gz" % version,
                                                 "hakux-%s-source.tar.gz" % version, jdk] + listed))
        self.assertIn("share/hakux/SOURCE.txt", listed)
        # libslirp's licence text is ours to add (the 1.3.0-4 tarball lacks it), byte for byte upstream's.
        self.assertRegex(mk, r"(?m)^HAKUX_POST_EXTRACT_HOOKS \+= HAKUX_ADD_LIBSLIRP_LICENSE$")
        text = (LINUX / "package/hakux/libslirp.txt").read_bytes()
        self.assertEqual(hashlib.sha256(text).hexdigest(), pinned["share/hakux/licenses/libslirp.txt"])
        joey = (LINUX / "package/joey64/joey64.hash").read_text(encoding="utf-8")
        if jdk in joey:   # the same archive while both runtimes are of one Temurin build
            self.assertIn("sha256  %s  %s\n" % (pinned[jdk], jdk), joey)

    def test_the_wrapper(self):
        run = (LINUX / "package/hakux/hakux-run").read_text(encoding="utf-8")
        self.assertRegex(run, r"rk3566\)\s+PAN_I_WANT_A_BROKEN_VULKAN_DRIVER=1")
        out = subprocess.run(["git", "-C", str(REPO), "ls-files", "-s", "linux/package/hakux/hakux-run"],
                             capture_output=True, text=True)
        if out.returncode == 0 and out.stdout:
            self.assertTrue(out.stdout.startswith("100755"), out.stdout)


class PocketNativePackage(unittest.TestCase):
    """linux/package/pocket-native (CU-POCKET-NATIVE-1); its wrapper is test_pocket_native_run.py's."""

    def test_recipe_and_pins(self):
        pkg = LINUX / "package/pocket-native"
        mk = (pkg / "pocket-native.mk").read_text(encoding="utf-8")
        version = re.search(r"(?m)^POCKET_NATIVE_VERSION = (\S+)$", mk).group(1)
        self.assertIn("POCKET_NATIVE_SITE = https://github.com/KristopherTadlock/pocket-native/releases/download/", mk)
        self.assertIn("tools/elf_deps.py", mk)
        # Upstream's scripts for other systems stay out of the image.
        self.assertIn("engine/,run 3ds migrate power)", mk)
        listed = mk.split("POCKET_NATIVE_LICENSE_FILES = \\\n", 1)[1].split("\nPOCKET_NATIVE_", 1)[0]
        listed = listed.replace("\\\n", " ").split()
        pinned = re.findall(r"(?m)^sha256  [0-9a-f]{64}  (\S+)$", (pkg / "pocket-native.hash").read_text(encoding="utf-8"))
        self.assertEqual(sorted(pinned), sorted(["pocket-native-%s-linux-aarch64.tar.gz" % version,
                                                 "pocket-native-%s-source.tar.gz" % version] + listed))


class BtPack(unittest.TestCase):
    """tools/bt_pack.py on a fake tier root (decision OA-15)."""

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="thimsy-bt-"))
        self.addCleanup(shutil.rmtree, str(self.dir), True)
        self.target = self.dir / "target"
        self.work = self.dir / "work"
        lines = []
        for pkg, files in BT_TREE.items():
            for rel, text in files.items():
                self.put(rel, text)
                lines.append("%s,./%s" % (pkg, rel))
        for rel in OTHER:
            self.put(rel, "sh\n")
        self.list = self.dir / "packages-file-list.txt"
        self.list.write_text("\n".join(lines) + "\n", encoding="utf-8")

    def put(self, rel, text=None):
        p = self.target / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        if text is None:
            p.write_bytes(elf64(NEEDS.get(rel, ["libc.so.6"])))
        else:
            p.write_text(text, encoding="utf-8")

    def run_pack(self, *args):
        return quiet(bt_pack.main, ["--target", str(self.target), "--work", str(self.work),
                                    "--file-list", str(self.list)] + list(args))

    def test_elf_needed(self):
        self.assertEqual(bt_pack.elf_needed(str(self.target / "usr/libexec/bluetooth/bluetoothd")),
                         ["libdbus-1.so.3", "libglib-2.0.so.0"])
        self.assertEqual(bt_pack.elf_needed(str(self.target / "etc/bluetooth/main.conf")), [])

    def test_a_program_cut_short_stops_the_pack(self):
        # Its libraries are not known: one it needs could leave the root unseen.
        p = self.target / "usr/bin/other-program"
        whole = elf64(["libdbus-1.so.3"])
        for size in (100, len(whole) - 20):
            p.write_bytes(whole[:size])
            code, _, err = self.run_pack()
            self.assertEqual(code, 1, err)
            self.assertIn("cut short", err)

    def test_moves_bluez_dbus_and_d35(self):
        code, out, err = self.run_pack()
        self.assertEqual(code, 0, err)
        tree = self.work / "bluetooth"
        m = json.loads((tree / "usr/share/thimsy/bluetooth.json").read_text(encoding="utf-8"))
        self.assertEqual(m["packages"], BT_PACKAGES)
        moved = sorted(sum((bt_packed(p) for p in BT_PACKAGES), []) + BT_EXTRA)
        self.assertEqual(m["files"], moved)
        for rel in moved:
            self.assertTrue((tree / rel).is_file(), rel)
            self.assertFalse(os.path.lexists(str(self.target / rel)), rel)
        # The folders that only held them go; the shared ones and the rest stay.
        for d in ("usr/libexec/bluetooth", "etc/dbus-1", "etc/bluetooth", "usr/share/dbus-1"):
            self.assertFalse((self.target / d).exists(), d)
        for d in ("usr/libexec", "usr/share", "var/lib", "etc/init.d/deferred"):
            self.assertTrue((self.target / d).is_dir(), d)
        for rel in ("usr/lib/libglib-2.0.so.0", "usr/bin/thimsy-nano", "etc/init.d/deferred/D30net",
                    "usr/lib/alsa-lib/libasound_module_pcm_thimsy_route.so",
                    "etc/alsa/conf.d/10-thimsy-default.conf", "usr/share/thimsy/features/factory-reset"):
            self.assertTrue((self.target / rel).is_file(), rel)
        self.assertEqual(m["left_in_root"], list(BT_KEPT))
        self.assertEqual(m["boot_scripts_dropped"], list(BT_BOOT))

    def test_launch_helper_stays_for_makedevs(self):
        """dbus.mk's permissions line ("f" type) names the helper; makedevs fails if it is gone.
        It needs libdbus, which leaves: only dbus-daemon runs it, so that is no error."""
        code, out, err = self.run_pack()
        self.assertEqual(code, 0, err)
        rel = "usr/libexec/dbus-daemon-launch-helper"
        self.assertTrue((self.target / rel).is_file())
        self.assertFalse((self.work / "bluetooth" / rel).exists())
        self.assertIn("/%s stays in the root" % rel, out)

    def test_boot_scripts_leave_root_and_pack(self):
        """rcS runs every S??*: the recipes' scripts would start D-Bus and bluetoothd at every
        boot; D35bluetooth starts them only when Bluetooth is on."""
        code, out, err = self.run_pack()
        self.assertEqual(code, 0, err)
        for rel in BT_BOOT:
            self.assertFalse((self.target / rel).exists(), rel)
            self.assertFalse((self.work / "bluetooth" / rel).exists(), rel)
            self.assertIn("/%s removed" % rel, out)
        self.assertTrue((self.target / "etc/init.d").is_dir())
        # Only S??* directly in etc/init.d: the deferred scripts are not boot scripts.
        self.assertTrue(bt_pack.BOOT_SCRIPT.match("etc/init.d/S30dbus"))
        self.assertFalse(bt_pack.BOOT_SCRIPT.match("etc/init.d/deferred/D35bluetooth"))
        self.assertFalse(bt_pack.BOOT_SCRIPT.match("etc/init.d/rcS"))

    @unittest.skipIf(os.name == "nt", "directory modes are POSIX")
    def test_pack_directories_are_0755(self):
        old = os.umask(0o077)
        try:
            code, _, err = self.run_pack()
        finally:
            os.umask(old)
        self.assertEqual(code, 0, err)
        tree = self.work / "bluetooth"
        for d in [tree] + [p for p in tree.rglob("*") if p.is_dir() and not p.is_symlink()]:
            self.assertEqual(stat.S_IMODE(d.stat().st_mode), 0o755, str(d))

    def test_rebuild_takes_moved_files_from_the_earlier_pack(self):
        self.assertEqual(self.run_pack()[0], 0)
        # Without per-package directories only the rebuilt package installs again.
        for rel, text in BT_TREE["bluez5_utils"].items():
            self.put(rel, text)
        self.put("etc/init.d/deferred/D35bluetooth", "sh\n")
        code, _, err = self.run_pack()
        self.assertEqual(code, 0, err)
        for rel in bt_packed("dbus") + bt_packed("bluez5_utils"):
            self.assertTrue((self.work / "bluetooth" / rel).is_file(), rel)
            self.assertFalse((self.target / rel).exists(), rel)
        for rel in BT_BOOT:
            self.assertFalse((self.target / rel).exists(), rel)
        self.assertTrue((self.target / BT_KEPT[0]).is_file())

    def test_a_missing_program_fails(self):
        (self.target / "usr/bin/bluetoothctl").unlink()
        code, _, err = self.run_pack()
        self.assertEqual(code, 1)
        self.assertIn("would lack bluetoothctl", err)
        self.assertTrue((self.target / "usr/bin/dbus-daemon").is_file())  # nothing moved

    def test_the_pairing_agent_goes_into_the_pack(self):
        """BT-AGENT: thimsy-btagent links libdbus, which leaves the root with the pack; left in
        the root it would fail rule 3 (and start nowhere without Bluetooth). The pack must hold it:
        D35bluetooth starts it."""
        self.assertIn("thimsy-btagent", bt_pack.PACKAGES)
        self.assertIn("thimsy-btagent", bt_pack.REQUIRED)
        code, _, err = self.run_pack()
        self.assertEqual(code, 0, err)
        self.assertTrue((self.work / "bluetooth/usr/bin/thimsy-btagent").is_file())
        self.assertFalse((self.target / "usr/bin/thimsy-btagent").exists())
        # A tier whose list lacks the agent (the fragment does not select it): the pack is refused.
        self.setUp()
        kept = [line for line in self.list.read_text(encoding="utf-8").splitlines()
                if not line.startswith("thimsy-btagent,")]
        self.list.write_text("\n".join(kept) + "\n", encoding="utf-8")
        code, _, err = self.run_pack()
        self.assertEqual(code, 1)
        self.assertIn("would lack thimsy-btagent", err)
        # The fragment that adds BlueZ to a tier selects it.
        frag = (LINUX / "configs/fragments/bluetooth.fragment").read_text(encoding="utf-8")
        self.assertIn("BR2_PACKAGE_THIMSY_BTAGENT=y", frag)

    def test_nanos_bus_policy_goes_into_the_pack(self):
        """W40-D14b: Nano runs as nano and its system actions run bluetoothctl, so the bus lets the
        nano group call org.bluez (send only; owning the name stays root's), and refuses the users
        Nano is not (ROOT-ORDERS-11; test_root_orders has the whole list). The policy belongs to
        devices with Bluetooth, with the bus."""
        rel = "etc/dbus-1/system.d/thimsy-nano.conf"
        self.assertIn(rel, bt_pack.EXTRA)
        import xml.etree.ElementTree as ET
        root = ET.parse(str(LINUX / "board/common/rootfs-overlay" / rel)).getroot()
        self.assertEqual(root.tag, "busconfig")
        policies = root.findall("policy")
        self.assertEqual(policies[0].attrib, {"group": "nano"})
        self.assertEqual({r.tag for p in policies[1:] for r in p}, {"deny"})
        self.assertEqual([(r.tag, r.attrib) for r in policies[0]],
                         [("allow", {"send_destination": "org.bluez"})])
        code, _, err = self.run_pack()
        self.assertEqual(code, 0, err)
        self.assertTrue((self.work / "bluetooth" / rel).is_file())
        self.assertFalse(os.path.lexists(str(self.target / rel)))

    def test_bluetooth_audio_goes_into_the_pack(self):
        """AUDIO-BT: bluez-alsa links libdbus (rule 3), its codec libraries serve only it, and the
        Bluetooth output's own files (25-bluealsa.conf, thimsy-btaudio, Cap::BluetoothAudio's
        marker) belong to devices with Bluetooth only. D35bluetooth starts bluealsa: the pack must
        hold it."""
        for pkg in ("bluez-alsa", "sbc", "libopenaptx", "ldacbt"):
            self.assertIn(pkg, bt_pack.PACKAGES)
        self.assertIn("bluealsa", bt_pack.REQUIRED)
        for rel in ("etc/alsa/conf.d/25-bluealsa.conf", "usr/bin/thimsy-btaudio",
                    "usr/share/thimsy/features/bluetooth-audio"):
            self.assertIn(rel, bt_pack.EXTRA)
        code, _, err = self.run_pack()
        self.assertEqual(code, 0, err)
        tree = self.work / "bluetooth"
        for rel in ("usr/bin/bluealsa", "usr/lib/alsa-lib/libasound_module_pcm_bluealsa.so",
                    "usr/lib/alsa-lib/libasound_module_ctl_bluealsa.so", "etc/alsa/conf.d/20-bluealsa.conf",
                    "usr/lib/libsbc.so.1", "usr/lib/libopenaptx.so.0", "usr/lib/libldacBT_enc.so.2",
                    "usr/bin/thimsy-btaudio",
                    "etc/alsa/conf.d/25-bluealsa.conf", "usr/share/thimsy/features/bluetooth-audio"):
            self.assertTrue((tree / rel).is_file(), rel)
            self.assertFalse(os.path.lexists(str(self.target / rel)), rel)
        # The routing PCM serves every device: it stays.
        self.assertTrue((self.target / "usr/lib/alsa-lib/libasound_module_pcm_thimsy_route.so").is_file())
        self.assertFalse((tree / "usr/lib/alsa-lib/libasound_module_pcm_thimsy_route.so").exists())
        # A tier whose list lacks bluez-alsa: the pack is refused.
        self.setUp()
        kept = [line for line in self.list.read_text(encoding="utf-8").splitlines()
                if not line.startswith("bluez-alsa,")]
        self.list.write_text("\n".join(kept) + "\n", encoding="utf-8")
        code, _, err = self.run_pack()
        self.assertEqual(code, 1)
        self.assertIn("would lack bluealsa", err)
        # The fragment that adds BlueZ selects bluez-alsa and the codecs OA-83 chose (OQ-A2DP): SBC
        # (bluez-alsa's own), aptX, LDAC; no fdk-aac. libopenaptx adds aptX HD (CU-AUDIO-BT-1).
        frag = (LINUX / "configs/fragments/bluetooth.fragment").read_text(encoding="utf-8")
        for sym in ("BR2_PACKAGE_BLUEZ_ALSA=y", "BR2_PACKAGE_LIBOPENAPTX=y", "BR2_PACKAGE_LDACBT=y"):
            self.assertIn(sym, frag)
        self.assertNotIn("FDK_AAC", frag)

    def test_ldac_builds_into_bluez_alsa(self):
        """ldacbt's recipe gives Buildroot's bluez-alsa --enable-ldac, ldacbt in the per-package
        directories its configure step gets, and the build order (CU-AUDIO-BT)."""
        mk = (LINUX / "package/ldacbt/ldacbt.mk").read_text(encoding="utf-8")
        self.assertIn("ifeq ($(BR2_PACKAGE_BLUEZ_ALSA),y)", mk)
        self.assertIn("BLUEZ_ALSA_DEPENDENCIES += ldacbt", mk)
        self.assertIn("BLUEZ_ALSA_CONF_OPTS += --enable-ldac", mk)
        self.assertIn("$(BLUEZ_ALSA_TARGET_CONFIGURE): | ldacbt", mk)
        self.assertIn("LDACBT_INSTALL_STAGING = YES", mk)

    def test_a_program_left_needing_a_moved_library_fails(self):
        p = self.target / "usr/bin/retroarch"
        p.write_bytes(elf64(["libdbus-1.so.3", "libc.so.6"]))
        code, _, err = self.run_pack()
        self.assertEqual(code, 1)
        self.assertIn("/usr/bin/retroarch needs libdbus-1.so.3, which only the Bluetooth pack has", err)
        self.assertTrue((self.target / "usr/lib/libdbus-1.so.3").is_file())
        # Another copy of the library left in the root is enough.
        self.put("usr/lib/other/libdbus-1.so.3")
        self.assertEqual(self.run_pack()[0], 0)

    def test_none_removes_d35_and_an_old_pack(self):
        out = self.dir / "images"
        out.mkdir()
        (out / "bluetooth.erofs").write_bytes(b"old")
        code, _, err = quiet(bt_pack.main, ["--target", str(self.target), "--none", "--out", str(out)])
        self.assertEqual(code, 0, err)
        self.assertFalse((self.target / "etc/init.d/deferred/D35bluetooth").exists())
        self.assertFalse(os.path.lexists(str(self.target / "var/lib/bluetooth")))
        for rel in BT_EXTRA:   # AUDIO-BT's too: a tier without Bluetooth has no Bluetooth audio
            self.assertFalse(os.path.lexists(str(self.target / rel)), rel)
        self.assertTrue((self.target / "etc/init.d/deferred/D30net").is_file())
        self.assertFalse((out / "bluetooth.erofs").exists())

    def test_usage(self):
        self.assertEqual(quiet(bt_pack.main, ["--target", str(self.target)])[0], 2)
        self.assertEqual(self.run_pack("--mkfs", "mkfs.erofs")[0], 2)
        self.assertEqual(quiet(bt_pack.main, ["--target", str(self.dir / "nope"), "--none"])[0], 1)

    def test_mkfs_is_called_reproducibly(self):
        calls = []

        def fake_run(cmd, check):
            calls.append(cmd)
            Path(cmd[-2]).write_text("img", encoding="utf-8")
        orig = bt_pack.subprocess.run
        bt_pack.subprocess.run = fake_run
        try:
            code, _, err = self.run_pack("--out", str(self.dir / "images"), "--mkfs", "mkfs.erofs",
                                         "--epoch", "1700000000")
        finally:
            bt_pack.subprocess.run = orig
        self.assertEqual(code, 0, err)
        self.assertEqual(len(calls), 1)
        self.assertIn("-T1700000000", calls[0])
        self.assertIn("--all-root", calls[0])
        self.assertEqual(Path(calls[0][-1]), self.work / "bluetooth")
        self.assertTrue((self.dir / "images/bluetooth.erofs").is_file())

    @unittest.skipIf(SH is None, "no POSIX shell found")
    def test_post_build_part(self):
        """post-build.d/40-bt-pack.sh: in a tier tree with BlueZ, the pack; without, --none; in
        a hardware pack's tree, nothing."""
        script = (LINUX / "board/common/post-build.d/40-bt-pack.sh").as_posix()
        build = self.dir / "build"
        build.mkdir()
        shutil.copy(str(self.list), str(build / "packages-file-list.txt"))
        fakebin = self.dir / "fakebin"
        fakebin.mkdir()
        mkfs = fakebin / "mkfs.erofs"
        with open(str(mkfs), "w", encoding="utf-8", newline="\n") as f:
            f.write('#!/bin/sh\nfor a; do out=$prev; prev=$a; done\necho fake > "$out"\n')
        os.chmod(str(mkfs), 0o755)
        fake_mkfs = {}
        if os.name == "nt":
            # bt_pack.py runs mkfs.erofs itself, and Windows runs no sh script: a batch file.
            writer = self.dir / "fake_mkfs.py"
            writer.write_text("import sys\nopen(sys.argv[-2], 'w').write('fake')\n", encoding="utf-8")
            bat = fakebin / "mkfs-erofs.bat"
            bat.write_text('@"%s" "%s" %%*\r\n' % (sys.executable, writer), encoding="utf-8")
            fake_mkfs = {"THIMSY_MKFS_EROFS": str(bat)}
        config = self.dir / ".config"
        env = dict(os.environ, BR2_CONFIG=config.as_posix(), BUILD_DIR=build.as_posix(),
                   BINARIES_DIR=(self.dir / "images").as_posix(), THIMSY_PYTHON=Path(sys.executable).as_posix(),
                   BR2_EXTERNAL_THIMSY_PATH=LINUX.as_posix(),
                   PATH=str(fakebin) + os.pathsep + os.environ.get("PATH", ""), **fake_mkfs)
        env.pop("SOURCE_DATE_EPOCH", None)

        def run(*args):
            return subprocess.run(SH + [script, self.target.as_posix()] + list(args), env=env,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  universal_newlines=True, timeout=120)
        config.write_text("BR2_PACKAGE_BLUEZ5_UTILS=y\n", encoding="utf-8")
        r = run("hw", "rk3566", "--family=rk3566")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertTrue((self.target / "usr/bin/dbus-daemon").is_file())
        r = run("tier", "v8_0")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("wrote", r.stdout)
        self.assertTrue((self.dir / "images/bluetooth.erofs").is_file())
        self.assertFalse((self.target / "usr/bin/dbus-daemon").exists())
        self.assertFalse((self.target / "etc/init.d/deferred/D35bluetooth").exists())
        self.put("etc/init.d/deferred/D35bluetooth", "sh\n")
        config.write_text("# BR2_PACKAGE_BLUEZ5_UTILS is not set\n", encoding="utf-8")
        r = run("tier", "v8_2")
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertFalse((self.target / "etc/init.d/deferred/D35bluetooth").exists())
        self.assertFalse((self.dir / "images/bluetooth.erofs").exists())


class Fragments(unittest.TestCase):
    """The userland and hardware-pack additions the init scripts need (G2e's open items)."""

    def read(self, name):
        return (LINUX / "configs" / "fragments" / (name + ".fragment")).read_text(encoding="utf-8")

    def test_userland_tools(self):
        text = self.read("userland")
        for sym in ("BR2_PACKAGE_UTIL_LINUX_BINARIES=y", "BR2_PACKAGE_UTIL_LINUX_PARTX=y",
                    "BR2_PACKAGE_EXFATPROGS=y", "BR2_PACKAGE_E2FSPROGS=y",
                    'BR2_PACKAGE_BUSYBOX_CONFIG_FRAGMENT_FILES="$(BR2_EXTERNAL_THIMSY_PATH)/board/common/'
                    'busybox.fragment"'):
            self.assertIn(sym, text.splitlines())
        bb = (LINUX / "board" / "common" / "busybox.fragment").read_text(encoding="utf-8")
        for opt in ("CONFIG_IP=y", "CONFIG_UDHCPC=y", "CONFIG_NTPD=y", "CONFIG_FLOAT_DURATION=y",
                    "CONFIG_DD=y", "CONFIG_OD=y", "CONFIG_DESKTOP=y", "CONFIG_CHOWN=y"):
            self.assertIn(opt, bb.splitlines())

    def test_rk3566_overlay_and_family(self):
        text = (LINUX / "configs" / "thimsy_rk3566_hw_defconfig").read_text(encoding="utf-8")
        self.assertIn("board/rk3566/common/rootfs-overlay", text)
        self.assertIn('BR2_ROOTFS_POST_SCRIPT_ARGS="hw rk3566 --family=rk3566"', text)
        self.assertTrue((LINUX / "board" / "rk3566" / "common" / "rootfs-overlay").is_dir())
        qemu = (LINUX / "configs" / "thimsy_qemu_aarch64_hw_defconfig").read_text(encoding="utf-8")
        self.assertIn("--family=qemu-aarch64-virt", qemu)


def markers(pkg):
    """The features/<name> markers a recipe's post-install hooks install: a marker only a comment, or a
    define no hook runs, names is none."""
    mk = (LINUX / "package" / pkg / (pkg + ".mk")).read_text(encoding="utf-8")
    hooks = re.findall(r"(?m)^%s_POST_INSTALL_TARGET_HOOKS \+= (\w+)$" % lp.prefix_of(pkg), mk)
    return [name for hook in hooks
            for body in re.findall(r"(?ms)^define %s\n(.*?)^endef$" % hook, mk)
            for name in re.findall(r"(?m)^\ttouch \$\(TARGET_DIR\)/usr/share/thimsy/features/(\S+)$", body)]


class Parity12Markers(unittest.TestCase):
    """parity-12: thimsy-nano installs the monitor-modes marker (MonitorModes.cpp
    is Nano's); the charging-sounds marker ships with charging.wav in the overlay
    (test_sounds.py)."""

    def test_thimsy_nano_installs_monitor_modes(self):
        self.assertIn("monitor-modes", markers("thimsy-nano"))


class Parity13Markers(unittest.TestCase):
    """parity-13: thimsy-nano installs the stay-awake and touch-viz markers."""

    def test_thimsy_nano_installs_developer_options_markers(self):
        self.assertIn("stay-awake", markers("thimsy-nano"))
        self.assertIn("touch-viz", markers("thimsy-nano"))


class Parity14Markers(unittest.TestCase):
    """Parity-14: thimsy-session installs the usb-debugging marker (its Debug
    module ships), and rk3566's kernel fragment has the NCM function."""

    def test_session_installs_the_marker(self):
        self.assertIn("usb-debugging", markers("thimsy-session"))

    def test_ncm_in_the_rk3566_fragment_and_pinned(self):
        frag = (LINUX / "board/rk3566/linux.d/usb-debug.fragment").read_text(encoding="utf-8")
        self.assertIn("CONFIG_USB_CONFIGFS_NCM=y", frag.splitlines())
        self.assertIn("CONFIG_USB_F_NCM=y", frag.splitlines())
        pin = (LINUX / "tools/thimsy-import/kernel-critical.d/mtp.conf").read_text(encoding="utf-8")
        self.assertIn("CONFIG_USB_CONFIGFS_NCM=y", pin.splitlines())
        bb = (LINUX / "board/common/busybox.fragment").read_text(encoding="utf-8")
        self.assertIn("CONFIG_UDHCPD=y", bb.splitlines())


if __name__ == "__main__":
    unittest.main()
