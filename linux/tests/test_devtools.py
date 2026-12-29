# SPDX-License-Identifier: MIT
"""The dev-image test programs (TOOLS-OVZ, DECISIONS.md CU-TOOLS-OVZ-1 to CU-TOOLS-OVZ-7).

- package/thimsy-devtools is built into dev tiers only (features/devtools.fragment, "# tiers: dev");
- the overlay test programs' check table (tools/overlay-z/src/ovz_core.c) has one row per check of
  docs/linux/overlay.md section 12, and section 12 names each program's invocation;
- every program and every sampler mode prints its check id and pass rule;
- the GPU Lock Test's constants equal the Android tool's (tools/gpu-lock-test, nano-144 f50cadc9;
  OA-72: the same probe on both builds);
- the Makefiles build every source file;
- ovz-sample's modes against a fake /proc and /sys (when a POSIX sh is on PATH).

The C programs' own tests are `make check` in each tool (core_test.c); nothing here compiles C.
"""
from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
REPO = LINUX.parent
OVZ = LINUX / "tools" / "overlay-z"
GLT = LINUX / "tools" / "gpu-lock-test"
ANDROID_GLT = REPO / "tools" / "gpu-lock-test" / "src" / "org" / "thimsy" / "gpulocktest" / "GpuRenderer.java"
OVERLAY_MD = REPO / "docs" / "linux" / "overlay.md"
sys.path.insert(0, str(LINUX / "tools"))

import defconfig  # noqa: E402

PROGRAMS = ("ovz-game", "ovz-plane", "ovz-sdl", "ovz-sample", "ovz-run", "gpu-lock-test")


def section12() -> str:
    text = OVERLAY_MD.read_text(encoding="utf-8")
    start = text.index("## 12. Phase 0 device checks")
    end = text.index("## 13.", start)
    return text[start:end]


def section12_ids() -> list:
    return re.findall(r"^\| \*\*([ZS]\d+)\*\*", section12(), re.M)


def core_checks() -> list:
    src = (OVZ / "src" / "ovz_core.c").read_text(encoding="utf-8")
    table = src[src.index("kChecks[] = {"):src.index("};", src.index("kChecks[] = {"))]
    return re.findall(r'\{"([ZS]\d+)",', table)


class PackageTest(unittest.TestCase):
    def test_config_in_and_recipe(self):
        cfg = (LINUX / "package" / "thimsy-devtools" / "Config.in").read_text(encoding="utf-8")
        self.assertIn("config BR2_PACKAGE_THIMSY_DEVTOOLS", cfg)
        mk = (LINUX / "package" / "thimsy-devtools" / "thimsy-devtools.mk").read_text(encoding="utf-8")
        self.assertIn("THIMSY_DEVTOOLS_DIRS = overlay-z gpu-lock-test boot-clock\n", mk)
        for d in ("overlay-z", "gpu-lock-test", "boot-clock"):
            self.assertTrue((LINUX / "tools" / d / "LICENSE").is_file(), d)
            self.assertIn(d + "/LICENSE", mk)
        top = (LINUX / "package" / "Config.in").read_text(encoding="utf-8")
        self.assertIn('package/thimsy-devtools/Config.in"', top)

    def test_dev_tiers_only(self):
        frag = LINUX / "configs" / "fragments" / "features" / "devtools.fragment"
        lines = frag.read_text(encoding="utf-8").splitlines()
        self.assertEqual(lines[0], "# tiers: dev")
        self.assertIn("BR2_PACKAGE_THIMSY_DEVTOOLS=y", lines)
        tree = defconfig.Tree(LINUX)
        ref = "configs/fragments/features/devtools.fragment"
        seen_dev = seen_release = 0
        for name, t in tree.targets.items():
            if t.kind != "tier":
                self.assertNotIn(ref, tree.features_for(name))
                continue
            if "dev" in t.fragments:
                seen_dev += 1
                self.assertIn(ref, tree.features_for(name), name)
                merged = tree.build_merge(name)
                self.assertEqual(merged.errors, [], name)
                self.assertTrue(merged.is_y("BR2_PACKAGE_THIMSY_DEVTOOLS"), name)
            else:
                seen_release += 1
                self.assertNotIn(ref, tree.features_for(name), name)
                self.assertFalse(tree.build_merge(name).is_y("BR2_PACKAGE_THIMSY_DEVTOOLS"), name)
        self.assertGreater(seen_dev, 0)
        self.assertGreater(seen_release, 0)


