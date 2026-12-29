# SPDX-License-Identifier: MIT
"""RetroArch on Linux (RA-PATCH; DECISIONS.md CU-RA-PATCH-1 to 10): Thimsy's patches in
gpl/patches/retroarch/, the retroarch and retroarch-assets recipes, and Thimsy's Cropped presets in
mods/retroarch-shaders.

What can be held without RetroArch's source or a compiler: every patch is a well-formed unified
diff with its licence and provenance lines; the recipe links the hook first, checks the stdin
interface and installs the one shader set where patch 0004 makes it RetroArch's default; the
connector names patch 0003 knows are the kernel's and cover every output device.json names; the
presets the recipe installs exist and name shader files that exist; the GLSL ports sample the same
texels as the slang presets they port, for frames inside larger textures.

Standard library only. One test compiles a few of patch 0007's own lines with stand-ins, where there is a
compiler; nothing else here builds or runs a program.

    py -3.12 -B -I -m unittest discover -s tests -t . -p test_retroarch.py   (from linux/)
"""
from __future__ import annotations

import glob
import json
import math
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
REPO = LINUX.parent
PATCHES = LINUX / "gpl" / "patches" / "retroarch"
RECIPE = LINUX / "package" / "retroarch"
ASSETS = LINUX / "package" / "retroarch-assets"
PRESETS = REPO / "mods" / "retroarch-shaders"
BUILD_SH = LINUX / "build.sh"
DEVICES = LINUX / "board"

# The kernel's drm_connector_enum_list (drivers/gpu/drm/drm_connector.c), by DRM_MODE_CONNECTOR_*.
KERNEL_CONNECTOR_NAMES = [
    "Unknown", "VGA", "DVI-I", "DVI-D", "DVI-A", "Composite", "SVIDEO", "LVDS", "Component", "DIN",
    "DP", "HDMI-A", "HDMI-B", "TV", "eDP", "Virtual", "DSI", "DPI", "Writeback", "SPI", "USB",
]

# The patch, the file it changes (or the files, in the order its diff lists them), and the decision
# it cites.
EXPECTED_PATCHES = {
    "0001-Makefile-link-the-plane-hook-first.patch": ("Makefile", "CU-RA-PATCH-1"),
    "0002-runloop-keep-video_rotation-under-a-core-rotation.patch": ("runloop.c", "CU-RA-PATCH-2"),
    "0003-drm-take-the-connector-THIMSY_OUTPUT-names.patch": ("gfx/common/drm_common.c", "CU-RA-PATCH-3"),
    "0004-unix-default-shader-folder-under-ASSETS_DIR.patch": ("frontend/drivers/platform_unix.c",
                                                              "CU-RA-PATCH-5"),
    "0005-drm-open-the-card-through-the-Dual-Screen-lease.patch": (
        ("gfx/common/drm_common.c", "gfx/common/drm_common.h", "gfx/drivers/drm_gfx.c",
         "gfx/drivers_context/drm_ctx.c"), "CU-DUAL-8"),
    "0006-command-THIMSY_ROTATION.patch": ("command.c", "ORIENT-APP-3"),
    "0007-drm-the-hook-turns-the-picture.patch": (
        ("command.c", "configuration.c", "gfx/common/drm_common.c", "gfx/common/drm_common.h",
         "gfx/drivers_context/drm_ctx.c", "gfx/video_driver.c", "input/input_driver.c", "retroarch.c"), "CU-TURN-5"),
    "0008-udev_joypad-open-a-pad-that-may-only-be-read.patch": ("input/drivers_joypad/udev_joypad.c",
                                                                "ROOT-ORDERS-5"),
    "0009-command-THIMSY_SAVE_ON_QUIT.patch": (
        ("command.c", "command.h", "content.h", "retroarch.c", "tasks/task_save.c"), "CU-AUTOSAVE-OFF-2"),
    "0010-command-GET_STATUS-without-core-info.patch": ("command.c", "CU-ARCD-7"),
    "0011-udev_input-a-mouse-that-joins-before-the-touch-screens.patch": ("input/drivers/udev_input.c",
                                                                          "CU-ARCD-PAD-MENUS-4"),
}

HUNK = re.compile(r"^@@ -(\d+),(\d+) \+(\d+),(\d+) @@")


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def parse_patch(text: str):
    """[(file, [(old_start, old_n, new_start, new_n, [lines])])], or raises AssertionError."""
    files = []
    lines = text.split("\n")
    i = 0
    while i < len(lines):
        if lines[i].startswith("diff --git a/"):
            path = lines[i].split(" b/", 1)[1]
            assert lines[i + 1] == "--- a/" + path, lines[i + 1]
            assert lines[i + 2] == "+++ b/" + path, lines[i + 2]
            hunks = []
            i += 3
            while i < len(lines) and lines[i].startswith("@@"):
                mo = HUNK.match(lines[i])
                assert mo, lines[i]
                o0, on, n0, nn = (int(g) for g in mo.groups())
                body = []
                i += 1
                old = new = 0
                while i < len(lines) and (old < on or new < nn):
                    ln = lines[i]
                    assert ln[:1] in (" ", "-", "+"), "line %r in a hunk of %s" % (ln, path)
                    if ln[0] in " -":
                        old += 1
                    if ln[0] in " +":
                        new += 1
                    body.append(ln)
                    i += 1
                assert (old, new) == (on, nn), "%s: hunk counts %d,%d, body %d,%d" % (path, on, nn, old, new)
                hunks.append((o0, on, n0, nn, body))
            files.append((path, hunks))
            continue
        i += 1
    return files


