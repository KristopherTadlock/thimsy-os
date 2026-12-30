# SPDX-License-Identifier: MIT
"""Thimsy's SDL2 and SDL3 (SDL-PATCH, DECISIONS.md CU-SDL-PATCH-1 to CU-SDL-PATCH-14).

- the patch series in gpl/patches/sdl2/<version>/ and sdl3/<version>/ are well formed (an SPDX
  line, a provenance line, every hunk's line counts right) and sit in the folder of the version
  each recipe builds;
- the pure files (core, blit, plane, the glue's headers) are the same in both series, and the glue
  and its keyboard part are the same below their "Common" lines;
- every change to an upstream file is under SDL_THIMSY, so the series is inert without it;
- the environment the glue reads is the one its header documents; the hook entry points SDL looks
  up are the ones libthimsy-plane exports (or documents as reserved);
- the rotation bits SDL sets on its rotating plane are the ones the hook reads back as the panel's
  rotation (so the shader runs unturned on that buffer), and the connector names are the kernel's;
- the recipes build KMSDRM dynamically with OpenGL ES only, define SDL_THIMSY and link the hook;
  thimsy-sdl2 installs where thimsy-session preloads it from;
- the screen keyboard is Nano's, through the hook's keyboard calls, and the hook speaks nano-144's
  keyboard bridge (the keys Nano reads, CU-KEYBOARD);
- features/sdl.fragment puts Thimsy's SDL in every tier, and nothing selects Buildroot's SDL2.

Only the pure core and plane files are compiled here (the plane rules, against the plane hook's fixture; a
parked window's plane, against a kernel's plane rule), and nothing reaches SDL's upstream sources: the series were checked against the release tags with git
apply and GNU patch when written (CU-SDL-PATCH-9).
"""
from __future__ import annotations

import ctypes
import json
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
PATCHES = LINUX / "gpl" / "patches"
PLANE = LINUX / "src" / "libthimsy-plane"
sys.path.insert(0, str(LINUX / "tools"))

import defconfig  # noqa: E402

SERIES = {"sdl2": "2.32.10", "sdl3": "3.4.22"}
KMS = "src/video/kmsdrm/"
SHARED = ["SDL_kmsdrm_thimsy_core.h", "SDL_kmsdrm_thimsy_core.c", "SDL_kmsdrm_thimsy_blit.h",
          "SDL_kmsdrm_thimsy_blit.c", "SDL_kmsdrm_thimsy_plane.h", "SDL_kmsdrm_thimsy_plane.c",
          "SDL_kmsdrm_thimsy.h", "SDL_kmsdrm_thimsy_osk.h", "SDL_kmsdrm_thimsy_vulkan.h"]
# Thimsy's .c files with SDL2 and SDL3 names above a "Common" line and the same code below it.
SPLIT = ["SDL_kmsdrm_thimsy.c", "SDL_kmsdrm_thimsy_osk.c", "SDL_kmsdrm_thimsy_vulkan.c"]
HUNK_RE = re.compile(r"^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@")


def series_files(name: str) -> list:
    return sorted((PATCHES / name / SERIES[name]).glob("*.patch"))


def parse_patch(path: Path) -> dict:
    """{file: {"new": bool, "hunks": [(old_start, old_len, new_start, new_len, lines)]}}"""
    files = {}
    cur = None
    lines = path.read_text(encoding="utf-8").split("\n")
    i = 0
    while i < len(lines):
        line = lines[i]
        if line.startswith("+++ b/"):
            cur = {"new": lines[i - 1] == "--- /dev/null", "hunks": []}
            files[line[len("+++ b/"):]] = cur
        elif line.startswith("@@"):
            m = HUNK_RE.match(line)
            assert m, (path.name, line)
            o_len = int(m.group(2)) if m.group(2) is not None else 1
            n_len = int(m.group(4)) if m.group(4) is not None else 1
            body = []
            o = n = 0
            i += 1
            while i < len(lines) and (o < o_len or n < n_len):
                b = lines[i]
                if b.startswith("\\"):
                    i += 1
                    continue
                tag = b[:1]
                if tag == " ":
                    o += 1
                    n += 1
                elif tag == "-":
                    o += 1
                elif tag == "+":
                    n += 1
                else:
                    raise AssertionError("%s: bad hunk line %r" % (path.name, b))
                body.append(b)
                i += 1
            assert (o, n) == (o_len, n_len), (path.name, line, o, n)
            cur["hunks"].append((int(m.group(1)), o_len, int(m.group(3)), n_len, body))
            continue
        i += 1
    return files


def new_file(name: str, rel: str) -> str:
    """Thimsy's own file rel as the whole series leaves it: the file a patch adds, then every later
    patch's hunks on it, each at its line (an offset allowed) with its old lines matching exactly,
    as git apply and GNU patch would need them with no fuzz."""
    text = None
    for p in series_files(name):
        f = parse_patch(p).get(rel)
        if not f:
            continue
        if f["new"]:
            assert text is None and len(f["hunks"]) == 1, (p.name, rel)
            text = [b[1:] for b in f["hunks"][0][4]]
            continue
        assert text is not None, (p.name, rel)
        shift = 0
        for old_start, old_len, _new_start, _new_len, body in f["hunks"]:
            old = [b[1:] for b in body if b[:1] in " -"]
            new = [b[1:] for b in body if b[:1] in " +"]
            at = old_start - 1 + shift
            if text[at:at + old_len] != old:
                found = [i for i in range(len(text)) if text[i:i + old_len] == old]
                assert len(found) == 1, (p.name, rel, old_start, len(found))
                at = found[0]
            text[at:at + old_len] = new
            shift = at + len(new) - (old_start - 1 + old_len)
    assert text is not None, (name, rel)
    return "\n".join(text) + "\n"


# A plane and its CRTC as the kernel keeps them. Plane 50 (the one that turns), its primary 51, CRTC 40,
# connector 70; a property's id is its object's times 100 plus its place in kNames.
RELIGHT_C = r"""
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "SDL_kmsdrm_thimsy_plane.h"

static const char *const kNames[] = {"FB_ID", "CRTC_ID", "SRC_X", "SRC_Y", "SRC_W", "SRC_H", "CRTC_X", "CRTC_Y",
                                     "CRTC_W", "CRTC_H", "rotation", "MODE_ID", "ACTIVE"};
#define N 13
enum { FB, CRTC, SRC_W = 4, SRC_H, CRTC_W = 8, CRTC_H, ROT, MODE, ACTIVE };

typedef struct { int n; uint32_t obj[32], prop[32]; uint64_t value[32]; } req_t;
static uint64_t state[100][N];
static int commits, revoked;

static int cap(int fd, uint64_t c, uint64_t v) { (void)fd; (void)c; (void)v; return 0; }
static drmModeObjectPropertiesPtr get_props(int fd, uint32_t obj, uint32_t type)
{
    drmModeObjectPropertiesPtr p = calloc(1, sizeof(*p));
    int i;
    (void)fd;
    (void)type;
    p->count_props = N;
    p->props = calloc(N, sizeof(*p->props));
    p->prop_values = calloc(N, sizeof(*p->prop_values));
    for (i = 0; i < N; i++) {
        p->props[i] = obj * 100 + (uint32_t)i;
        p->prop_values[i] = state[obj][i];
    }
    return p;
}
static void free_props(drmModeObjectPropertiesPtr p) { free(p->props); free(p->prop_values); free(p); }
static drmModePropertyPtr get_prop(int fd, uint32_t id)
{
    drmModePropertyPtr p = calloc(1, sizeof(*p));
    (void)fd;
    p->prop_id = id;
    strcpy(p->name, kNames[id % 100]);
    return p;
}
static void free_prop(drmModePropertyPtr p) { free(p); }
static int make_blob(int fd, const void *data, size_t size, uint32_t *id)
{ (void)fd; (void)data; (void)size; *id = 9; return 0; }
static int drop_blob(int fd, uint32_t id) { (void)fd; (void)id; return 0; }
static drmModeAtomicReqPtr req_new(void) { return (drmModeAtomicReqPtr)calloc(1, sizeof(req_t)); }
static void req_free(drmModeAtomicReqPtr r) { free(r); }
static int req_add(drmModeAtomicReqPtr req, uint32_t obj, uint32_t prop, uint64_t value)
{
    req_t *r = (req_t *)req;
    r->obj[r->n] = obj;
    r->prop[r->n] = prop % 100;
    r->value[r->n] = value;
    return ++r->n;
}
static int commit(int fd, drmModeAtomicReqPtr req, uint32_t flags, void *ud)
{
    uint64_t next[100][N];
    const req_t *r = (const req_t *)req;
    int i;
    (void)fd;
    (void)ud;
    commits++;
    if (revoked) {
        return -ENOENT;
    }
    memcpy(next, state, sizeof(next));
    for (i = 0; i < r->n; i++) {
        next[r->obj[i]][r->prop[i]] = r->value[i];
    }
    if ((next[50][FB] == 0) != (next[50][CRTC] == 0) || (next[51][FB] == 0) != (next[51][CRTC] == 0)) {
        return -EINVAL;
    }
    if (!(flags & DRM_MODE_ATOMIC_TEST_ONLY)) {
        memcpy(state, next, sizeof(state));
    }
    return 0;
}
static int shown(uint32_t fb)
{
    return state[50][FB] == fb && state[50][CRTC] == 40 && state[50][SRC_W] == (uint64_t)640 << 16 &&
           state[50][SRC_H] == (uint64_t)480 << 16 && state[50][CRTC_W] == 480 && state[50][CRTC_H] == 640 &&
           state[50][ROT] == DRM_MODE_ROTATE_90 && state[51][FB] == 0 && state[51][CRTC] == 0 &&
           state[40][MODE] == 9 && state[40][ACTIVE] == 1 && state[70][CRTC] == 40;
}
/* The plane off and upright, Nano's picture on the primary. */
static void park(void)
{
    state[50][FB] = state[50][CRTC] = 0;
    state[50][ROT] = DRM_MODE_ROTATE_0;
    state[51][FB] = 7;
    state[51][CRTC] = 40;
}

static int failures;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); failures++; } } while (0)

int main(void)
{
    THIMSY_DrmFns d;
    THIMSY_Plane pl;
    drmModeModeInfo mode;
    memset(&d, 0, sizeof(d));
    d.SetClientCap = cap;
    d.ObjectGetProperties = get_props;
    d.FreeObjectProperties = free_props;
    d.GetProperty = get_prop;
    d.FreeProperty = free_prop;
    d.CreatePropertyBlob = make_blob;
    d.DestroyPropertyBlob = drop_blob;
    d.AtomicAlloc = req_new;
    d.AtomicFree = req_free;
    d.AtomicAddProperty = req_add;
    d.AtomicCommit = commit;
    memset(&pl, 0, sizeof(pl));
    pl.plane_id = 50;
    pl.primary_id = 51;
    pl.crtc_id = 40;
    pl.connector_id = 70;
    pl.rotation_bit = DRM_MODE_ROTATE_90;
    memset(&mode, 0, sizeof(mode));
    mode.hdisplay = 480;
    mode.vdisplay = 640;

    CHECK(THIMSY_PlaneRelight(&d, 3, &pl, &mode, 1, 640, 480) == -EINVAL && commits == 0); /* never lit */
    CHECK(THIMSY_PlaneLight(&d, 3, &pl, &mode, 1, 640, 480) == 0 && shown(1));
    commits = 0;
    CHECK(THIMSY_PlaneFlip(&d, 3, &pl, 2, NULL) == 0 && shown(2) && commits == 1);

    park();
    revoked = 1; /* the lease went and the new one is not there yet */
    CHECK(THIMSY_PlaneFlip(&d, 3, &pl, 1, NULL) == -ENOENT);
    CHECK(THIMSY_PlaneRelight(&d, 3, &pl, &mode, 1, 640, 480) == -ENOENT && pl.lit && !pl.failed);
    revoked = 0;
    CHECK(THIMSY_PlaneFlip(&d, 3, &pl, 1, NULL) == -EINVAL); /* the framebuffer alone lights nothing */
    CHECK(THIMSY_PlaneRelight(&d, 3, &pl, &mode, 1, 640, 480) == 0 && shown(1));
    commits = 0;
    CHECK(THIMSY_PlaneFlip(&d, 3, &pl, 2, NULL) == 0 && shown(2) && commits == 1);

    THIMSY_PlaneOff(&d, 3, &pl);
    CHECK(state[50][FB] == 0 && state[50][CRTC] == 0 && state[50][ROT] == DRM_MODE_ROTATE_0 && !pl.lit);
    return failures != 0;
}
"""