class ChecksTest(unittest.TestCase):
    def test_table_matches_section12(self):
        ids = section12_ids()
        self.assertIn("Z0", ids)
        self.assertIn("Z12", ids)
        self.assertEqual(sorted(core_checks()), sorted(ids),
                         "ovz_core.c's kChecks and overlay.md section 12 list the same checks")

    def test_section12_names_each_invocation(self):
        text = section12()
        self.assertIn("### 12.1 The test programs", text)
        sub = text[text.index("### 12.1 The test programs"):]
        rows = {m.group(1): m.group(2) for m in re.finditer(r"^\| (?:\*\*)?([ZS]\d+)(?:\*\*)? \| (.*)$", sub, re.M)}
        for cid in section12_ids():
            self.assertIn(cid, rows, "12.1 has a row for %s" % cid)
            calls = re.findall(r"`([^`]+)`", rows[cid])
            self.assertTrue(any(c.split()[0] in PROGRAMS or (c.startswith("ovz-run ") and c.split()[1] in PROGRAMS)
                                for c in calls if c.split()),
                            "the row for %s names a program's invocation: %s" % (cid, rows[cid]))
        for p in PROGRAMS:
            self.assertIn("`%s" % p, sub, "12.1 names %s" % p)

    def test_core_rows_name_programs(self):
        src = (OVZ / "src" / "ovz_core.c").read_text(encoding="utf-8")
        table = src[src.index("kChecks[] = {"):src.index("};", src.index("kChecks[] = {"))]
        programs = re.findall(r'"([^"]*)"\},', table)
        self.assertEqual(len(programs), len(core_checks()))
        for p in programs:
            self.assertTrue(any(name in p for name in PROGRAMS), p)

    def test_every_program_prints_its_check(self):
        for f in ("ovz_game.c", "ovz_plane.c", "ovz_sdl.c"):
            self.assertIn("ovz_check_banner(stdout", (OVZ / "src" / f).read_text(encoding="utf-8"), f)
        glt = (GLT / "src" / "gpu_lock_test.c").read_text(encoding="utf-8")
        self.assertIn("check Z12:", glt)
        self.assertIn("pass:", glt)
        sample = (OVZ / "scripts" / "ovz-sample").read_text(encoding="utf-8")
        for mode in ("engine", "mem", "maps", "launch", "kmsg", "audio"):
            body = sample[sample.index("mode_%s() {" % mode):]
            body = body[:body.index("\n}\n")]
            self.assertRegex(body, r"banner [ZS]\d+ ", mode)