OVERRIDE_PROGRAM = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define RARCH_LOG(...) ((void)0)
typedef struct { struct { unsigned other, video_rotation; } uints; } settings_t;
static settings_t live, file;
static settings_t *config_get_ptr(void) { return &live; }
static int plane_turns = 1, written, hook_degrees;
static int turn_fd_(int fd, int how) { return how ? plane_turns : 0; }
static void set_rotation_(int degrees) { hook_degrees = degrees; }
static bool drm_thimsy_hook(const char *name, void *fn)
{
   int (*t)(int, int) = turn_fd_;
   void (*s)(int) = set_rotation_;
   if (!strcmp(name, "thimsy_plane_turn_fd")) memcpy(fn, &t, sizeof(t));
   else if (!strcmp(name, "thimsy_plane_set_rotation")) memcpy(fn, &s, sizeof(s));
   else return false;
   return true;
}
@TURN@
struct config_uint_setting { const char *ident; unsigned *ptr; };
static void config_set_int(void *conf, const char *key, int v) { if (!strcmp(key, "video_rotation")) written = v; }
static int saved(void)
{
   settings_t *settings = &file, *overrides = &live;
   struct config_uint_setting uint_settings[2] = {{"other", &settings->uints.other},
      {"video_rotation", &settings->uints.video_rotation}};
   struct config_uint_setting uint_overrides[2] = {{"other", &overrides->uints.other},
      {"video_rotation", &overrides->uints.video_rotation}};
   void *conf = NULL;
   int i;
   written = -1;
   for (i = 0; i < 2; i++)
   {
@LOOP@
      if (*uint_settings[i].ptr != *uint_overrides[i].ptr)
         config_set_int(conf, uint_overrides[i].ident, *uint_overrides[i].ptr);
   }
   return written;
}
static void turn_live(unsigned r) { if (!drm_thimsy_turn_live(r)) live.uints.video_rotation = r; }
#define WANT(x, v) do { int got = (x); if (got != (v)) { printf("line %d: %s is %d, not %d\n", __LINE__, #x, got, v); bad = 1; } } while (0)
static void fresh(unsigned rotation)
{
   thimsy_turned = thimsy_turn_failed = false;
   thimsy_rotation = 0;
   thimsy_base = -1;
   file.uints.video_rotation = live.uints.video_rotation = rotation;
}
int main(void)
{
   int bad = 0;
   fresh(1); /* before any turn, and where nothing turns it: the user's change is written */
   WANT(saved(), -1);
   live.uints.video_rotation = 2;
   WANT(saved(), 2);
   fresh(1); /* a plane turns the picture */
   WANT(drm_thimsy_turn_begin(3), 1);
   WANT(live.uints.video_rotation, 0);
   WANT(saved(), -1);
   live.uints.video_rotation = 1; /* the menu's own Video Rotation, on top */
   WANT(saved(), 2);
   live.uints.video_rotation = 0;
   turn_live(2); /* the Quick Menu's, while playing */
   WANT(hook_degrees, 180);
   WANT(live.uints.video_rotation, 0);
   WANT(saved(), -1);
   drm_thimsy_turn_end(3, false); /* the video driver starts again */
   WANT(live.uints.video_rotation, 2);
   WANT(saved(), -1);
   WANT(drm_thimsy_turn_begin(3), 1);
   WANT(saved(), -1);
   drm_thimsy_turn_end(3, false);
   fresh(3); /* the first mode set was refused: RetroArch turns it itself */
   drm_thimsy_turn_begin(3);
   drm_thimsy_turn_end(3, true);
   WANT(live.uints.video_rotation, 3);
   WANT(saved(), -1);
   fresh(1); /* no plane turns: a turn while playing is still not the user's setting */
   plane_turns = 0;
   WANT(drm_thimsy_turn_begin(3), 0);
   turn_live(2);
   WANT(live.uints.video_rotation, 2);
   WANT(saved(), -1);
   turn_live(3);
   WANT(saved(), -1);
   live.uints.video_rotation = 0; /* and then the menu's own setting */
   WANT(saved(), 0);
   return bad;
}
"""

# 0009's own lines with stand-ins for RetroArch: when a quit writes the auto state, and what it says. One word
# of arguments a quit: s the user's setting, c THIMSY_SAVE_ON_QUIT came in, g a game is loaded, w the write works,
# o the game was loaded from RetroArch's menu, l a state that loads does not reach the core. First the game on
# RetroArch's own command line, "-" for none.
QUIT_STATE_PROGRAM = r"""
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#define RARCH_PATH_CONTENT 0
#define PATH_MAX_LENGTH 4096
#define string_is_equal(a, b) (!strcmp(a, b))
#define strlcpy(d, src, n) snprintf(d, n, "%s", src)
static bool works, loads, loaded;
static bool string_is_empty(const char *s) { return !s || !*s; }
static const char *running;
static const char *path_get(int type) { (void)type; return running; }
static bool content_thimsy_finish_loads(void) { return loaded = loads; }
static size_t command_event_save_auto_state(void)
{
   printf("write%s ", loaded ? "" : " over a load");
   return works ? 9 : 0;
}
@QUIT@
int main(int argc, char **argv)
{
   int i;
   command_thimsy_launched(strcmp(argv[1], "-") ? argv[1] : NULL);
   for (i = 2; i < argc; i++)
   {
      works   = strchr(argv[i], 'w') != NULL;
      loads   = strchr(argv[i], 'l') == NULL;
      loaded  = false;
      running = !strchr(argv[i], 'g') ? "" : strchr(argv[i], 'o') ? "/r/c.sfc" : "/r/a.sfc";
      if (strchr(argv[i], 'o'))
         command_thimsy_launched(running); /* as every start of a game does */
      if (strchr(argv[i], 'c'))
         command_thimsy_save_on_quit();
      command_thimsy_quit_state(strchr(argv[i], 's') != NULL, strchr(argv[i], 'g') != NULL);
   }
   return 0;
}
"""

# How a quit waits for a state that still loads. The wait ends between the task queue's two lists, as the
# threaded one's can; the callback runs at the argument's nth look at the queue ("0": it had run, "-1": never).
FINISH_LOADS_PROGRAM = r"""
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
static int thimsy_loads, looks, at;
static void content_wait_for_load_state_task(void) { }
static void retro_sleep(unsigned ms) { (void)ms; }
static void task_queue_check(void) { if (++looks == at) thimsy_loads--; }
@FINISH@
int main(int argc, char **argv)
{
   bool in;
   at           = argc > 1 ? atoi(argv[1]) : 0;
   thimsy_loads = at ? 1 : 0;
   in           = content_thimsy_finish_loads();
   printf("%s %d", in ? "in" : "not in", looks);
   return 0;
}
"""

# And how it reads the state file back: a memory "file", cut short or changed.
READ_BACK_PROGRAM = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define RETRO_VFS_FILE_ACCESS_READ 1
#define RETRO_VFS_FILE_ACCESS_HINT_NONE 0
typedef struct { size_t at; } intfstream_t;
static uint8_t disk[40000], want[40000];
static size_t disk_len;
static bool there = true;
static intfstream_t *intfstream_open_file(const char *path, unsigned mode, unsigned hint)
{
   (void)path; (void)mode; (void)hint;
   return there ? (intfstream_t*)calloc(1, sizeof(intfstream_t)) : NULL;
}
static int64_t intfstream_read(intfstream_t *f, void *s, uint64_t len)
{
   size_t n = MIN((size_t)len, disk_len - f->at);
   if (n > 10000)
      n = 10000; /* a short read */
   memcpy(s, disk + f->at, n);
   f->at += n;
   return (int64_t)n;
}
static int intfstream_close(intfstream_t *f) { (void)f; return 0; }
@HOLDS@
int main(void)
{
   size_t i;
   for (i = 0; i < sizeof(want); i++)
      disk[i] = want[i] = (uint8_t)(i * 7);
   disk_len = sizeof(want);
   if (!content_state_file_holds("x", want, sizeof(want))) return 1;
   disk_len = sizeof(want) - 1; /* a full card */
   if (content_state_file_holds("x", want, sizeof(want))) return 2;
   disk_len = 0;
   if (content_state_file_holds("x", want, sizeof(want))) return 3;
   disk_len = sizeof(want);
   disk[39999] ^= 1;
   if (content_state_file_holds("x", want, sizeof(want))) return 4;
   there = false;
   if (content_state_file_holds("x", want, sizeof(want))) return 5;
   return 0;
}
"""


