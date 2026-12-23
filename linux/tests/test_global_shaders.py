# SPDX-License-Identifier: MIT
"""Global shaders on Linux (OA-70, docs/linux/global-shaders.md): checks that hold before any of the
C is compiled (OA-36), each on numbers that do not come from the code under test.

- The crop projection and the four rotations: the shared fixtures in
  linux/src/libthimsy-shade/tests/fixtures/ against a Python reference written from Android's rules
  (the filters README's cases, gammaCropProjection's stated sizes, the device trees' panel
  rotations). The C core's tests (tests/core_test.c, make check) and Android's own
  gammaCropProjection (tests/android_crop_test.cpp, make check) read the same tables, so this
  reference matters only until they run.
- The built-in bundles against the shared model (nano/shade/GlobalShaderModel.h and
  GlobalShaderParams.inc, which Nano and libthimsy-shade both compile): each built-in type has a
  bundle, its manifest binds the type (builtin <type>) instead of listing its parameters, and every
  uniform the model binds for the type is declared and read in that bundle's GLSL. The store's parse
  rules are the model's and are tested in C (core_test.c, libthimsy's shade_store_test).
- The GLSL: each pass names its GammaOS source with its URL and commit and is an exact port, uses
  the runner's portable names so one file is GLSL ES 1.00 and 3.00, keeps ES 1.00's loop rules, uses
  no word either version reserves, and declares only uniforms the runner sets. When a GLSL validator
  is installed (glslangValidator on PATH), each pass is also compiled as ES 1.00 and 3.00; none is on
  the Windows host, so that test skips, and runner_test.c (make check-gl, which GitHub runs)
  compiles every bundle on llvmpipe.
- Wiring: the hook's exported interposers, its dlsym table and its Makefiles agree.

    py -3.12 -B -I -m unittest discover -s linux/tests -t linux -p test_global_shaders.py
"""
from __future__ import annotations

import math
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from typing import Dict, List, Optional, Tuple

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
REPO = LINUX.parent
SHADE = LINUX / "src" / "libthimsy-shade"
PLANE = LINUX / "src" / "libthimsy-plane"
BUILTIN = LINUX / "src" / "thimsy-shaders" / "builtin"
FIXTURES = SHADE / "tests" / "fixtures"
# The GL runner is the shared one since SHADE-CHAIN (src/gl/runner.c compiles it in).
RUNNER = REPO / "nano" / "shade" / "gl" / "ShadeGlRunner.c"
MODEL = REPO / "nano" / "shade" / "GlobalShaderModel.h"
MODEL_PARAMS = REPO / "nano" / "shade" / "GlobalShaderParams.inc"

BUNDLES = ("crt-simple", "lcd3x", "lcd-shader", "blur-fill", "4x3-cropped", "8x7-cropped")
# The bundles ported from GammaOS's base renderengine (the crops are Thimsy's own Android code).
GAMMAOS_PORTS = ("crt-simple", "lcd3x", "lcd-shader", "blur-fill")
GAMMAOS_COMMIT = "0bc531e2d64698316f28cedc8992ffa0e44f1a76"


def _f(text: str) -> float:
    return float(text)


def _close(a: float, b: float) -> bool:
    return abs(a - b) <= 1e-3 + 1e-5 * abs(b)   # core_test.c's near()


def _lines(path: Path):
    for n, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.strip()
        if line and not line.startswith("#"):
            yield n, line


# --- The shared model, read from its source ---------------------------------------------------------


def model_types() -> Dict[str, Tuple[str, bool, bool]]:
    """gs_type_rows: enum name -> (canonical name, is_custom, is_crop)."""
    text = MODEL.read_text(encoding="utf-8")
    rows = re.findall(r'\{(GS_TYPE_\w+), "([\w-]*)", "[^"]*", \{[^}]*\}, (\d), (\d), -?\d+\}', text)
    assert rows, "gs_type_rows"
    return {enum: (name, custom == "1", crop == "1") for enum, name, custom, crop in rows}


