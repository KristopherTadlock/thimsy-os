# SPDX-License-Identifier: MIT
"""CU-BROWSER-H264, CU-VP9-9: the browser decodes H.264 and VP9 with the SoC's stateless
decoders. GStreamer's v4l2codecs without GUdev (patches), the decoders' nodes in /dev/v4l
(D25video), Cog's probe of them (patch 0013) and the script it then gives YouTube's pages."""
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
GST_LIMITS_PATCH = GST_PATCH.with_name("0002-v4l2codecs-h264-accept-only-what-the-decoder-takes.patch")
SCRIPT = LINUX / "gpl/package/thimsy-cog/h264-sites.js"
SANDBOX_PATCH = next((LINUX / "gpl/patches/gst1-plugins-bad/1.24.13").glob("0003-*.patch"))
NODES_SCRIPT = LINUX / "board/common/rootfs-overlay/etc/init.d/deferred/D25video"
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
/* What each of video0 to video3 takes in /dev/v4l; 0 ends a list, and a node with none there is not
 * there. media_of[n] is the number of node n's media device + 1; one is in /dev/v4l unless hidden. */
static unsigned takes[4][4];
static int media_of[4], hidden_media, plugin = 1;
static int fake_access(const char *path, int mode)
{
    (void) mode;
    int n, m;
    if (strstr(path, "libgstv4l2codecs.so"))
        return plugin ? 0 : -1;
    if (sscanf(path, "/sys/class/video4linux/video%d/device/media%d", &n, &m) == 2)
        return n < 4 && media_of[n] == m + 1 ? 0 : -1;
    if (sscanf(path, "/dev/v4l/media%d", &m) == 1)
        return hidden_media ? -1 : 0;
    return -1;
}
static int fake_open(const char *path, int flags)
{
    int n;
    (void) flags;
    return sscanf(path, "/dev/v4l/video%d", &n) == 1 && n < 4 && takes[n][0] ? 100 + n : -1;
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
static void expect(const char *what, int want_h264, int want_vp9)
{
    int h264, vp9;
    page_decoders(&h264, &vp9);
    if (h264 != want_h264 || vp9 != want_vp9) {
        printf("%s: %d %d\n", what, h264, vp9);
        bad = 1;
    }
    memset(takes, 0, sizeof(takes));
    memset(media_of, 0, sizeof(media_of));
    hidden_media = 0;
    plugin = 1;
}
int main(void)
{
    expect("no video node", 0, 0);
    takes[0][0] = VP8; takes[0][1] = H264; media_of[0] = 1;
    expect("an H.264 and VP8 decoder", 1, 0);
    takes[0][0] = H264; media_of[0] = 1; takes[2][0] = VP9; media_of[2] = 3;
    expect("Hantro and rkvdec", 1, 1);
    takes[3][0] = VP9; media_of[3] = 1;
    expect("any numbers", 0, 1);
    takes[0][0] = H264;
    expect("no media device", 0, 0);
    takes[0][0] = H264; media_of[0] = 1; hidden_media = 1;
    expect("its media device is not in /dev/v4l", 0, 0);
    takes[0][0] = H264; media_of[0] = 1; plugin = 0;
    expect("no plugin in the image", 0, 0);
    takes[0][0] = VP8; media_of[0] = 1;
    expect("neither codec", 0, 0);
    return bad;
}
"""

# Runs the frame size query, taken from the GStreamer patch, against made-up drivers.
SIZE_PROGRAM = r"""
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
typedef int gboolean, gint;
typedef unsigned guint, guint32;
#define TRUE 1
#define FALSE 0
#define G_MAXINT INT_MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define g_return_val_if_fail(c, v) do { if (!(c)) return (v); } while (0)
#define VIDIOC_ENUM_FRAMESIZES 1
#define V4L2_FRMSIZE_TYPE_DISCRETE 1
#define V4L2_FRMSIZE_TYPE_STEPWISE 3
struct v4l2_frmsizeenum {
    guint32 index, pixel_format, type;
    struct { guint32 width, height; } discrete;
    struct { guint32 max_width, max_height; } stepwise;
};
typedef struct { int opened, video_fd; } GstV4l2Decoder;
static struct v4l2_frmsizeenum sizes[2];
static unsigned count;
static int fake_ioctl(int fd, unsigned long request, ...)
{
    va_list args;
    va_start(args, request);
    struct v4l2_frmsizeenum *s = va_arg(args, struct v4l2_frmsizeenum *);
    va_end(args);
    if (s->index >= count)
        return -1;
    guint32 index = s->index;
    *s = sizes[index];
    return 0;
}
#define ioctl fake_ioctl
@QUERY@
static int bad;
static void expect(const char *what, int want, int w, int h)
{
    GstV4l2Decoder d = {1, 3};
    int width = 0, height = 0;
    if (gst_v4l2_decoder_get_max_size(&d, 0, &width, &height) != want || width != w || height != h) {
        printf("%s: %dx%d\n", what, width, height);
        bad = 1;
    }
    memset(sizes, 0, sizeof(sizes));
    count = 0;
}
int main(void)
{
    expect("no answer", 0, 0, 0);
    sizes[0].type = V4L2_FRMSIZE_TYPE_STEPWISE;
    sizes[0].stepwise.max_width = 1920; sizes[0].stepwise.max_height = 1088; count = 1;
    expect("a range", 1, 1920, 1088);
    sizes[0].type = sizes[1].type = V4L2_FRMSIZE_TYPE_DISCRETE; count = 2;
    sizes[0].discrete.width = 1920; sizes[0].discrete.height = 1080;
    sizes[1].discrete.width = 1280; sizes[1].discrete.height = 720;
    expect("a list", 1, 1920, 1080);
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
// Newer Node has a navigator of its own, which a var does not replace.
Object.defineProperty(globalThis, "navigator", {configurable: true, writable: true,
    value: {mediaCapabilities: {decodingInfo: function () { return Promise.resolve({supported: true}); }}}});
@SCRIPT@
var types = ['video/webm; codecs="vp9"', 'video/webm; codecs="vp9, opus"', 'video/mp4; codecs="vp09.00.40.08"',
    'video/webm; codecs="vp09.02.51.10"', 'video/webm; codecs="vp9.2"',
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
    def test_the_probe_finds_the_decoders_a_page_reaches(self):
        cc = shutil.which("cc") or shutil.which("gcc")
        if not cc:
            missing(self, "no C compiler")
        code = added(COG_PATCH)
        probe = code[code.index("#define HW_SCRIPT"):code.index("/* YouTube alone")]
        with tempfile.TemporaryDirectory() as tmp:
            tmp = pathlib.Path(tmp)
            (tmp / "videodev2.h").write_text(VIDEODEV, encoding="utf-8")
            (tmp / "probe.c").write_text(PROBE_PROGRAM.replace("@PROBE@", probe), encoding="utf-8")
            build = subprocess.run([cc, "-std=c11", "-Wall", "-Werror", "-Wno-unused-variable", "probe.c", "-o", "probe"],
                                   cwd=tmp, capture_output=True, text=True, timeout=120)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(tmp / "probe")], capture_output=True, text=True, timeout=30)
            self.assertEqual(run.returncode, 0, run.stdout)

    def test_the_decoder_offers_only_what_it_can_take(self):
        code = added(GST_LIMITS_PATCH)
        caps = code[code.index("#define SINK_CAPS"):code.index("#define SINK_CAPS_QUARK")]
        self.assertIn("constrained-baseline, baseline, main,", caps)
        self.assertIn("constrained-high, progressive-high, high }", caps)
        for profile in ("high-10", "4:2:2", "4:4:4"):
            self.assertNotIn(profile, caps)
        self.assertIn('"width", GST_TYPE_INT_RANGE, 1, max_width', code)
        self.assertIn('"height", GST_TYPE_INT_RANGE, 1, max_height', code)
        cc = shutil.which("cc") or shutil.which("gcc")
        if not cc:
            missing(self, "no C compiler")
        query = code[code.index("gboolean\ngst_v4l2_decoder_get_max_size"):]
        query = query[:query.index("\n}\n") + 3]
        with tempfile.TemporaryDirectory() as tmp:
            tmp = pathlib.Path(tmp)
            (tmp / "size.c").write_text(SIZE_PROGRAM.replace("@QUERY@", query), encoding="utf-8")
            build = subprocess.run([cc, "-std=c11", "-Wall", "-Werror", "size.c", "-o", "size"],
                                   cwd=tmp, capture_output=True, text=True, timeout=120)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(tmp / "size")], capture_output=True, text=True, timeout=30)
            self.assertEqual(run.returncode, 0, run.stdout)

    def test_the_script_is_for_youtube_alone_and_installed(self):
        code = added(COG_PATCH)
        self.assertIn('{"https://*.youtube.com/*", "https://*.youtube-nocookie.com/*", NULL}', code)
        self.assertIn('"/usr/share/thimsy/browser/h264-sites.js"', code)
        self.assertIn("$(TARGET_DIR)/usr/share/thimsy/browser/h264-sites.js", COG_MK.read_text(encoding="utf-8"))

    def test_the_script_refuses_what_the_hardware_does_not_take(self):
        node = shutil.which("node") or shutil.which("nodejs")
        if not node:
            self.skipTest("no node")
        no, yes = [False, "", False], [True, "probably", True]
        # Without VP9 hardware: no VP9, no AV1. With it: 8 bit VP9, not 10 bit, no AV1.
        for vp9, want in (("false", [no] * 6 + [yes] * 4), ("true", [yes] * 3 + [no] * 3 + [yes] * 4)):
            script = SCRIPT.read_text(encoding="utf-8") + "(%s);" % vp9
            run = subprocess.run([node, "-"], input=BROWSER.replace("@SCRIPT@", script),
                                 capture_output=True, text=True, timeout=30)
            self.assertEqual(run.returncode, 0, run.stderr)
            self.assertEqual(json.loads(run.stdout), want, vp9)

    def test_the_plugin_looks_in_the_sandboxs_folder_and_takes_8_bit_vp9(self):
        code = added(SANDBOX_PATCH)
        self.assertIn('"/dev/v4l/media%u"', code)
        self.assertIn('{ "/dev", "/dev/v4l", NULL }', code)
        self.assertIn('"profile=(string) 0"', code)
        self.assertIn("GST_RANK_NONE", code)

    def test_the_decoders_get_nodes_in_dev_v4l(self):
        sh = shutil.which("sh")
        if not sh:
            missing(self, "no POSIX shell")
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)

            def put(path, text):
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_bytes(text.encode())

            put("usr/share/thimsy/init/lib.sh",
                'R=$THIMSY_ROOT\nthimsy_persist() { PERSIST_OUT=${SWITCH:-$2}; }\n'
                'thimsy_log() { :; }\nthimsy_warn() { echo "$*"; }\n')
            for number, name in enumerate(("rockchip,rk3568-vpu-dec", "rockchip,rk3568-vepu-enc",
                                           "rkvdec", "rockchip-rga")):
                node = "sys/class/video4linux/video%d/" % number
                put(node + "name", name + "\n")
                put(node + "dev", "81:%d\n" % number)
                if name != "rockchip-rga":
                    put(node + "device/media%d/dev" % number, "250:%d\n" % number)
            put("sys/module/rockchip_vdec/parameters/vdpu346", "Y\n")
            put("sys/bus/platform/drivers/rkvdec/fdf80200.video-codec/dev", "")
            run_it = ('mknod() { echo "$*" >> "$THIMSY_ROOT/made"; }; chown() { :; }; '
                      'set -- start; . "$SCRIPT"')
            for switch in ("on", "off"):
                env = dict(os.environ, THIMSY_ROOT=root.as_posix(), SWITCH=switch,
                           SCRIPT=NODES_SCRIPT.as_posix())
                run = subprocess.run([sh, "-c", run_it], env=env, capture_output=True, text=True, timeout=60)
                self.assertEqual(run.returncode, 0, run.stderr)
                made = (root / "made").read_text()
                (root / "made").unlink()
                # The decoders' nodes alone: no encoder's, no blitter's.
                self.assertEqual(sorted(line.split("/dev/v4l/")[1] for line in made.splitlines()),
                                 ["media0 c 250 0", "media2 c 250 2", "video0 c 81 0", "video2 c 81 2"])
                param = (root / "sys/module/rockchip_vdec/parameters/vdpu346").read_text().strip()
                bound = (root / "sys/bus/platform/drivers/rkvdec/bind").exists()
                self.assertEqual((param, bound), ("Y", False) if switch == "on" else ("0", True))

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