# command_get_status()'s own lines around patch 0010, with stand-ins: the reply for a core with its .info file
# (argument "info"), for RetroArch's empty core_info when there is none ("empty"), and for no core_info ("none").
GET_STATUS_PROGRAM = r"""
#include <stdio.h>
#include <string.h>
#define RUNLOOP_FLAG_PAUSED 1
typedef struct { const char *system_id; } core_info_t;
static struct { int flags; struct { struct { const char *library_name; } info; } system; }
   state = {0, {{"FCEUmm"}}}, *runloop_st = &state;
static size_t copy(char *s, const char *source, size_t len)
{
   size_t n = 0;
   while (n + 1 < len && source[n]) { s[n] = source[n]; n++; }
   s[n] = '\0';
   return n;
}
#define strlcpy copy
int main(int argc, char **argv)
{
   core_info_t known = {"nes"}, empty = {NULL};
   core_info_t *core_info = !strcmp(argv[1], "info") ? &known : !strcmp(argv[1], "empty") ? &empty : NULL;
   char reply[4096];
   size_t _len;
@REPLY@
   return puts(reply) < 0 || _len == 0;
}
"""


class Patches(unittest.TestCase):
    def test_the_series(self):
        names = sorted(p.name for p in PATCHES.glob("*.patch"))
        self.assertEqual(sorted(EXPECTED_PATCHES), names)
        readme = read(PATCHES / "README.md")
        for name in names:
            self.assertIn("`%s`" % name[:4], readme, name)

    def test_headers(self):
        for name, (path, decision) in EXPECTED_PATCHES.items():
            text = read(PATCHES / name)
            first = text.split("\n", 1)[0]
            self.assertEqual("SPDX-License-Identifier: GPL-3.0-or-later", first, name)
            self.assertRegex(text, r"(?m)^Thimsy-Provenance: written for Thimsy .*%s$" % re.escape(decision))
            self.assertRegex(text, r"(?m)^Upstream: ", name)
            self.assertRegex(text, r"(?m)^Signed-off-by: ", name)
            self.assertRegex(text, r"(?m)^Subject: \[PATCH\] ", name)
            self.assertNotIn("\r", text, name)

    def test_well_formed_diffs(self):
        for name, (path, _) in EXPECTED_PATCHES.items():
            files = parse_patch(read(PATCHES / name))
            self.assertEqual(list(path) if isinstance(path, tuple) else [path], [f for f, _ in files], name)
            for _, hunks in files:
                self.assertTrue(hunks, name)
                delta = 0
                for o0, on, n0, nn, body in hunks:
                    self.assertEqual(o0 + delta, n0, "%s: the new start follows the hunks before" % name)
                    delta += nn - on
                    # Equal context at both ends, so patch(1) never takes a hunk for the file's
                    # start or end.
                    lead = next(k for k, ln in enumerate(body) if ln[0] != " ")
                    trail = next(k for k, ln in enumerate(reversed(body)) if ln[0] != " ")
                    self.assertEqual(lead, trail, "%s: context %d before, %d after" % (name, lead, trail))
                    self.assertGreaterEqual(lead, 2, name)

    def added(self, name: str) -> str:
        return "\n".join(ln[1:] for _, hunks in parse_patch(read(PATCHES / name))
                         for *_, body in hunks for ln in body if ln.startswith("+"))

    def added_block(self, name: str, path: str, start: str) -> str:
        """The lines a patch adds to a file from `start` on, to the end of that hunk's addition."""
        (body,) = [body for file, hunks in parse_patch(read(PATCHES / name)) if file == path
                   for *_, body in hunks if any(ln.startswith("+" + start) for ln in body)]
        block = "\n".join(ln[1:] for ln in body if ln[0] == "+")
        return block[block.index(start):]

    def test_live_rotation_command(self):
        # Parity item 20 (ORIENT-APP-3): THIMSY_ROTATION <0-3> sets video_rotation and re-applies
        # it composed with the core's rotation, as patch 0002 does; Nano's turnLive sends it.
        added = self.added("0006-command-THIMSY_ROTATION.patch")
        self.assertIn('strncmp(tok, "THIMSY_ROTATION", 15) == 0', added)
        self.assertIn("rotation >= 0 && rotation <= 3", added)
        self.assertIn("settings->uints.video_rotation = (unsigned)rotation;", added)
        self.assertIn("video_driver_set_rotation(retroarch_get_rotation());", added)
        ((_, hunks),) = parse_patch(read(PATCHES / "0006-command-THIMSY_ROTATION.patch"))
        self.assertEqual(hunks[0][4][0], " static void command_parse_sub_msg(command_t *handle, const char *tok)")
        # The verb the stage passes on (thimsy-stage's valid_ra_command: upper-case name, ASCII args).
        self.assertRegex("THIMSY_ROTATION 3", r"^[A-Z0-9_]+ [ -~]*$")

    def test_the_hook_turns_the_picture(self):
        # CU-TURN-5: the turn is asked for before the connector is read, only where video_rotation turns
        # something, and taken back before the descriptor is closed; the values are the hook's.
        name = "0007-drm-the-hook-turns-the-picture.patch"
        added = self.added(name)
        header = read(LINUX / "src" / "libthimsy-plane" / "include" / "thimsy" / "plane.h")
        for value in re.findall(r"(?m)^#define THIMSY_TURN_\w+ +\d$", added):
            self.assertIn(re.sub(" +", " ", value), header)
        for symbol in re.findall(r'"(thimsy_plane_\w+)"', added):
            self.assertRegex(header, r"\b%s\(" % symbol)
        self.assertIn("thimsy_turned || thimsy_turn_failed || rotation == 0 || !panel", added)
        files = dict(parse_patch(read(PATCHES / name)))
        ctx = ["\n".join(ln[1:] for ln in body if ln[0] in " +") for *_, body in files["gfx/drivers_context/drm_ctx.c"]]
        (init,) = [h for h in ctx if "drm_thimsy_turn_begin(fd);" in h]
        self.assertLess(init.index("drm_thimsy_turn_begin(fd);"), init.index("drm_get_resources(fd)"))
        (free,) = [h for h in ctx if "drm_thimsy_turn_end(drm->fd, false);" in h]
        self.assertLess(free.index("drm_restore_crtc();"), free.index("drm_thimsy_turn_end(drm->fd, false);"))
        # The way back: every failure of the mode set reads the output again and starts over, once, asking for the
        # panel's own size (the one it was given came from the turned modes, and the panel lists no such mode).
        back = added[added.index("   if (gfx_ctx_drm_unturn(drm))\n"):]
        steps = [back.index(s) for s in ("if (settings->uints.video_rotation % 2)", "width          = height;",
                                         "height         = asked;", "goto again;")]
        self.assertEqual(steps, sorted(steps))
        self.assertIn("drm_thimsy_turn_end(g_drm_fd, true);", added)

    def test_what_lies_on_its_side_is_left_out(self):
        # Where RetroArch turns the picture itself: widgets, messages and input overlays, by the rotation in
        # force, so the launcher writes none of the user's three settings.
        files = dict(parse_patch(read(PATCHES / "0007-drm-the-hook-turns-the-picture.patch")))
        for path, want in (("retroarch.c", "+       && settings->uints.video_rotation == 0"),
                           ("gfx/video_driver.c", "+         && settings->uints.video_rotation == 0;"),
                           ("input/input_driver.c", "+         || settings->uints.video_rotation != 0")):
            self.assertIn(want, [ln for *_, body in files[path] for ln in body], path)

    @unittest.skipUnless(shutil.which("cc"), "no C compiler here")
    def test_an_override_keeps_the_users_rotation(self):
        # The patch's own lines, compiled with stand-ins for RetroArch and the hook: what a "save override" in the
        # menu writes for video_rotation while a plane turns the picture, after a turn while playing, and after a
        # video driver restart. -1: nothing written, as the config file's own value holds.
        files = dict(parse_patch(read(PATCHES / "0007-drm-the-hook-turns-the-picture.patch")))
        plus = lambda path: ["\n".join(ln[1:] for ln in body if ln[0] == "+") for *_, body in files[path]]
        (turn,) = [h for h in plus("gfx/common/drm_common.c") if "bool drm_thimsy_turn_begin(int fd)" in h]
        (loop,) = plus("configuration.c")
        program = OVERRIDE_PROGRAM.replace("@TURN@", turn).replace("@LOOP@", loop)
        with tempfile.TemporaryDirectory() as tmp:
            src, exe = Path(tmp) / "t.c", Path(tmp) / "t"
            src.write_text(program, encoding="utf-8")
            subprocess.run(["cc", "-std=gnu99", "-Wall", "-Werror", "-DHAVE_KMS", "-o", str(exe), str(src)], check=True)
            done = subprocess.run([str(exe)], capture_output=True, text=True, env={"THIMSY_PANEL_ROTATION": "90"})
        self.assertEqual((0, ""), (done.returncode, done.stdout))

    def test_a_pad_that_may_only_be_read_still_opens(self):
        added = self.added("0008-udev_joypad-open-a-pad-that-may-only-be-read.patch")
        self.assertLess(added.index("O_RDWR"), added.index("O_RDONLY"))   # rumble where it may
        self.assertIn("errno != EACCES", added)   # any other failure ends the wait at once
        self.assertIn("#include <errno.h>", added)

    def test_a_mouse_that_joins_comes_before_the_touch_screens(self):
        # CU-ARCD-PAD-MENUS-4: Mouse Mode's mouse joins during a game; behind the handheld's touch screen it is
        # the second pointer, which no port reads. The first pass leaves the touch screens to a second one.
        added = self.added("0011-udev_input-a-mouse-that-joins-before-the-touch-screens.patch")
        self.assertRegex(added, r"(?s)== UDEV_INPUT_TOUCHSCREEN\)\s+continue;.*mouse < MAX_USERS"
                                r".*== UDEV_INPUT_TOUCHSCREEN\)\s+\{.*udev->pointers\[mouse\]")

    def test_save_on_quit(self):
        # CU-AUTOSAVE-OFF-2: the command only sets a flag (it is read inside the core's own run), the user's
        # settings are read and never written, and the names are the ones thimsy-stage sends and reads.
        name = "0009-command-THIMSY_SAVE_ON_QUIT.patch"
        added = self.added(name)
        self.assertNotRegex(added, r"savestate_auto_(save|load)\s*=")
        self.assertNotIn("configuration_set", added)
        self.assertIn("command_thimsy_quit_state(settings->bools.savestate_auto_save,", added)
        command = dict(parse_patch(read(PATCHES / name)))["command.c"][0][4]
        self.assertEqual([ln[1:].strip() for ln in command if ln[0] == "+"][2:],
                         ['if (string_is_equal(tok, "THIMSY_SAVE_ON_QUIT"))', "{", "command_thimsy_save_on_quit();",
                          "return;", "}"])
        shared = read(REPO / "nano" / "NanoRetroArchCmd.h")
        self.assertIn('kRaSaveOnQuit = "THIMSY_SAVE_ON_QUIT"', shared)
        for word in ("saved", "none"):
            self.assertIn('"THIMSY_STATE %s"' % word, shared)
        self.assertIn('printf("\\nTHIMSY_STATE %s\\n", saved ? "saved" : "none");', added)

    def run_c(self, program: str, *args: str) -> subprocess.CompletedProcess:
        with tempfile.TemporaryDirectory() as tmp:
            src, exe = Path(tmp) / "t.c", Path(tmp) / "t"
            src.write_text(program, encoding="utf-8")
            subprocess.run(["cc", "-std=gnu99", "-Wall", "-Werror", "-o", str(exe), str(src)], check=True)
            return subprocess.run([str(exe), *args], capture_output=True, text=True)

    @unittest.skipUnless(shutil.which("cc"), "no C compiler here")
    def test_what_a_quit_says_of_its_state(self):
        block = self.added_block("0009-command-THIMSY_SAVE_ON_QUIT.patch", "command.c",
                                 "static bool thimsy_save_on_quit")
        program = QUIT_STATE_PROGRAM.replace("@QUIT@", block)
        for quits, said in (
                ("gw", ""),                                       # an ordinary quit, Auto Save off: nothing written
                ("cgw", "write \nTHIMSY_STATE saved\n"),          # a power off
                ("cg", "write \nTHIMSY_STATE none\n"),            # no states in this core, or the write failed
                ("cw", "\nTHIMSY_STATE none\n"),                  # no game
                ("sgw", "write \nTHIMSY_STATE saved\n"),          # the user's own Auto Save
                ("scgw", "write \nTHIMSY_STATE saved\n"),         # both: written once
                ("cgw gw", "write \nTHIMSY_STATE saved\n"),       # the command is for one quit
                ("cgwo", "\nTHIMSY_STATE none\n"),                # another game: not the one that would resume
                ("scgwo", "write \nTHIMSY_STATE none\n"),         # the user's Auto Save writes it all the same
                ("cgwl", "\nTHIMSY_STATE none\n"),                # its own state never got in: left as it is
                ("sgwl", "\nTHIMSY_STATE none\n"),
        ):
            with self.subTest(quits=quits):
                done = self.run_c(program, "/r/a.sfc", *quits.split())
                self.assertEqual((0, said), (done.returncode, done.stdout))
        # RetroArch opened with no game: one loaded in its menu is not what Quick Resume starts.
        self.assertEqual("\nTHIMSY_STATE none\n", self.run_c(program, "-", "cgwo").stdout)

    @unittest.skipUnless(shutil.which("cc"), "no C compiler here")
    def test_a_quit_waits_until_a_loading_state_is_in_the_core(self):
        block = self.added_block("0009-command-THIMSY_SAVE_ON_QUIT.patch", "tasks/task_save.c",
                                 "bool content_thimsy_finish_loads(void)")
        program = FINISH_LOADS_PROGRAM.replace("@FINISH@", block)
        for at, said in (("0", "in 0"), ("1", "in 1"), ("5", "in 5"), ("-1", "not in 1000")):
            with self.subTest(at=at):
                self.assertEqual(said, self.run_c(program, at).stdout)

    def test_a_load_is_counted_from_its_push_to_its_callback(self):
        name = "0009-command-THIMSY_SAVE_ON_QUIT.patch"
        added = self.added(name)
        self.assertIn("   if (task_queue_push(task))\n      thimsy_loads++;", added)   # a refused push has no callback
        # A save's own load ends in the same function and was never counted.
        self.assertIn("   if (task->callback == content_load_state_cb)\n      thimsy_loads--;", added)
        self.assertIn("command_thimsy_launched(optind < argc ? argv[optind] : NULL);", added)

    @unittest.skipUnless(shutil.which("cc"), "no C compiler here")
    def test_a_state_counts_only_when_it_reads_back(self):
        block = self.added_block("0009-command-THIMSY_SAVE_ON_QUIT.patch", "tasks/task_save.c",
                                 "static bool content_state_file_holds")
        self.assertEqual(0, self.run_c(READ_BACK_PROGRAM.replace("@HOLDS@", block)).returncode)

    @unittest.skipUnless(shutil.which("cc"), "no C compiler here")
    def test_get_status_answers_without_core_info(self):
        # CU-ARCD-7: closing the Quick Menu crashed the game on the RG ARC-D: RetroArch had no information on the
        # core, and upstream's lines (the patch's old side) copy a NULL then. The answer keeps the form the stage reads.
        ((_, ((*_, body),)),) = parse_patch(read(PATCHES / "0010-command-GET_STATUS-without-core-info.patch"))
        old, new = (GET_STATUS_PROGRAM.replace("@REPLY@", "\n".join(ln[1:] for ln in body if ln[0] in side))
                    for side in (" -", " +"))
        for info, said in (("info", "nes"), ("empty", "FCEUmm"), ("none", "FCEUmm")):
            with self.subTest(info=info):
                done = self.run_c(new, info)
                self.assertEqual((0, "GET_STATUS PLAYING %s,\n" % said), (done.returncode, done.stdout))
        self.assertNotEqual(0, self.run_c(old, "empty").returncode)

    def test_link_line_puts_the_hook_first(self):
        added = self.added("0001-Makefile-link-the-plane-hook-first.patch")
        self.assertIn("$(RARCH_OBJ) $(THIMSY_PLANE_LIBS) $(LIBS)", added)

    def test_rotation_composes(self):
        added = self.added("0002-runloop-keep-video_rotation-under-a-core-rotation.patch")
        self.assertIn("(rotation + settings->uints.video_rotation) % 4", added)

    def test_connector_names_are_the_kernels(self):
        added = self.added("0003-drm-take-the-connector-THIMSY_OUTPUT-names.patch")
        table = re.search(r"thimsy_connector_types\[\] = \{(.*?)\};", added, re.S)
        self.assertIsNotNone(table)
        self.assertEqual(KERNEL_CONNECTOR_NAMES, re.findall(r'"([^"]*)"', table.group(1)))
        self.assertIn('getenv("THIMSY_OUTPUT")', added)

    def test_every_device_output_parses(self):
        # A connector name the session can put in THIMSY_OUTPUT (device.json's outputs) splits into
        # one of the kernel's type names and a number, as thimsy_connector_is reads it.
        names = []
        for path in glob.glob(str(DEVICES / "*" / "devices" / "*.json")):
            data = json.loads(Path(path).read_text(encoding="utf-8"))
            for out in (data.get("outputs") or {}).get("external", []):
                names.append(out["connector"])
        self.assertTrue(names)
        for name in names:
            self.assertTrue(any(re.fullmatch(re.escape(t) + r"-[0-9]+", name) for t in KERNEL_CONNECTOR_NAMES),
                            name)

    def test_shader_folder_default(self):
        added = self.added("0004-unix-default-shader-folder-under-ASSETS_DIR.patch")
        self.assertIn('path_is_directory(ASSETS_DIR "/shaders")', added)