def model_params() -> List[Tuple[str, str, str]]:
    """GlobalShaderParams.inc's rows: (gs_type enum, key suffix, uniform)."""
    rows = re.findall(r'^GS_PARAM\(\s*\w+,\s*(GS_TYPE_\w+),\s*"([^"]+)",\s*"[^"]*",\s*"(\w+)",',
                      MODEL_PARAMS.read_text(encoding="utf-8"), flags=re.M)
    assert rows, "GS_PARAM rows"
    return rows


def model_switches() -> List[Tuple[str, str, str]]:
    """gs_switch_rows: (gs_type enum, key suffix, uniform)."""
    text = MODEL.read_text(encoding="utf-8")
    start = text.index("gs_switch_rows(void)")
    return re.findall(r'\{(GS_TYPE_\w+), "([\w.-]+)", "(\w+)"\}', text[start:text.index("return k;", start)])


def bound_uniforms(bundle: str) -> List[str]:
    """The uniforms a builtin line binds for this type, as manifest.c's parse_builtin adds them."""
    types = model_types()
    enum = [e for e, (name, _c, _k) in types.items() if name == bundle][0]
    out = [u for t, _s, u in model_params() if t == enum] + [u for t, _s, u in model_switches() if t == enum]
    if bundle == "blur-fill":
        out.append("uOrientation")
    return out


class Manifest:
    def __init__(self, path: Path):
        self.path = path
        self.needs = "es100"
        self.builtin = ""
        self.passes: List[Dict] = []
        self.params: List[Dict] = []
        self.history = 0
        self.feedback: List[int] = []
        for n, line in _lines(path):
            word, *rest = line.split()
            if word == "needs":
                self.needs = rest[0]
            elif word == "builtin":
                self.builtin = rest[0]
                self.params.extend({"uniform": u} for u in bound_uniforms(rest[0]))
            elif word == "history":
                self.history = int(rest[0])
            elif word == "feedback":
                self.feedback.append(int(rest[0]))
            elif word == "param":
                uniform, key, d, lo, hi, step = rest
                self.params.append({"uniform": uniform, "key": key, "def": _f(d), "min": _f(lo), "max": _f(hi),
                                    "step": _f(step)})
            elif word == "pass":
                index, file, *opts = rest
                assert int(index) == len(self.passes), "%s:%d: passes out of order" % (path, n)
                p = {"file": file, "scale": None, "opts": {}}
                for o in opts:
                    if "=" in o:
                        k, v = o.split("=", 1)
                        p["opts"][k] = v
                        if k == "scale":
                            axes = v.split(",")
                            p["scale"] = [a.split(":", 1) for a in (axes if len(axes) == 2 else axes * 2)]
                self.passes.append(p)
            else:
                raise AssertionError("%s:%d: unknown item %s" % (path, n, word))

    def sizes(self, ow: int, oh: int, vw: int, vh: int) -> List[Tuple[int, int]]:
        out, src = [], (ow, oh)
        for i, p in enumerate(self.passes):
            scale = p["scale"] or ([["viewport", "1"]] * 2 if i == len(self.passes) - 1 else [["source", "1"]] * 2)
            dims = []
            for axis, (kind, factor) in enumerate(scale):
                assert not factor.startswith("@"), "pass_sizes.txt holds only fixed scales"
                base = {"source": src[axis], "viewport": (vw, vh)[axis], "absolute": 1}[kind]
                v = base * _f(factor)
                dims.append(1 if v < 1 else int(math.floor(v + 0.5)))
            src = (dims[0], dims[1])
            out.append(src)
        return out


# --- Reference: the crop projection (ThimsySurfaceFilter.h, ThimsySurfaceScaler.cpp) ----------------


def crop_projection(crop: str, size: str, pw: float, ph: float, dw: float, dh: float):
    if pw <= 0 or ph <= 0 or dw <= 0 or dh <= 0:
        return None
    k8x7 = crop == "8x7"
    aspect = 4.0 / 3.0
    ratio = pw / ph
    gx, gy, gw, gh = 0.0, 0.0, pw, ph
    if size == "output":
        if k8x7:
            height = min(dw, dh)
            width = height * 10.0 / 9.0
        else:
            w, h = dw, dh
            if dw > dh * aspect:
                w = dh * aspect
            else:
                h = dw / aspect
            width, height = w * 10.0 / 9.0, h * 10.0 / 9.0
    else:
        hd = dh >= 1080.0
        if k8x7:
            width, height = (1200.0, 1080.0) if hd else (800.0, 720.0)
        else:
            width, height = (1600.0, 1200.0) if hd else (800.0, 600.0)
    if abs(ratio / aspect - 1.0) <= 0.05 or (k8x7 and abs(ratio / (8.0 / 7.0) - 1.0) <= 0.05):
        return (gx, gy, gw, gh, width, height)
    if pw > ph * aspect:
        gw = ph * aspect
        gx = (pw - gw) / 2.0
    else:
        gh = pw / aspect
        gy = (ph - gh) / 2.0
    return (gx, gy, gw, gh, width, height)