class SeriesTest(unittest.TestCase):
    def test_headers_and_hunks(self):
        for name in SERIES:
            files = series_files(name)
            self.assertGreaterEqual(len(files), 4, name)
            for p in files:
                head = p.read_text(encoding="utf-8").split("\n")
                self.assertEqual(head[0], "SPDX-License-Identifier: Zlib", p.name)
                self.assertTrue(head[1].startswith("Thimsy-Provenance: "), p.name)
                self.assertRegex(p.name, r"^\d{4}-thimsy-[a-z0-9-]+\.patch$")
                parsed = parse_patch(p)
                self.assertTrue(parsed, p.name)
                for rel, f in parsed.items():
                    self.assertTrue(f["hunks"], (p.name, rel))

    def test_versions_match_recipes(self):
        sdl3 = (LINUX / "package" / "thimsy-sdl3" / "thimsy-sdl3.mk").read_text(encoding="utf-8")
        self.assertIn("THIMSY_SDL3_VERSION = %s\n" % SERIES["sdl3"], sdl3)
        self.assertIn("gpl/patches/sdl3/$(THIMSY_SDL3_VERSION)", sdl3)
        sdl2 = (LINUX / "package" / "thimsy-sdl2" / "thimsy-sdl2.mk").read_text(encoding="utf-8")
        self.assertIn("THIMSY_SDL2_VERSION = %s\n" % SERIES["sdl2"], sdl2)
        self.assertIn("gpl/patches/sdl2/$(THIMSY_SDL2_VERSION)", sdl2)
        # Only version folders: Buildroot's own sdl2/sdl3 (BR2_GLOBAL_PATCH_DIR) never reads them.
        for name in SERIES:
            self.assertEqual(list((PATCHES / name).glob("*.patch")), [], name)

    def test_shared_files_identical(self):
        # As the whole series leaves them: a later patch that mends one series only is seen too.
        for name in SERIES:
            added = [rel for p in series_files(name) for rel, f in parse_patch(p).items() if f["new"]]
            self.assertEqual(sorted(added), sorted(KMS + f for f in SHARED + SPLIT), name)
        for f in SHARED:
            self.assertEqual(new_file("sdl2", KMS + f), new_file("sdl3", KMS + f), f)
        marker = "/* ---- Common to Thimsy's SDL2 and SDL3 series"
        for f in SPLIT:
            g2 = new_file("sdl2", KMS + f)
            g3 = new_file("sdl3", KMS + f)
            self.assertIn(marker, g2, f)
            # The entry points SDL calls differ in their types: compared up to them.
            end = "/* ---- SDL"
            c2 = g2[g2.index(marker):]
            c3 = g3[g3.index(marker):]
            if end in c2:
                c2, c3 = c2[:c2.index(end)], c3[:c3.index(end)]
            self.assertEqual(c2, c3, f)

    def test_new_files_guarded(self):
        for name in SERIES:
            for f in SHARED + SPLIT:
                text = new_file(name, KMS + f)
                self.assertIn("Permission is granted to anyone to use this software", text, f)
                if f.endswith(".c"):
                    self.assertRegex(text, r"#(ifdef SDL_THIMSY|if defined\(SDL_VIDEO_DRIVER_KMSDRM\) && "
                                           r"(defined\(SDL_VIDEO_VULKAN\) && )?defined\(SDL_THIMSY\))", f)

    def test_upstream_changes_under_sdl_thimsy(self):
        for name in SERIES:
            for p in series_files(name):
                for rel, f in parse_patch(p).items():
                    if f["new"]:
                        continue
                    for h in f["hunks"]:
                        added = [b for b in h[4] if b.startswith("+")]
                        removed = [b for b in h[4] if b.startswith("-")]
                        self.assertTrue(added, (p.name, rel, h[0]))
                        self.assertTrue(any("SDL_THIMSY" in b for b in added), (p.name, rel, h[0]))
                        # Upstream lines are kept (in an #else) unless a hunk only splits one.
                        self.assertLessEqual(len(removed), 1, (p.name, rel, h[0]))