class Recipe(unittest.TestCase):
    def setUp(self):
        self.mk = read(RECIPE / "retroarch.mk")
        self.cfg = read(RECIPE / "Config.in")

    def var(self, name: str) -> str:
        mo = re.search(r"(?ms)^%s\s*=\s*(.*?)(?<!\\)$" % re.escape(name), self.mk)
        self.assertIsNotNone(mo, name)
        return re.sub(r"\s*\\\n\s*", " ", mo.group(1)).strip()

    def test_links_the_hook(self):
        self.assertIn("libthimsy-plane", self.var("RETROARCH_DEPENDENCIES").split())
        opts = self.var("RETROARCH_MAKE_OPTS")
        self.assertIn("-Wl,--push-state,--no-as-needed -lthimsy-plane -Wl,--pop-state", opts)
        self.assertIn("-Wl,-rpath,/usr/lib/thimsy", opts)
        self.assertIn("-L$(STAGING_DIR)/usr/lib/thimsy", opts)
        # The same link line for the build and for make install, which may link again.
        self.assertRegex(self.mk, r"\$\(MAKE\) -C \$\(@D\) \$\(RETROARCH_MAKE_OPTS\)\n")
        self.assertRegex(self.mk, r"\$\(MAKE\) -C \$\(@D\) \$\(RETROARCH_MAKE_OPTS\) DESTDIR=")
        self.assertIn("RETROARCH_POST_BUILD_HOOKS += RETROARCH_CHECK_HOOK_FIRST", self.mk)
        self.assertIn("select BR2_PACKAGE_LIBTHIMSY_PLANE", self.cfg)
        self.assertIn("depends on !BR2_STATIC_LIBS", self.cfg)

    def test_stdin_interface_is_held(self):
        self.assertIn("RETROARCH_POST_CONFIGURE_HOOKS += RETROARCH_CHECK_CONFIG", self.mk)
        self.assertIn("^HAVE_STDIN_CMD[[:space:]]*=[[:space:]]*1", self.mk)
        self.assertIn("^HAVE_COMMAND[[:space:]]*=[[:space:]]*1", self.mk)
        self.assertIn("RETROARCH_POST_PATCH_HOOKS += RETROARCH_CHECK_STDIN_REPLY", self.mk)
        # Networking stays on for the network command interface; there is no stdin option to pass.
        self.assertIn("--enable-networking", self.mk)
        self.assertNotIn("stdin_cmd", self.var("RETROARCH_CONF_OPTS"))

    def test_one_shader_set_in_retroarchs_folder(self):
        # Patch 0004 defaults to ASSETS_DIR/shaders; ASSETS_DIR is $SHARE_DIR/retroarch, with
        # --prefix=/usr.
        self.assertIn("--prefix=/usr", self.var("RETROARCH_CONF_OPTS"))
        self.assertEqual("$(TARGET_DIR)/usr/share/retroarch/shaders", self.var("RETROARCH_SHADER_DIR"))
        for name in ("RETROARCH_GLSL_SHADERS_VERSION", "RETROARCH_SLANG_SHADERS_VERSION"):
            self.assertRegex(self.var(name), r"^[0-9a-f]{40}$")
        self.assertIn("$(call RETROARCH_INSTALL_SHADER_SET,$(RETROARCH_GLSL_SHADERS),shaders_glsl)", self.mk)
        self.assertIn("$(call RETROARCH_INSTALL_SHADER_SET,$(RETROARCH_SLANG_SHADERS),shaders_slang)", self.mk)
        # No second copy anywhere else (OA-75 Q7).
        self.assertFalse((LINUX / "package" / "retroarch-shaders").exists())
        hashes = read(RECIPE / "retroarch.hash")
        for name in ("RETROARCH_GLSL_SHADERS_VERSION", "RETROARCH_SLANG_SHADERS_VERSION"):
            self.assertIn(self.var(name), hashes)

    def test_slang_half_follows_the_option(self):
        self.assertIn("config BR2_PACKAGE_RETROARCH_SLANG", self.cfg)
        block = re.search(r"(?ms)^ifeq \(\$\(BR2_PACKAGE_RETROARCH_SLANG\),y\)\n(.*?)^else\n(.*?)^endif",
                          self.mk)
        self.assertIsNotNone(block)
        on, off = block.group(1), block.group(2)
        for flag in ("opengl_core", "slang", "builtinglslang", "spirv_cross"):
            self.assertIn("--enable-" + flag, on)
        for flag in ("opengl_core", "slang", "glslang", "spirv_cross"):
            self.assertIn("--disable-" + flag, off)
        # It means the system's glslang to configure, which stops without its headers (CU-FIRST-IMAGE-9).
        self.assertNotIn("--enable-glslang", on)
        self.assertIn("slang-shaders/archive", on)
        self.assertNotIn("slang-shaders", self.var("RETROARCH_EXTRA_DOWNLOADS"))

    def test_presets_tarball(self):
        build = read(BUILD_SH)
        self.assertRegex(build, r"(?m)^archive - retroarch-presets mods/retroarch-shaders$")
        self.assertIn('[ "$1" = - ] || hashfile', build)
        self.assertIn("retroarch-presets-$(THIMSY_GIT_SHA).tar.gz", self.var("RETROARCH_PRESETS_TARBALL"))

    def installed_presets(self):
        names = set()
        for block in re.findall(r"(?ms)for f in (.*?); do", self.mk):
            for word in re.sub(r"\\\n", " ", block).split():
                if re.fullmatch(r"[a-z0-9_]+\.(glslp?|slangp?)", word):
                    names.add(word)
        return names

    def test_installed_presets_exist(self):
        names = self.installed_presets()
        self.assertEqual({"thimsy_4_3_cropped.glsl", "thimsy_4_3_cropped.glslp", "thimsy_8_7_cropped.glsl",
                          "thimsy_8_7_cropped.glslp", "thimsy_4_3_cropped.slangp", "thimsy_8_7_cropped.slangp",
                          "rg_cube_4_3_cropped.slangp", "rg_cube_8_7_cropped.slangp",
                          "rg_cube_4_3_cropped.slang", "rg_cube_8_7_cropped.slang"}, names)
        for name in names:
            self.assertTrue((PRESETS / name).is_file(), name)
        # mods/retroarch-shaders keeps only Thimsy's two presets (RA-PATCH's brief).
        self.assertEqual(names, {p.name for p in PRESETS.iterdir()})
        # A define nobody calls installs nothing, and the build says nothing about it.
        install = re.search(r"(?ms)^define RETROARCH_INSTALL_TARGET_CMDS\n(.*?)^endef", self.mk).group(1)
        for shader_set, presets in (("GLSL", "THIMSY_PRESETS"), ("SLANG", "THIMSY_SLANG_PRESETS")):
            # After the shader set, which empties its folder first.
            self.assertLess(install.index("RETROARCH_INSTALL_SHADER_SET,$(RETROARCH_%s_SHADERS)" % shader_set),
                            install.index("\t$(RETROARCH_INSTALL_%s)\n" % presets))


