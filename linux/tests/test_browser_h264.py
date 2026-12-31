# SPDX-License-Identifier: MIT
"""CU-BROWSER-H264: the browser decodes H.264 with the SoC's stateless decoder. GStreamer's
v4l2codecs without GUdev (a patch), Cog's probe for an H.264-only decoder (patch 0013) and the
script it then gives YouTube's pages."""
import json
import os
import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
LINUX = ROOT / "linux"
COG_PATCH = LINUX / "gpl/patches/thimsy-cog/0.18.5/0013-h264.patch"
GST_PATCH = next((LINUX / "gpl/patches/gst1-plugins-bad/1.24.13").glob("0001-v4l2codecs-*.patch"))
SCRIPT = LINUX / "gpl/package/thimsy-cog/h264-sites.js"
COG_MK = LINUX / "gpl/package/thimsy-cog/thimsy-cog.mk"
WEBKIT_MK = LINUX / "gpl/package/thimsy-wpewebkit/thimsy-wpewebkit.mk"


def missing(test, why):
    if os.environ.get("CI"):
        test.fail(why)
    test.skipTest(why)


def added(patch):
    text = patch.read_text(encoding="utf-8")
    body = text[text.index("\ndiff --git "):]
    return "\n".join(l[1:] for l in body.split("\n") if l[:1] == "+" and not l.startswith("+++"))


# The kernel's names the probe uses, so it compiles on any host.
VIDEODEV = r"""
#define V4L2_BUF_TYPE_VIDEO_OUTPUT 2
#define V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE 10
#define V4L2_PIX_FMT_H264_SLICE 0x34363253u
#define V4L2_PIX_FMT_VP9_FRAME 0x46395056u
#define VIDIOC_ENUM_FMT 2
struct v4l2_fmtdesc { unsigned index, type, pixelformat; };
"""

# Runs the probe, taken from the patch, against made-up video nodes.
PROBE_PROGRAM = r"""
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "videodev2.h"
typedef int gboolean;
typedef unsigned guint32;
#define TRUE 1
#define FALSE 0
#define g_snprintf snprintf
#define H264 V4L2_PIX_FMT_H264_SLICE
#define VP9 V4L2_PIX_FMT_VP9_FRAME
#define VP8 1u
/* What each of video0 to video3 takes; 0 ends a list, and a node with none there is not there. */
static unsigned takes[4][4];
static int media_of = -1, plugin = 1;
static int fake_access(const char *path, int mode)
{
    (void) mode;
    int n;
    if (strstr(path, "libgstv4l2codecs.so"))
        return plugin ? 0 : -1;
    if (sscanf(path, "/sys/class/video4linux/video%d/device/media0", &n) == 1)
        return n == media_of ? 0 : -1;
    return -1;
}
static int fake_open(const char *path, int flags)
{
    int n;
    (void) flags;
    return sscanf(path, "/dev/video%d", &n) == 1 && n < 4 && takes[n][0] ? 100 + n : -1;
}
static int fake_close(int fd) { (void) fd; return 0; }
static int fake_ioctl(int fd, unsigned long request, ...)
{
    va_list args;
    va_start(args, request);
    struct v4l2_fmtdesc *f = va_arg(args, struct v4l2_fmtdesc *);
    va_end(args);
    if (f->type != V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE || f->index >= 4 || !takes[fd - 100][f->index])
        return -1;
    f->pixelformat = takes[fd - 100][f->index];
    return 0;
}
#define access fake_access
#define open fake_open
#define close fake_close
#define ioctl fake_ioctl
#define F_OK 0
#define O_RDWR 2
#define O_NONBLOCK 4
@PROBE@
static int bad;
static void expect(const char *what, int want)
{
    if (h264_decoder_only() != want) {
        printf("%s: not %d\n", what, want);
        bad = 1;
    }
    memset(takes, 0, sizeof(takes));
    media_of = -1;
    plugin = 1;
}
int main(void)
{
    expect("no video node", 0);
    takes[0][0] = VP8; takes[0][1] = H264; media_of = 0;
    expect("an H.264 and VP8 decoder", 1);
    takes[1][0] = H264; media_of = 1; takes[0][0] = VP8;
    expect("the decoder is video1", 1);
    takes[0][0] = H264; takes[0][1] = VP9; media_of = 0;
    expect("it decodes VP9 too", 0);
    takes[0][0] = H264; media_of = 0; takes[2][0] = VP9;
    expect("another one decodes VP9", 0);
    takes[0][0] = H264;
    expect("its media device is not the sandbox's", 0);
    takes[3][0] = H264; media_of = 3;
    expect("a node the sandbox lacks", 0);
    takes[0][0] = H264; media_of = 0; plugin = 0;
    expect("no plugin in the image", 0);
    takes[0][0] = VP8; media_of = 0;
    expect("no H.264", 0);
    return bad;
}
"""

