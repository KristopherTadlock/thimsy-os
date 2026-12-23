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
        self.assertIn("THIMSY_DEVTOOLS_DIRS = overlay-z gpu-lock-test", mk)
        for d in ("overlay-z", "gpu-lock-test"):
            self.assertTrue((LINUX / "tools" / d / "LICENSE").is_file(), d)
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
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def put(self, rel, text):
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding="utf-8", newline="\n")

    def run_sample(self, *args, rc=0):
        env = dict(os.environ, OVZ_ROOT=self.root.as_posix(), TMPDIR=self.root.as_posix())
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
        self.assertIn("one SDL at most: ok", out)
        self.assertIn("the hook is not attached", out)

    def test_maps_sdl2_beside_sdl3(self):
        sdl3 = "7f10 r-xp 0 b3:02 2 /usr/lib/libSDL3.so.0.4.22\n"
        self.put("proc/202/comm", "game\n")
        self.put("proc/202/maps", "7f00 r-xp 0 b3:02 1 /usr/lib/libSDL2-2.0.so.0.3200.10\n" + sdl3)
        self.assertIn("FAIL: more than one SDL", self.run_sample("maps", "--pid", "202", rc=1))
        # sdl2-compat is SDL3 answering SDL2's names.
        self.put("proc/202/maps", "7f00 r-xp 0 b3:02 1 /usr/lib/libSDL2-2.0.so.0.3200.74\n" + sdl3)
        self.assertIn("one SDL at most: ok", self.run_sample("maps", "--pid", "202"))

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
        out = self.run_sample("launch")
        self.assertIn("check S5:", out)
        self.assertIn("Nano exit to first frame: 150.0 ms (under 200 ms)", out)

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


if __name__ == "__main__":
    unittest.main()