def crop_uniforms(crop: str, size: str, pw: float, ph: float, dw: float, dh: float):
    p = crop_projection(crop, size, pw, ph, dw, dh)
    if p is None:
        return None
    gx, gy, gw, gh, width, height = p
    px, py = (dw - width) / 2.0, (dh - height) / 2.0
    dst = (max(px, 0.0), max(py, 0.0), min(px + width, dw), min(py + height, dh))
    if not (dst[0] < dst[2] and dst[1] < dst[3]):
        return None
    sx, sy = gw / width, gh / height
    m = (sx, 0.0, gx - px * sx, 0.0, sy, gy - py * sy)
    clamp = (gx + min(0.5, gw / 2), gy + min(0.5, gh / 2), gx + gw - min(0.5, gw / 2), gy + gh - min(0.5, gh / 2))
    tpx, tpy = math.hypot(m[0], m[1]), math.hypot(m[3], m[4])
    scale = (max(1.0, 1.0 / tpx) if tpx > 0 else 1.0, max(1.0, 1.0 / tpy) if tpy > 0 else 1.0)
    return dst + m + scale + clamp


# --- Reference: logical space (shade_core.h) --------------------------------------------------------


def logical_size(rot: int, w: int, h: int) -> Tuple[int, int]:
    return (h, w) if rot in (90, 270) else (w, h)


def l2p(rot: int, lw: float, lh: float, x: float, y: float) -> Tuple[float, float]:
    if rot == 90:
        return (lh - y, x)
    if rot == 180:
        return (lw - x, lh - y)
    if rot == 270:
        return (y, lw - x)
    return (x, y)


def p2l(rot: int, lw: float, lh: float, px: float, py: float) -> Tuple[float, float]:
    if rot == 90:
        return (py, lh - px)
    if rot == 180:
        return (lw - px, lh - py)
    if rot == 270:
        return (lw - py, px)
    return (px, py)


def normalize(deg: int) -> int:
    return deg % 360 if deg % 90 == 0 else -1


# --- The tests -------------------------------------------------------------------------------------