class ThimsyShaders(unittest.TestCase):
    """SYNC56 (owner54-6, CU-SYNC56-7), CU-BORDER-DEFAULT: Thimsy's border shader, the default, and
    sharp-bilinear-simple, the one before, the files Android ships
    (mods/shaders/thimsy, mods/54-shaders.sh), packed by build.sh and installed by the recipe in
    shaders_glsl/thimsy (shaders_slang/thimsy with the slang half), where the hotkey profiles' Linux
    rules name them."""

    SRC = REPO / "mods" / "shaders" / "thimsy"
    GLSLP = "/usr/share/retroarch/shaders/shaders_glsl/thimsy/thimsy-border.glslp"
    NAMES = ("thimsy-border", "sharp-bilinear-simple")

    def setUp(self):
        self.mk = read(RECIPE / "retroarch.mk")

    def test_build_packs_the_androids_files(self):
        build = read(BUILD_SH)
        self.assertRegex(build, r"(?m)^archive - emulator-shaders mods/shaders/thimsy$")
        m = re.search(r"(?m)^RETROARCH_SHADERS_TARBALL = (.*)$", self.mk)
        self.assertIsNotNone(m)
        self.assertEqual(m.group(1),
                         "$(or $(THIMSY_SRC_DIR),$(DL_DIR)/thimsy-src)/emulator-shaders-$(THIMSY_GIT_SHA).tar.gz")
        # Android installs the same files from the same folder.
        android = read(REPO / "mods" / "54-shaders.sh")
        self.assertIn('SRC="$MODS/shaders/thimsy"', android)
        for f in [f % n for n in self.NAMES for f in ("%s.glslp", "%s.slangp", "shaders/%s.glsl",
                                                      "shaders/%s.slang")]:
            self.assertTrue((self.SRC / f).is_file(), f)
            self.assertIn(f, android)

    def test_recipe_installs_both_halves(self):
        glsl = re.search(r"(?ms)^define RETROARCH_INSTALL_THIMSY_SHADERS\n(.*?)^endef", self.mk).group(1)
        self.assertIn("$(RETROARCH_SHADERS_TARBALL)", glsl)
        for n in self.NAMES:
            self.assertIn("$(@D)/thimsy-shaders/%s.glslp \\\n"
                          "\t\t$(RETROARCH_SHADER_DIR)/shaders_glsl/thimsy/%s.glslp" % (n, n), glsl)
            self.assertIn("$(@D)/thimsy-shaders/shaders/%s.glsl \\\n"
                          "\t\t$(RETROARCH_SHADER_DIR)/shaders_glsl/thimsy/shaders/%s.glsl" % (n, n), glsl)
        slang = re.search(r"(?ms)^ifeq \(\$\(BR2_PACKAGE_RETROARCH_SLANG\),y\)\n"
                          r"define RETROARCH_INSTALL_THIMSY_SLANG_SHADERS\n(.*?)^endef", self.mk).group(1)
        for n in self.NAMES:
            self.assertIn("shaders_slang/thimsy/%s.slangp" % n, slang)
            self.assertIn("shaders_slang/thimsy/shaders/%s.slang" % n, slang)
        install = re.search(r"(?ms)^define RETROARCH_INSTALL_TARGET_CMDS\n(.*?)^endef", self.mk).group(1)
        # After the shader sets (which empty their folders first).
        self.assertLess(install.index("RETROARCH_INSTALL_SHADER_SET,$(RETROARCH_GLSL_SHADERS)"),
                        install.index("$(RETROARCH_INSTALL_THIMSY_SHADERS)"))
        self.assertIn("$(RETROARCH_INSTALL_THIMSY_SLANG_SHADERS)", install)

    def test_the_preset_names_the_shader_beside_it(self):
        for n in self.NAMES:
            p = preset(self.SRC / (n + ".glslp"))
            self.assertEqual(p["shaders"], "1")
            self.assertEqual(p["shader0"], "shaders/%s.glsl" % n)
            self.assertTrue((self.SRC / p["shader0"]).is_file())
            self.assertEqual(p["filter_linear0"], "true")

    def test_the_overlay_rules_name_the_installed_preset(self):
        overlay = json.loads(read(REPO / "mods" / "hotkeys" / "linux" / "retroarch.json"))
        named = [r for r in overlay["provision"] if "requires" in r]
        self.assertEqual(len(named), 2)
        for r in named:
            self.assertEqual(r["requires"]["file"], self.GLSLP)
        glslp, = [r for r in overlay["provision"] if r.get("onceFile")]
        self.assertEqual(glslp["template"], '#reference "%s"\n' % self.GLSLP)
        # The installed path is the recipe's: RETROARCH_SHADER_DIR is /usr/share/retroarch/shaders.
        self.assertIn("RETROARCH_SHADER_DIR = $(TARGET_DIR)/usr/share/retroarch/shaders", self.mk)


