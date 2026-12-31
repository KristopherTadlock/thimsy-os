# SPDX-License-Identifier: MIT
"""The thimsy-cog patches: SPDX, the low-memory constant, and the host test
for the pure tab logic the patches add (CU-BROWSER, parity item 18), and how
an input device is opened (CU-BATCH-NEXT3-4)."""
import json
import os
import pathlib
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
PATCH_DIR = ROOT / "linux/gpl/patches/thimsy-cog/0.18.5"
PKG = ROOT / "linux/gpl/package/thimsy-cog"
TEST_C = ROOT / "linux/gpl/patches/thimsy-cog/tests/tabs_test.c"


SOURCES = ("cog-browser.h", "cog-browser.c", "cog-tabs.h", "cog-tabs.c")


# Runs patch 0005's function against a file system of two answers: for writing, and for reading only.
OPEN_PROGRAM = r"""
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
static int write_errno, read_errno, ready_at, calls, naps, last;
static int fake_open(const char *path, int flags)
{
    (void)path;
    calls++;
    last = flags;
    int e = (flags & O_ACCMODE) == O_RDONLY ? read_errno : write_errno;
    if (e && !(ready_at && naps >= ready_at && (flags & O_ACCMODE) == O_RDONLY)) {
        errno = e;
        return -1;
    }
    return 7;
}
static void g_usleep(unsigned long us) { (void)us; naps++; }
#define open fake_open
@OPEN@
#undef open
static int bad;
static void expect(const char *what, int we, int re, int ready, int fd, int want_calls, int want_naps, int mode)
{
    const int more = O_NONBLOCK | O_CLOEXEC;
    write_errno = we; read_errno = re; ready_at = ready; calls = naps = 0;
    int got = input_interface_open_restricted("/dev/input/event3", O_RDWR | more, NULL);
    if (got != fd || calls != want_calls || naps != want_naps || last != (mode | more)) {
        printf("%s: fd %d, %d calls, %d naps, flags %o\n", what, got, calls, naps, last);
        bad = 1;
    }
}
int main(void)
{
    expect("a node it may write", 0, 0, 0, 7, 1, 0, O_RDWR);
    expect("a node it may only read", EACCES, 0, 0, 7, 2, 0, O_RDONLY);
    expect("a node the session opens in a moment", EACCES, EACCES, 2, 7, 6, 2, O_RDONLY);
    expect("a node that is never its own", EACCES, EACCES, 0, -EACCES, 30, 14, O_RDONLY);
    expect("a node that has gone", ENOENT, ENOENT, 0, -ENOENT, 1, 0, O_RDWR);
    expect("one that goes in between", EACCES, ENODEV, 0, -ENODEV, 2, 0, O_RDONLY);
    return bad;
}
"""