class GlueTest(unittest.TestCase):
    def glue(self, name="sdl3"):
        return new_file(name, KMS + "SDL_kmsdrm_thimsy.c")

    def test_environment_documented(self):
        header = new_file("sdl3", KMS + "SDL_kmsdrm_thimsy.h")
        read = set(re.findall(r'SDL_getenv\("(\w+)"\)', self.glue()))
        documented = set(re.findall(r"^\s+(THIMSY_\w+)\s{2,}", header, flags=re.M))
        self.assertEqual(read, documented)
        self.assertIn("THIMSY_PANEL_ROTATION", read)
        self.assertIn("THIMSY_OUTPUT", read)

    def test_hook_entry_points(self):
        looked_up = set(re.findall(r'hook_symbol\("(\w+)"\)', self.glue()))
        route = parse_patch(series_files("sdl3")[1])
        loadso = "\n".join(b for f in route.values() for h in f["hunks"] for b in h[4])
        looked_up |= set(re.findall(r'"(thimsy_plane_\w+)"', loadso))
        looked_up |= set(re.findall(r'"(thimsy_plane_\w+)"', self.glue()))
        looked_up |= set(re.findall(r'"(thimsy_plane_\w+)"', new_file("sdl3", KMS + "SDL_kmsdrm_thimsy_osk.c")))
        header = (PLANE / "include" / "thimsy" / "plane.h").read_text(encoding="utf-8")
        exported = set()
        for src in (PLANE / "src" / "shell").glob("*.c"):
            text = src.read_text(encoding="utf-8")
            # Every export carries export.h's TP_EXPORT, never the attribute spelled out.
            self.assertNotIn('visibility("default")', text, src.name)
            exported |= set(re.findall(r"^TP_EXPORT [\w* ]*?\b(thimsy_plane_\w+)\(", text, flags=re.M))
        for n in looked_up:
            self.assertIn(n, header, n)
        self.assertEqual(looked_up - exported, {"thimsy_plane_shade_blit"},
                         "only the fused shader blit is reserved, not yet written (CU-SDL-PATCH-6)")
        self.assertIn("thimsy_plane_gate_listener", exported)
        self.assertIn("thimsy_plane_ready", exported)
        for n in ("open", "poll", "close"):
            self.assertIn("thimsy_plane_osk_" + n, looked_up)

    def test_only_a_ready_hook_is_used(self):
        # SDL_LoadFunction (0002) and the glue use the hook only when thimsy_plane_ready() says it can
        # forward (a linked hook that found no real function, or THIMSY_HOOK=none; CU-SDL-PATCH-3, 13).
        for name in SERIES:
            route = parse_patch(series_files(name)[1])
            loadso = "\n".join(b for f in route.values() for h in f["hunks"] for b in h[4])
            self.assertIn('dlsym(thimsy_hook, "thimsy_plane_ready")', loadso, name)
            self.assertIn("if (ready && ready() && dladdr(probe, &info)", loadso, name)
            glue = self.glue(name)
            self.assertIn('dlsym(handle, "thimsy_plane_ready")', glue, name)
            self.assertIn("if (!ready || !ready())", glue, name)
        real = (PLANE / "src" / "shell" / "real.c").read_text(encoding="utf-8")
        self.assertIn('dlopen("libc.so.6", RTLD_NOW | RTLD_NOLOAD)', real)
        self.assertIn('strcmp(off, "none") == 0', real)

    def test_copy_state_released_when_the_window_leaves_copy(self):
        # A raw-GL window made again as a renderer or plane window drops copy (i)'s blit context and
        # gives the shading back to the hook (CU-SDL-PATCH-6).
        glue = self.glue()
        create = glue[glue.index("struct gbm_surface *KMSDRM_Thimsy_CreateGbmSurface("):]
        create = create[:create.index("\n}\n")]
        self.assertIn("if (tw->mode != THIMSY_MODE_COPY) {", create)
        self.assertEqual(create.count("thimsy_copy_release(tw);"), 2)
        gone = glue[glue.index("void KMSDRM_Thimsy_WindowGone("):]
        self.assertIn("thimsy_copy_release(tw);", gone[:gone.index("\n}\n")])

    def test_plane_zpos_is_the_ranges_minimum(self):
        plane = new_file("sdl3", KMS + "SDL_kmsdrm_thimsy_plane.c")
        self.assertIn("pd->zpos = pr->count_values >= 1 ? (int)pr->values[0] : (int)props->prop_values[k];", plane)

    def test_plane_left_unturned(self):
        # The kernel keeps a plane's rotation when it goes off; the Quick Menu or Nano may use it next.
        for name in SERIES:
            plane = new_file(name, KMS + "SDL_kmsdrm_thimsy_plane.c")
            off = plane[plane.index("void THIMSY_PlaneOff("):]
            self.assertIn("d->AtomicAddProperty(req, pl->plane_id, pl->rotation, DRM_MODE_ROTATE_0);",
                          off[:off.index("\n}\n")], name)

    def test_a_refused_flip_sends_the_whole_state_again(self):
        # Keep Running (CU-TURN-11): the plane went off while the program was parked.
        for name in SERIES:
            glue = self.glue(name)
            swap = glue[glue.index("int KMSDRM_Thimsy_SwapWindow("):]
            swap = swap[:swap.index("\n}\n")]
            self.assertRegex(swap, r"THIMSY_PlaneFlip\([^;]*;\s+if \(ret == 0\) \{\s+windata->waiting_for_flip = "
                                   r"THIMSY_TRUE;\s+\} else if \(ret == -EBUSY \|\|\s+THIMSY_PlaneRelight\(", name)

    @unittest.skipIf(sys.platform == "win32" or shutil.which("cc") is None, "no C compiler")
    def test_a_parked_windows_plane_is_lit_again(self):
        """The plane file, compiled, against a kernel that refuses a framebuffer on a plane with no CRTC."""
        flags = subprocess.run(["pkg-config", "--cflags", "libdrm"], capture_output=True, text=True) \
            if shutil.which("pkg-config") else None
        if flags is None or flags.returncode != 0:
            self.skipTest("no libdrm headers")
        with tempfile.TemporaryDirectory() as tmp:
            files = ["SDL_kmsdrm_thimsy_core.h", "SDL_kmsdrm_thimsy_core.c", "SDL_kmsdrm_thimsy_plane.h",
                     "SDL_kmsdrm_thimsy_plane.c"]
            for f in files:
                (Path(tmp) / f).write_text(new_file("sdl3", KMS + f), encoding="utf-8")
            (Path(tmp) / "relight.c").write_text(RELIGHT_C, encoding="utf-8")
            exe = Path(tmp) / "relight"
            subprocess.run(["cc", "-DSDL_THIMSY", "-Wall", "-Wextra", "-Werror", *flags.stdout.split(), "-o", str(exe)] +
                           [str(Path(tmp) / f) for f in files if f.endswith(".c")] + [str(Path(tmp) / "relight.c"), "-lm"],
                           check=True)
            r = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual((r.returncode, r.stdout), (0, ""))

    @unittest.skipIf(sys.platform == "win32" or shutil.which("cc") is None, "no C compiler")
    def test_plane_rules_are_the_hooks(self):
        """The core file, compiled, gives the answers the hook's own tests expect of its rules
        (libthimsy-plane/tests/fixtures/turn_planes.txt)."""
        class PlaneDesc(ctypes.Structure):
            _fields_ = [("id", ctypes.c_uint32), ("possible_crtcs", ctypes.c_uint32), ("type", ctypes.c_int),
                        ("rotations", ctypes.c_uint64), ("format_ok", ctypes.c_int), ("zpos", ctypes.c_int)]

        with tempfile.TemporaryDirectory() as tmp:
            for f in ("SDL_kmsdrm_thimsy_core.h", "SDL_kmsdrm_thimsy_core.c"):
                (Path(tmp) / f).write_text(new_file("sdl3", KMS + f), encoding="utf-8")
            so = Path(tmp) / "core.so"
            subprocess.run(["cc", "-DSDL_THIMSY", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC", "-o", str(so),
                            str(Path(tmp) / "SDL_kmsdrm_thimsy_core.c"), "-lm"], check=True)
            core = ctypes.CDLL(str(so))
        core.THIMSY_DrmRotationBit.restype = ctypes.c_uint64
        ran = {"rotation": 0, "modifier": 0, "planes": 0}
        text = (PLANE / "tests" / "fixtures" / "turn_planes.txt").read_text(encoding="utf-8")
        for line in text.splitlines():
            if not line or line.startswith("#") or " hook " in line:
                continue
            kind, rest = line.split(" ", 1)
            args, want = (s.split() for s in rest.split("->"))
            if kind == "rotation":
                bit = core.THIMSY_DrmRotationBit(int(args[0]))
                got = ["%x" % (bit if bit & int(args[1], 16) else 0)]
            elif kind == "modifier":
                got = [str(core.THIMSY_ModifierUsable(ctypes.c_uint64(int(args[0], 16)), int(args[1]), int(args[2])))]
            else:
                rows = [a.split("/") for a in args[3:]]
                planes = (PlaneDesc * len(rows))(*(
                    PlaneDesc(int(i), int(crtcs, 16), int(t), int(rot, 16), 1, int(z)) for i, t, crtcs, rot, z in rows))
                order = (ctypes.c_int * 8)()
                bit = ctypes.c_uint64(core.THIMSY_DrmRotationBit(int(args[1])))
                n = core.THIMSY_RankPlanes(planes, len(rows), int(args[0]), bit, order, 8)
                got = [str(planes[order[k]].id) for k in range(n)] or ["none"]
            ran[kind] += 1
            self.assertEqual(got, want, line)
        self.assertTrue(all(ran.values()), ran)

    def test_plane_rotation_reads_back_as_the_panels(self):
        """SDL's rotating plane holds a picture-oriented buffer, so the hook's
        ts_shader_rotation(panel, plane) must be 0: the bit SDL sets for a clockwise panel rotation R
        is the one tp_plane_rotation_cw turns back into R."""
        core = new_file("sdl3", KMS + "SDL_kmsdrm_thimsy_core.c")
        fn = core[core.index("uint64_t THIMSY_DrmRotationBit"):]
        fn = fn[:fn.index("\n}\n")]
        sdl_bits = {int(r): 1 << int(b) for r, b in re.findall(r"case (\d+):\s*return 1u << (\d+);", fn)}
        self.assertEqual(set(sdl_bits), {0, 90, 180, 270})
        hook = (PLANE / "src" / "core" / "shadestate.c").read_text(encoding="utf-8")
        body = hook[hook.index("int tp_plane_rotation_cw"):]
        body = body[:body.index("\n}\n")]
        rules = [(int(m), int(r)) for m, r in re.findall(r"if \(drm_rotation & (\d+)u\) return (\d+);", body)]

        def hook_cw(bits: int) -> int:
            for mask, r in rules:
                if bits & mask:
                    return r
            return 0

        for r, bit in sdl_bits.items():
            self.assertEqual(hook_cw(bit), r, r)

    def test_panel_rotation_sense_matches_the_hook(self):
        core = new_file("sdl3", KMS + "SDL_kmsdrm_thimsy_core.c")
        hook = (PLANE / "src" / "core" / "shadestate.c").read_text(encoding="utf-8")
        self.assertIn("return (int)((360 - v) % 360);", core)
        self.assertIn("return (int)((360 - v) % 360);", hook)

    def test_connector_names_are_the_kernels(self):
        core = new_file("sdl3", KMS + "SDL_kmsdrm_thimsy_core.c")
        table = core[core.index("kConnectorTypes[] = {"):]
        table = table[:table.index("};")]
        names = re.findall(r'"([^"]+)"', table)
        # drivers/gpu/drm/drm_connector.c, drm_connector_enum_list, in DRM_MODE_CONNECTOR_* order.
        self.assertEqual(names, ["Unknown", "VGA", "DVI-I", "DVI-D", "DVI-A", "Composite", "SVIDEO", "LVDS",
                                 "Component", "DIN", "DP", "HDMI-A", "HDMI-B", "TV", "eDP", "Virtual", "DSI",
                                 "DPI", "Writeback", "SPI", "USB"])

    def test_gles2_turns_viewport_scissor_and_readback(self):
        for name in SERIES:
            p = [f for f in series_files(name) if "gles2" in f.name][0]
            text = p.read_text(encoding="utf-8")
            for call in ("GLES2_ThimsyViewport(data);", "GLES2_ThimsyScissor(data);", "GLES2_ThimsyReadPixels(",
                         "KMSDRM_Thimsy_RendererRotation(window);", "THIMSY_RotateProjection("):
                self.assertIn(call, text, (name, call))