class Fixtures(unittest.TestCase):
    """The shared fixtures against the Python reference (until core_test.c and android_crop_test run)."""

    def test_crop_cases(self):
        n_proj = n_unif = 0
        for n, line in _lines(FIXTURES / "crop_cases.txt"):
            left, right = [s.strip() for s in line.split("->")]
            kind, crop, size, *nums = left.split()
            args = [float(x) for x in nums]
            if kind == "proj":
                got = crop_projection(crop, size, *args)
                n_proj += 1
            else:
                got = crop_uniforms(crop, size, *args)
                n_unif += 1
            if right == "none":
                self.assertIsNone(got, "crop_cases.txt:%d" % n)
                continue
            want = [float(x) for x in right.replace("|", " ").split()]
            self.assertIsNotNone(got, "crop_cases.txt:%d" % n)
            self.assertEqual(len(got), len(want), "crop_cases.txt:%d" % n)
            for g, w in zip(got, want):
                self.assertTrue(_close(g, w), "crop_cases.txt:%d: got %s" % (n, got))
        self.assertGreaterEqual(n_proj, 12)
        self.assertGreaterEqual(n_unif, 6)

    def test_crop_table_covers_the_review_cases(self):
        """An 8:7 unif row, a picture just outside the 5% tolerance and the output rule on a
        non-square display (the review of step W26)."""
        rows = [line.split("->")[0].split() for _n, line in _lines(FIXTURES / "crop_cases.txt")]
        self.assertTrue(any(r[0] == "unif" and r[1] == "8x7" for r in rows))
        self.assertIn(["proj", "4x3", "android", "704", "480", "720", "720"], rows)
        self.assertTrue(any(r[0] == "unif" and r[2] == "output" and r[5] != r[6] for r in rows))

    def test_rotation_cases(self):
        seen = set()
        for n, line in _lines(FIXTURES / "rotation_cases.txt"):
            left, right = [s.strip() for s in line.split("->")]
            kind, *a = left.split()
            want = [float(x) for x in right.split()]
            v = [float(x) for x in a]
            seen.add(kind)
            if kind == "size":
                got = logical_size(int(v[0]), int(v[1]), int(v[2]))
            elif kind == "l2p":
                got = l2p(int(v[0]), v[1], v[2], v[3], v[4])
            elif kind == "uv":
                lw, lh = logical_size(int(v[0]), int(v[1]), int(v[2]))
                px, py = l2p(int(v[0]), lw, lh, v[3], v[4])
                got = (px / v[1], py / v[2])
            elif kind == "final":
                rot, pw, ph, y_up, tx, ty = int(v[0]), v[1], v[2], int(v[3]), v[4], v[5]
                lw, lh = logical_size(rot, int(pw), int(ph))
                got = p2l(rot, lw, lh, tx, ph - ty if y_up else ty)
            elif kind == "shader":
                p, q = normalize(int(v[0])), normalize(int(v[1]))
                got = (normalize(p - q) if p >= 0 and q >= 0 else -1,)
            else:
                self.fail("rotation_cases.txt:%d: unknown kind %s" % (n, kind))
            for g, w in zip(got, want):
                self.assertTrue(_close(g, w), "rotation_cases.txt:%d: got %s" % (n, got))
        self.assertEqual(seen, {"size", "l2p", "uv", "final", "shader"})

    def test_rotations_round_trip(self):
        for rot in (0, 90, 180, 270):
            px, py = l2p(rot, 640, 480, 123.5, 45.25)
            self.assertEqual(p2l(rot, 640, 480, px, py), (123.5, 45.25))

    def test_pass_sizes(self):
        count = 0
        for n, line in _lines(FIXTURES / "pass_sizes.txt"):
            left, right = [s.strip() for s in line.split("->")]
            bundle, ow, oh, vw, vh = left.split()
            got = Manifest(BUILTIN / bundle / "manifest").sizes(int(ow), int(oh), int(vw), int(vh))
            want = [tuple(int(x) for x in s.split("x")) for s in right.split()]
            self.assertEqual(got, want, "pass_sizes.txt:%d" % n)
            count += 1
        self.assertGreaterEqual(count, 3)

    def test_panel_rotation(self):
        """THIMSY_PANEL_ROTATION is counter-clockwise (the session's --rotation, RetroArch's
        video_rotation); shade_core's rotation is clockwise. Anchored on real panels' device-tree
        rotation (panel-common: counter-clockwise mounting)."""
        def from_env(text: str) -> int:
            if not re.fullmatch(r"-?\d{1,6}", text):
                return 0
            v = int(text)
            if v % 90:
                return 0
            return (360 - v % 360) % 360

        kinds = set()
        for n, line in _lines(PLANE / "tests" / "fixtures" / "panel_rotation.txt"):
            left, right = [s.strip() for s in line.split("->")]
            kind, *a = left.split()
            kinds.add(kind)
            if kind == "env":
                self.assertEqual(from_env(a[0]), int(right), "panel_rotation.txt:%d" % n)
            elif kind == "panel":
                _name, pw, ph, dt = a[0], int(a[1]), int(a[2]), int(a[3])
                env, x, y = (int(v) for v in right.split())
                self.assertEqual(env, (360 - dt) % 360, "panel_rotation.txt:%d: the session passes the inverse" % n)
                rot = from_env(str(env))
                self.assertEqual(rot, dt, "panel_rotation.txt:%d: the shader turns as the panel is mounted" % n)
                lw, lh = logical_size(rot, pw, ph)
                self.assertEqual(l2p(rot, lw, lh, 0.0, 0.0), (float(x), float(y)), "panel_rotation.txt:%d" % n)
            else:
                self.fail("panel_rotation.txt:%d: unknown kind %s" % (n, kind))
        self.assertEqual(kinds, {"env", "panel"})


