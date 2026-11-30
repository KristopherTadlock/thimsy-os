# SPDX-License-Identifier: MIT
"""Global shaders on Linux (OA-70, docs/linux/global-shaders.md): the runner's maths, the built-in
bundles and their GLSL, held to Android's numbers before any of the C is compiled (OA-36).

- The shared fixtures in linux/src/libthimsy-shade/tests/fixtures/ (crop projection and the sharp
  bilinear kernel's inputs, logical space and the four rotations, the store reader and the
  settings, each bundle's pass sizes) are checked here against a Python reference written from
  the same sources (Android's gammaCropProjection and ThimsySurfaceScaler::make, libthimsy's store
  format). The C core's tests (linux/src/libthimsy-shade/tests/core_test.c) read the same files, so
  once builds resume the C and this reference are held to the same numbers.
- The built-in parameters: libthimsy-shade's table (shade_params.inc), every built-in manifest and
  Nano's GsParamDef tables (nano/NanoMenuPS3Menu.cpp, which mirror ShaderControl) must agree.
- The GLSL: each pass names its Android source and port status, uses the runner's portable names
  so one file is GLSL ES 1.00 and 3.00, keeps ES 1.00's loop rules, and declares only uniforms the
  runner sets. When a GLSL validator is installed (glslangValidator on PATH, or the Python
  'glslang' module), each pass is also compiled as ES 1.00 and 3.00, vertex and fragment, with the
  runner's preamble; none is installed on the Windows host today, so that test skips and says so.
- Wiring: the hook's exported interposers, its dlsym table and its Makefile agree.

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
PARAMS_INC = SHADE / "include" / "thimsy" / "shade_params.inc"
RUNNER = SHADE / "src" / "gl" / "runner.c"
NANO_PS3 = REPO / "nano" / "NanoMenuPS3Menu.cpp"

BUNDLES = ("crt-simple", "lcd3x", "lcd-shader", "blur-fill", "4x3-cropped", "8x7-cropped")
TYPE_OF_PREFIX = {"crt-simple": "crt-simple", "lcd3x": "lcd3x", "lcd": "lcd-shader", "blurfill": "blur-fill"}


def _f(text: str) -> float:
    return float(text)


def _close(a: float, b: float) -> bool:
    return abs(a - b) <= 1e-3 * (1.0 + abs(b))


def _lines(path: Path):
    for n, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.strip()
        if line and not line.startswith("#"):
            yield n, line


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


# --- Reference: the store and the settings ---------------------------------------------------------


def kept(key: str) -> bool:
    return (key.startswith("persist.gammaos.shader.") or key.startswith("sys.thimsy.shader.")
            or key in ("sys.gammaos.nano.launch_app", "sys.gammaos.nano.app_launched"))


def unescape(text: str) -> str:
    out, i = [], 0
    while i < len(text):
        c = text[i]
        if c == "\\" and i + 1 < len(text):
            i += 1
            c = text[i]
            c = "\n" if c == "n" else "\r" if c == "r" else c
        out.append(c)
        i += 1
    return "".join(out)


def parse_persist(text: str) -> Dict[str, str]:
    out: Dict[str, str] = {}
    for line in text.split("\n"):
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        if not key or not kept(key) or not key.startswith("persist."):
            continue
        value = unescape(value)
        if value:
            out[key] = value
        else:
            out.pop(key, None)
    return out


_NUM = re.compile(r"^\s*[+-]?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?\s*$")


def parse_float(v: Optional[str]) -> Optional[float]:
    if v is None or not _NUM.match(v):
        return None
    f = float(v)
    return f if math.isfinite(f) and abs(f) <= 3.4e38 else None


def type_parse(v: Optional[str]) -> str:
    if not v:
        return "crt-simple"
    if v in ("lcd_shader", "lcdshader", "lcd"):
        return "lcd-shader"
    if v in ("blurfill", "blur_fill"):
        return "blur-fill"
    known = ("crt-simple", "lcd3x", "lcd-shader", "blur-fill", "4x3-cropped", "8x7-cropped", "custom-vk",
             "custom-gl", "custom")
    return v if v in known else "unknown"


def parse_bool(v: Optional[str], default: int) -> int:
    if v in ("1", "y", "yes", "on", "true"):
        return 1
    if v in ("0", "n", "no", "off", "false"):
        return 0
    return default


# --- The tables ------------------------------------------------------------------------------------

ParamRow = Tuple[str, str, float, float, float, float]  # suffix, uniform-or-label, min, max, step, default


def params_inc() -> List[Tuple[str, str, str, float, float, float, float]]:
    """shade_params.inc's rows: type, key suffix, uniform, min, max, step, default."""
    rows = []
    rx = re.compile(r'^TS_PARAM\(\s*(\w+),\s*(\w+),\s*"([^"]+)",\s*"([^"]+)",\s*([\d.]+)f,\s*([\d.]+)f,\s*([\d.]+)f,'
                    r'\s*([\d.]+)f\)\s*$')
    for line in PARAMS_INC.read_text(encoding="utf-8").splitlines():
        if line.startswith("TS_PARAM("):
            m = rx.match(line)
            assert m, line
            rows.append((m.group(2), m.group(3), m.group(4), _f(m.group(5)), _f(m.group(6)), _f(m.group(7)),
                         _f(m.group(8))))
    return rows