class KeyboardTest(unittest.TestCase):
    """Nano's keyboard as SDL's screen keyboard (DECISIONS.md CU-KEYBOARD)."""

    def osk(self, name: str) -> str:
        return new_file(name, KMS + "SDL_kmsdrm_thimsy_osk.c")

    def series_text(self, name: str, part: str) -> str:
        p = [f for f in series_files(name) if part in f.name][0]
        return p.read_text(encoding="utf-8")

    def test_driver_uses_the_keyboard_part(self):
        for name in SERIES:
            text = self.series_text(name, "nano-keyboard")
            self.assertIn("KMSDRM_Thimsy_OskDevice(device);", text, name)
            self.assertIn("KMSDRM_Thimsy_OskPump(_this);", text, name)
            self.assertIn("KMSDRM_Thimsy_OskQuit(_this);", text, name)
            # The keyboard, Dual Screen's lease (DUAL-1b), per-app orientation's live turn (parity item 20),
            # the Vulkan surface, which uses the lease (CU-GPU-LINUX-2), and a window's end
            # (CU-GPU-LINUX-6), last in the series.
            last = len(series_files(name))
            self.assertEqual([p.name for p in series_files(name)[-5:]],
                             ["%04d-thimsy-kmsdrm-nano-keyboard.patch" % (last - 4),
                              "%04d-thimsy-kmsdrm-dual-screen-lease.patch" % (last - 3),
                              "%04d-thimsy-live-rotation.patch" % (last - 2),
                              "%04d-thimsy-kmsdrm-vulkan-display.patch" % (last - 1),
                              "%04d-thimsy-kmsdrm-destroy-window.patch" % last], name)

    def test_driver_opens_the_card_through_the_lease(self):
        # DUAL-1b (DECISIONS.md CU-DUAL-8): every open of the card asks the linked hook's
        # thimsy_plane_open_card first, under SDL_THIMSY, with upstream's open kept in the #else.
        header = (PLANE / "include" / "thimsy" / "plane.h").read_text(encoding="utf-8")
        self.assertIn("int thimsy_plane_open_card(const char* path, int flags);", header)
        lease = (PLANE / "src" / "shell" / "lease.c").read_text(encoding="utf-8")
        self.assertRegex(lease, r"(?m)^TP_EXPORT int thimsy_plane_open_card\(")
        for name in SERIES:
            text = self.series_text(name, "dual-screen-lease")
            files = parse_patch([f for f in series_files(name) if "dual-screen-lease" in f.name][0])
            self.assertEqual(list(files), [KMS + "SDL_kmsdrmvideo.c"], name)
            self.assertIn('dlsym(handle, "thimsy_plane_open_card")', text, name)
            self.assertIn('dlopen("libthimsy-plane.so", RTLD_NOW | RTLD_NOLOAD)', text, name)
            self.assertIn("return open(path, flags);", text, name)
            calls = re.findall(r"^\+\s*(.*) = KMSDRM_Thimsy_OpenCard\((.*)\);$", text, flags=re.M)
            self.assertEqual(3, len(calls), name)   # get_driindex, the video init and the GBM init
            for lhs, args in calls:
                self.assertIn("    %s = open(%s);" % (lhs, args), text, name)
            # No upstream open of the card is left outside the #ifdef.
            added = "\n".join(b[1:] for f in files.values() for h in f["hunks"] for b in h[4] if b[:1] == "+")
            self.assertEqual(added.count("#ifdef SDL_THIMSY"), 4, name)

    def test_only_a_ready_hook_gives_a_keyboard(self):
        for name in SERIES:
            osk = self.osk(name)
            self.assertIn('dlopen("libthimsy-plane.so", RTLD_NOW | RTLD_NOLOAD)', osk, name)
            self.assertIn("if (ready && ready()) {", osk, name)
            dev = osk[osk.index("void KMSDRM_Thimsy_OskDevice("):]
            dev = dev[:dev.index("\n}\n")]
            # No hook, no screen keyboard: SDL's device keeps upstream's (none).
            self.assertLess(dev.index("if (!thimsy_osk_available()) {"),
                            dev.index("device->ShowScreenKeyboard"), name)

    def test_sdl2_text_input_active_means_the_game_asked(self):
        """Review round 2's I8 (DECISIONS.md CU-REVIEW-43). SDL 2.32's SDL_VideoInit calls
        SDL_StartTextInput itself (the screen keyboard's hint at 0), so the text events are on from
        the start on every device and a hardware keyboard's text reaches a game that never asks.
        Upstream's SDL_IsTextInputActive was then true before the game had asked, and a game that
        calls SDL_StartTextInput only while it is false never opened Nano's keyboard. While a screen
        keyboard is offered, the answer is whether the game itself has asked."""
        patch = [f for f in series_files("sdl2") if "nano-keyboard" in f.name][0]
        files = parse_patch(patch)
        self.assertIn("src/video/SDL_video.c", files)
        hunks = files["src/video/SDL_video.c"]["hunks"]

        def added_in(context: str) -> list:
            """The added lines of the hunk whose unchanged lines hold `context`."""
            for h in hunks:
                if any(b[:1] == " " and context in b for b in h[4]):
                    return [b[1:].strip() for b in h[4] if b[:1] == "+"]
            raise AssertionError("no SDL_video.c hunk at %r" % context)

        flag = "thimsy_text_input_asked"
        self.assertIn("static SDL_bool %s = SDL_FALSE;" % flag,
                      added_in("static SDL_VideoDevice *_this = NULL;"))
        # SDL_VideoInit's own start is not the game's ask.
        self.assertIn("%s = SDL_FALSE; /* SDL's default, not the program's ask */" % flag,
                      added_in('SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, "0");'))
        self.assertIn("%s = SDL_TRUE;" % flag, added_in("/* First, enable text events */"))
        self.assertIn("%s = SDL_FALSE;" % flag, added_in("/* Finally disable text events */"))
        query = added_in("SDL_bool SDL_IsTextInputActive(void)")
        self.assertIn("if (!%s && SDL_HasScreenKeyboardSupport() &&" % flag, query)
        # A game's own SDL_ENABLE_SCREEN_KEYBOARD=0 keeps upstream's answer.
        self.assertIn("SDL_GetHintBoolean(SDL_HINT_ENABLE_SCREEN_KEYBOARD, SDL_TRUE)) {", query)
        self.assertIn("return SDL_FALSE;", query)
        # The text events themselves are SDL_VideoInit's: the glue no longer sets them.
        self.assertNotIn("SDL_EventState", self.osk("sdl2"))
        # The keyboard itself is still shown only by SDL's own call for the game's SDL_StartTextInput.
        self.assertEqual(self.osk("sdl2").count("thimsy_osk_show(THIMSY_OSK_TEXT);"), 1)
        self.assertNotIn("SDL_EventState", self.osk("sdl3"))

    def test_commit_is_text_then_return(self):
        for name in SERIES:
            osk = self.osk(name)
            pump = osk[osk.index("void KMSDRM_Thimsy_OskPump("):]
            pump = pump[:pump.index("\n}\n")]
            self.assertLess(pump.index("SDL_SendKeyboardText(text);"), pump.index("THIMSY_OSK_RETURN_KEY();"), name)
            self.assertIn("SDL_SCANCODE_RETURN", osk, name)

    def test_sdl3_password_fields_and_hint(self):
        osk = self.osk("sdl3")
        self.assertIn("SDL_TEXTINPUT_TYPE_TEXT_PASSWORD_HIDDEN", osk)
        self.assertIn("SDL_TEXTINPUT_TYPE_NUMBER_PASSWORD_HIDDEN", osk)
        # A default, so a game's own SDL_ENABLE_SCREEN_KEYBOARD=0 still wins.
        self.assertIn('SDL_SetHintWithPriority(SDL_HINT_ENABLE_SCREEN_KEYBOARD, "1", SDL_HINT_DEFAULT);', osk)

    def test_hook_speaks_nanos_bridge(self):
        """The keys and file names the hook uses are the ones nano-144's overlay reads, and its
        request ids are Nano Keyboard's ("ime-", which Nano drops after 2.5 s)."""
        core = (PLANE / "src" / "core" / "osk.h").read_text(encoding="utf-8")
        nano = (LINUX.parent / "nano" / "NanoMenuOverlay.cpp").read_text(encoding="utf-8")
        names = dict(re.findall(r'#define (TP_OSK_(?:KEY|IN|OUT|LIVE)_\w+) "([^"]+)"', core))
        self.assertEqual(len(names), 8)
        # The folder is the platform's: a game does not tell Nano where to read and write (ROOT-ORDERS-4).
        for f in sorted((PLANE / "src").rglob("*.[ch]")):
            self.assertNotIn("nano.osk_dir", f.read_text(encoding="utf-8"), f.name)
        for macro, value in names.items():
            # Keys and the three files' names, whole (nanoosk opens a name in a folder it is given).
            self.assertIn('"%s"' % value, nano, macro)
        self.assertIn('strncmp(req, "ime-", 4) == 0', nano)
        osk = (PLANE / "src" / "core" / "osk.c").read_text(encoding="utf-8")
        self.assertIn('"ime-%lld"', osk)

    def test_a_password_is_in_no_file_longer_than_needed(self):
        """Nano's side, both builds: the field's text is read once and removed, and a masked field is not
        streamed key by key (osk_test.c holds the client's side)."""
        nano = (LINUX.parent / "nano" / "NanoMenuOverlay.cpp").read_text(encoding="utf-8")
        self.assertIn('nanoosk::takeText(mOskAppDir, "nano_osk_in.txt", &pre)', nano)
        live = nano[nano.index("void NanoMenu::oskPublishLive() {"):]
        live = live[:live.index("\n}\n")]
        self.assertLess(live.index("!mOskPlaintext) return;"), live.index("nanoosk::writeText("))
        self.assertIn("    mOskPlaintext = !masked;", nano)