class AndroidParityTest(unittest.TestCase):
    """The probe and the hang watch use the Android tool's numbers (OA-72)."""

    def test_constants(self):
        if not ANDROID_GLT.is_file():
            self.skipTest("the Android GPU Lock Test is not in this tree")
        java = ANDROID_GLT.read_text(encoding="utf-8")
        header = (GLT / "src" / "glt_core.h").read_text(encoding="utf-8")

        def java_value(name):
            m = re.search(r"static final \w+ %s = ([^;]+);" % name, java)
            self.assertIsNotNone(m, name)
            return eval(m.group(1).replace("_", ""))  # noqa: S307 (numbers and shifts only)

        def c_value(name):
            m = re.search(r"#define %s (.+)$" % name, header, re.M)
            self.assertIsNotNone(m, name)
            return eval(m.group(1).strip().strip("()"))  # noqa: S307 (numbers and shifts only)

        pairs = {
            "HANG_ITERATIONS": "GLT_HANG_ITERATIONS",
            "TARGET_MS": "GLT_TARGET_MS",
            "FIRST_ITERATIONS": "GLT_FIRST_ITERATIONS",
            "MAX_ITERATIONS": "GLT_MAX_ITERATIONS",
            "PROBE_SIZE": "GLT_PROBE_SIZE",
            "PROBE_FIRST": "GLT_PROBE_FIRST",
            "PROBE_CUT_RATIO": "GLT_PROBE_CUT_RATIO",
            "PROBE_LOCK_MS": "GLT_PROBE_LOCK_MS",
            "HANG_MAX_PENDING": "GLT_HANG_MAX_PENDING",
        }
        for j, c in pairs.items():
            self.assertEqual(java_value(j), c_value(c), "%s and %s" % (j, c))
        self.assertIn("tag % 250 + 1", java, "the Android tag cycle the Linux tool repeats")
        main = (ANDROID_GLT.parent / "Main.java").read_text(encoding="utf-8")
        m = re.search(r"MODES = \{([^}]*)\}", main)
        self.assertIsNotNone(m)
        android_modes = re.findall(r'"([a-z-]+)"', m.group(1))
        core = (GLT / "src" / "glt_core.c").read_text(encoding="utf-8")
        linux_modes = re.findall(r'"([a-z-]+)"', core[core.index("kNames"):core.index("};", core.index("kNames"))])
        self.assertEqual(android_modes, linux_modes[1:], "the same modes, keys 1 to 5 in the same order")

    def test_the_loop_counter_is_highp(self):
        """ES 3's fragment integers are mediump unless told otherwise, and may then be 16 bits: a bound of
        2^31 - 1 would end after 32767 steps, or none, and hang and probe would measure nothing."""
        for path, bound in ((GLT / "src" / "gpu_lock_test.c", "uniform int uSteps;"),
                            (ANDROID_GLT, "uniform int uIters;")):
            if path == ANDROID_GLT and not path.is_file():
                continue
            src = path.read_text(encoding="utf-8")
            self.assertIn('"precision highp int;\\n"', src[:src.index(bound)], path.name)

    def test_lose_context_on_reset(self):
        """CU-TOOLS-OVZ-7: SDL2's EGL code never passes a reset strategy, so the tool asks EGL itself,
        with the Android tool's attributes (the strategy only, no robust access)."""
        src = (GLT / "src" / "gpu_lock_test.c").read_text(encoding="utf-8")
        code = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
        self.assertNotIn("SDL_GL_CONTEXT_RESET_NOTIFICATION", code, "SDL2 on EGL ignores it")
        self.assertNotIn("SDL_GL_CONTEXT_ROBUST_ACCESS_FLAG", code)
        self.assertIn('"EGL_EXT_create_context_robustness"', code)
        attrs = code[code.index("static const EGLint attrs[]"):]
        attrs = attrs[:attrs.index("};")]
        self.assertIn("EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_EXT", attrs)
        self.assertIn("EGL_LOSE_CONTEXT_ON_RESET_EXT", attrs)
        self.assertNotIn("ROBUST_ACCESS", attrs, "Android asks for the strategy only")
        self.assertIn("eglCreateContext(egl_dpy, egl_cfg, EGL_NO_CONTEXT, attrs)", code)
        self.assertIn("eglDestroyContext(egl_dpy, robust_ctx)", code, "a lost context is made again")
        mk = (GLT / "Makefile").read_text(encoding="utf-8")
        self.assertRegex(mk, r"--cflags sdl2 egl glesv2")
        self.assertRegex(mk, r"--libs sdl2 egl glesv2")
        if ANDROID_GLT.is_file():
            java = ANDROID_GLT.read_text(encoding="utf-8")
            self.assertIn("EGL_LOSE_CONTEXT_ON_RESET_EXT = 0x31BF", java)
            self.assertIn("EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_EXT = 0x3138", java)

    def test_hang_trims_after_the_poll(self):
        """Android adds the fence, polls, then trims to HANG_MAX_PENDING (GpuRenderer.watchHangDraw)."""
        src = (GLT / "src" / "gpu_lock_test.c").read_text(encoding="utf-8")
        body = src[src.index("static void watch_hang_draw("):]
        body = body[:body.index("\n}\n")]
        push, poll, trim = body.index("glt_hang_push("), body.index("glt_hang_finished("), body.index("glt_hang_trim(")
        self.assertLess(push, poll)
        self.assertLess(poll, trim)

    def test_a_verdict_is_about_its_own_draw(self):
        """The probe's clock starts after the earlier draws have ended and a context they lost is made
        again; stall makes a lost context again before it submits the next draw."""
        src = (GLT / "src" / "gpu_lock_test.c").read_text(encoding="utf-8")

        def body(signature):
            b = src[src.index(signature):]
            return b[:b.index("\n}\n")]

        probe = body("static void do_probe(void) {")
        order = [probe.index(s) for s in ("glFinish();", "check_errors();", "t0 = now_ms();", "draw(probe.n);")]
        self.assertEqual(order, sorted(order))
        stall = body("static void do_stall(void) {")
        loop = stall[stall.index("for (;;)"):]
        order = [loop.index(s) for s in ("draw(GLT_HANG_ITERATIONS);", "reset = reset_status();", "context_lost(",
                                         "check_errors();")]
        self.assertEqual(order, sorted(order))