def nano_params() -> List[Tuple[str, float, float, float, float]]:
    """Nano's GsParamDef rows, in order: suffix, min, max, step, default."""
    text = NANO_PS3.read_text(encoding="utf-8", errors="replace")
    rx = re.compile(r'\{"([\w.-]+)",\s*"[^"]*",\s*([\d.]+)f,\s*([\d.]+)f,\s*([\d.]+)f,\s*([\d.]+)f,\s*\d+\}')
    out = []
    for name in ("kCrtParams", "kLcd3xParams", "kLcdParams", "kBlurParams"):
        start = text.index("const GsParamDef %s[] = {" % name)
        end = text.index("};", start)
        for m in rx.finditer(text[start:end]):
            out.append((m.group(1), _f(m.group(2)), _f(m.group(3)), _f(m.group(4)), _f(m.group(5))))
    return out


class Manifest:
    def __init__(self, path: Path):
        self.path = path
        self.needs = "es100"
        self.passes: List[Dict] = []
        self.params: List[Dict] = []
        self.history = 0
        self.feedback: List[int] = []
        for n, line in _lines(path):
            word, *rest = line.split()
            if word == "needs":
                self.needs = rest[0]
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

    def param_value(self, uniform: str, overrides: Dict[str, float]) -> float:
        if uniform in overrides:
            return overrides[uniform]
        for p in self.params:
            if p["uniform"] == uniform:
                return p["def"]
        raise KeyError(uniform)

    def sizes(self, ow: int, oh: int, vw: int, vh: int, overrides: Dict[str, float]) -> List[Tuple[int, int]]:
        out, src = [], (ow, oh)
        for i, p in enumerate(self.passes):
            scale = p["scale"] or ([["viewport", "1"]] * 2 if i == len(self.passes) - 1 else [["source", "1"]] * 2)
            dims = []
            for axis, (kind, factor) in enumerate(scale):
                f = self.param_value(factor[1:], overrides) if factor.startswith("@") else _f(factor)
                base = {"source": src[axis], "viewport": (vw, vh)[axis], "absolute": 1}[kind]
                v = base * f
                dims.append(1 if v < 1 else int(math.floor(v + 0.5)))
            src = (dims[0], dims[1])
            out.append(src)
        return out


# --- The tests -------------------------------------------------------------------------------------