class Bundles(unittest.TestCase):
    """The built-in bundles against the shared model."""

    def test_every_builtin_type_has_a_bundle(self):
        names = [name for name, custom, _crop in model_types().values() if name and not custom]
        self.assertIn("crt-simple", names)
        self.assertEqual(sorted(names), sorted(BUNDLES), "one bundle per built-in type, named as the type")
        self.assertEqual(sorted(p.name for p in BUILTIN.iterdir() if p.is_dir()), sorted(BUNDLES))

    def test_manifests_bind_their_type(self):
        """A built-in with parameters binds them from the shared model; none lists them itself."""
        for bundle in BUNDLES:
            m = Manifest(BUILTIN / bundle / "manifest")
            has_params = bool(bound_uniforms(bundle)) if bundle in GAMMAOS_PORTS else False
            self.assertEqual(m.builtin, bundle if has_params else "", bundle)
            self.assertFalse([p for p in m.params if "key" in p], "%s lists a param line" % bundle)
            self.assertEqual(m.needs, "es100", "%s: built-ins also run in a GLES 2 game's context (S2)" % bundle)

    def test_every_bound_uniform_is_declared_and_read(self):
        for bundle in GAMMAOS_PORTS:
            m = Manifest(BUILTIN / bundle / "manifest")
            code = "".join(strip_comments((BUILTIN / bundle / p["file"]).read_text(encoding="utf-8")) for p in m.passes)
            manifest_text = (BUILTIN / bundle / "manifest").read_text(encoding="utf-8")
            for u in bound_uniforms(bundle):
                if ("@%s" % u) in manifest_text:
                    continue  # a pass size factor
                self.assertRegex(code, r"\buniform float %s;" % u, "%s never declares %s" % (bundle, u))
                uses = len(re.findall(r"\b%s\b" % u, code)) - len(re.findall(r"\buniform float %s;" % u, code))
                self.assertGreater(uses, 0, "%s declares %s and never reads it" % (bundle, u))


# --- The GLSL --------------------------------------------------------------------------------------

def runner_known_names() -> List[str]:
    text = RUNNER.read_text(encoding="utf-8")
    start = text.index("kExact[] = {")
    return re.findall(r'\{"(\w+)",\s*[US]_\w+\}', text[start:text.index("};", start)])


INDEXED = re.compile(r"^(PassOutput|PassFeedback|OriginalHistory|PassOutputSize|PassFeedbackSize|OriginalHistorySize)(\d+)$")


def strip_comments(src: str) -> str:
    src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    return re.sub(r"//[^\n]*", "", src)


def sections(src: str) -> Tuple[str, str]:
    code = strip_comments(src)
    m = re.search(r"#if defined\(VERTEX\)\n(.*?)#elif defined\(FRAGMENT\)\n(.*?)#endif\s*$", code, flags=re.S)
    assert m, "the VERTEX and FRAGMENT sections"
    return m.group(1), m.group(2)


def preamble(version: int, fragment: bool) -> str:
    """The runner's preamble (runner.c preamble()), for the validator."""
    ver = {100: "#version 100\n", 300: "#version 300 es\n", 310: "#version 310 es\n"}[version]
    if not fragment:
        return (ver + "#define VERTEX 1\nprecision highp float;\n#define TS_ATTR %s\n#define TS_VARY %s\n#line 1\n"
                % (("in", "out") if version >= 300 else ("attribute", "varying")))
    if version >= 300:
        return (ver + "#define FRAGMENT 1\nprecision highp float;\n#define TS_VARY in\n"
                "#define TS_TEX(s, uv) texture(s, uv)\nout vec4 ts_FragColor;\n#define TS_FRAG_COLOR ts_FragColor\n"
                "#line 1\n")
    return (ver + "#define FRAGMENT 1\n#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\n"
            "precision mediump float;\n#endif\n#define TS_VARY varying\n#define TS_TEX(s, uv) texture2D(s, uv)\n"
            "#define TS_FRAG_COLOR gl_FragColor\n#line 1\n")


