"""4:3 Cropped and 8:7 Cropped's pixel-grid reconstruction (pixel_grid_plan.md).

Builds ThimsyPixelGrid's host tests (frameworks/native/libs/renderengine/skia/filters/
ThimsyPixelGrid_test.cpp, as patches/thimsy/0001-thimsy.patch ships them) with g++ against the
GoogleTest stand-in (tests/fixtures/nano_gtest): the estimator on synthetic frames scaled the way
emulators scale (bilinear, nearest, sharp bilinear, at 1.1 to 4.5 texels per pixel, bars, offsets,
interlacing, overlays, 30 and 20 fps repeats; under 1.5 through the exact fit of the raw lines), the
tracker's locking rules and its requests for the raw lines, the native pixel reconstruction (the
exact taps under 1.5 texels per pixel, through Pass B's packed F16 tables) and the layer draw's
geometry. Builds ThimsyGridBorder (the reader of thimsy-border's ring, plain C that the Linux build
carries too) as C11 and as C++17, runs its host tests on both, and checks its encoder against the
shaders' own (tests/fixtures/pixel_grid/border_encoder.inc). Builds ThimsyBorderGrid, which joins that
reader to the tracker, and runs its end-to-end tests: frames with a ring, through copies of the shader
passes on the CPU, back to the emulator's native pixels. Builds the geometry of ThimsySurfaceFilter.h (gammaCropScale) against the android-base
stand-in of tests/fixtures/gammapad. Reads the patch's sections for the wiring: the passes run before the frame's first draw, SurfaceFlinger marks the
game layer whatever it shows, with its layer id and frame number, and the properties are the ones
the READMEs name.

With THIMSY_SKIA_PYTHON set to a Python that has skia-python and numpy, the shaders' SkSL also
runs on Skia's CPU backend and is compared with the C++ reference
(tests/fixtures/pixel_grid/verify_sksl.py). skia-python's module links libEGL and libGL; on a host
without them, any stand-in that exports the symbols will do, as nothing calls them on the CPU.
"""
import concurrent.futures
import os
import re
import shutil
import tempfile

from tests import util
from tests.unit import test_monitor_audio as audio
from tests.unit import test_screen_arrangement as arrangement

PATCH = arrangement.PATCH
RE = "frameworks/native/libs/renderengine"
FILTERS = RE + "/skia/filters"
SF = "frameworks/native/services/surfaceflinger/SurfaceFlinger.cpp"
GTEST = os.path.join(util.TESTS, "fixtures", "nano_gtest")
BASE_STUBS = os.path.join(util.TESTS, "fixtures", "gammapad")
FIXTURES = os.path.join(util.TESTS, "fixtures", "pixel_grid")
GRID = (FILTERS + "/ThimsyPixelGrid.h", FILTERS + "/ThimsyPixelGrid.cpp",
        FILTERS + "/ThimsyPixelGrid_test.cpp")
BORDER = (FILTERS + "/ThimsyGridBorder.h", FILTERS + "/ThimsyGridBorder.c",
          FILTERS + "/ThimsyGridBorder_test.cpp")
JOINED = (FILTERS + "/ThimsyBorderGrid.h", FILTERS + "/ThimsyBorderGrid.cpp",
          FILTERS + "/ThimsyBorderGrid_test.cpp", FILTERS + "/ThimsyGridRecord.h")
REPLAY = os.path.join(util.ROOT, "tools", "pixel_grid", "grid_replay.cpp")
FILTER_H = RE + "/include/renderengine/ThimsySurfaceFilter.h"
TARGET_H = RE + "/include/renderengine/ThimsyShaderTarget.h"
SCALER = FILTERS + "/ThimsySurfaceScaler.cpp"
# As renderengine's Android.bp builds it (renderengine_defaults: -Wall -Werror -Wunused ...).
CXXFLAGS = ["-std=c++17", "-O2", "-Wall", "-Werror", "-Wunused", "-Wunreachable-code"]
# ThimsyGridBorder.c has to build as both languages, on Android and Linux.
BORDER_FLAGS = ["-O2", "-Wall", "-Wextra", "-Werror", "-pedantic", "-Wunused", "-Wunreachable-code"]


