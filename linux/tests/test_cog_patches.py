# SPDX-License-Identifier: MIT
"""The thimsy-cog patches: SPDX, the low-memory constant, and the host test
for the pure tab logic the patches add (CU-BROWSER, parity item 18), and how
an input device is opened (CU-BATCH-NEXT3-4)."""
import os
import pathlib
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
PATCH_DIR = ROOT / "linux/gpl/patches/thimsy-cog/0.18.5"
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


class CogPatches(unittest.TestCase):
    def patches(self):
        return sorted(PATCH_DIR.glob("*.patch"))

    def test_the_patches_with_spdx(self):
        patches = self.patches()
        self.assertEqual([p.name[:4] for p in patches], ["0001", "0002", "0003", "0004", "0005", "0006"])
        for patch in patches:
            self.assertIn("SPDX-License-Identifier: MIT", patch.read_text())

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
        # Let go of at the next image, when its view goes and at the end: three calls and the function.
        self.assertEqual(added.count("release_shown_image(self);"), 3)
        self.assertIn("if (self->shown_exportable == gone->exportable)", added)
        self.assertIn("cursor.drawn ? 0 : platform->rotation * 90", added)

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