class Fixtures(unittest.TestCase):
    """The shared fixtures against the Python reference."""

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
        self.assertGreaterEqual(n_proj, 10)
        self.assertGreaterEqual(n_unif, 3)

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

    def test_store_and_settings(self):
        store = parse_persist((FIXTURES / "store.props").read_text(encoding="utf-8"))
        self.assertFalse([k for k in store if "scraper" in k or "locale" in k], "only shader keys are kept")
        self.assertNotIn("hunter2", "".join(store.values()))
        rows = {r[1]: r for r in params_inc()}
        for n, line in _lines(FIXTURES / "store_expected.txt"):
            kind, rest = line.split(" ", 1)
            if kind == "kept":
                key, want = rest.split(" = ", 1)
                self.assertEqual(store.get(key), want.replace("<NL>", "\n"), "store_expected.txt:%d" % n)
            elif kind == "count":
                self.assertEqual(len(store), int(rest), "store_expected.txt:%d" % n)
            elif kind == "enabled":
                self.assertEqual(parse_bool(store.get("persist.gammaos.shader.enable"), 0), int(rest))
            elif kind == "type":
                self.assertEqual(type_parse(store.get("persist.gammaos.shader.type")), rest)
            elif kind == "param":
                suffix, want = rest.split()
                row = rows[suffix]
                v = parse_float(store.get("persist.gammaos.shader." + suffix))
                got = row[6] if v is None else min(max(v, row[3]), row[4])
                self.assertTrue(_close(got, float(want)), "store_expected.txt:%d: %s is %s" % (n, suffix, got))
            elif kind == "orientation":
                self.assertEqual(store.get("persist.gammaos.shader.blurfill.orientation", "auto"), rest)

    def test_pass_sizes(self):
        count = 0
        for n, line in _lines(FIXTURES / "pass_sizes.txt"):
            left, right = [s.strip() for s in line.split("->")]
            bundle, ow, oh, vw, vh, *over = left.split()
            m = Manifest(BUILTIN / bundle / "manifest")
            overrides = {k: float(v) for k, v in (o.split("=") for o in over)}
            got = m.sizes(int(ow), int(oh), int(vw), int(vh), overrides)
            want = [tuple(int(x) for x in s.split("x")) for s in right.split()]
            self.assertEqual(got, want, "pass_sizes.txt:%d" % n)
            count += 1
        self.assertGreaterEqual(count, 5)

    def test_panel_rotation(self):
        """THIMSY_PANEL_ROTATION is counter-clockwise (the session's --rotation, RetroArch's
        video_rotation); shade_core's rotation is clockwise; tp_panel_rotation converts, anchored on
        real panels' device-tree rotation (panel-common: counter-clockwise mounting)."""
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
        shadestate = (PLANE / "src" / "core" / "shadestate.c").read_text(encoding="utf-8")
        self.assertIn("(360 - v) % 360", shadestate, "tp_panel_rotation converts the direction")

    def test_c_tests_read_the_same_fixtures(self):
        c = (SHADE / "tests" / "core_test.c").read_text(encoding="utf-8")
        for name in ("crop_cases.txt", "rotation_cases.txt", "store.props", "store_expected.txt", "pass_sizes.txt"):
            self.assertIn('"%s"' % name, c)
        self.assertIn("panel_rotation.txt", (PLANE / "tests" / "core_test.c").read_text(encoding="utf-8"))