# Runs patch 0008's own functions, taken from the patch, against a screen of 60 Hz. present() is a stand-in
# that starts a flip, which ends at the next refresh. A page draws its next frame a given time after it is
# told that the last one was shown; the pointer moves every 8 ms.
PACING_PROGRAM = r"""
#include "cog-browser.h"
#include <assert.h>
#include <stdio.h>
struct wpe_view_backend_exportable_fdo { int told; };
struct wpe_fdo_egl_exported_image { int id; };
struct gbm_device;
typedef struct {
    struct wpe_view_backend_exportable_fdo *exportable, *shown_exportable, *next_exportable;
    struct wpe_fdo_egl_exported_image *shown_image, *next_image;
    CogBrowserFlip flip;
    CogBrowserPace pace;
    gboolean repaint;
    guint pointer_source, late_source;
    struct gbm_device *gbm_device;
    int drm_context;
} CogDrmGlesRenderer;
typedef struct { CogDrmGlesRenderer *renderer; struct wpe_view_backend_exportable_fdo *exportable; } ExportableData;

static gint64 now;
static int held, presents, failures;       /* images not given back; flips */
static gint64 vblank;                       /* the end of the flip on its way */
static gboolean lost;                       /* it does not come */
static struct { GSourceFunc fn; void *data; gint64 at; } timers[8];
static guint fake_timeout_add(guint ms, GSourceFunc fn, void *data)
{
    for (guint i = 0; i < 8; i++)
        if (!timers[i].fn) {
            timers[i].fn = fn; timers[i].data = data; timers[i].at = now + ms * 1000;
            return i + 1;
        }
    assert(0);
    return 0;
}
static gboolean fake_source_remove(guint id) { timers[id - 1].fn = NULL; return TRUE; }
#define g_timeout_add fake_timeout_add
#define g_source_remove fake_source_remove
#define g_get_monotonic_time() now
static CogDrmGlesRenderer *screen;          /* whose flip's end is here and not read */
static int gbm_device_get_fd(struct gbm_device *d) { (void) d; return 3; }
static int fake_poll(GPollFD *fds, guint n, int wait) { (void) fds; (void) n; assert(!wait); return screen != NULL; }
#define g_poll fake_poll
static void drmHandleEvent(int fd, int *context);
static void wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(
    struct wpe_view_backend_exportable_fdo *e, struct wpe_fdo_egl_exported_image *i) { assert(e && i); held--; }
static void wpe_view_backend_exportable_fdo_dispatch_frame_complete(struct wpe_view_backend_exportable_fdo *e) { e->told++; }
static void release_shown_image(CogDrmGlesRenderer *self)
{
    if (self->shown_image) held--;
    self->shown_image = NULL; self->shown_exportable = NULL;
}
@RELEASE_NEXT@
@SHOW@
static void present(CogDrmGlesRenderer *self, struct wpe_view_backend_exportable_fdo *frame_of)
{
@PRESENT@
    assert(!self->flip.pending);
    presents++;
    cog_browser_flip_start(&self->flip, frame_of);
    vblank = (now / 16667 + 1) * 16667;
}
@POINTER@
static void flip_end(CogDrmGlesRenderer *self)
{
@FLIP_END@
}
static void drmHandleEvent(int fd, int *context)
{
    CogDrmGlesRenderer *self = screen;
    (void) fd; (void) context;
    screen = NULL;
    flip_end(self);
}
static void image_comes(CogDrmGlesRenderer *self, struct wpe_view_backend_exportable_fdo *e,
                        struct wpe_fdo_egl_exported_image *image)
{
    ExportableData data = {self, e}, *exportable_data = &data;
    held++;
@IMAGE@
}
static void step(CogDrmGlesRenderer *self)
{
    now += 100;
    for (guint i = 0; i < 8; i++)
        if (timers[i].fn && timers[i].at <= now) {
            GSourceFunc fn = timers[i].fn;
            timers[i].fn = NULL;
            fn(timers[i].data);
        }
    if (self->flip.pending && !lost && now >= vblank)
        flip_end(self);
}
static void start(CogDrmGlesRenderer *self)
{
    *self = (CogDrmGlesRenderer){0};
    cog_browser_pace_init(&self->pace, 0, 0, 0);
    now = 16667 * 1000; held = presents = 0; lost = FALSE;
    for (guint i = 0; i < 8; i++) timers[i].fn = NULL;
}
static void expect(const char *what, int got, int least, int most)
{
    if (got < least || got > most) {
        printf("%s: %d, not %d to %d\n", what, got, least, most);
        failures++;
    }
}
/* One second of a page that needs draw_us for a frame (0: a still one). */
static void second(const char *what, int draw_us, gboolean pointer, int least, int most)
{
    CogDrmGlesRenderer self;
    struct wpe_view_backend_exportable_fdo page = {0};
    struct wpe_fdo_egl_exported_image image = {0};
    start(&self);
    image_comes(&self, &page, &image);
    int told = 0;
    gint64 due = 0;
    for (int i = 0; i < 10000; i++) {
        step(&self);
        if (page.told > told) { told = page.told; due = draw_us ? now + draw_us : 0; }
        if (due && now >= due) { due = 0; image_comes(&self, &page, &image); }
        if (pointer && i % 80 == 0) pointer_changed(&self);
        assert(held >= 1 && held <= 2);
    }
    expect(what, draw_us ? page.told : presents, least, most);
}
int main(void)
{
    /* The page's rate is what it is without a pointer, a fast page's and slow ones'. */
    second("a page of 60", 8000, FALSE, 59, 60);
    second("a page of 60 under the pointer", 8000, TRUE, 59, 60);
    second("a page of 30", 25000, FALSE, 29, 30);
    second("a page of 30 under the pointer", 25000, TRUE, 29, 30);
    second("a page of 20 under the pointer", 45000, TRUE, 19, 20);
    second("the pointer over a still page", 0, TRUE, 58, 61);
    second("a still page", 0, FALSE, 1, 1);

    /* Another tab's image while one waits: the one passed over is given back and its view told. */
    CogDrmGlesRenderer self;
    struct wpe_view_backend_exportable_fdo a = {0}, b = {0};
    struct wpe_fdo_egl_exported_image image = {0};
    start(&self);
    image_comes(&self, &a, &image);
    image_comes(&self, &a, &image);
    image_comes(&self, &b, &image);
    assert(a.told == 1 && b.told == 0 && held == 2 && self.next_exportable == &b);
    while (!b.told) step(&self);
    assert(a.told == 2 && self.shown_exportable == &b && !self.next_image && held == 1 && !self.late_source);

    /* A flip whose end never comes: the page's next image is shown all the same. */
    start(&self);
    image_comes(&self, &a, &image);
    lost = TRUE;
    image_comes(&self, &a, &image);
    int before = presents, told = a.told;
    for (int i = 0; i < 990; i++) step(&self);
    assert(presents == before);
    for (int i = 0; i < 20; i++) step(&self);
    assert(presents == before + 1 && held == 1 && a.told == told + 1);

    /* The same with no image after it: the view is told, so the page goes on, and it is drawn once more. */
    start(&self);
    a.told = 0;
    image_comes(&self, &a, &image);
    lost = TRUE;
    watch_flip(&self);
    for (int i = 0; i < 1010; i++) step(&self);
    assert(a.told == 1 && presents == 2 && held == 1);
    watch_flip(&self);
    for (int i = 0; i < 3000; i++) step(&self);
    assert(a.told == 1 && presents == 2);

    /* Cog stood still, not the screen: the end that is here counts, and nothing is shown twice. */
    start(&self);
    a.told = 0;
    image_comes(&self, &a, &image);
    pointer_changed(&self);
    image_comes(&self, &b, &image);
    lost = TRUE;
    now += 300 * 1000;
    screen = &self;
    step(&self);
    assert(!screen && a.told == 1 && presents == 2 && self.shown_exportable == &b && self.flip.pending && !self.late_source);
    return failures != 0;
}
"""