class DestroyWindowTest(unittest.TestCase):
    """A window's end touches no freed memory (DECISIONS.md CU-GPU-LINUX-6)."""

    def hunks(self, name: str) -> list:
        files = parse_patch(series_files(name)[-1])
        self.assertEqual(sorted(files), [KMS + "SDL_kmsdrmvideo.c"], name)
        hunks = files[KMS + "SDL_kmsdrmvideo.c"]["hunks"]
        self.assertFalse([b for h in hunks for b in h[4] if b[:1] == "-"], name)
        return ["\n".join(h[4]) for h in hunks]

    def test_the_last_flips_event_is_read_before_the_window_is_freed(self):
        # Its event points into the window's data; left queued, the next window's wait wrote there.
        for name in SERIES:
            text = "\n".join(self.hunks(name))
            self.assertIn("windata->waiting_for_flip && viddata->drm_fd >= 0 && i < 10", text, name)  # it ends
            self.assertIn("poll(&pfd, 1, 50)", text, name)
            self.assertIn("+    KMSDRM_Thimsy_FinishFlip(viddata, windata);", text, name)

    def test_sdl2_releases_the_buffers_before_the_egl_surface(self):
        # After eglDestroySurface Mesa has freed what a release writes to. SDL3 has the right order.
        text = self.hunks("sdl2")[-1]
        for release, buf in (("+            KMSDRM_gbm_surface_release_buffer(windata->gs, windata->bo);", "bo"),
                             ("+        KMSDRM_gbm_surface_release_buffer(windata->gs, windata->next_bo);", "next_bo")):
            forget = text.index("+        windata->%s = NULL;" % buf)  # upstream's own release then does nothing
            self.assertLess(text.index(release), forget)
            self.assertLess(forget, text.index("/* Destroy the EGL surface */"))
        self.assertIn("windata->bo != windata->next_bo", text)  # one buffer is given back once
        self.assertNotIn("release_buffer", "\n".join(self.hunks("sdl3")))