class Assets(unittest.TestCase):
    def test_assets_in_retroarchs_assets_dir(self):
        mk = read(ASSETS / "retroarch-assets.mk")
        self.assertIn("$(TARGET_DIR)/usr/share/retroarch/assets", mk)
        self.assertRegex(mk, r"(?m)^RETROARCH_ASSETS_VERSION = 1\.22\.\d+$")
        self.assertIn("select BR2_PACKAGE_RETROARCH_ASSETS", read(RECIPE / "Config.in"))
        dirs = re.search(r"(?m)^RETROARCH_ASSETS_DIRS = (.*)$", mk).group(1).split()
        # The menus' own folders; never the sources, the console builds or every XMB theme.
        for left_out in ("src", "ctr", "switch", "nxrgui", "branding", "wallpapers", "xmb"):
            self.assertNotIn(left_out, dirs)
        self.assertIn("xmb/monochrome", dirs)


def preset(path: Path) -> dict:
    out = {}
    for line in read(path).splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        key, _, value = line.partition("=")
        out[key.strip()] = value.strip().strip('"')
    return out


class Presets(unittest.TestCase):
    def test_every_preset_names_a_shader_beside_it(self):
        for path in sorted(PRESETS.glob("*.slangp")) + sorted(PRESETS.glob("*.glslp")):
            p = preset(path)
            self.assertEqual("1", p["shaders"], path.name)
            self.assertTrue((PRESETS / p["shader0"]).is_file(), path.name)
            self.assertEqual(path.suffix[:-1], Path(p["shader0"]).suffix, path.name)
            self.assertEqual("true", p["filter_linear0"], path.name)
            self.assertEqual("viewport", p["scale_type0"], path.name)

    def test_aliases(self):
        # The new names and the build-47 names run the same shader with the same keys.
        for kind in ("4_3", "8_7"):
            self.assertEqual(preset(PRESETS / ("rg_cube_%s_cropped.slangp" % kind)),
                             preset(PRESETS / ("thimsy_%s_cropped.slangp" % kind)))

    def test_glsl_ports(self):
        for kind in ("4_3", "8_7"):
            src = read(PRESETS / ("thimsy_%s_cropped.glsl" % kind))
            vertex, _, fragment = src.partition("#elif defined(FRAGMENT)")
            self.assertIn("#if defined(VERTEX)", vertex)
            self.assertIn("License: Public domain", vertex)
            # Size uniforms in the fragment stage only, so the stages never disagree on precision.
            for name in ("OutputSize", "TextureSize", "InputSize"):
                self.assertNotIn(name, vertex.split("*/", 1)[1])
                self.assertIn("uniform vec2 %s;" % name, fragment)
            self.assertIn("GL_FRAGMENT_PRECISION_HIGH", fragment)
            self.assertIn("/ TextureSize", fragment)