class OvzGameTest(unittest.TestCase):
    """ovz-game's KMS paths that only a device would show wrong."""

    def setUp(self):
        self.src = (OVZ / "src" / "ovz_game.c").read_text(encoding="utf-8")

    def body(self, signature: str) -> str:
        b = self.src[self.src.index(signature):]
        return b[:b.index("\n}\n")]

    def test_atomic_modeset_sets_the_whole_primary(self):
        b = self.body("static void modeset(game_buf* b)")
        atomic = b[b.index("if (opt.atomic) {"):b.index("} else {", b.index("if (opt.atomic) {"))]
        self.assertIn("ovz_atomic_plane(req, K.fd, &primary_props, &ps, K.crtc_id)", atomic,
                      "CRTC_ID and the rectangles with FB_ID: the home's planes were disabled")
        self.assertNotIn("primary_props.fb_id", atomic)

    def test_freeze_commits_the_menu_alone(self):
        main = self.body("int main(int argc, char** argv)")
        freeze = main[main.index("if (freeze_at >= 0"):main.index("continue;", main.index("if (freeze_at >= 0"))]
        self.assertIn("menu_solo(", freeze, "Z8: the menu animates while the game is silent")
        self.assertIn("2.0 * period_ms", freeze, "after 2 silent frame periods, as the hook")
        solo = self.body("static void menu_solo(double now)")
        self.assertIn("drmModeAtomicCommit(K.fd, req, 0, NULL)", solo, "blocking, no event")
        self.assertIn("menu_ebusy++", solo)

    def test_a_legacy_game_finds_the_planes_atomic_properties(self):
        # The kernel lists FB_ID, CRTC_ID and the rectangles only to a descriptor with the atomic cap,
        # which --legacy sets at the first show: Z2's and Z8's own commands ended at the start.
        self.assertNotIn("ovz_plane_props_load(", self.src)
        self.assertIn("ovz_kms_plane_props(&K, opt.menu_plane, &menu_props)", self.body("static int setup_menu(void)"))
        self.assertIn("ovz_kms_plane_props(&K, primary_id, &primary_props)", self.body("int main(int argc, char** argv)"))
        kms = (OVZ / "src" / "kms.c").read_text(encoding="utf-8")
        b = kms[kms.index("int ovz_kms_plane_props("):]
        b = b[:b.index("\n}\n")]
        order = [b.index(s) for s in ("fd = open(k->path", "drmSetClientCap(fd, DRM_CLIENT_CAP_ATOMIC, 1)",
                                      "ovz_plane_props_load(fd, plane_id, p)", "close(fd);")]
        self.assertEqual(order, sorted(order))
        self.assertNotIn("drmSetClientCap(k->fd", b, "the game's own descriptor stays legacy until the first show")

    def test_a_run_stopped_by_a_signal_is_not_finished(self):
        # Ctrl-C after 3 of Z2's 30 seconds printed PASS, and a bare run's 3 seconds became the baseline.
        main = self.body("int main(int argc, char** argv)")
        order = [main.index(s) for s in ("while (!g_stop) {", "stopped = g_stop;", "    g_stop = 1;\n",
                                         "rc = summarise(stopped);")]
        self.assertEqual(order, sorted(order), "asked before the end of every run sets g_stop")
        b = self.body("static int summarise(int stopped)")
        early = b[b.index("if (stopped) {"):]
        early = early[:early.index("\n    }\n")]
        self.assertIn("result: NOT FINISHED", early)
        self.assertIn("return 1;", early)
        self.assertLess(b.index("printf(\"flip interval:"), b.index("if (stopped) {"), "the numbers are still shown")
        for later in ("fopen(opt.baseline", "fopen(opt.save", '"PASS"'):
            self.assertLess(b.index("if (stopped) {"), b.index(later), later)


class OvzKmsTest(unittest.TestCase):
    """What a commit must say itself, as a plane keeps its properties when a program ends."""

    def test_every_shown_plane_gets_a_rotation(self):
        src = (OVZ / "src" / "kms.c").read_text(encoding="utf-8")
        b = src[src.index("int ovz_atomic_plane("):]
        b = b[:b.index("\n}\n")]
        self.assertIn("ADD(p->rotation, s->rotation);", b)
        self.assertIn("ADD(p->rotation, DRM_MODE_ROTATE_0);", b,
                      "else a menu after `--rotate 90`, or after a turned game, is shown turned")


class BuildFilesTest(unittest.TestCase):
    def test_makefiles_build_every_source(self):
        for tool in (OVZ, GLT):
            mk = (tool / "Makefile").read_text(encoding="utf-8")
            for src in (tool / "src").glob("*.c"):
                self.assertIn(src.stem + ".o", mk, "%s builds %s" % (tool.name, src.name))
            self.assertIn("tests/core_test.c", mk)
            self.assertIn("check:", mk)

    def test_boot_clock_is_what_s00devlog_runs(self):
        tool = LINUX / "tools" / "boot-clock"
        mk = (tool / "Makefile").read_text(encoding="utf-8")
        for src in (tool / "src").glob("*.c"):
            self.assertIn("$(SRC)/src/" + src.name, mk)
        self.assertIn("$(SRC)/tests/core_test.c", mk)
        self.assertIn("$(DESTDIR)$(PREFIX)/bin/boot-clock", mk)
        devlog = (LINUX / "board/common/rootfs-overlay-dev/etc/init.d/S00devlog").read_text(encoding="utf-8")
        self.assertIn("thimsy_tool BOOT_CLOCK boot-clock\n", devlog)

    def test_scripts_installed(self):
        mk = (OVZ / "Makefile").read_text(encoding="utf-8")
        for s in (OVZ / "scripts").iterdir():
            self.assertIn(s.name, mk)
            self.assertTrue(s.read_text(encoding="utf-8").startswith("#!/bin/sh\n"), s.name)
            self.assertNotIn("\r", s.read_text(encoding="utf-8"), s.name)


def sh() -> str:
    return shutil.which("sh") or ""