class VulkanTest(unittest.TestCase):
    """SDL's output handed to the Vulkan driver (DECISIONS.md CU-GPU-LINUX-2)."""

    def glue(self, name: str) -> str:
        return new_file(name, KMS + "SDL_kmsdrm_thimsy_vulkan.c")

    def body(self, name: str, start: str) -> str:
        text = self.glue(name)
        text = text[text.index(start):]
        return text[:text.index("\n}\n")]

    def patch(self, name: str) -> dict:
        return parse_patch([f for f in series_files(name) if "vulkan-display" in f.name][0])

    def added(self, name: str, rel: str) -> list:
        return ["\n".join(b[1:] for b in h[4] if b[:1] == "+") for h in self.patch(name)[KMS + rel]["hunks"]]

    def card(self, name: str) -> str:
        """The card's functions in the shared driver file."""
        (text,) = [a for a in self.added(name, "SDL_kmsdrmvideo.c") if "int KMSDRM_Thimsy_OpenVulkanCard(" in a]
        return text

    def test_files_and_nothing_removed(self):
        for name in SERIES:
            files = self.patch(name)
            self.assertEqual(sorted(files), [KMS + f for f in (
                "SDL_kmsdrm_thimsy_vulkan.c", "SDL_kmsdrm_thimsy_vulkan.h", "SDL_kmsdrmvideo.c",
                "SDL_kmsdrmvulkan.c")], name)
            for rel, f in files.items():
                for h in f["hunks"]:
                    self.assertFalse([b for b in h[4] if b[:1] == "-"], (name, rel))

    def test_a_turned_panel_is_refused_only_without_a_hook_that_turns_it(self):
        # The driver's display surface has the identity transform only: the plane hook turns the picture
        # (CU-TURN-1). Where it is missing, older or declines, SDL_Vulkan_LoadLibrary fails before it opens the
        # loader, so the program takes its OpenGL ES path before it makes a window.
        for name, fail in (("sdl2", "return -1;"), ("sdl3", "return false;")):
            hunk = [h for h in self.patch(name)[KMS + "SDL_kmsdrmvulkan.c"]["hunks"]
                    if any("KMSDRM_Thimsy_VulkanRefused(_this)" in b for b in h[4])]
            self.assertEqual(len(hunk), 1, name)
            text = "\n".join(b[1:] for b in hunk[0][4])
            self.assertLess(text.index("Vulkan already loaded"), text.index("KMSDRM_Thimsy_VulkanRefused("), name)
            self.assertIn(fail, text[text.index("KMSDRM_Thimsy_VulkanRefused("):], name)
            refused = self.body(name, "int KMSDRM_Thimsy_VulkanRefused(SDL_VideoDevice *_this)")
            self.assertIn("if (turned > 0 && !turns) {\n        turns = KMSDRM_Thimsy_CardTurns(_this) == 1;", refused, name)
            self.assertEqual(refused.count("SDL_SetError("), refused.count("return 1;"), name)
            # The question is asked on a descriptor of its own, and nothing of it is left.
            card = self.card(name)
            asks = card[card.index("int KMSDRM_Thimsy_CardTurns("):]
            asks = asks[:asks.index("\n}\n")]
            steps = [asks.index(s) for s in ("KMSDRM_Thimsy_OpenCard(", "turns = KMSDRM_Thimsy_TurnFd(fd, THIMSY_TURN_ON);",
                                             "    KMSDRM_Thimsy_TurnFd(fd, THIMSY_TURN_OFF);\n    close(fd);")]
            self.assertEqual(steps, sorted(steps), name)

    def test_the_hook_has_the_turn_before_the_driver_reads_the_modes(self):
        for name in SERIES:
            create = self.body(name, "int KMSDRM_Thimsy_VulkanCreateSurface(")
            steps = [create.index(s) for s in (
                "fd = KMSDRM_Thimsy_OpenVulkanCard(_this);", "copy = fcntl(fd, F_DUPFD_CLOEXEC, 3);",
                "KMSDRM_Thimsy_TurnFd(copy, THIMSY_TURN_OFF);", "if (!turn_on(fd, copy)) {", "gpu = pick_gpu(",
                "result = vk.AcquireDrmDisplay(gpu, copy, display);",
                "if (hook_turn() > 0 && (s_vk.copy < 0 || KMSDRM_Thimsy_TurnFd(fd, THIMSY_TURN_ON) != 1)) {", "pick_mode(&vk, gpu, display")]
            self.assertEqual(steps, sorted(steps), name)
            both = self.body(name, "static int turn_on(int fd, int copy)")
            for one in ("fd", "copy"):
                self.assertIn("KMSDRM_Thimsy_TurnFd(%s, THIMSY_TURN_ON)" % one, both, name)
            self.assertIn("return turned == 0 || (fd == 1 && copy == 1);", both, name)

    def test_every_way_out_takes_the_turn_back(self):
        # The hook's table is by number: one left behind would turn an OpenGL ES window that SDL turns itself.
        for name in SERIES:
            for fn in ("static void close_card(void)", "void KMSDRM_Thimsy_VulkanWindowGone(",
                       "void KMSDRM_Thimsy_VulkanLetGo("):
                body = self.body(name, fn)
                self.assertLess(body.index("turn_off();"), body.index("KMSDRM_Thimsy_LeaveVulkanCard(s_vk.fd);"),
                                (name, fn))
            off = self.body(name, "static void turn_off(void)")
            self.assertLess(off.index("s_vk.copy, THIMSY_TURN_OFF"), off.index("s_vk.fd, THIMSY_TURN_OFF"), name)
            self.assertIn("s_vk.copy = -1;", off, name)  # a later window's copy may get the number
            create = self.body(name, "int KMSDRM_Thimsy_VulkanCreateSurface(")
            for var in ("copy", "fd"):  # every close in it, of either descriptor
                closes = [m.start() for m in re.finditer(r"\n +close\(%s\);" % var, create)]
                self.assertEqual(len(closes), 2, (name, var))
                for at in closes:
                    self.assertIn("KMSDRM_Thimsy_TurnFd(%s, THIMSY_TURN_OFF);" % var, create[at - 120:at], (name, var))
            opened = self.card(name)
            opened = opened[opened.index("int KMSDRM_Thimsy_OpenVulkanCard("):]
            self.assertIn("KMSDRM_Thimsy_TurnFd(fd, THIMSY_TURN_OFF);", opened[:opened.index("\n}\n")], name)

    def test_a_program_that_turns_itself_is_not_turned_twice(self):
        # A program with THIMSY_SDL_ROTATE=0 turns its own picture: nothing is registered for it. The session's
        # THIMSY_TURN_COPY says that the hook turns the program all the same.
        for name in SERIES:
            turn = self.body(name, "static int hook_turn(void)")
            off = turn[turn.index('!THIMSY_ParseBool(SDL_getenv("THIMSY_SDL_ROTATE"), 1)'):]
            self.assertLess(off.index("return -1;"), off.index("return turned > 0 ? turned : 0;"), name)
            for how in ('"1"', '"auto"'):
                self.assertIn("SDL_strcmp(copy, %s) == 0" % how, off[:off.index("return -1;")], name)
            on = self.body(name, "static int turn_on(int fd, int copy)")
            self.assertLess(on.index("if (turned < 0) {\n        return 1;"), on.index("THIMSY_TURN_ON"), name)

    def test_the_fallback_mode_is_the_panel_as_the_driver_sees_it(self):
        for name in SERIES:
            size = self.body(name, "static void mode_size(")
            self.assertIn("THIMSY_LogicalSize(turned, mode->hdisplay, mode->vdisplay, &lw, &lh);", size, name)
            pick = self.body(name, "static int pick_mode(")
            self.assertIn("mode_size(&dispdata->original_mode, &sizes[1][0], &sizes[1][1]);", pick, name)
            self.assertNotIn("hdisplay", pick, name)

    def test_the_turn_values_are_the_hooks(self):
        header = (PLANE / "include" / "thimsy" / "plane.h").read_text(encoding="utf-8")
        want = dict(re.findall(r"(?m)^#define (THIMSY_TURN_\w+) (\d)$", header))
        for name in SERIES:
            have = dict(re.findall(r"(?m)^#define (THIMSY_TURN_\w+) (\d)$", new_file(name, KMS + "SDL_kmsdrm_thimsy.h")))
            self.assertEqual(have, {k: want[k] for k in ("THIMSY_TURN_OFF", "THIMSY_TURN_ON", "THIMSY_TURN_SELF")}, name)

    def test_sdl_says_that_it_turns_its_own_windows(self):
        # THIMSY_TURN_COPY=auto turns every program that does not say so (a port's own SDL): Thimsy's does, for
        # each descriptor it opens, unless its turn is off.
        for name in SERIES:
            own = new_file(name, KMS + "SDL_kmsdrm_thimsy.c")
            own = own[own.index("void KMSDRM_Thimsy_TurnsItself(int fd)"):]
            own = own[:own.index("\n}\n")]
            for part in ('SDL_strcmp(copy, "auto") == 0', 'THIMSY_ParseBool(SDL_getenv("THIMSY_SDL_ROTATE"), 1)',
                         "KMSDRM_Thimsy_TurnFd(fd, THIMSY_TURN_SELF)"):
                self.assertIn(part, own, name)
            lease = "\n".join(p.read_text(encoding="utf-8") for p in series_files(name) if "dual-screen-lease" in p.name)
            self.assertIn("+    const int fd = KMSDRM_Thimsy_OpenCardFile(path, flags);\n+    KMSDRM_Thimsy_TurnsItself(fd);",
                          lease, name)

    def test_joey64_is_not_refused_on_a_turned_panel(self):
        # Joey64 turns its own picture (CU-JOEY64-LINUX-12): joey64-run sets THIMSY_SDL_ROTATE=0
        # (test_joey64_first_run.py runs it), with which SDL's rotation, the one the refusal asks for,
        # is 0; and its definition asks for no copy of the plane hook's, the other reason to refuse.
        run = (LINUX / "package" / "joey64" / "joey64-run").read_text(encoding="utf-8")
        self.assertRegex(run, r"(?m)^\tTHIMSY_SDL_ROTATE=0$")
        self.assertRegex(run, r"(?m)^\texport JOEY64_ROTATION THIMSY_SDL_ROTATE$")
        for name in SERIES:
            rotation = c_function(new_file(name, KMS + "SDL_kmsdrm_thimsy.c"), "int KMSDRM_Thimsy_Rotation(void)")
            off = rotation[rotation.index('if (!THIMSY_ParseBool(SDL_getenv("THIMSY_SDL_ROTATE"), 1)) {'):]
            self.assertLess(off.index("r = 0;"), off.index("}"), name)
            self.assertLess(off.index("}"), off.index("s_rotation = r;"), name)
        d = json.loads((LINUX.parent / "mods" / "emulators" / "joey64.json").read_text(encoding="utf-8"))
        self.assertEqual([e["rotation"]["mode"] for e in d["launch"]["linux"]], ["none", "none"])   # a game, its library

    def test_environment_documented(self):
        header = new_file("sdl3", KMS + "SDL_kmsdrm_thimsy_vulkan.h")
        read = set(re.findall(r'SDL_getenv\("(\w+)"\)', self.glue("sdl3")))
        documented = set(re.findall(r"^\s+(THIMSY_\w+)\s+\w", header, flags=re.M))
        self.assertEqual(read, documented)

    def test_the_instance_gets_both_extensions_or_upstreams_list(self):
        for name in SERIES:
            glue = self.glue(name)
            for ext in ("VK_KHR_SURFACE", "VK_KHR_DISPLAY", "VK_EXT_DIRECT_MODE_DISPLAY",
                        "VK_EXT_ACQUIRE_DRM_DISPLAY"):
                self.assertIn(ext + "_EXTENSION_NAME", glue[:glue.index("};")], name)
            self.assertIn("s_have_extensions = direct && acquire;", glue, name)
            self.assertIn("if (!s_have_extensions) {\n        return NULL;", glue, name)

    def test_the_driver_gets_an_open_file_of_its_own(self):
        # The kernel queues page flip events per open file, and the driver's thread reads its own for as
        # long as the instance lives: on a copy of SDL's descriptor it took the event of an OpenGL ES
        # window's last frame for one of its images and crashed (GitHub Actions, vkms, 2026-12-22).
        for name in SERIES:
            card = self.card(name)
            opened = card[card.index("int KMSDRM_Thimsy_OpenVulkanCard("):]
            opened = opened[:opened.index("\n}\n")]
            self.assertIn("fd = KMSDRM_Thimsy_OpenCard(viddata->devpath, O_RDWR | O_CLOEXEC);", opened, name)
            self.assertNotIn("return viddata->drm_fd", card, name)
            self.assertNotIn(" open(", card, name)  # through the Dual Screen lease, always
            # One open file is DRM master at a time: SDL's own gives it up first.
            self.assertLess(opened.index("KMSDRM_DropMaster(_this);"), opened.index("KMSDRM_Thimsy_OpenCard("), name)
            create = self.body(name, "int KMSDRM_Thimsy_VulkanCreateSurface(")
            # vkReleaseDisplayEXT closes the descriptor it was given: the driver gets a copy.
            self.assertIn("copy = fcntl(fd, F_DUPFD_CLOEXEC, 3);", create, name)
            self.assertIn("vk.AcquireDrmDisplay(gpu, copy, display)", create, name)
            self.assertNotIn("AcquireDrmDisplay(gpu, fd", create, name)

    def test_a_leases_leftover_events_are_dropped_on_both_sides(self):
        # A lease cannot be opened twice, so there SDL and the driver do share the queue.
        for name in SERIES:
            card = self.card(name)
            for fn in ("int KMSDRM_Thimsy_OpenVulkanCard(", "void KMSDRM_Thimsy_LeaveVulkanCard("):
                body = card[card.index(fn):]
                self.assertIn("KMSDRM_Thimsy_DropLeaseEvents(fd);", body[:body.index("\n}\n")], (name, fn))
            drop = card[card.index("static void KMSDRM_Thimsy_DropLeaseEvents("):]
            drop = drop[:drop.index("\n}\n")]
            self.assertIn("for (i = 0; i < 8; i++)", drop, name)  # it ends whatever the queue does

    def test_every_failure_says_why_and_gives_the_card_back(self):
        for name in SERIES:
            create = self.body(name, "int KMSDRM_Thimsy_VulkanCreateSurface(")
            main, fail = create.split("\nfail:\n")
            parts = main.split("goto fail;")[:-1]
            for before in parts[1:]:  # the first is OpenVulkanCard's, which sets its own errors
                self.assertIn("SDL_SetError(", before[before.rindex("if ("):], name)
            self.assertIn("if (fd < 0) {", parts[0][parts[0].rindex("if ("):], name)
            self.assertIn("vk.ReleaseDisplay(gpu, display);\n        close_card();", fail, name)
            self.assertIn("KMSDRM_Thimsy_LeaveVulkanCard(fd);\n        close(fd);", fail, name)
            self.assertIn("KMSDRM_Thimsy_LeaveVulkanCard(s_vk.fd);", fail, name)
            self.assertIn("return 0;", fail, name)
            # Once the card is taken, only the end and "fail" leave the function.
            taken = main[main.index("fd = KMSDRM_Thimsy_OpenVulkanCard("):]
            self.assertEqual(re.findall(r"return (\w+);", taken), ["1"], name)
            card = self.card(name)
            opened = card[card.index("int KMSDRM_Thimsy_OpenVulkanCard("):]
            opened = opened[:opened.index("\n}\n")]
            self.assertEqual(opened.count("return -1;"), opened.count("SDL_SetError("), name)

    def test_a_second_surface_of_an_instance_acquires_the_output_anew(self):
        # Mesa sets the output's mode only at the first picture after an acquisition, so a second surface with
        # another mode, or one after an OpenGL ES window with another, was shown in the wrong one. Releasing
        # frees the display a live swapchain points to: only without one, and the mode is picked from the new one.
        for name in SERIES:
            create = self.body(name, "int KMSDRM_Thimsy_VulkanCreateSurface(")
            first = create.index("result = vk.AcquireDrmDisplay(gpu, copy, display);")
            cond = create[create.index("if (", first):create.index("vk.ReleaseDisplay(gpu, display);", first)]
            for part in ("result != VK_SUCCESS", "s_vk.instance == instance", "s_vk.gpu == gpu",
                         "s_vk.connector == connector", "!swapchain_alive()"):
                self.assertIn(part, cond, name)
            steps = [create.index(s, first) for s in (
                "vk.ReleaseDisplay(gpu, display);", "close_card();", "KMSDRM_Thimsy_TakeVulkanCard(fd);",
                "vk.GetDrmDisplay(gpu, fd, connector, &display);", "    result = vk.AcquireDrmDisplay(gpu, copy, display);",
                "if (result == VK_SUCCESS) {\n        acquired = 1;", "pick_mode(&vk, gpu, display")]
            self.assertEqual(steps, sorted(steps), name)

    def test_a_live_swapchain_keeps_the_card_until_sdl_needs_it(self):
        # A program that destroys its window, or quits SDL, before its swapchain: without DRM master Mesa waits
        # for ever for the next flip and holds the lock vkDestroyInstance needs.
        for name in SERIES:
            self.assertIn("buffer_id != 0", self.body(name, "static int swapchain_alive(void)"), name)
            gone = self.body(name, "void KMSDRM_Thimsy_VulkanWindowGone(")
            self.assertLess(gone.index("s_vk.busy = swapchain_alive();"), gone.index("s_vk.window = NULL;"), name)
            self.assertIn("if (!s_vk.busy) {\n            turn_off();\n            KMSDRM_Thimsy_LeaveVulkanCard(s_vk.fd);",
                          gone, name)
            self.assertIn("if (!swapchain_alive()) {\n        close_card();",
                          self.body(name, "void KMSDRM_Thimsy_VulkanQuit("), name)
            self.assertIn("if (s_vk.window || s_vk.busy) {\n            KMSDRM_Thimsy_TakeVulkanCard(s_vk.fd);",
                          self.body(name, "int KMSDRM_Thimsy_VulkanCreateSurface("), name)
            # SDL takes the card in two places, for an OpenGL ES window and in a new SDL_Init.
            hunks = ["\n".join(b[1:] for b in h[4]) for h in self.patch(name)[KMS + "SDL_kmsdrmvideo.c"]["hunks"]
                     if any("KMSDRM_Thimsy_VulkanLetGo();" in b for b in h[4])]
            self.assertEqual(len(hunks), 2, name)
            for h, then in zip(hunks, ("KMSDRM_drmSetMaster(drm_fd);", "if (viddata->drm_fd < 0) {")):
                self.assertLess(h.index("KMSDRM_Thimsy_VulkanLetGo();"), h.index(then), name)

    def test_no_vulkan_call_when_the_window_goes(self):
        # The program may have destroyed its instance before its window.
        for name in SERIES:
            for fn in ("void KMSDRM_Thimsy_VulkanWindowGone(", "void KMSDRM_Thimsy_VulkanQuit(",
                       "void KMSDRM_Thimsy_VulkanLetGo(", "static int swapchain_alive("):
                self.assertNotRegex(self.body(name, fn), r"\bvk\.\w+|\bvk\w+\(", (name, fn))

    def test_opengl_es_windows_untouched(self):
        # In the shared driver file: an include, the card's new functions, the calls when a window or the video
        # goes, and those before SDL takes the card. Nothing in the surfaces, the swap or the page flip.
        for name in SERIES:
            added = self.added(name, "SDL_kmsdrmvideo.c")
            self.assertEqual(len(added), 6, name)
            for a in added:
                self.assertIn("#if defined(SDL_THIMSY) && defined(SDL_VIDEO_VULKAN)", a, name)
            card = self.card(name)
            calls = re.findall(r"(?m)^ +(KMSDRM_Thimsy_\w+\([^)]*\));$", "\n".join(a for a in added if a != card))
            self.assertEqual(calls, ["KMSDRM_Thimsy_VulkanLetGo()"] * 2 + [
                "KMSDRM_Thimsy_VulkanQuit()", "KMSDRM_Thimsy_VulkanWindowGone(window)"], name)
            # The atomic capability is off again and master dropped, so an OpenGL ES window made next
            # opens as if there had been no Vulkan one.
            leave = card[card.index("void KMSDRM_Thimsy_LeaveVulkanCard("):]
            for line in ("DRM_CLIENT_CAP_ATOMIC, 0);", "DRM_CLIENT_CAP_UNIVERSAL_PLANES, 0);",
                         "KMSDRM_drmDropMaster(fd);"):
                self.assertIn(line, leave, name)