# Words a portable pass may not use as identifiers: the GLSL ES 1.00 (section 3.7) and 3.00
# (section 3.7) "reserved for future use" lists, plus 3.00's keywords that 1.00 lacks (a 1.00
# identifier named 'sample', 'flat' or 'layout' breaks the 3.00 compile).
GLSL_ES_RESERVED = frozenset("""
asm class union enum typedef template this packed resource goto switch default inline noinline
volatile public static extern external interface long short double half fixed unsigned superp input
output hvec2 hvec3 hvec4 dvec2 dvec3 dvec4 fvec2 fvec3 fvec4 sampler1D sampler3DRect sampler1DShadow
sampler2DRect sampler2DRectShadow sampler1DArray sampler1DArrayShadow isampler1D isampler1DArray
usampler1D usampler1DArray sampler2DMS isampler2DMS usampler2DMS sampler2DMSArray isampler2DMSArray
usampler2DMSArray samplerBuffer isamplerBuffer usamplerBuffer filter image1D iimage1D uimage1D
image1DArray iimage1DArray uimage1DArray imageBuffer iimageBuffer uimageBuffer image2DRect
iimage2DRect uimage2DRect image2DMS iimage2DMS uimage2DMS image2DMSArray iimage2DMSArray
uimage2DMSArray sizeof cast namespace using attribute varying coherent restrict readonly writeonly
atomic_uint noperspective patch sample subroutine common partition active
centroid flat smooth layout case uint uvec2 uvec3 uvec4 sampler3D sampler2DShadow samplerCubeShadow
sampler2DArray sampler2DArrayShadow isampler2D isampler3D isamplerCube isampler2DArray usampler2D
usampler3D usamplerCube usampler2DArray invariant
image2D image3D imageCube image2DArray iimage2D iimage3D iimageCube iimage2DArray uimage2D uimage3D
uimageCube uimage2DArray
""".split())

# The gl_ built-ins the passes use (any other name starting with gl_ is reserved).
GL_BUILTINS_USED = frozenset({"gl_Position", "gl_FragCoord", "gl_FragColor"})


def pass_files():
    for bundle in BUNDLES:
        m = Manifest(BUILTIN / bundle / "manifest")
        for i, p in enumerate(m.passes):
            yield bundle, m, i, BUILTIN / bundle / p["file"]