# The two shaders' sampling, restated from the files (slang: vTexCoord over the output and
# SourceSize the frame; GLSL: TEX0 up to InputSize / TextureSize and the frame inside a texture).
def proj_of(kind: str, out):
    ox, oy = out
    if kind == "4_3":
        fit = (oy * 4.0 / 3.0, oy) if ox * 3.0 > oy * 4.0 else (ox, ox * 3.0 / 4.0)
        return (fit[0] * 10.0 / 9.0, fit[1] * 10.0 / 9.0)
    side = min(ox, oy)
    return (side * 10.0 / 9.0, side)


def sample(t, src, proj):
    """The texel position (in frame pixels) sharp bilinear reads, or None for the black border."""
    if any(t[k] < 0.0 or t[k] > src[k] for k in (0, 1)):
        return None
    out = []
    for k in (0, 1):
        scale = max(proj[k] / src[k], 1.0)
        c = t[k] - 0.5
        i = math.floor(c)
        f = min(max((c - i - 0.5) * scale + 0.5, 0.0), 1.0)
        out.append(min(max(i + f + 0.5, 0.5), src[k] - 0.5))
    return tuple(out)


def slang_texel(kind, out, src, px):
    proj = proj_of(kind, out)
    v = (px[0] / out[0], px[1] / out[1])   # vTexCoord at the output pixel's centre
    t = tuple((v[k] * out[k] - (out[k] - proj[k]) * 0.5) * src[k] / proj[k] for k in (0, 1))
    return sample(t, src, proj)