class RecipeTest(unittest.TestCase):
    def read(self, pkg: str, f: str) -> str:
        return (LINUX / "package" / pkg / f).read_text(encoding="utf-8")

    def test_build_options(self):
        for pkg, var in (("thimsy-sdl2", "THIMSY_SDL2"), ("thimsy-sdl3", "THIMSY_SDL3")):
            mk = self.read(pkg, pkg + ".mk")
            # Vulkan on in both (D11's amendment, CU-JOEY64-LINUX-9): thimsy-sdl2's sdl2-compat choice runs on
            # thimsy-sdl3, so Joey64's SDL_Vulkan_* reach a Vulkan-capable SDL whichever SDL2 the image has.
            for opt in ("-DSDL_KMSDRM=ON", "-DSDL_KMSDRM_SHARED=ON", "-DSDL_OPENGLES=ON", "-DSDL_OPENGL=OFF",
                        "-DSDL_VULKAN=ON", "-DSDL_X11=OFF", "-DSDL_WAYLAND=OFF"):
                self.assertIn(opt, mk, (pkg, opt))
            self.assertNotIn("-DSDL_VULKAN=OFF", mk, pkg)
            if pkg == "thimsy-sdl3":
                # No Vulkan renderer or SDL_GPU: SDL_Renderer keeps only the GLES renderer the patches turn.
                for opt in ("-DSDL_RENDER_VULKAN=OFF", "-DSDL_GPU=OFF", "-DSDL_RENDER_GPU=OFF"):
                    self.assertIn(opt, mk, (pkg, opt))
            self.assertIn("-DSDL_THIMSY=1", mk, pkg)
            self.assertIn("--no-as-needed -lthimsy-plane", mk, pkg)
            self.assertIn("-Wl,-rpath,/usr/lib/thimsy", mk, pkg)
            self.assertIn("-Wl,-rpath,/usr/lib32/thimsy", mk, pkg)
            self.assertRegex(mk, r"%s_DEPENDENCIES = [^\n]*libthimsy-plane" % var)
            self.assertIn("$(APPLY_PATCHES) $(@D) $(%s_PATCH_DIR)" % var, mk)
            cfg = self.read(pkg, "Config.in")
            self.assertIn("select BR2_PACKAGE_LIBTHIMSY_PLANE", cfg)
            self.assertIn("depends on BR2_PACKAGE_LIBTHIMSY_PLANE_ARMHF", cfg)
            top = (LINUX / "package" / "Config.in").read_text(encoding="utf-8")
            self.assertIn('package/%s/Config.in"' % pkg, top)

    def test_sdl2_implementations(self):
        cfg = self.read("thimsy-sdl2", "Config.in")
        self.assertRegex(cfg, r"default BR2_PACKAGE_THIMSY_SDL2_REAL")
        self.assertRegex(cfg, r"config BR2_PACKAGE_THIMSY_SDL2_COMPAT\n(?:\t[^\n]*\n)*\tselect BR2_PACKAGE_THIMSY_SDL3")
        mk = self.read("thimsy-sdl2", "thimsy-sdl2.mk")
        self.assertIn("THIMSY_SDL2_DEPENDENCIES = host-pkgconf thimsy-sdl3", mk)

    def test_preload_paths_match_the_session(self):
        launch = (LINUX.parent / "rust/crates/thimsy-session/src/modules/launch/start.rs").read_text(encoding="utf-8")
        self.assertIn('const SDL_LIB: &str = "/usr/lib/libSDL2-2.0.so.0";', launch)
        self.assertIn('const SDL_LIB_32: &str = "/usr/lib32/libSDL2-2.0.so.0";', launch)
        mk = self.read("thimsy-sdl2", "thimsy-sdl2.mk")
        self.assertIn("$(TARGET_DIR)/usr/lib32/", mk)
        self.assertIn("libSDL2-2.0.so*", mk)
        # CMake installs libSDL2-2.0.so.0 in the prefix's lib folder: /usr/lib on the target.
        self.assertNotIn("CMAKE_INSTALL_LIBDIR", mk)

    def test_hashes(self):
        """Each tarball and its LICENSE.txt are pinned; thimsy-sdl2 has a hash file per
        version, since its two archives' licence texts differ (CU-W40-A4-2)."""
        for hash_file, tarball in (("thimsy-sdl2/2.32.10/thimsy-sdl2.hash", "SDL2-2.32.10.tar.gz"),
                                   ("thimsy-sdl2/2.32.74/thimsy-sdl2.hash", "sdl2-compat-2.32.74.tar.gz"),
                                   ("thimsy-sdl3/thimsy-sdl3.hash", "SDL3-3.4.22.tar.gz")):
            h = (LINUX / "package" / hash_file).read_text(encoding="utf-8")
            for f in (tarball, "LICENSE.txt"):
                self.assertRegex(h, r"(?m)^sha256  [0-9a-f]{64}  %s$" % re.escape(f), hash_file)
        self.assertFalse((LINUX / "package" / "thimsy-sdl2" / "thimsy-sdl2.hash").exists())