def write_new_files(case, work, rels):
    """Writes the files the patch creates at RELS under WORK, by their names; fails when it doesn't
    create one."""
    patch = util.slurp(PATCH, text=True)
    for rel in rels:
        text = arrangement.new_file(patch, rel)
        case.assertIsNotNone(text, f"the patch doesn't create {rel}")
        dest = os.path.join(work, os.path.basename(rel))
        with open(dest, "w", encoding="utf-8") as f:
            f.write(text)


class HostTests(util.TestCase):
    def setUp(self):
        super().setUp()
        self.gxx = shutil.which("g++")
        if not self.gxx:
            self.skipTest("g++ isn't on PATH")

    def test_pixel_grid(self):
        work = tempfile.mkdtemp(prefix="thimsy-pixel-grid-", dir=self.tmp)
        write_new_files(self, work, GRID)
        exe = os.path.join(work, "pixel_grid")
        self.assertOk(util.run([self.gxx] + CXXFLAGS + ["-I", GTEST, "-I", work,
                                os.path.join(work, "ThimsyPixelGrid.cpp"),
                                os.path.join(work, "ThimsyPixelGrid_test.cpp"), "-o", exe],
                               timeout=600))
        proc = self.assertOk(util.run([exe], timeout=600))
        m = re.search(r"\n(\d+) tests, 0 failed\n$", proc.stdout)
        self.assertIsNotNone(m, proc.stdout[-2000:])
        self.assertGreaterEqual(int(m.group(1)), 59)
        self.assertNotIn("FAILED", proc.stdout)

    def border_objects(self, work):
        """ThimsyGridBorder.c in WORK compiled as C11 and as C++17: the two object files."""
        gcc = shutil.which("gcc") or shutil.which("cc")
        if not gcc:
            self.skipTest("gcc isn't on PATH")
        source = os.path.join(work, "ThimsyGridBorder.c")
        builds = (("c11", [gcc, "-std=c11"]), ("cxx17", [self.gxx, "-x", "c++", "-std=c++17"]))
        objects = []
        for name, cmd in builds:
            obj = os.path.join(work, f"border_{name}.o")
            self.assertOk(util.run(cmd + BORDER_FLAGS + ["-c", source, "-o", obj], timeout=300))
            objects.append(obj)
        return objects

    def test_grid_border(self):
        """The border reader's own tests pass on its C11 and its C++17 build, with the same output (the
        fuzz test prints a digest of every border it read)."""
        work = tempfile.mkdtemp(prefix="thimsy-grid-border-", dir=self.tmp)
        write_new_files(self, work, BORDER)
        objects = self.border_objects(work)
        test = os.path.join(work, "border_test.o")
        self.assertOk(util.run([self.gxx] + CXXFLAGS + ["-Wextra", "-I", GTEST, "-I", work, "-c",
                                os.path.join(work, "ThimsyGridBorder_test.cpp"), "-o", test],
                               timeout=600))
        exes = []
        for obj in objects:
            exes.append(obj[:-2])
            self.assertOk(util.run([self.gxx, test, obj, "-o", exes[-1]], timeout=300))
        env = {"THIMSY_BORDER_FUZZ": "", "THIMSY_BORDER_SEED": ""}
        with concurrent.futures.ThreadPoolExecutor(2) as pool:
            procs = list(pool.map(lambda exe: util.run([exe], env=env, timeout=600), exes))
        for proc in procs:
            self.assertOk(proc)
            m = re.search(r"\n(\d+) tests, 0 failed\n$", proc.stdout)
            self.assertIsNotNone(m, proc.stdout[-2000:])
            self.assertGreaterEqual(int(m.group(1)), 61)
            self.assertNotIn("FAILED", proc.stdout)
            self.assertRegex(proc.stdout, r"fuzz: 300 frames, 0 wrong; .*digest [0-9a-f]{8}\n")
        self.assertEqual(procs[0].stdout, procs[1].stdout)

    def test_border_grid(self):
        """From an emulator's frame with a ring to its native pixels, and who gives the grid when."""
        work = tempfile.mkdtemp(prefix="thimsy-border-grid-", dir=self.tmp)
        write_new_files(self, work, GRID[:2] + BORDER[:2] + JOINED)
        flags = CXXFLAGS + ["-Wextra", "-I", GTEST, "-I", work, "-c"]
        sources = ("ThimsyPixelGrid.cpp", "ThimsyBorderGrid.cpp", "ThimsyBorderGrid_test.cpp")
        objects = [os.path.join(work, s[:-4] + ".o") for s in sources]
        with concurrent.futures.ThreadPoolExecutor(3) as pool:
            for proc in pool.map(lambda so: util.run([self.gxx] + flags + [
                    os.path.join(work, so[0]), "-o", so[1]], timeout=600), zip(sources, objects)):
                self.assertOk(proc)
        exe = os.path.join(work, "border_grid")
        self.assertOk(util.run([self.gxx] + objects + [self.border_objects(work)[0], "-o", exe],
                               timeout=300))
        proc = self.assertOk(util.run([exe], env={"TMPDIR": work}, timeout=900))
        m = re.search(r"\n(\d+) tests, 0 failed\n$", proc.stdout)
        self.assertIsNotNone(m, proc.stdout[-2000:])
        self.assertGreaterEqual(int(m.group(1)), 37)
        self.assertNotIn("FAILED", proc.stdout)

    def test_grid_replay_builds(self):
        """The recordings' replay tool builds against this tree's grid code, and replays what it
        synthesises without a difference."""
        work = tempfile.mkdtemp(prefix="thimsy-grid-replay-", dir=self.tmp)
        write_new_files(self, work, GRID[:2] + BORDER[:2] + JOINED[:2] + JOINED[3:])
        exe = os.path.join(work, "grid_replay")
        self.assertOk(util.run([self.gxx, "-std=c++17", "-O2", "-ffp-contract=off", "-Wall", "-Werror",
                                "-iquote", work, "-I", work, REPLAY,
                                os.path.join(work, "ThimsyPixelGrid.cpp"),
                                os.path.join(work, "ThimsyBorderGrid.cpp"),
                                os.path.join(work, "ThimsyGridBorder.c"), "-o", exe], timeout=600))
        frame, tgr = os.path.join(work, "frame.rgba"), os.path.join(work, "synth.tgr")
        with open(frame, "wb") as f:  # stripes: something for the estimator to look at
            f.write(b"".join(bytes([(x // 3 * 37 + y // 3 * 91) % 256] * 3 + [255])
                             for y in range(720) for x in range(720)))
        self.assertOk(util.run([exe, "synth", tgr, "12", frame], timeout=300))
        proc = self.assertOk(util.run([exe, tgr], timeout=300))
        self.assertIn("12 frames", proc.stdout)
        self.assertIn("frames whose replayed locks differ: 0", proc.stdout)
        proc = self.assertOk(util.run([exe, tgr, "--border"], timeout=300))
        self.assertIn("0 line readbacks", proc.stdout)

    def test_grid_border_encoder_is_the_shaders(self):
        """tgb_encode_digit, which the reader predicts rings with, against the shaders' encoder."""
        work = tempfile.mkdtemp(prefix="thimsy-border-encoder-", dir=self.tmp)
        write_new_files(self, work, BORDER[:2])
        exe = os.path.join(work, "encoder")
        # 32-bit floats as a GPU without fused arithmetic has them.
        self.assertOk(util.run([self.gxx] + CXXFLAGS + ["-Wno-unused-function", "-ffp-contract=off",
                                "-I", work, os.path.join(FIXTURES, "border_encoder_check.cpp"),
                                self.border_objects(work)[0], "-o", exe], timeout=300))
        proc = self.assertOk(util.run([exe], timeout=600))
        self.assertRegex(proc.stdout, r"^288 combos, 3775552 ring pixels compared .*, 0 differ\n$")

    def test_crop_scale(self):
        work = tempfile.mkdtemp(prefix="thimsy-crop-", dir=self.tmp)
        include = os.path.join(work, "include", "renderengine")
        os.makedirs(include)
        write_new_files(self, include, (FILTER_H, TARGET_H))
        exe = os.path.join(work, "crop_scale")
        self.assertOk(util.run([self.gxx] + CXXFLAGS + ["-I", GTEST, "-I", BASE_STUBS, "-I",
                                os.path.join(work, "include"),
                                os.path.join(FIXTURES, "crop_scale_test.cpp"), "-o", exe],
                               timeout=300))
        proc = self.assertOk(util.run([exe]))
        self.assertRegex(proc.stdout, r"\n\d+ tests, 0 failed\n$")

    def test_sksl_matches_the_reference(self):
        python = os.environ.get("THIMSY_SKIA_PYTHON")
        if not python:
            self.skipTest("THIMSY_SKIA_PYTHON isn't set (a Python with skia-python and numpy)")
        work = tempfile.mkdtemp(prefix="thimsy-sksl-", dir=self.tmp)
        write_new_files(self, work, GRID + (SCALER,))
        with open(os.path.join(work, "ThimsyPixelGrid_test.cpp"), encoding="utf-8") as f:
            body = f.read()
        # Keep the generator, not the tests.
        body = re.sub(r"\bTEST\(ThimsyPixelGrid, (\w+)\)",
                      r"[[maybe_unused]] static void unused\1()", body)
        with open(os.path.join(work, "pixel_grid_body.cpp"), "w", encoding="utf-8") as f:
            f.write(body)
        exe = os.path.join(work, "dump")
        self.assertOk(util.run([self.gxx, "-std=c++17", "-O2", "-I", GTEST, "-I", work,
                                os.path.join(work, "ThimsyPixelGrid.cpp"),
                                os.path.join(FIXTURES, "dump_reference.cpp"), "-o", exe],
                               timeout=600))
        self.assertOk(util.run([exe], cwd=work, timeout=600))
        proc = self.assertOk(util.run([python, "-I", os.path.join(FIXTURES, "verify_sksl.py"),
                                       os.path.join(work, "ThimsySurfaceScaler.cpp"),
                                       "case_bilinear", "case_nearest", "case_fine",
                                       "case_mixed", "case_vonly"],
                                      cwd=work, timeout=600))
        self.assertIn("all SkSL effects compile", proc.stdout)
        self.assertTrue(proc.stdout.rstrip().endswith("OK"), proc.stdout)


class Wiring(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.slurp(PATCH, text=True)
        cls.sections = audio.sections(cls.patch)

    def post(self, rel):
        """REL's text as the patch leaves it, where its hunks show it (context and added lines)."""
        return "\n".join(l[1:] for l in self.sections[rel]
                         if l[:1] in (" ", "+") and not l.startswith("+++"))

    def test_built_and_tested(self):
        bp = audio.added(self.sections[RE + "/Android.bp"])
        self.assertIn('"skia/filters/ThimsyPixelGrid.cpp",\n'
                      '        "skia/filters/ThimsySurfaceScaler.cpp",', bp)
        self.assertIn('name: "thimsy_pixel_grid_test"', bp)
        self.assertIn("host_supported: true", bp)
        self.assertIn('"skia/filters/ThimsyPixelGrid_test.cpp"', bp)

    def test_border_reader_is_shared_plain_c(self):
        """ThimsyGridBorder is built and tested, and stays what the Linux build can carry byte for byte:
        C with only the standard headers it needs, no heap, threads, clock or I/O, under the licence of
        Nano's shared sources there (nano/shade/PixelGrid.h)."""
        bp = audio.added(self.sections[RE + "/Android.bp"])
        self.assertIn('"skia/filters/ThimsyGridBorder.c",\n        "skia/filters/ThimsyPixelGrid.cpp",\n'
                      '        "skia/filters/ThimsySurfaceScaler.cpp",', bp)
        self.assertIn('name: "thimsy_grid_border_test"', bp)
        self.assertIn('"skia/filters/ThimsyGridBorder.c",\n'
                      '        "skia/filters/ThimsyGridBorder_test.cpp"', bp)
        header = arrangement.new_file(self.patch, BORDER[0])
        source = arrangement.new_file(self.patch, BORDER[1])
        for text in (header, source):
            self.assertTrue(text.startswith("/* SPDX-License-Identifier: Apache-2.0 OR MIT\n"), text[:100])
        self.assertEqual(re.findall(r"#include (\S+)", header), ["<stddef.h>", "<stdint.h>"])
        self.assertEqual(re.findall(r"#include (\S+)", source), ['"ThimsyGridBorder.h"', "<string.h>"])
        self.assertIn('extern "C" {', header)
        self.assertNotRegex(source, r"\b(malloc|calloc|realloc|free|time|clock_gettime|printf|pthread_\w+)\(")
        # No state outside the reader: everything at file scope is a function, a type or const.
        self.assertNotRegex(source, r"(?m)^static (?!const\b|inline\b)[^(\n]*(=|;)")

    def test_border_reader_is_wired(self):
        """The scaler does what ThimsyBorderGrid plans: lines only when they are due, Pass A only when the
        detector is wanted, no Pass B for the buffer's own pixels, and a line pass that fails or blocks
        never takes the detector with it."""
        bp = audio.added(self.sections[RE + "/Android.bp"])
        self.assertIn('"skia/filters/ThimsyBorderGrid.cpp",\n        "skia/filters/ThimsyGridBorder.c",\n'
                      '        "skia/filters/ThimsyPixelGrid.cpp",\n', bp)
        self.assertIn('name: "thimsy_border_grid_test"', bp)
        scaler = arrangement.new_file(self.patch, SCALER)
        prepare = scaler[scaler.index("void ThimsySurfaceScaler::prepare("):
                         scaler.index("ThimsySurfaceScaler::make(")]
        self.assertIn("planFrame(view, s.buffer, custom, s.readBorder, newFrame, "
                      "s.analysis->linesInFlight,", prepare)
        self.assertIn("if (plan.lines && !runLines(context, image, s, plan.plan, custom)) {\n"
                      "            tgb_not_issued(&s.pace);", prepare)
        self.assertIn("if (plan.detector) runPassA(context, image, s, view.wantLines);", prepare)
        self.assertEqual(scaler.count("runPassA("), 2)  # its definition and that call
        self.assertLess(prepare.index("s.direct = true;"), prepare.index("runPassB("))
        # The ring is exact bytes: read raw, into RGBA8, rounded in the shader.
        lines = scaler[scaler.index("bool runLines("):scaler.index("void runPassA(")]
        self.assertIn('builder.child("image") = image->makeRawShader(', lines)
        self.assertIn("SkImageInfo::Make(len, TGB_MAX_LINES, kRGBA_8888_SkColorType,", lines)
        self.assertIn("half3(floor(v * 255.0 + 0.5) / 255.0)", scaler)
        self.assertIn('base::GetProperty("persist.gammaos.shader.crop.border", "on") != "off"', scaler)
        on_lines = scaler[scaler.index("void onLines("):]
        on_lines = on_lines[:on_lines.index("\n}\n")]
        self.assertIn("gLinesBlock.exchange(true)", on_lines)
        self.assertNotIn("gReadbackBlocks", on_lines)
        # Every decision between the ring and the tracker is in ThimsyBorderGrid, which the host tests.
        self.assertNotRegex(scaler, r"\btgb_(?!not_issued\b|plan\b|run\b|pace\b)\w+")

    def test_passes_run_before_the_first_draw(self):
        """Passes A and B are drawn before the frame's canvas is cleared, so their offscreen passes
        don't split its render pass; the layer draw then builds Pass C from the layer's own maps."""
        sre = self.post(RE + "/skia/SkiaRenderEngine.cpp")
        begin = sre.index("ThimsySurfaceScaler::beginFrame(grContext);")
        prepare = sre.index("ThimsySurfaceScaler::prepare(grContext, image, layerToTexel,\n"
                            "                                     getSkM44(layer.geometry."
                            "positionTransform).asM33(), bounds,\n"
                            "                                     getSkRect(display.clip), "
                            "*layer.thimsySurfaceFilter, native);")
        clear = sre.index("canvas->clear(SK_ColorTRANSPARENT);")
        self.assertLess(begin, prepare)
        self.assertLess(prepare, clear)
        self.assertIn("ThimsySurfaceScaler::make(\n                        image, layerToTexel, "
                      "getSkM44(layer.geometry.positionTransform).asM33(),", sre)
        # The pre-pass reads the buffer with the same alpha type as the layer draw.
        self.assertEqual(sre.count("bufferAlphaType(item, "), 2)

    def test_surfaceflinger_marks_every_picture(self):
        sf = audio.added(self.sections[SF])
        self.assertIn("ThimsySurfaceFilter{target->crop,", sf)
        self.assertIn("snapshot.sequence,", sf)
        self.assertIn("snapshot.frameNumber,", sf)
        self.assertIn("target->kind})", sf)
        # Custom presets on the game are surface shaders too.
        self.assertIn("renderengine::gammaSurfaceShader()", sf)
        self.assertNotIn("gammaCropProjection", self.patch)
        self.assertNotIn("GammaProjection", self.patch)

    def test_shaders_follow_the_tuning(self):
        scaler = arrangement.new_file(self.patch, SCALER)
        self.assertIsNotNone(scaler)
        # Pass A's sample lines and dead zones come from ThimsyPixelGrid's Tuning, which the
        # estimator was tuned with.
        profile = scaler[scaler.index("std::string profileSkSL()"):scaler.index("// Pass B")]
        self.assertIn("const Tuning t;", profile)
        self.assertIn("t.sampleLines, t.sampleLines, t.deadZone2, t.deadZone1", profile)
        self.assertNotRegex(profile, r"for \(int r = 0; r < \d")
        # The worker is never real-time, whatever RenderEngine's thread is.
        self.assertIn("sched_setscheduler(0, SCHED_OTHER, &param);", scaler)
        # bionic declares __system_property_area_serial only in its private header.
        self.assertIn("__system_property_area_serial()", scaler)
        self.assertIn("#define _REALLY_INCLUDE_SYS__SYSTEM_PROPERTIES_H_\n"
                      "#include <sys/_system_properties.h>", scaler)

    def test_custom_presets_run_on_the_native_pixels(self):
        """A custom preset whose target is surface gets the game layer: RenderEngine hands each
        chain's applyNative to the scaler, which always finds the grid for it. 4:3 and 8:7 Cropped
        reconstruct only when asked to."""
        sre = self.post(RE + "/skia/SkiaRenderEngine.cpp")
        for chain in ("GammaVulkanShaderChain", "GammaGLSLShaderChain", "GammaCustomShader"):
            with self.subTest(chain=chain):
                self.assertIn(f"native.run = {chain}::applyNative;", sre)
        scaler = arrangement.new_file(self.patch, SCALER)
        self.assertIn("const bool analyse = (custom || st.reconstruct) && !gReadbackBlocks;",
                      scaler)
        self.assertIn('base::GetProperty("persist.gammaos.shader.crop.reconstruct", "off")',
                      scaler)

    def test_properties_are_documented(self):
        scaler = arrangement.new_file(self.patch, SCALER)
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        filters = audio.added(self.sections[FILTERS + "/README.md"])
        for prop in ("persist.gammaos.shader.crop.reconstruct", "persist.gammaos.shader.crop.border",
                     "persist.gammaos.shader.crop.debug",
                     "sys.gammaos.shader.crop.state", "sys.gammaos.shader.crop.record"):
            with self.subTest(prop=prop):
                self.assertIn(f'"{prop}"', scaler)
                self.assertIn(prop, readme.replace("\n  ", ""))
                self.assertIn(prop, filters)
        headers = (arrangement.new_file(self.patch, FILTER_H) +
                   arrangement.new_file(self.patch, TARGET_H))
        for prop in ("persist.gammaos.shader.custom.target", "persist.gammaos.shader.custom.crop",
                     "sys.gammaos.shader.custom.target_now"):
            with self.subTest(prop=prop):
                self.assertIn(f'"{prop}"', headers)
                self.assertIn(prop, readme.replace("\n  ", ""))
                self.assertIn(prop, filters)

    def test_window_games_are_one_table_shared_with_the_host_test(self):
        """SurfaceFlinger decides which emulators draw into their window through ThimsySurfaceFilter.h's
        gammaGameInWindow (RetroArch and Joey64, joeyfix52-1), not a list of its own."""
        sf = audio.added(self.sections[SF])
        header = arrangement.new_file(self.patch, FILTER_H)
        self.assertIn("renderengine::gammaGameInWindow(pkg)", sf)
        self.assertNotIn("gammaIsRetroArch", sf)
        self.assertIn('pkg == "com.joeysretro.joey64"', header)
        self.assertIn("persist.gammaos.shader.4x3.window.", header)
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        self.assertIn("Joey64", readme[readme.index("4x3.window.<package>"):][:900])