@unittest.skipUnless(sh(), "needs a POSIX sh")
class SampleTest(unittest.TestCase):
    def setUp(self):
        self.bin = tempfile.TemporaryDirectory()
        self.addCleanup(self.bin.cleanup)
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)  # last: the runs a test started are killed before
        self.root = Path(self.tmp.name)

    def put(self, rel, text):
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding="utf-8", newline="\n")

    def env(self):
        """With the devices' awk, BusyBox's, where it is installed. Ubuntu's own, mawk, holds back what it read of a log
        that stays open until its buffer is full."""
        env = dict(os.environ, OVZ_ROOT=self.root.as_posix(), TMPDIR=self.root.as_posix())
        awk = "busybox awk" if shutil.which("busybox") else "mawk -W interactive" if shutil.which("mawk") else ""
        if awk:
            exe = Path(self.bin.name) / "awk"
            exe.write_text('#!/bin/sh\nexec %s "$@"\n' % awk, encoding="utf-8", newline="\n")
            exe.chmod(0o755)
            env["PATH"] = self.bin.name + os.pathsep + env.get("PATH", "")
        return env

    def run_sample(self, *args, rc=0):
        env = self.env()
        r = subprocess.run([sh(), (OVZ / "scripts" / "ovz-sample").as_posix(), *args], env=env,
                           capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, rc, r.stdout + r.stderr)
        return r.stdout

    def test_engine_counts_each_client_once(self):
        self.put("proc/uptime", "100.00 50.00\n")
        self.put("proc/100/comm", "ovz-game\n")
        client7 = "pos:\t0\nflags:\t02\ndrm-driver:\tpanfrost\ndrm-client-id:\t7\n" \
                  "drm-engine-fragment:\t1000 ns\ndrm-engine-vertex-tiler:\t500 ns\n"
        self.put("proc/100/fdinfo/3", client7)
        self.put("proc/100/fdinfo/4", client7)  # a second fd of the same client
        self.put("proc/100/fdinfo/5", "drm-client-id:\t8\ndrm-engine-fragment:\t250 ns\n")
        self.put("proc/100/fdinfo/6", "pos:\t0\nflags:\t0100002\n")
        self.put("proc/101/comm", "nano\n")
        self.put("sys/class/devfreq/fde60000.gpu/cur_freq", "400000000\n")
        self.put("sys/class/power_supply/battery/type", "Battery\n")
        self.put("sys/class/power_supply/battery/current_now", "-512000\n")
        self.put("sys/class/power_supply/battery/voltage_now", "3800000\n")
        out = self.run_sample("engine", "--comm", "ovz-game", "--once")
        self.assertIn("check Z6:", out)
        self.assertIn("pass:", out)
        self.assertIn("pid 100 comm ovz-game engine fragment ns 1250", out)
        self.assertIn("pid 100 comm ovz-game engine vertex-tiler ns 500", out)
        self.assertNotIn("pid 101", out)
        self.assertIn("devfreq cur_freq 400000000", out)
        self.assertIn("battery current_ua -512000 voltage_uv 3800000", out)

    def test_engine_needs_a_process(self):
        self.put("proc/uptime", "1.00 1.00\n")
        self.run_sample("engine", "--comm", "nothing", "--once", rc=2)

    def test_maps_two_sdls_fail(self):
        self.put("proc/200/comm", "port\n")
        self.put("proc/200/maps",
                 "7f00 r-xp 0 b3:02 1 /usr/lib/libSDL2-2.0.so.0.2800.5\n"
                 "7f10 r-xp 0 b3:02 2 /storage/roms/ports/x/libs/libSDL2-2.0.so.0\n"
                 "7f20 r-xp 0 b3:02 3 /usr/lib/thimsy/libthimsy-plane.so\n"
                 "7f30 r-xp 0 b3:02 4 /usr/lib/libEGL.so.1\n")
        out = self.run_sample("maps", "--pid", "200", rc=1)
        self.assertIn("check Z7:", out)
        self.assertIn("FAIL: more than one SDL", out)
        self.assertIn("the hook is attached", out)

    def test_maps_one_sdl(self):
        self.put("proc/201/comm", "seedlessds\n")
        self.put("proc/201/maps", "7f00 r-xp 0 b3:02 1 /usr/lib/libSDL2-2.0.so.0\n")
        out = self.run_sample("maps", "--comm", "seedlessds")
        self.assertIn("one SDL: ok", out)
        self.assertIn("the hook is not attached", out)

    def test_maps_sdl2_beside_sdl3(self):
        sdl3 = "7f10 r-xp 0 b3:02 2 /usr/lib/libSDL3.so.0.4.22\n"
        self.put("proc/202/comm", "game\n")
        self.put("proc/202/maps", "7f00 r-xp 0 b3:02 1 /usr/lib/libSDL2-2.0.so.0.3200.10\n" + sdl3)
        self.assertIn("FAIL: more than one SDL", self.run_sample("maps", "--pid", "202", rc=1))
        # sdl2-compat is SDL3 answering SDL2's names.
        self.put("proc/202/maps", "7f00 r-xp 0 b3:02 1 /usr/lib/libSDL2-2.0.so.0.3200.74\n" + sdl3)
        self.assertIn("one SDL: ok", self.run_sample("maps", "--pid", "202"))
        # A new build of it was installed while the program runs.
        self.put("proc/202/maps", "7f00 r-xp 0 b3:02 1 /usr/lib/libSDL2-2.0.so.0.3200.74 (deleted)\n" + sdl3)
        self.assertIn("one SDL: ok", self.run_sample("maps", "--pid", "202"))

    def test_maps_satellites_are_not_sdl(self):
        self.put("proc/203/maps",
                 "7f00 r-xp 0 b3:02 1 /usr/lib/libSDL2-2.0.so.0.3200.74\n"
                 "7f10 r-xp 0 b3:02 2 /usr/lib/libSDL2_image-2.0.so.0.800.2\n"
                 "7f20 r-xp 0 b3:02 3 /usr/lib/libSDL2_mixer-2.0.so.0\n")
        self.assertIn("one SDL: ok", self.run_sample("maps", "--pid", "203"))

    def test_maps_a_path_with_spaces(self):
        self.put("proc/204/maps",
                 "7f00 r-xp 0 b3:02 1    /usr/lib/libSDL2-2.0.so.0.2800.5\n"
                 "7f10 r-xp 0 b3:02 2    /storage/games/My Port/libs/libSDL2-2.0.so.0\n")
        out = self.run_sample("maps", "--pid", "204", rc=1)
        self.assertIn("  /storage/games/My Port/libs/libSDL2-2.0.so.0\n", out)
        self.assertIn("FAIL: more than one SDL", out)

    def test_maps_nothing_to_count_is_no_ok(self):
        self.put("proc/205/maps", "7f00 r-xp 0 b3:02 1 /usr/lib/libc.so.6\n")
        out = self.run_sample("maps", "--pid", "205")
        self.assertIn("no SDL mapped", out)
        self.assertNotIn(": ok", out)
        self.put("proc/206/comm", "game\n")  # its maps cannot be read
        out = self.run_sample("maps", "--pid", "206", rc=1)
        self.assertIn("NOT MEASURED", out)
        self.assertNotIn(": ok", out)

    def test_a_pid_that_does_not_exist(self):
        self.put("proc/uptime", "1.00 1.00\n")
        self.kmsg()
        for mode in (["maps"], ["mem", "--once"], ["engine", "--once"], ["launch"]):
            self.assertNotIn(": ok", self.run_sample(*mode, "--pid", "999", rc=2))

    def kmsg(self):
        self.put("dev/kmsg",
                 "6,1,1000000,-;thimsy-session: nano exited\n"
                 "6,2,1150000,-;ovz-game: first frame\n"
                 "3,3,2000000,-;panfrost fde60000.gpu: gpu sched timeout, js=1, config=0x7300\n"
                 "3,4,2400000,-;rockchip-drm display-subsystem: [drm] *ERROR* POST_BUF_EMPTY irq err at vp1\n")

    def test_kmsg_gpu_and_display(self):
        self.kmsg()
        out = self.run_sample("kmsg", "gpu", "--once")
        self.assertIn("check Z12:", out)
        self.assertIn("gpu sched timeout", out)
        self.assertIn("matches: 1", out)
        out = self.run_sample("kmsg", "display", "--once")
        self.assertIn("check Z5:", out)
        self.assertIn("POST_BUF_EMPTY", out)
        self.assertIn("matches: 1", out)

    def test_launch_timing(self):
        self.kmsg()
        self.put("proc/400/limits", "Max realtime priority     2                    2\n")
        self.put("proc/400/stat", "400 (nano) S " + " ".join(str(n) for n in range(4, 53)) + "\n")
        out = self.run_sample("launch", "--pid", "400", rc=1)
        self.assertIn("cgroup.kill: NOT MEASURED, no launch", out)
        for f in ("thimsy/cgroup.kill", "thimsy/launch-3/game/cgroup.freeze", "thimsy/launch-3/game/cgroup.kill"):
            self.put("sys/fs/cgroup/" + f, "")
        out = self.run_sample("launch", "--pid", "400")
        self.assertIn("check S5:", out)
        self.assertIn("RLIMIT_RTPRIO soft 2 hard 2", out)
        self.assertIn("policy 41 rt_priority 40", out)
        self.assertRegex(out, r"cgroup\.kill: \S+/thimsy/launch-3/game/cgroup\.kill, owner \S+")
        self.assertIn("Nano exit to first frame: 150.0 ms (under 200 ms)", out)

    def test_launch_without_markers_or_pid(self):
        self.put("dev/kmsg", "6,1,1000000,-;thimsy-session: nano exited\n")
        self.put("sys/fs/cgroup/thimsy/launch-1/game/cgroup.freeze", "0\n")
        self.put("sys/fs/cgroup/thimsy/launch-1/game/cgroup.kill", "")
        out = self.run_sample("launch", rc=1)
        self.assertIn("realtime limit: NOT MEASURED", out)
        self.assertIn('no "first frame" marker', out)

    def test_kmsg_pattern_in_capitals(self):
        self.kmsg()
        self.assertIn("matches: 1", self.run_sample("kmsg", "POST_BUF_EMPTY", "--once"))

    def test_kmsg_unreadable_is_not_zero_matches(self):
        self.assertNotIn("matches", self.run_sample("kmsg", "display", "--once", rc=2))

    def test_engine_without_engine_time(self):
        self.put("proc/uptime", "1.00 1.00\n")
        self.put("proc/100/comm", "game\n")
        # Panfrost with its profiling off
        self.put("proc/100/fdinfo/3", "drm-driver:\tpanfrost\ndrm-client-id:\t7\ndrm-maxfreq-fragment:\t800000000 Hz\n")
        for once in (["--once"], []):
            out = self.run_sample("engine", "--comm", "game", *once, rc=1)
            self.assertIn("result: NOT MEASURED", out)

    def test_audio_without_streams(self):
        self.put("proc/uptime", "5.00 1.00\n")
        self.put("proc/asound/card0/id", "rk817\n")
        self.assertIn("result: NOT MEASURED", self.run_sample("audio", "--once", rc=1))

    def start(self, *args, interval="0.2"):
        """A timed run; its output goes to a file, its shell's pid to another (Git's sh on Windows has its own)."""
        return self.spawn('exec sh "$@"', (OVZ / "scripts" / "ovz-sample").as_posix(), *args,
                          *(["--interval", interval] if interval else []), out="out")

    def spawn(self, script, *args, out):
        env = self.env()
        pid = self.root / ("pid%d" % len(list(self.root.glob("pid*"))))
        with open(self.root / out, "wb") as f:
            run = subprocess.Popen([sh(), "-c", 'echo $$ >"$1"; shift; ' + script, "sh", pid.as_posix(), *args],
                                   env=env, stdout=f, stderr=subprocess.STDOUT)
        run.pid_file = pid
        self.addCleanup(self.kill, run)
        return run

    def signal(self, run, name):
        subprocess.run([sh(), "-c", 'kill -%s "$(cat "$1")"' % name, "sh", run.pid_file.as_posix()],
                       capture_output=True, timeout=30)

    def kill(self, run):
        if run.poll() is None:
            self.signal(run, "KILL")
            run.wait(timeout=30)

    def output(self, run=None, until=None):
        """The output once `until` is in it, or once the run has ended."""
        if run:
            run.wait(timeout=30)
        end = time.monotonic() + 30
        while True:
            text = (self.root / "out").read_text(encoding="utf-8")
            if until is None or until in text:
                return text
            self.assertLess(time.monotonic(), end, text)
            time.sleep(0.05)

    def game(self, ns=1000000000):
        self.put("proc/100/comm", "game\n")
        self.put("proc/100/status", "VmRSS:\t   4096 kB\n")
        self.put("proc/100/fdinfo/3", "drm-client-id:\t7\ndrm-engine-fragment:\t%d ns\n" % ns)
        self.put("proc/meminfo", "MemAvailable:   500000 kB\n")
        self.put("proc/asound/card0/pcm0p/sub0/status", "state: RUNNING\ndelay       : 1024\n")

    TIMED = ((("engine", "--pid", "100"), "gpu_mhz -"), (("mem", "--pid", "100"), "mem_available_kb"),
             (("audio",), "state RUNNING"))

    def test_a_signal_ends_a_timed_run(self):
        self.put("proc/uptime", "100.00 50.00\n")  # time stands still: only the signal ends it
        self.game()
        for args, sample in self.TIMED:
            with self.subTest(mode=args[0]):
                run = self.start(*args)
                self.output(until=sample)
                self.signal(run, "TERM")  # INT has the same trap, but a runner may ignore it for its children
                out = self.output(run)
                self.assertIn("result: NOT FINISHED (stopped by hand)", out)
                self.assertEqual(run.returncode, 1)
                self.assertEqual(list(self.root.glob("ovz-*")), [], "the temporary file is gone")

    def kmsg_device(self):
        """A kernel log that stays open after its records, as the device's does (a FIFO), until this process ends."""
        self.kmsg()
        (self.root / "dev/kmsg").rename(self.root / "records")
        dev = self.spawn('mkfifo "$1"; exec 5<>"$1"; cat "$2" >&5; : >"$3"; exec sleep 60',
                         *((self.root / p).as_posix() for p in ("dev/kmsg", "records", "ready")), out="dev.out")
        end = time.monotonic() + 30
        while not (self.root / "ready").exists():
            self.assertLess(time.monotonic(), end, "no FIFO")
            time.sleep(0.05)
        return dev

    def test_a_signal_ends_a_kmsg_run(self):
        self.kmsg_device()
        run = self.start("kmsg", "display", "--secs", "50", interval=None)
        self.output(until="irq err at vp1")  # the record, not the pass rule
        self.signal(run, "TERM")
        out = self.output(run)
        self.assertIn("matches: 1\nresult: NOT FINISHED (stopped by hand)", out)
        self.assertEqual(run.returncode, 1)
        self.assertEqual(list(self.root.glob("ovz-*")), [], "the FIFO is gone")

    def test_a_kmsg_run_over_its_whole_time(self):
        self.kmsg_device()
        out = self.run_sample("kmsg", "display", "--secs", "1")
        self.assertIn("matches: 1", out)
        self.assertNotIn("NOT FINISHED", out)

    def test_a_kmsg_reader_that_ends_early(self):
        dev = self.kmsg_device()
        run = self.start("kmsg", "display", "--secs", "4", interval=None)
        self.output(until="irq err at vp1")  # the record, not the pass rule
        self.kill(dev)
        out = self.output(run)
        self.assertIn("matches: 1\nresult: NOT FINISHED (the kernel log could not be read to the end)", out)
        self.assertEqual(run.returncode, 1)

    def test_a_process_that_ends_ends_the_run(self):
        self.put("proc/uptime", "100.00 50.00\n")
        for args, sample in self.TIMED[:2]:
            with self.subTest(mode=args[0]):
                self.game()
                run = self.start(*args)
                self.output(until=sample)
                shutil.rmtree(self.root / "proc" / "100")
                self.assertIn("result: NOT FINISHED (pid 100 has ended)", self.output(run))
                self.assertEqual(run.returncode, 1)

    def test_engine_busy_over_a_whole_run(self):
        self.put("proc/uptime", "100.00 50.00\n")
        self.game()
        run = self.start("engine", "--pid", "100", "--secs", "10", interval="3")
        self.output(until="t_s pid engine")  # the first reading is taken, the second is 3 s away
        self.game(ns=6000000000)  # 5 s of work in 10 s
        self.put("proc/uptime", "110.00 50.00\n")
        out = self.output(run)
        self.assertEqual(run.returncode, 0, out)
        self.assertIn("result: recorded", out)
        self.assertRegex(out, r"110\.0 100 fragment 50\.0 ")

    def test_engine_leaves_out_a_closed_client(self):
        self.put("proc/uptime", "100.00 50.00\n")
        self.game()
        run = self.start("engine", "--pid", "100", "--secs", "10", interval="3")
        self.output(until="t_s pid engine")  # the first reading is taken, the second is 3 s away
        self.game(ns=5)
        self.put("proc/uptime", "110.00 50.00\n")
        out = self.output(run)
        self.assertNotRegex(out, r"fragment -")

    def test_audio_once(self):
        self.put("proc/uptime", "5.00 1.00\n")
        self.put("proc/asound/card0/pcm0p/sub0/status",
                 "state: RUNNING\nowner_pid   : 321\ntrigger_time: 1.0\ndelay       : 1024\navail       : 512\n")
        self.put("proc/asound/card0/pcm1p/sub0/status", "closed\n")
        out = self.run_sample("audio", "--once")
        self.assertIn("check Z11:", out)
        self.assertIn("card0/pcm0p/sub0/status: xruns 0, largest delay 1024 frames, last state RUNNING", out)
        self.assertIn("card0/pcm1p/sub0/status: xruns 0, largest delay 0 frames, last state closed", out)

    def test_mem_budget(self):
        self.put("proc/uptime", "5.00 1.00\n")
        self.put("proc/300/comm", "thimsy-stage\n")
        self.put("proc/300/status", "Name:\tthimsy-stage\nVmRSS:\t   4096 kB\nVmSwap:\t      0 kB\n")
        self.put("proc/meminfo", "MemAvailable:   500000 kB\nCmaTotal:  65536 kB\nCmaFree:  30000 kB\n")
        self.put("proc/vmstat", "oom_kill 0\n")
        out = self.run_sample("mem", "--comm", "thimsy-stage", "--once")
        self.assertIn("check S7:", out)
        self.assertIn("max rss thimsy-stage: 4096 kB (within its budget)", out)
        self.assertIn("cma_free_kb 30000", out)
        self.assertIn("OOM kills during the run: 0", out)

    def test_mem_the_home_is_not_the_overlay(self):
        # a game kept in the background: its overlay beside the home, both named nano
        self.put("proc/uptime", "5.00 1.00\n")
        self.put("proc/meminfo", "MemAvailable:   500000 kB\n")
        for pid, cmdline, kb in ((300, "nano\0", 150000), (301, "nano\0--overlay\0", 50000)):
            self.put("proc/%d/comm" % pid, "nano\n")
            self.put("proc/%d/cmdline" % pid, cmdline)
            self.put("proc/%d/status" % pid, "VmRSS:\t   %d kB\n" % kb)
        out = self.run_sample("mem", "--comm", "nano", "--once")
        self.assertIn("max rss nano--overlay: 50000 kB (within its budget)", out)
        self.assertIn("max rss nano: 150000 kB\n", out)


if __name__ == "__main__":
    unittest.main()