class ShaderSources(unittest.TestCase):

    def test_preamble_matches_the_runner(self):
        text = RUNNER.read_text(encoding="utf-8")
        for needle in ("#define TS_TEX(s, uv) texture2D(s, uv)", "#define TS_TEX(s, uv) texture(s, uv)",
                       "out vec4 ts_FragColor;", "#define TS_FRAG_COLOR gl_FragColor", "#define TS_ATTR %s",
                       "#ifdef GL_FRAGMENT_PRECISION_HIGH", '"#version 300 es\\n"', '"#version 100\\n"'):
            self.assertIn(needle, text, "runner.c's preamble changed: update preamble() here")

    def test_headers_name_their_android_source(self):
        for bundle, _m, i, path in pass_files():
            head = path.read_text(encoding="utf-8").split("\n#if defined(VERTEX)")[0]
            self.assertIn("SPDX-License-Identifier:", head, path)
            self.assertRegex(head, r"Thimsy OS global shader: .+\(%s\), pass %d of \d+" % (re.escape(bundle), i), path)
            self.assertIn("Android source:", head, path)
            self.assertRegex(head, r"Port status: (exact|EXACT)\b", "%s: every built-in is an exact port" % path)
            self.assertNotIn("PROVISIONAL", head, path)
            if bundle in GAMMAOS_PORTS:
                self.assertIn("https://github.com/TheGammaSqueeze/GammaOSNextDistribution-14/", head, path)
                self.assertIn(GAMMAOS_COMMIT, head, "%s names the commit it was ported from" % path)
                self.assertIn("SPDX-License-Identifier: Apache-2.0", head, "%s keeps its source's licence" % path)

    def test_portable_glsl(self):
        for bundle, _m, _i, path in pass_files():
            src = path.read_text(encoding="utf-8")
            code = strip_comments(src)
            self.assertNotIn("#version", code, "%s: the runner writes the #version line" % path)
            self.assertEqual(code.count("{"), code.count("}"), path)
            self.assertEqual(code.count("("), code.count(")"), path)
            vert, frag = sections(src)
            for name, rx in (("texture2D/texture", r"\btexture(2D)?\s*\("), ("gl_FragColor", r"\bgl_FragColor\b"),
                             ("attribute", r"\battribute\b"), ("varying", r"\bvarying\b"),
                             ("in/out qualifier", r"^\s*(in|out)\s+\w+\s+\w+\s*;"), ("uint", r"\buint\b"),
                             ("texelFetch", r"\btexelFetch\b"), ("switch", r"\bswitch\b"),
                             ("array constructor", r"\]\s*\(")):
                self.assertIsNone(re.search(rx, code, flags=re.M), "%s: %s is not portable; use TS_* names" % (path, name))
            self.assertIn("TS_FRAG_COLOR", frag, path)
            self.assertIn("gl_Position", vert, path)
            self.assertIn("TS_ATTR vec2 aPosition;", vert, path)
            # GLSL ES 1.00 Appendix A: for loops with an int index, a constant bound, a constant step.
            for m in re.finditer(r"for\s*\(([^)]*)\)", code):
                self.assertRegex(m.group(1), r"^int (\w+) = \d+; \1 (<|<=) \d+; \1\+\+$",
                                 "%s: loop '%s' is not ES 1.00's form" % (path, m.group(1)))

    def test_no_reserved_words(self):
        """One source is compiled as GLSL ES 1.00 and as 3.00 (runner.c picks #version 300 es on every
        GLES 3 context, which is every target's), so no identifier may be a word either version
        reserves: Mesa's lexer refuses them, and the pass fails with compile_fail on the device."""
        for _bundle, _m, _i, path in pass_files():
            self._check_reserved(strip_comments(path.read_text(encoding="utf-8")), str(path))
        runner = RUNNER.read_text(encoding="utf-8")
        start = runner.index("kCopySource =")
        copy = "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', runner[start:runner.index(";\n", start)]))
        self.assertIn("uSampleFromLogical", copy)
        self._check_reserved(copy.replace("\\n", "\n"), "runner.c kCopySource")

    def test_the_reserved_word_check_catches_active(self):
        with self.assertRaises(AssertionError):
            self._check_reserved("void main() {\n    vec4 active = vec4(0.0);\n}\n", "sample")

    def _check_reserved(self, code: str, where: str):
        for n, line in enumerate(code.splitlines(), 1):
            if line.lstrip().startswith("#"):
                continue  # preprocessor lines: defined(VERTEX) and the like
            for word in re.findall(r"\b[A-Za-z_]\w*\b", line):
                self.assertNotIn(word, GLSL_ES_RESERVED, "%s line %d: '%s' is reserved in GLSL ES 1.00 or 3.00"
                                 % (where, n, word))
                self.assertNotIn("__", word, "%s line %d: '%s': names with __ are reserved" % (where, n, word))
                if word.startswith("gl_"):
                    self.assertIn(word, GL_BUILTINS_USED, "%s line %d: '%s': gl_ names are reserved" % (where, n, word))

    def test_uniforms_are_set_by_the_runner(self):
        known = set(runner_known_names())
        self.assertIn("uOriginalFromPanel", known)
        for bundle, m, i, path in pass_files():
            vert, frag = sections(path.read_text(encoding="utf-8"))
            params = {p["uniform"] for p in m.params}
            for stage in (vert, frag):
                for typ, name in re.findall(r"^\s*uniform\s+(\w+)\s+(\w+)\s*;", stage, flags=re.M):
                    idx = INDEXED.match(name)
                    if idx:
                        n = int(idx.group(2))
                        if idx.group(1) in ("PassOutput", "PassOutputSize"):
                            self.assertLess(n, i, "%s reads pass %d's output, which is not drawn yet" % (path, n))
                        if idx.group(1) == "PassFeedback":
                            self.assertIn(n, m.feedback, "%s: feedback %d is not in the manifest" % (path, n))
                        if idx.group(1) == "OriginalHistory":
                            self.assertLessEqual(n, m.history, "%s: history %d is deeper than the manifest's" % (path, n))
                        continue
                    if name in params:
                        self.assertEqual(typ, "float", "%s: params are floats" % path)
                        continue
                    self.assertIn(name, known, "%s: the runner never sets uniform %s" % (path, name))
                    if name in ("Original", "Source"):
                        self.assertEqual(typ, "sampler2D", path)
            # A pass sampling the game texture itself carries the rotation (4.1).
            if re.search(r"\bOriginal\b", frag):
                self.assertTrue("uOriginalFromLogical" in frag or "uOriginalFromPanel" in frag, path)