# A browser that supports everything, then the script.
BROWSER = r"""
var window = globalThis;
var asked = [];
window.MediaSource = {isTypeSupported: function (t) { asked.push(t); return true; }};
function HTMLMediaElement() {}
HTMLMediaElement.prototype.canPlayType = function () { return "probably"; };
var navigator = {mediaCapabilities: {decodingInfo: function () { return Promise.resolve({supported: true}); }}};
Object.defineProperty(globalThis, "navigator", {value: navigator, configurable: true});
@SCRIPT@
var types = ['video/webm; codecs="vp9"', 'video/webm; codecs="vp9, opus"', 'video/mp4; codecs="vp09.00.40.08"',
    'video/mp4; codecs=av01.0.05M.08', 'video/mp4; codecs="avc1.64001F"', 'audio/webm; codecs="opus"',
    'video/webm; codecs="vp8"', 'video/mp4'];
var video = new HTMLMediaElement();
Promise.all(types.map(function (t) {
    return navigator.mediaCapabilities.decodingInfo({video: {contentType: t}}).then(function (info) {
        return [window.MediaSource.isTypeSupported(t), video.canPlayType(t), info.supported];
    });
})).then(function (answers) { console.log(JSON.stringify(answers)); });
"""


class BrowserH264(unittest.TestCase):
    def test_the_probe_wants_a_bound_h264_decoder_and_no_vp9(self):
        cc = shutil.which("cc") or shutil.which("gcc")
        if not cc:
            missing(self, "no C compiler")
        code = added(COG_PATCH)
        probe = code[code.index("#define H264_SCRIPT"):code.index("/* YouTube alone")]
        with tempfile.TemporaryDirectory() as tmp:
            tmp = pathlib.Path(tmp)
            (tmp / "videodev2.h").write_text(VIDEODEV, encoding="utf-8")
            (tmp / "probe.c").write_text(PROBE_PROGRAM.replace("@PROBE@", probe), encoding="utf-8")
            build = subprocess.run([cc, "-std=c11", "-Wall", "-Werror", "-Wno-unused-variable", "probe.c", "-o", "probe"],
                                   cwd=tmp, capture_output=True, text=True, timeout=120)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(tmp / "probe")], capture_output=True, text=True, timeout=30)
            self.assertEqual(run.returncode, 0, run.stdout)

    def test_the_script_is_for_youtube_alone_and_installed(self):
        code = added(COG_PATCH)
        self.assertIn('{"https://*.youtube.com/*", "https://*.youtube-nocookie.com/*", NULL}', code)
        self.assertIn('"/usr/share/thimsy/browser/h264-sites.js"', code)
        self.assertIn("$(TARGET_DIR)/usr/share/thimsy/browser/h264-sites.js", COG_MK.read_text(encoding="utf-8"))

    def test_the_script_refuses_vp9_and_av1_and_nothing_else(self):
        node = shutil.which("node") or shutil.which("nodejs")
        if not node:
            self.skipTest("no node")
        program = BROWSER.replace("@SCRIPT@", SCRIPT.read_text(encoding="utf-8"))
        run = subprocess.run([node, "-"], input=program, capture_output=True, text=True, timeout=30)
        self.assertEqual(run.returncode, 0, run.stderr)
        no, yes = [False, "", False], [True, "probably", True]
        self.assertEqual(json.loads(run.stdout), [no, no, no, no, yes, yes, yes, yes])

    def test_v4l2codecs_is_built_without_gudev(self):
        code = added(GST_PATCH)
        self.assertNotIn("gudev", code.lower().replace("no udev library", ""))
        self.assertIn("/sys/dev/char/%u:%u/uevent", code)
        self.assertIn("if have_v4l2\n", code + "\n")
        self.assertIn("GST1_PLUGINS_BAD_CONF_OPTS += -Dv4l2codecs=enabled",
                      (LINUX / "external.mk").read_text(encoding="utf-8"))
        mk = WEBKIT_MK.read_text(encoding="utf-8")
        self.assertRegex(mk[mk.index("THIMSY_WPEWEBKIT_GST_PLUGINS ="):], r"\sv4l2codecs\s")


if __name__ == "__main__":
    unittest.main()