def after_patch(text):
    """What a patch's hunks leave: their lines but the removed ones."""
    body = text[text.index("\ndiff --git "):]
    return "\n".join(l[1:] for l in body.split("\n") if l[:1] in (" ", "+") and not l.startswith("+++"))


def between(text, start, end):
    at = text.index(start)
    return text[at:text.index(end, at)]


def patched_sources(patches, into):
    """Apply the patches in order, as Buildroot does, to the files they add under core/ (the
    browser and tab sources), in the directory into. None and git's message when one does not
    apply. Only those files: the rest of each patch changes Cog's own sources, not here."""
    git = shutil.which("git")
    if not git:
        return None, "no git"
    for patch in patches:
        run = subprocess.run(
            [git, "apply", "--include=core/cog-browser.*", "--include=core/cog-tabs.*", str(patch)],
            cwd=str(into), capture_output=True, text=True, timeout=60)
        if run.returncode:
            return None, "%s: %s" % (patch.name, run.stderr)
    return [into / "core" / name for name in SOURCES], ""


# Runs patch 0012's own functions, taken from the patch: the DRM platform's answer to a page that asks
# for the full screen, and the pad's B on a page that has it.
FULLSCREEN_PROGRAM = r"""
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#define G_GNUC_UNUSED __attribute__((unused))
#define FALSE 0
#define TRUE 1
#define GINT_TO_POINTER(i) ((void *) (long) (i))
#define G_OBJECT(o) (o)
typedef int gboolean;
typedef void *gpointer;
typedef void GAction, GVariant;
struct wpe_view_backend { int entered, left, asked_out; };
typedef struct wpe_view_backend WebKitWebViewBackend;
typedef struct { void *mark; int can_go_back, back; struct wpe_view_backend backend; } WebKitWebView;
typedef struct { WebKitWebView *shell; int closed; } CogLauncher;
#define g_object_set_data(o, key, value) ((o)->mark = (value))
static void *g_object_steal_data(WebKitWebView *o, const char *key)
{
    (void) key;
    void *mark = o->mark;
    o->mark = NULL;
    return mark;
}
static void wpe_view_backend_dispatch_did_enter_fullscreen(struct wpe_view_backend *b) { b->entered++; }
static void wpe_view_backend_dispatch_did_exit_fullscreen(struct wpe_view_backend *b) { b->left++; }
static void wpe_view_backend_dispatch_request_exit_fullscreen(struct wpe_view_backend *b) { b->asked_out++; }
static WebKitWebViewBackend *webkit_web_view_get_backend(WebKitWebView *v) { return &v->backend; }
static struct wpe_view_backend *webkit_web_view_backend_get_wpe_backend(WebKitWebViewBackend *b) { return b; }
static WebKitWebView *cog_shell_get_web_view(WebKitWebView *shell) { return shell; }
static gboolean webkit_web_view_can_go_back(WebKitWebView *v) { return v->can_go_back; }
static void webkit_web_view_go_back(WebKitWebView *v) { v->back++; }
static void tabs_close_current(CogLauncher *l) { l->closed++; }
@FUNCTIONS@
#define expect(what) do { if (!(what)) { printf("line %d: %s\\n", __LINE__, #what); return 1; } } while (0)
int main(void)
{
    WebKitWebView view = {0};
    CogLauncher launcher = {&view, 0};
    expect(on_dom_fullscreen(&view.backend, true) && view.backend.entered == 1);
    expect(on_dom_fullscreen(&view.backend, false) && view.backend.left == 1);
    view.can_go_back = 1;
    on_enter_fullscreen(&view, NULL);
    on_action_browser_back(NULL, NULL, &launcher);      /* B leaves full screen, and stays on the page */
    expect(view.backend.asked_out == 1 && !view.back && !launcher.closed);
    on_action_browser_back(NULL, NULL, &launcher);      /* never said it left (its process ended): B goes back */
    expect(view.backend.asked_out == 1 && view.back == 1);
    on_enter_fullscreen(&view, NULL);
    on_leave_fullscreen(&view, NULL);                   /* the page left by itself */
    on_action_browser_back(NULL, NULL, &launcher);
    expect(view.backend.asked_out == 1 && view.back == 2);
    view.can_go_back = 0;
    on_enter_fullscreen(&view, NULL);
    on_action_browser_back(NULL, NULL, &launcher);      /* a tab's only page is not closed by leaving */
    expect(!launcher.closed);
    on_action_browser_back(NULL, NULL, &launcher);
    expect(launcher.closed == 1);
    return 0;
}
"""