def _validator() -> Optional[List[str]]:
    exe = shutil.which("glslangValidator")
    if exe:
        return [exe]
    try:  # an installed Python binding, if one is
        import glslang  # type: ignore  # noqa: F401
        return ["python-glslang"]
    except ImportError:
        return None


class GlslValidator(unittest.TestCase):
    """Each pass as GLSL ES 1.00 and 3.00, both stages, with the runner's preamble."""

    def test_compile_every_pass(self):
        tool = _validator()
        if tool is None:
            self.skipTest("no GLSL validator installed (glslangValidator or the Python glslang module); the "
                          "structural checks in ShaderSources still ran")
        if tool == ["python-glslang"]:
            self.skipTest("the Python glslang module is installed but its API is not wired here; install "
                          "glslangValidator to run this test")
        with tempfile.TemporaryDirectory() as tmp:
            for bundle, _m, i, path in pass_files():
                src = path.read_text(encoding="utf-8")
                for version in (100, 300):
                    for stage, frag in (("vert", False), ("frag", True)):
                        f = Path(tmp) / ("%s.%d.%d.%s" % (bundle, i, version, stage))
                        f.write_text(preamble(version, frag) + src, encoding="utf-8")
                        r = subprocess.run(tool + ["-S", stage, str(f)], capture_output=True, text=True, timeout=60)
                        self.assertEqual(r.returncode, 0, "%s as ES %d %s:\n%s%s" % (path, version, stage, r.stdout,
                                                                                    r.stderr))


# --- Wiring ----------------------------------------------------------------------------------------


class Wiring(unittest.TestCase):

    def test_exports_and_dlsym_table_agree(self):
        interpose = (PLANE / "src" / "shell" / "interpose.c").read_text(encoding="utf-8")
        real = (PLANE / "src" / "shell" / "real.c").read_text(encoding="utf-8")
        exported = set(re.findall(r"^TP_EXPORT [\w* ]*?\b(\w+)\(", interpose, flags=re.M))
        table = set(re.findall(r'\{"(\w+)", \(void\*\)\w+\}', real))
        api = {n for n in exported if n.startswith("thimsy_plane_")}
        self.assertEqual(exported - api, table, "every interposer is in dlsym's table, and only those")
        self.assertIn("thimsy_plane_shade_owned", api)
        header = (PLANE / "include" / "thimsy" / "plane.h").read_text(encoding="utf-8")
        for n in api:
            self.assertIn(n + "(", header)
        # overlay.md 2A.2's list plus the shader's record-only interposers (2A.7).
        for n in ("drmModeSetCrtc", "drmModePageFlip", "drmModeAtomicCommit", "eglSwapBuffers", "gbm_create_device",
                  "drmModeAddFB", "drmModeAddFB2", "drmModeAddFB2WithModifiers", "drmModeRmFB", "drmModeCloseFB",
                  "gbm_device_destroy", "eglTerminate"):
            self.assertIn(n, table)

    def test_makefiles_build_every_source(self):
        for lib, var_files in ((SHADE, ("CORE_NAMES", "IO_NAMES", "GL_NAMES")),
                               (PLANE, ("CORE_NAMES", "SHELL_NAMES"))):
            mk = (lib / "Makefile").read_text(encoding="utf-8")
            listed = set()
            for var in var_files:
                m = re.search(r"^%s := (.*)$" % var, mk, flags=re.M)
                self.assertIsNotNone(m, "%s: %s" % (lib.name, var))
                listed.update(m.group(1).split())
            on_disk = {str(p.relative_to(lib / "src").with_suffix("")).replace("\\", "/")
                       for p in (lib / "src").rglob("*.c")}
            self.assertEqual(listed, on_disk, "%s's Makefile and its sources differ" % lib.name)


if __name__ == "__main__":
    unittest.main()