def glsl_texel(kind, out, src, tex, px):
    proj = proj_of(kind, out)
    tex0 = tuple(px[k] / out[k] * src[k] / tex[k] for k in (0, 1))   # the quad's coordinates
    pos = tuple(tex0[k] * tex[k] / src[k] * out[k] for k in (0, 1))
    t = tuple((pos[k] - (out[k] - proj[k]) * 0.5) / proj[k] * src[k] for k in (0, 1))
    s = sample(t, src, proj)
    if s is None:
        return None
    uv = tuple(s[k] / tex[k] for k in (0, 1))     # what the shader samples
    return tuple(uv[k] * tex[k] for k in (0, 1))  # back in frame pixels


class GlslPortMatchesSlang(unittest.TestCase):
    def test_same_texels(self):
        cases = [((720, 720), (256, 224), (256, 256)), ((720, 720), (320, 240), (512, 256)),
                 ((1920, 1080), (256, 224), (512, 256)), ((640, 480), (160, 144), (256, 256))]
        for kind in ("4_3", "8_7"):
            for out, src, tex in cases:
                for px in ((0.5, 0.5), (out[0] / 2 + 0.5, out[1] / 2 + 0.5), (out[0] / 3 + 0.5, out[1] - 0.5),
                           (out[0] * 0.77 + 0.5, out[1] * 0.21 + 0.5)):
                    a = slang_texel(kind, out, src, px)
                    b = glsl_texel(kind, out, src, tex, px)
                    if a is None or b is None:
                        self.assertEqual(a, b, (kind, out, src, px))
                    else:
                        for k in (0, 1):
                            self.assertAlmostEqual(a[k], b[k], places=6, msg=(kind, out, src, px))

    def test_shader_text_matches_the_model(self):
        # The model above is only worth something while the files compute this way.
        for kind in ("4_3", "8_7"):
            glsl = read(PRESETS / ("thimsy_%s_cropped.glsl" % kind))
            self.assertIn("vec2 pos = TEX0.xy * TextureSize / InputSize * outSize;", glsl)
            self.assertIn("vec2 t = (pos - (outSize - proj) * 0.5) / proj * src;", glsl)
            self.assertIn("vec2 uv = clamp(i + f + 0.5, vec2(0.5), src - 0.5) / TextureSize;", glsl)
            slang = read(PRESETS / ("rg_cube_%s_cropped.slang" % kind))
            self.assertIn("vec2 t = (vTexCoord * outSize - (outSize - proj) * 0.5) * src / proj;", slang)
            for line in ("vec2 scale = max(proj / src, vec2(1.0));",
                         "vec2 f = clamp((c - i - 0.5) * scale + 0.5, 0.0, 1.0);"):
                self.assertIn(line, glsl)
                self.assertIn(line, slang)

    def test_both_files_crop_alike(self):
        # Android runs the .slang file and Linux the .glsl port: the shape and the size of the picture, and
        # where the black begins, are the same lines in both, so neither is changed without the other.
        def crop(path):
            text = read(PRESETS / path)
            size = re.search(r"vec2 outSize = (?:params\.OutputSize\.xy|OutputSize);\n", text)
            shape = text[size.end():text.index("\n\n", size.end())]
            return shape, re.search(r"if \(any\(lessThan\(t, .*\n   \{\n.*\n", text).group(0)

        for kind in ("4_3", "8_7"):
            slang = crop("rg_cube_%s_cropped.slang" % kind)
            self.assertIn("vec2 proj = ", slang[0])
            self.assertEqual(slang, crop("thimsy_%s_cropped.glsl" % kind), kind)


if __name__ == "__main__":
    unittest.main()