class CogPatches(unittest.TestCase):
    def patches(self):
        return sorted(PATCH_DIR.glob("*.patch"))

    def test_the_patches_with_spdx(self):
        patches = self.patches()
        self.assertEqual([p.name[:4] for p in patches], ["%04d" % n for n in range(1, 14)])
        for patch in patches:
            self.assertIn("SPDX-License-Identifier: MIT", patch.read_text())

    def test_webkits_folders_are_cogs_and_its_page_cache_is_small(self):
        """Patch 0011 (CU-DATA-ROOM-2, -3): the name WebKit's folders get is set before anything of WebKit's is
        made, and is the one LaunchViews hides from games; the cache model is the one of 20 MB."""
        text = (PATCH_DIR / "0011-folders.patch").read_text(encoding="utf-8")
        main = text[text.index("+++ b/launcher/cog.c"):]
        name = main.index('+    g_set_prgname("cog");')
        self.assertLess(main.index(" main(int argc, char *argv[])"), name)
        self.assertLess(name, main.index("     cog_modules_add_directory("))
        self.assertIn("+    } else {\n", text)
        self.assertIn("+        webkit_web_context_set_cache_model(web_context, WEBKIT_CACHE_MODEL_DOCUMENT_BROWSER);", text)

    def test_the_pointer_and_the_tab_bar_turn_with_the_page(self):
        """Patch 0006's cog_gl_rotate_ndc against the corners Cog's own page quad has at each
        rotation (cog-gl-utils.c's vertex table): the page's four corners land in the same place."""
        added = "\n".join(l[1:] for l in (PATCH_DIR / "0006-pointer.patch").read_text(encoding="utf-8").splitlines()
                          if l[:1] in "+ " and not l.startswith("+++"))
        cases = dict((int(n), (a, b)) for n, a, b in re.findall(
            r"case COG_GL_RENDERER_ROTATION_(\d+): out\[0\] = (-?[xy]); out\[1\] = (-?[xy]); break;", added))
        self.assertEqual(sorted(cases), [90, 180, 270])
        cases[0] = ("x", "y")
        # The quad's vertices, and the page's u, v (v down) at each: the table's four blocks.
        quad = [(-1, 1), (1, 1), (-1, -1), (1, -1)]
        uv = {0: [(0, 0), (1, 0), (0, 1), (1, 1)], 90: [(1, 0), (1, 1), (0, 0), (0, 1)],
              180: [(1, 1), (0, 1), (1, 0), (0, 0)], 270: [(0, 1), (0, 0), (1, 1), (1, 0)]}
        for rotation, corners in uv.items():
            for (px, py), (u, v) in zip(quad, corners):
                x, y = 2 * u - 1, 1 - 2 * v
                value = {"x": x, "-x": -x, "y": y, "-y": -y}
                self.assertEqual(tuple(value[c] for c in cases[rotation]), (px, py), (rotation, u, v))
        # The RG ARC-D (THIMSY_PANEL_ROTATION 270): the page's top left at the panel's top right.
        self.assertEqual(quad[uv[270].index((0, 0))], (1, 1))

    def test_a_still_page_keeps_its_image_for_the_pointer(self):
        text = (PATCH_DIR / "0006-pointer.patch").read_text(encoding="utf-8")
        added = "\n".join(l[1:] for l in text.splitlines() if l.startswith("+"))
        # Let go of at the next image (patch 0008 moves that call), when its view goes and at the end.
        self.assertEqual(added.count("release_shown_image(self);"), 3)
        self.assertIn("if (self->shown_exportable == gone->exportable)", added)
        self.assertIn("cursor.drawn ? 0 : platform->rotation * 90", added)

    def compiled(self, name, program, *more):
        """program built with glib and the patches' own core sources; its exit code and output."""
        def missing(why):
            if os.environ.get("CI"):
                self.fail(why)
            self.skipTest(why)
        cc = shutil.which("cc") or shutil.which("gcc")
        pkg = shutil.which("pkg-config")
        if not cc or not pkg:
            missing("no C compiler/pkg-config")
        flags = subprocess.run([pkg, "--cflags", "--libs", "glib-2.0"], capture_output=True, text=True)
        if flags.returncode:
            missing("no glib-2.0")
        with tempfile.TemporaryDirectory() as tmp:
            tmp = pathlib.Path(tmp)
            files, why = patched_sources(self.patches(), tmp)
            self.assertIsNotNone(files, why)
            src, exe = tmp / (name + ".c"), tmp / name
            src.write_text(program, encoding="utf-8")
            build = subprocess.run([cc, "-std=gnu11", "-Wall", "-Werror", "-I%s" % (tmp / "core"), str(src),
                                    str(tmp / "core/cog-browser.c"), *more, "-o", str(exe), *flags.stdout.split()],
                                   capture_output=True, text=True, timeout=120)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
            return run.returncode, run.stdout + run.stderr

    def test_the_pages_frames_come_before_the_pointers(self):
        """CU-BROWSER-SPEED-3: the renderer's own functions against a screen of 60 Hz."""
        after = after_patch((PATCH_DIR / "0008-pacing.patch").read_text(encoding="utf-8"))
        renderer = after[after.index("release_next_image(CogDrmGlesRenderer *self)") - 12:]
        program = PACING_PROGRAM
        for mark, code in {
                "@RELEASE_NEXT@": between(renderer, "static void\nrelease_next_image", "/* The view is closed"),
                "@SHOW@": between(renderer, "static void present(", "static void\ndrop_buffer("),
                "@IMAGE@": between(renderer, "    if (self->flip.pending)\n        keep_next_image", "}\n"),
                "@PRESENT@": between(renderer, "    self->repaint = FALSE; /* whatever is drawn", "\n\n"),
                "@FLIP_END@": between(renderer, "    g_clear_handle_id(&self->late_source", "}\n"),
                "@POINTER@": "static void pointer_changed(void *data);\n"
                             + between(renderer, "static gboolean\npointer_due", "    else\n        present(self, NULL);\n}")
                             + "    else\n        present(self, NULL);\n}",
        }.items():
            self.assertEqual(program.count(mark), 1)
            program = program.replace(mark, code)
        self.assertEqual(self.compiled("pacing_test", program), (0, ""))
        self.assertEqual(re.findall(r"g_poll\(.*?\)", after), ["g_poll(&events, 1, 0)"])   # nothing waits for the screen
        # A refused flip has no end either, and the screen's few buffers come back.
        refused = after[after.index("if (drmModePageFlip("):]
        self.assertIn("watch_flip(self);", refused[:refused.index("}\n")])
        self.assertIn("drop_buffer(self, unshown);", refused[:refused.index("\n}\n")])
        poll = after[after.index("\ntab_bar_repaint_poll("):]
        self.assertIn("watch_flip(self);", poll[:poll.index("return ")])

    def test_a_wheels_step_is_one_axis(self):
        """CU-BROWSER-SPEED-4: WebKit reads the sign of both axes of a 2D event, and none as a zero."""
        text = (PATCH_DIR / "0007-wheel.patch").read_text(encoding="utf-8")
        after = after_patch(text)
        wheel = after[after.index("input_dispatch_wheel_steps(struct"):]
        self.assertNotIn("mask_2d", wheel[:wheel.index("\n#")] if "\n#" in wheel else wheel)
        self.assertIn("-        .base.type = wpe_input_axis_event_type_mask_2d | wpe_input_axis_event_type_motion,", text)
        # Down and right (libinput's plus) are both WebKit's minus, as in its own WPEDRMSeat.cpp.
        self.assertIn(".value = steps > 0 ? -1 : 1,", wheel)

    def test_the_ad_list_blocks_ads_and_no_page(self):
        """CU-BROWSER-SPEED-2: block-ads.json in what WebKit's content filters take, a rule for each
        host, only for what another site's page loads, and nothing a page needs."""
        rules = json.loads((PKG / "block-ads.json").read_text(encoding="utf-8"))
        self.assertGreater(len(rules), 50)
        filters = []
        for rule in rules:
            self.assertEqual(rule, {"trigger": {"url-filter": rule["trigger"]["url-filter"], "load-type": ["third-party"]},
                                    "action": {"type": "block"}})
            pattern = rule["trigger"]["url-filter"]
            # WebKit's filters know no "|", no {n}, no \w and no look-ahead (URLFilterParser.cpp), and one
            # bad rule leaves the user without the whole list.
            self.assertRegex(pattern, r"^\^\[a-z\]\+://(\(\[\^/:@\]\+\\\.\)\?)?[a-z0-9-]+(\\\.[a-z0-9-]+)+(\[/:\]|/[a-z.*/\\]+(\[/\?\])?)$")
            filters.append(re.compile(pattern))
        self.assertEqual(len({f.pattern for f in filters}), len(filters))

        def blocked(url):
            return any(f.search(url) for f in filters)
        for url in ("https://doubleclick.net/x", "https://stats.g.doubleclick.net/dc.js", "https://www.googletagmanager.com/gtm.js?id=1",
                    "https://www.google-analytics.com:443/analytics.js", "wss://ws.hotjar.com/api",
                    "https://connect.facebook.net/en_US/fbevents.js", "https://www.facebook.com/tr?id=1",
                    "https://c.amazon-adsystem.com/aax2/apstag.js"):
            self.assertTrue(blocked(url), url)
        for url in ("https://notdoubleclick.net/x", "https://doubleclick.net.example.org/x", "https://example.org/?u=https://doubleclick.net/x",
                    "https://example.org/doubleclick.net/x", "https://user@example.org/", "https://www.google.com/recaptcha/api.js",
                    "https://accounts.google.com/gsi/client", "https://fonts.googleapis.com/css", "https://ajax.googleapis.com/x.js",
                    "https://connect.facebook.net/en_US/sdk.js", "https://www.facebook.com/plugins/video.php",
                    "https://cdnjs.cloudflare.com/x.js", "https://challenges.cloudflare.com/turnstile/v0/api.js",
                    "https://www.youtube.com/embed/x", "https://imasdk.googleapis.com/js/sdkloader/ima3.js", "https://duckduckgo.com/?q=x",
                    "https://js.stripe.com/v3/", "https://www.paypal.com/sdk/js", "https://yandex.ru/", "https://www.bing.com/"):
            self.assertFalse(blocked(url), url)

    def test_the_ad_list_is_installed_where_the_browser_reads_it(self):
        added = (PATCH_DIR / "0010-pages.patch").read_text(encoding="utf-8")
        path = re.search(r'#define AD_LIST "([^"]+)"', added)[1]
        mk = (PKG / "thimsy-cog.mk").read_text(encoding="utf-8")
        self.assertIn("$(THIMSY_COG_PKGDIR)/block-ads.json \\\n\t\t$(TARGET_DIR)%s\n" % path, mk)

    def test_the_pads_browser_keys_are_cogs(self):
        """CU-BROWSER-SPEED-1 and 2: what thimsy-padd's Y and Select+Y send is what patch 0010 takes, and
        the actions it asks for are the launcher's."""
        after = after_patch((PATCH_DIR / "0010-pages.patch").read_text(encoding="utf-8"))
        keys = dict(re.findall(r'else if \(ctrl && shift && evdev == (KEY_\w)\)\n\s+action = "([\w-]+)";', after))
        self.assertEqual(keys, {"KEY_B": "browser-block-ads", "KEY_M": "browser-pages"})
        for action in keys.values():
            self.assertIn('cog_launcher_add_action(launcher, "%s", ' % action, after)
        padd = (ROOT / "linux/src/thimsy-padd/src/core/BrowserMode.cpp").read_text(encoding="utf-8")
        self.assertIn("chord(select ? KEY_M : KEY_B, true, out);", padd)

    def test_a_start_with_no_page_stays_empty(self):
        text = (PATCH_DIR / "0006-pointer.patch").read_text(encoding="utf-8")
        self.assertIn('*uri ? cog_uri_guess_from_user_input(uri, TRUE, &error) : g_strdup("")', text)

    def test_lowmem_constant_agrees(self):
        header = (ROOT / "nano/NanoLowMem.h").read_text()
        script = (ROOT / "mods/15-update-apps.sh").read_text()
        patch = (PATCH_DIR / "0001-keys.patch").read_text()
        self.assertIn("kLowMemKb = 1300000", header)
        self.assertIn("LOW_MEM_KB=1300000", script)
        self.assertIn("COG_BROWSER_LOW_MEM_KB 1300000L", patch)

    def test_patches_build_the_tab_sources_in_order(self):
        # 0001 adds cog-browser.c/h, 0004 changes them and adds cog-tabs.c/h: applied in order.
        with tempfile.TemporaryDirectory() as tmp:
            files, why = patched_sources(self.patches(), pathlib.Path(tmp))
            if files is None and why == "no git":
                self.skipTest(why)
            self.assertIsNotNone(files, why)
            for f in files:
                self.assertTrue(f.is_file(), f.name)
            self.assertIn("cog_browser_tab_bar_visible", (pathlib.Path(tmp) / "core/cog-browser.h").read_text())

    def test_a_closed_tabs_frames_are_forgotten(self):
        """Cog's own sources are not here, so the calls around the tested helpers are read from the
        patch: every view's frames are registered with what forgets them, removed before they are
        destroyed, and a background tab's frame is completed as well as released."""
        text = (PATCH_DIR / "0004-tabs.patch").read_text(encoding="utf-8")
        added = "\n".join(l[1:] for l in text.splitlines() if l.startswith("+"))
        self.assertIn("(GDestroyNotify) view_frames_destroy, exportable)", added)
        destroy = added[added.index("view_frames_destroy(struct"):]
        self.assertLess(destroy.index("cog_browser_frames_remove(exportable);"),
                        destroy.index("wpe_view_backend_exportable_fdo_destroy(exportable);"))
        self.assertEqual(added.count("cog_browser_frames_add(data->exportable"), 2)
        self.assertNotIn("buffer->owner ?:", added)
        early = re.findall(r"if \(!self \|\| !(?:modeset_)?exportable_is_active\(exportable_data\)\) \{(.*?)return;", added, re.S)
        self.assertEqual(len(early), 4)
        for body in early:
            self.assertRegex(body, r"dispatch_release_\w+\(")
            self.assertIn("dispatch_frame_complete(exportable_data->exportable)", body)

    def test_the_scroll_position_is_asked_kept_and_restored(self):
        text = (PATCH_DIR / "0004-tabs.patch").read_text(encoding="utf-8")
        added = "\n".join(l[1:] for l in text.splitlines() if l.startswith("+"))
        self.assertIn('"window.scrollY"', added)
        self.assertIn("tabs_ask_scroll(self, left, FALSE);", added)
        self.assertEqual(added.count("tab_watch_view(self, "), 2)   # a tab's view and the first one
        self.assertNotIn("%.1f)", added)   # a number for the page is written the same in every language

    def test_the_launcher_sees_what_the_patches_add(self):
        """The first compile (CU-FIRST-IMAGE-9): the launcher includes Cog's headers through core/cog.h only,
        which did not name cog-tabs.h; and two names it used are not in WPE's WebKit 2.50 (GTK's
        allocated size, and an input purpose for a PIN)."""
        added = "\n".join(l[1:] for p in self.patches() for l in p.read_text(encoding="utf-8").splitlines()
                          if l.startswith("+"))
        for header in ("cog-browser.h", "cog-tabs.h"):
            self.assertTrue(any(re.search(r'(?ms)^diff --git a/core/cog\.h .*?^\+#include "%s"$' % re.escape(header),
                                          p.read_text(encoding="utf-8")) for p in self.patches()), header)
        self.assertNotRegex(added, r"webkit_web_view_get_allocated_")
        used = set(re.findall(r"\bWEBKIT_INPUT_PURPOSE_\w+", added))
        self.assertLessEqual(used, {"WEBKIT_INPUT_PURPOSE_" + n for n in (
            "FREE_FORM", "DIGITS", "NUMBER", "PHONE", "URL", "EMAIL", "PASSWORD")})

    def test_the_cookie_jar_names_its_format(self):
        start = (ROOT / "linux/gpl/package/thimsy-cog/cog-start").read_text(encoding="utf-8")
        self.assertIn('--cookie-jar="text:$XDG_DATA_HOME/cog/cookies.txt"', start)

    def test_hunks_count_their_lines(self):
        # Edited by hand where Cog's sources are the context: git and patch refuse a wrong count.
        for patch in self.patches():
            lines = patch.read_text(encoding="utf-8").split("\n")
            i = 0
            while i < len(lines):
                m = re.match(r"@@ -\d+(?:,(\d+))? \+\d+(?:,(\d+))? @@", lines[i])
                i += 1
                if not m:
                    continue
                old, new = int(m[1] or 1), int(m[2] or 1)
                while old > 0 or new > 0:
                    c = lines[i][:1]
                    self.assertIn(c, (" ", "+", "-"), "%s:%d" % (patch.name, i + 1))
                    old -= c in " -"
                    new -= c in " +"
                    i += 1
                self.assertEqual((old, new), (0, 0), "%s:%d" % (patch.name, i))
                self.assertFalse(lines[i][:1] in ("+", " ") or (lines[i][:1] == "-" and lines[i] != "-- "),
                                 "%s:%d" % (patch.name, i + 1))

    def test_a_device_that_may_only_be_read_is_opened(self):
        """The browser may read a keyboard, a mouse and a touchscreen and write none (ROOT-ORDERS-5);
        libinput asks for both and drops what it is refused (CU-BATCH-NEXT3-4)."""
        text = (PATCH_DIR / "0005-input-read-only.patch").read_text(encoding="utf-8")
        hunk = text[text.index("\n@@ ") + 1:].split("\n")[1:]
        after = "\n".join(l[1:] for l in hunk if l[:1] in (" ", "+"))
        function = after[:after.index("\n}\n") + 3]
        self.assertTrue(function.startswith("static int\ninput_interface_open_restricted (const char *path"), function)
        cc = shutil.which("cc") or shutil.which("gcc")
        if not cc:
            if os.environ.get("CI"):
                self.fail("no C compiler")
            self.skipTest("no C compiler")
        with tempfile.TemporaryDirectory() as tmp:
            src, exe = pathlib.Path(tmp) / "open_test.c", pathlib.Path(tmp) / "open_test"
            src.write_text(OPEN_PROGRAM.replace("@OPEN@", function), encoding="utf-8")
            build = subprocess.run([cc, "-std=gnu11", "-Wall", "-Werror", "-o", str(exe), str(src)],
                                   capture_output=True, text=True, timeout=120)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
            self.assertEqual((run.returncode, run.stdout), (0, ""))

    def test_a_page_may_have_the_full_screen(self):
        """Patch 0012 (CU-BROWSER-FULLSCREEN): every view gets a libwpe fullscreen handler, without which
        WebKit cancels the request, and the pad's B leaves full screen before it goes back."""
        text = (PATCH_DIR / "0012-fullscreen.patch").read_text(encoding="utf-8")
        after = after_patch(text)
        self.assertIn("wpe_view_backend_set_fullscreen_handler(backend, on_dom_fullscreen, backend);", after)
        for signal, handler in (("enter-fullscreen", "on_enter_fullscreen"), ("leave-fullscreen", "on_leave_fullscreen")):
            self.assertIn('g_signal_connect(web_view, "%s", G_CALLBACK(%s), NULL);' % (signal, handler), after)
        functions = []
        for name in ("on_dom_fullscreen", "on_enter_fullscreen", "on_leave_fullscreen", "on_action_browser_back"):
            found = re.search(r"(?ms)^static (?:bool|gboolean|void)\n%s\(.*?^\}\n" % name, after)
            self.assertIsNotNone(found, name)
            functions.append(found[0])
        cc = shutil.which("cc") or shutil.which("gcc")
        if not cc:
            if os.environ.get("CI"):
                self.fail("no C compiler")
            self.skipTest("no C compiler")
        with tempfile.TemporaryDirectory() as tmp:
            src, exe = pathlib.Path(tmp) / "fullscreen_test.c", pathlib.Path(tmp) / "fullscreen_test"
            define = re.search(r"(?m)^#define THIMSY_FULLSCREEN .*\n", after)[0]
            src.write_text(FULLSCREEN_PROGRAM.replace("@FUNCTIONS@", define + "".join(functions)), encoding="utf-8")
            build = subprocess.run([cc, "-std=gnu11", "-Wall", "-Werror", "-o", str(exe), str(src)],
                                   capture_output=True, text=True, timeout=120)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
            self.assertEqual((run.returncode, run.stdout), (0, ""))

    def test_tabs_host_test(self):
        # The only test of the tab logic: on CI (host-tests.yml installs libglib2.0-dev) a missing
        # compiler or glib fails rather than skips.
        def missing(why):
            if os.environ.get("CI"):
                self.fail(why)
            self.skipTest(why)
        cc = shutil.which("cc") or shutil.which("gcc")
        pkg = shutil.which("pkg-config")
        if not cc or not pkg:
            missing("no C compiler/pkg-config")
        cflags = subprocess.run([pkg, "--cflags", "glib-2.0"], capture_output=True, text=True)
        libs = subprocess.run([pkg, "--libs", "glib-2.0"], capture_output=True, text=True)
        if cflags.returncode or libs.returncode:
            missing("no glib-2.0")
        with tempfile.TemporaryDirectory() as tmp:
            tmp = pathlib.Path(tmp)
            files, why = patched_sources(self.patches(), tmp)
            self.assertIsNotNone(files, why)
            core = tmp / "core"
            exe = tmp / "tabs_test"
            build = subprocess.run(
                [cc, "-std=c11", "-Wall", "-Wextra", "-Werror", *cflags.stdout.split(),
                 f"-I{core}", str(TEST_C), str(core / "cog-browser.c"), str(core / "cog-tabs.c"),
                 "-o", str(exe), *libs.stdout.split()],
                capture_output=True, text=True, timeout=120)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
            self.assertEqual(run.returncode, 0, run.stderr)


if __name__ == "__main__":
    unittest.main()