class Tables(unittest.TestCase):
    """libthimsy-shade's table, the manifests and Nano's GsParamDef tables agree."""

    def test_table_is_nanos(self):
        mine = [(r[1], r[3], r[4], r[5], r[6]) for r in params_inc()]
        nano = nano_params()
        self.assertEqual(len(nano), 22, "Nano's four tables have 22 sliders")
        self.assertEqual([m[0] for m in mine], [x[0] for x in nano], "same keys, same order")
        for a, b in zip(mine, nano):
            for x, y in zip(a[1:], b[1:]):
                self.assertTrue(_close(x, y), "%s: %s vs Nano's %s" % (a[0], a, b))

    def test_manifests_match_the_table(self):
        rows = params_inc()
        for r in rows:
            bundle = TYPE_OF_PREFIX[r[1].split(".", 1)[0]]
            m = Manifest(BUILTIN / bundle / "manifest")
            match = [p for p in m.params if p["uniform"] == r[2]]
            self.assertEqual(len(match), 1, "%s declares %s once" % (bundle, r[2]))
            p = match[0]
            self.assertEqual(p["key"], r[1], bundle)
            for k, v in (("min", r[3]), ("max", r[4]), ("step", r[5]), ("def", r[6])):
                self.assertTrue(_close(p[k], v), "%s %s %s: %s vs %s" % (bundle, r[2], k, p[k], v))

    def test_every_nano_type_has_a_bundle(self):
        text = NANO_PS3.read_text(encoding="utf-8", errors="replace")
        start = text.index("const GsType kShaderTypes[] = {")
        types = re.findall(r'\{"[^"]*",\s*"([^"]*)"\}', text[start:text.index("};", start)])
        self.assertIn("crt-simple", types)
        for t in types:
            if t in ("", "custom-vk", "custom-gl"):
                continue
            self.assertTrue((BUILTIN / t / "manifest").is_file(), "no bundle for Nano's type %s" % t)
        self.assertEqual(sorted(p.name for p in BUILTIN.iterdir() if p.is_dir()), sorted(BUNDLES))

    def test_aliases_are_nanos(self):
        """The runner folds the aliases Nano's shaderCurType folds, no more and no fewer."""
        text = NANO_PS3.read_text(encoding="utf-8", errors="replace")
        nano = re.findall(r'if \((t == "[^)]+)\) t = "([\w-]+)";', text)
        self.assertTrue(nano)
        settings = (SHADE / "src" / "core" / "settings.c").read_text(encoding="utf-8")
        for cond, target in nano:
            for alias in re.findall(r'"([\w-]+)"', cond):
                self.assertEqual(type_parse(alias), target)
                self.assertRegex(settings, r'strcmp\(v, "%s"\) == 0' % re.escape(alias))

    def test_blur_fill_orientation_values_are_nanos(self):
        text = NANO_PS3.read_text(encoding="utf-8", errors="replace")
        m = re.search(r'persist\.gammaos\.shader\.blurfill\.orientation\|([\w:,]+)\|', text)
        self.assertIsNotNone(m)
        values = [x.split(":")[0] for x in m.group(1).split(",")]
        manifest = Manifest(BUILTIN / "blur-fill" / "manifest")
        key = [p["key"] for p in manifest.params if p["uniform"] == "uOrientation"][0]
        self.assertEqual(key, "enum:blurfill.orientation:" + ",".join(values))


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
            self.assertRegex(head, r"Port status: (exact|PROVISIONAL)", path)
            exact = bundle in ("4x3-cropped", "8x7-cropped")
            self.assertEqual("Port status: exact" in head, exact, "%s: only the crop kernels are exact ports" % path)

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
        self.assertIn("uOriginalFromLogical", known)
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
                self.assertIn("uOriginalFromLogical", frag, path)

    def test_every_param_is_used(self):
        for bundle in BUNDLES:
            m = Manifest(BUILTIN / bundle / "manifest")
            text = "".join((BUILTIN / bundle / p["file"]).read_text(encoding="utf-8") for p in m.passes)
            manifest_text = (BUILTIN / bundle / "manifest").read_text(encoding="utf-8")
            for p in m.params:
                used = re.search(r"\buniform float %s;" % p["uniform"], text) or ("@%s" % p["uniform"]) in manifest_text
                self.assertTrue(used, "%s: param %s is never read" % (bundle, p["uniform"]))
            self.assertEqual(m.needs, "es100", "%s: built-ins also run in a GLES 2 game's context (S2)" % bundle)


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

    def test_the_hook_reads_only_shader_keys(self):
        """global-shaders.md 6.2: persist.props also holds the scraper account; the reader keeps none of it."""
        store = (SHADE / "src" / "core" / "store.c").read_text(encoding="utf-8")
        self.assertIn('"persist.gammaos.shader."', store)
        self.assertIn("ts_store_key_kept(key)", store)
        io = (SHADE / "src" / "io" / "store_io.c").read_text(encoding="utf-8")
        self.assertIn("memset(text, 0, len)", io, "the file's copy is wiped before it is freed")


if __name__ == "__main__":
    unittest.main()