class OutOfSourceTest(unittest.TestCase):
    def test_sdl2_and_its_add_ons_build_outside_their_source(self):
        # The first lines of their CMakeLists.txt stop an in-tree build, Buildroot's
        # default for a CMake package (the first real build, CU-SEEDLESS-PIN-4).
        for pkg in ("thimsy-sdl2", "thimsy-sdl2-image", "thimsy-sdl2-mixer", "thimsy-sdl2-ttf"):
            mk = (LINUX / "package" / pkg / (pkg + ".mk")).read_text(encoding="utf-8")
            var = pkg.upper().replace("-", "_") + "_SUPPORTS_IN_SOURCE_BUILD"
            self.assertRegex(mk, r"(?m)^%s = NO$" % var, pkg)

    def test_no_run_path_to_the_build_folder(self):
        # SDL_RPATH (on by default) puts -Wl,-rpath,<staging>/usr/lib in sdl2.pc and
        # sdl3.pc: SeedlessDS came out of the first build with that RUNPATH.
        for pkg in ("thimsy-sdl2", "thimsy-sdl3"):
            mk = (LINUX / "package" / pkg / (pkg + ".mk")).read_text(encoding="utf-8")
            self.assertRegex(mk, r"(?m)^\t-DSDL_RPATH=OFF \\$", pkg)


class FragmentTest(unittest.TestCase):
    def test_every_tier_and_no_buildroot_sdl2(self):
        frag = LINUX / "configs" / "fragments" / "features" / "sdl.fragment"
        lines = frag.read_text(encoding="utf-8").splitlines()
        self.assertFalse(any(l.startswith("# tiers:") for l in lines))
        for s in ("BR2_PACKAGE_THIMSY_SDL3=y", "BR2_PACKAGE_THIMSY_SDL2=y", "BR2_PACKAGE_THIMSY_SDL2_REAL=y"):
            self.assertIn(s, lines)
        for f in sorted((LINUX / "configs").rglob("*.fragment")) + sorted((LINUX / "configs").glob("*_defconfig")):
            text = f.read_text(encoding="utf-8")
            self.assertNotRegex(text, r"(?m)^BR2_PACKAGE_SDL2\w*=y", f.name)
        for cfg in (LINUX / "package").glob("*/Config.in"):
            self.assertNotIn("select BR2_PACKAGE_SDL2\n", cfg.read_text(encoding="utf-8"), cfg.parent.name)
        # Refused in the .mk: in Config.in it is a recursive dependency through
        # ffplay, Kodi, Python and thimsy-portmaster (CU-SEEDLESS-PIN-4).
        sdl2 = LINUX / "package" / "thimsy-sdl2"
        self.assertNotRegex((sdl2 / "Config.in").read_text(encoding="utf-8"), r"(?m)^\s*depends on .*BR2_PACKAGE_SDL2\b")
        self.assertRegex((sdl2 / "thimsy-sdl2.mk").read_text(encoding="utf-8"),
                         r"ifeq \(\$\(BR2_PACKAGE_THIMSY_SDL2\)\$\(BR2_PACKAGE_SDL2\),yy\)\n\$\(error ")
        for mk in (LINUX / "package").glob("*/*.mk"):
            for line in mk.read_text(encoding="utf-8").splitlines():
                if "_DEPENDENCIES" in line and "=" in line:
                    self.assertNotIn(" sdl2 ", " " + line.split("=", 1)[1] + " ", mk.name)

        tree = defconfig.Tree(LINUX)
        ref = "configs/fragments/features/sdl.fragment"
        seen = 0
        for name, t in tree.targets.items():
            if t.kind != "tier":
                continue
            seen += 1
            self.assertIn(ref, tree.features_for(name), name)
            merged = tree.build_merge(name)
            self.assertEqual(merged.errors, [], name)
            self.assertTrue(merged.is_y("BR2_PACKAGE_THIMSY_SDL2"), name)
        self.assertGreater(seen, 0)


def c_function(text: str, signature: str) -> str:
    """The body of the C function that starts at the line `signature` (to its closing brace at
    column 0)."""
    start = text.index("\n" + signature + "\n") + 1
    end = text.index("\n}\n", start)
    return text[start:end + 3]


class LiveRotationTest(unittest.TestCase):
    """Parity item 20: Thimsy's SDL follows the overlay's live `rotation` (the hook's
    thimsy_plane_rotation) at every swap; DECISIONS.md ORIENT-APP."""

    EVENTS = {"sdl2": "SDL_WINDOWEVENT_RESIZED", "sdl3": "SDL_EVENT_WINDOW_RESIZED"}

    def glue(self, name):
        return new_file(name, KMS + "SDL_kmsdrm_thimsy.c")

    def test_its_place_in_the_series(self):
        # After the lease; the Vulkan surface and a window's end (CU-GPU-LINUX) come after it.
        for name in SERIES:
            self.assertRegex(series_files(name)[-3].name, r"^\d{4}-thimsy-live-rotation\.patch$", name)

    def test_the_series_applies(self):
        for name in SERIES:
            text = self.glue(name)
            self.assertIn("static void follow_live_rotation(SDL_Window *window)", text, name)

    def test_read_at_every_swap_not_only_the_first_call(self):
        # The launch value is read once (the `if (s_rotation < 0)` block); the live one is read
        # before every swap picks its path, also for a program launched unturned (no Thimsy window
        # then, so it never reaches KMSDRM_Thimsy_SwapWindow).
        for name in SERIES:
            text = self.glue(name)
            rotation = c_function(text, "int KMSDRM_Thimsy_Rotation(void)")
            self.assertNotIn("live_rotation()", rotation, name)
            self.assertNotIn("thimsy_plane_rotation", rotation, name)
            owns = c_function(text, "int KMSDRM_Thimsy_OwnsSwap(SDL_Window *window)")
            self.assertLess(owns.index("follow_live_rotation(window);"), owns.index("thimsy_of(window, 0)"), name)
            follow = c_function(text, "static void follow_live_rotation(SDL_Window *window)")
            self.assertIn("live_rotation()", follow, name)
            self.assertIn("KMSDRM_CreateSurfaces(video, window);", follow, name)
            self.assertLess(follow.index("s_rotation = live;"), follow.index("KMSDRM_CreateSurfaces"), name)

    def test_sdl_rotate_off_keeps_it_unturned(self):
        for name in SERIES:
            text = self.glue(name)
            rotation = c_function(text, "int KMSDRM_Thimsy_Rotation(void)")
            off = rotation[rotation.index('SDL_getenv("THIMSY_SDL_ROTATE")'):]
            self.assertLess(off.index("s_rotate_off = 1;"), off.index("}"), name)
            live = c_function(text, "static int live_rotation(void)")
            self.assertLess(live.index("if (s_rotate_off)"), live.index('hook_symbol("thimsy_plane_rotation")'), name)
            # The session's counter-clockwise value, turned clockwise as THIMSY_PanelRotation does.
            self.assertIn("return (360 - v) % 360;", live, name)

    def test_size_event_declared_and_named_per_series(self):
        for name in SERIES:
            text = self.glue(name)
            common = text.index("/* ---- Common to Thimsy's SDL2 and SDL3 series")
            include = '#include "../../events/SDL_windowevents_c.h"'
            self.assertIn(include, text, name)
            self.assertLess(text.index(include), common, name)
            define = "#define THIMSY_EVENT_RESIZED %s\n" % self.EVENTS[name]
            self.assertIn(define, text, name)
            self.assertLess(text.index(define), common, name)
            self.assertIn("SDL_SendWindowEvent(window, THIMSY_EVENT_RESIZED, w, h);", text, name)

    def test_common_part_still_shared(self):
        marker = "/* ---- Common to Thimsy's SDL2 and SDL3 series"
        g2, g3 = self.glue("sdl2"), self.glue("sdl3")
        self.assertEqual(g2[g2.index(marker):], g3[g3.index(marker):])

    def test_renderer_window_hands_the_turn_to_the_hook(self):
        follow = c_function(self.glue("sdl3"), "static void follow_live_rotation(SDL_Window *window)")
        start = follow.index("tw->mode == THIMSY_MODE_RENDERER")
        renderer = follow[start:follow.index("return;", start)]
        self.assertIn('hook_symbol("thimsy_plane_turn_copy")', renderer)
        self.assertIn("turn_copy((live - KMSDRM_Thimsy_Rotation() + 360) % 360);", renderer)
        self.assertNotIn("KMSDRM_CreateSurfaces", renderer)

    def test_hook_exports_what_it_looks_up(self):
        header = (PLANE / "include" / "thimsy" / "plane.h").read_text(encoding="utf-8")
        exported = set()
        for src in (PLANE / "src" / "shell").glob("*.c"):
            exported |= set(re.findall(r"^TP_EXPORT [\w* ]*?\b(thimsy_plane_\w+)\(",
                                       src.read_text(encoding="utf-8"), flags=re.M))
        for name in SERIES:
            p = series_files(name)[-3]
            looked = set(re.findall(r'hook_symbol\("(\w+)"\)', p.read_text(encoding="utf-8")))
            self.assertEqual(looked, {"thimsy_plane_rotation", "thimsy_plane_turn_copy"}, name)
            for n in looked:
                self.assertIn(n, exported, (name, n))
                self.assertIn(n + "(", header, (name, n))


if __name__ == "__main__":
    unittest.main()
