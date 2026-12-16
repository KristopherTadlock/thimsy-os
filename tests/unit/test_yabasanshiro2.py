"""tools/yabasanshiro2 (YabaSanshiro 2 from source in Docker) against the build mods/added-apps.txt installs.

tools/yabasanshiro2/build.sh pins the source distribution, its two submodules and the build number
(THIMSY_BUILD); YabaSanshiro 2's line in mods/added-apps.txt must be that build. These check the two
agree, check the pins and the patch series, and that the image installs what the build uses."""
import ast
import os
import re

from tests import util

TOOL = os.path.join(util.ROOT, "tools", "yabasanshiro2")
PATCHES = os.path.join(TOOL, "patches")
PACKAGE = "org.devmiyax.yabasanshioro2"


def read(*parts):
    return util.slurp(os.path.join(TOOL, *parts), text=True)


def build_sh():
    return read("build.sh")


def var(name):
    return re.search(rf"^{name}=(\S+)", build_sh(), re.M).group(1)


def submodules():
    block = re.search(r"^SUBMODULES=\(\n(.*?)^\)", build_sh(), re.M | re.S).group(1)
    return [line.strip().strip('"').split() for line in block.splitlines()]


def series():
    """[(file, reason)] from tools/yabasanshiro2/patches/series."""
    out = []
    for line in read("patches", "series").splitlines():
        if line.strip() and not line.startswith("#"):
            name, reason = line.split(None, 1)
            out.append((name, reason))
    return out


def added_entry():
    """(file, fields) of YabaSanshiro 2's line in mods/added-apps.txt, split the way 40-added-apps.sh does."""
    found = []
    for line in util.slurp(f"{util.MODS}/added-apps.txt", text=True).splitlines():
        if line.startswith("apk ") and f"package={PACKAGE}" in line:
            _kind, file, *pairs = re.split(r" {2,}", line)
            found.append((file, dict(p.split("=", 1) for p in pairs)))
    assert len(found) == 1, found
    return found[0]


class YabaSanshiro2Pins(util.TestCase):
    def test_source_distribution_is_pinned(self):
        self.assertRegex(var("YABA_URL"), r"^https://d1t36rsydvwkyk\.cloudfront\.net/yabasanshiro-src-[\d.]+\.tar\.gz$")
        self.assertRegex(var("YABA_SHA256"), r"^[0-9a-f]{64}$")
        self.assertIn(var("YABA_VERSION"), var("YABA_URL"))

    def test_submodules(self):
        """Both submodules .gitmodules names, each at a full commit of an https repository."""
        subs = submodules()
        self.assertEqual([s[0] for s in subs],
                         ["yabause/src/android/oboe", "yabause/src/retroachievements/rcheevos"])
        for path, url, rev, _tag in subs:
            self.assertRegex(url, r"^https://github\.com/\S+\.git$", path)
            self.assertRegex(rev, r"^[0-9a-f]{40}$", path)

    def test_added_apps_entry_is_this_build(self):
        """The file build.sh names (YabaSanshiro2-<version>-thimsy<N>.apk) from the mirror release, its
        source being the mirrored source tarball; and the line is for the free build, never the Pro one."""
        file, fields = added_entry()
        n = int(var("THIMSY_BUILD"))
        version = var("YABA_VERSION")
        self.assertEqual(file, f"YabaSanshiro2-{version}-thimsy{n}.apk")
        self.assertRegex(fields["url"], r"^https://github\.com/KristopherTadlock/thimsy-os/releases/download/app-mirror-\d+/")
        self.assertTrue(fields["url"].endswith("/" + file), fields["url"])
        self.assertRegex(fields["sha256"], r"^[0-9a-f]{64}$")
        self.assertEqual(fields["name"], "YabaSanshiro 2 Saturn emulator")
        self.assertEqual(fields["package"], PACKAGE)
        self.assertEqual(fields["source"], fields["url"].rsplit("/", 1)[0] + f"/YabaSanshiro2-{version}-thimsy{n}-source.tar.xz")
        self.assertNotIn(".pro", file)

    def test_throwaway_key_is_not_the_project_key(self):
        """The build signs with a key made in the container; it never reads keys/ or a key.properties."""
        text = build_sh()
        self.assertIn("keytool -genkeypair", text)
        self.assertNotIn("keys/", re.sub(r"^\s*#.*$", "", text, flags=re.M))
        self.assertNotIn("KEY_PROPERTIES", re.sub(r"^\s*#.*$", "", text, flags=re.M))

    def test_downloads_come_from_official_hosts(self):
        hosts = set(re.findall(r"https?://([^/\s\"')]+)", build_sh() + read("Dockerfile")))
        self.assertLessEqual(hosts, {"d1t36rsydvwkyk.cloudfront.net", "github.com", "dl.google.com",
                                     "services.gradle.org", "download.sourceforge.net", "www.yabasanshiro.com"})


class YabaSanshiro2Image(util.TestCase):
    def test_image_is_pinned(self):
        dockerfile = read("Dockerfile")
        self.assertRegex(dockerfile, r"(?m)^FROM --platform=linux/amd64 ubuntu:24\.04@sha256:[0-9a-f]{64}$")
        self.assertRegex(dockerfile, r"(?m)^ARG CMDLINE_TOOLS_SHA1=[0-9a-f]{40}$")
        self.assertRegex(dockerfile, r"(?m)^ARG GRADLE_SHA256=[0-9a-f]{64}$")
        self.assertIn("sdkmanager --licenses", dockerfile)
        self.assertIn("sha256sum -c", dockerfile)

    def test_toolchain_matches_the_project(self):
        """Build tools, Gradle and JDK the image installs are what the source's Gradle files name (checked
        against the unpacked source when the build runs; here against build.sh and manifest.py)."""
        dockerfile = read("Dockerfile")
        self.assertIn('"build-tools;36.0.0"', dockerfile)
        self.assertIn("build-tools/36.0.0", build_sh())
        self.assertIn("openjdk-17-jdk-headless", dockerfile)
        self.assertIn("ARG GRADLE_VERSION=8.13", dockerfile)


class YabaSanshiro2Patches(util.TestCase):
    def test_series_lists_every_patch_once(self):
        names = [name for name, _ in series()]
        self.assertEqual(names, sorted(f for f in os.listdir(PATCHES) if f != "series"))
        self.assertEqual(len(names), len(set(names)))
        for i, name in enumerate(names, 1):
            self.assertTrue(name.startswith(f"{i:04d}-"), name)
            self.assertTrue(name.endswith((".patch", ".sh")), name)

    def test_patch_scripts_fail_when_the_source_is_not_what_they_expect(self):
        for name, _ in series():
            body = read("patches", name)
            if name.endswith(".sh"):
                self.assertIn("set -euo pipefail", body, name)
                self.assertRegex(body, r"assert |exit 1", name)

    def test_tools_parse(self):
        ast.parse(read("manifest.py"))
        self.assertTrue(build_sh().startswith("#!/usr/bin/env bash\n"))


class YabaSanshiro2Hotkeys(util.TestCase):
    """Thimsy's hotkeys in YabaSanshiro 2 (yabahot52): the app had no key for them, so its game screen
    is patched (0005) to act on the keys the profile sends."""

    PATCH = "0005-thimsy-hotkeys.sh"

    def profile(self):
        import json
        with open(os.path.join(util.MODS, "hotkeys", "yabasanshiro2.json"), encoding="utf-8") as f:
            return json.load(f)

    def test_profile_sends_the_keys_the_patch_reads(self):
        p = self.profile()
        self.assertEqual(p["packages"], [PACKAGE])
        a = p["actions"]
        self.assertEqual(a["save_state"], {"driver": "key", "key": "F2"})
        self.assertEqual(a["load_state"], {"driver": "key", "key": "F4"})
        self.assertEqual(a["fast_forward"], {"driver": "key_toggle", "key": "F6"})
        self.assertEqual(a["quit"], {"driver": "key", "key": "F8", "then": "exit", "timeout_ms": 10000})
        self.assertEqual(a["rewind"], {"driver": "none"})
        self.assertEqual(a["disc_next"], {"driver": "none"})
        body = read("patches", self.PATCH)
        for key, fn in (("F2", "thimsySaveState"), ("F4", "thimsyLoadState"),
                        ("F6", "thimsyToggleFastForward"), ("F8", "thimsyExit")):
            self.assertIn(f"KeyEvent.KEYCODE_{key} -> {fn}()", body)

    def test_patch_is_in_the_series_before_the_slot_fix(self):
        self.assertEqual([name for name, _ in series()][-5:],
                         [self.PATCH, "0006-one-render-request-at-a-time.sh", "0007-game-code-from-the-file.sh",
                          "0008-center-on-a-square-screen.sh", "0009-fast-forward-as-fast-as-the-cpu.sh"])
        self.assertGreaterEqual(int(var("THIMSY_BUILD")), 5)

    def test_patch_applies_to_the_expected_shape_and_refuses_twice(self):
        """Run the script on a stand-in Yabause.kt with the two anchors (CRLF, as the source)."""
        import shutil
        import subprocess
        import tempfile
        if not shutil.which("python3") or not shutil.which("bash"):
            self.skipTest("needs bash and python3")
        top = tempfile.mkdtemp(prefix="thimsy-yaba-")
        try:
            d = os.path.join(top, "yabause/src/android/app/src/main/java/org/uoyabause/android")
            os.makedirs(d)
            kt = os.path.join(d, "Yabause.kt")
            src = ("class Yabause {\r\n"
                   "    override fun dispatchKeyEvent(event: KeyEvent): Boolean {\r\n"
                   "        if (menuShowing) {\r\n"
                   "            return super.dispatchKeyEvent(event)\r\n"
                   "        }\r\n"
                   "\r\n"
                   "        return super.dispatchKeyEvent(event)\r\n"
                   "    }\r\n"
                   "\r\n"
                   "    private var menuShowing = false\r\n"
                   "\r\n"
                   "    fun settingsClosed() {\r\n"
                   "        YabauseRunnable.setFrameLimitMode(frameLimitMode)\r\n"
                   "    }\r\n"
                   "\r\n"
                   "    private fun readPreferences() {\r\n"
                   "        YabauseRunnable.setFrameLimitMode(frameLimitMode)\r\n"
                   "    }\r\n"
                   "}\r\n")
            with open(kt, "w", encoding="utf-8", newline="") as f:
                f.write(src)
            script = os.path.join(PATCHES, self.PATCH)
            r = subprocess.run(["bash", script, top], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            out = util.slurp(kt, text=True)
            with open(kt, "rb") as f:
                raw = f.read()
            self.assertNotIn(b"\n", raw.replace(b"\r\n", b""), "only CRLF line ends")
            hook = out.index("event.deviceId == android.view.KeyCharacterMap.VIRTUAL_KEYBOARD &&")
            self.assertIn("if (benchmarkDisc == 0 && ", out)
            self.assertLess(out.index("if (menuShowing) {"), hook)
            self.assertLess(hook, out.index("private fun thimsyIsHotkey"))
            self.assertLess(out.index("private fun thimsyExit()"), out.index("private var menuShowing = false"))
            # Applying the game's frame limit again ends fast forward, at both places.
            self.assertEqual(raw.count(b"YabauseRunnable.setFrameLimitMode(frameLimitMode)\r\n        thimsyFastForward = false\r\n"), 2)
            # A second run refuses (already patched), and a file without the anchors is refused.
            r = subprocess.run(["bash", script, top], capture_output=True, text=True)
            self.assertNotEqual(r.returncode, 0)
            with open(kt, "w", encoding="utf-8", newline="") as f:
                f.write("class Yabause {\r\n}\r\n")
            r = subprocess.run(["bash", script, top], capture_output=True, text=True)
            self.assertNotEqual(r.returncode, 0)
        finally:
            shutil.rmtree(top, ignore_errors=True)

    def test_save_and_load_run_off_the_ui_thread_and_load_respects_hardcore(self):
        body = read("patches", self.PATCH)
        save = body[body.index("private fun thimsySaveState()"):body.index("private fun thimsyLoadState()")]
        load = body[body.index("private fun thimsyLoadState()"):body.index("private fun thimsyToggleFastForward()")]
        for part in (save, load):
            self.assertIn("Thread {", part)
            self.assertIn("if (thimsyStateBusy) return", part)
            self.assertIn("runOnUiThread {", part)
        self.assertLess(save.index("Thread {"), save.index("YabauseRunnable.savestate("))
        self.assertLess(load.index("isHardcoreEnabled()"), load.index("Thread {"))
        self.assertIn('.endsWith(\\".yss\\")', load)
        self.assertIn("onNavigationItemSelected(item)", body)

    def test_docs(self):
        hotkeys = util.slurp(os.path.join(util.ROOT, "HOTKEYS.md"), text=True)
        row = next(line for line in hotkeys.splitlines() if line.startswith("| YabaSanshiro 2"))
        for cell in ("F2", "F4", "F6", "F8"):
            self.assertIn(cell, row)
        od = util.slurp(os.path.join(util.ROOT, "OWNER_DECISIONS_45.md"), text=True)
        self.assertIn("### yabahot52-1:", od)

    def test_slot_fix_gives_answered_requests_their_own_slot(self):
        """0006: save, load, screenshot, record and play wait for a free slot of their own and for their
        own numbered answer; the loop serves that slot first and keeps a pending g_msg request; pause,
        resume, window, tray, reset and exit keep g_msg as they were."""
        body = read("patches", "0006-one-render-request-at-a-time.sh")
        self.assertIn("set -euo pipefail", body)
        for name in ("record", "play", "savestate_1compress", "loadstate_1compress", "savestate", "loadstate",
                     "screenshot"):
            self.assertIn(f'"{name}"', body)
        for name in ("pause", "resume", "initViewport", "deinit", "reset", "openTray", "closeTray"):
            self.assertNotIn(f'"{name}"', body, name)
        for line in ('"    pthread_cond_wait(&g_cndReqFree, &g_mtxGlLock);"',
                     '"const unsigned long thimsyTicket = ++s_replyAsked;"',
                     '"while (s_replyDone < thimsyTicket)"',
                     '"s_replyDone++;"',
                     '"            thimsyHeld = g_msg;"',
                     '"        g_msg = thimsyHeld;"',
                     '"            pthread_cond_broadcast(&g_cndReqFree);"'):
            self.assertIn(line.strip('"'), body, line)
        self.assertIn('assert data.count(signal) == 7', body)
        self.assertNotIn("timedwait", body)

    def test_0005_fast_forward_is_replaced_by_0009(self):
        """0005's F6 set the app's Double mode (2), which gave no speed-up on the Cube (build 52 test);
        0009 replaces that function by its comment's first line, which must stay as 0005 writes it."""
        body = read("patches", self.PATCH)
        ff = body[body.index("private fun thimsyToggleFastForward()"):body.index("private fun thimsyExit()")]
        self.assertRegex(ff, r'"            if \(thimsyFastForward\) \{",\n\s*"                2",')
        self.assertIn('"    // Double speed (2 in entryValuesFrameLimit', body)
        self.assertIn('"    // The menu\'s Exit: its state save', body)
        ff9 = read("patches", "0009-fast-forward-as-fast-as-the-cpu.sh")
        self.assertIn('k.data.find("    // Double speed (2 in entryValuesFrameLimit")', ff9)
        self.assertIn('k.data.find("    // The menu\'s Exit: its state save")', ff9)

    def test_game_code_is_read_from_the_file(self):
        """0007, on a stand-in Yabause.kt: a FileNameEx path with no game code gets the file's code
        before the game is set up; one whose code cannot be read still gets the settings."""
        import shutil
        import subprocess
        import tempfile
        if not shutil.which("python3") or not shutil.which("bash"):
            self.skipTest("needs bash and python3")
        top = tempfile.mkdtemp(prefix="thimsy-yaba7-")
        try:
            d = os.path.join(top, "yabause/src/android/app/src/main/java/org/uoyabause/android")
            os.makedirs(d)
            kt = os.path.join(d, "Yabause.kt")
            src = ("class Yabause {\r\n"
                   "    fun onCreate() {\r\n"
                   "        testCase = intent.getStringExtra(\"TestCase\")\r\n"
                   "        if (gameCode != null) {\r\n"
                   "            setupGameContext(gameCode!!)\r\n"
                   "        }\r\n"
                   "    }\r\n"
                   "\r\n"
                   "    private fun thimsyToggleFastForward() {\r\n"
                   "                val gamecode = YabauseRunnable.getCurrentGameCode()\r\n"
                   "                if (gamecode.isNullOrEmpty()) {\r\n"
                   "                }\r\n"
                   "    }\r\n"
                   "\r\n"
                   "    private var menuShowing = false\r\n"
                   "}\r\n")
            with open(kt, "w", encoding="utf-8", newline="") as f:
                f.write(src)
            script = os.path.join(PATCHES, "0007-game-code-from-the-file.sh")
            r = subprocess.run(["bash", script, top], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            with open(kt, "rb") as f:
                raw = f.read()
            self.assertNotIn(b"\n", raw.replace(b"\r\n", b""), "only CRLF line ends")
            out = raw.decode()
            read_code = out.index("gameCode = thimsyGameCodeFromFile(thimsyPath)")
            self.assertLess(read_code, out.index('testCase = intent.getStringExtra("TestCase")'))
            self.assertLess(out.index("setupGameContext(gameCode!!)"), out.index("readPreferences(thimsyFallbackKey)"))
            for ext, fn in ((".chd", "genGameInfoFromCHD"), (".cue", "genGameInfoFromCUE"),
                            (".mds", "genGameInfoFromMDS"), (".ccd", "genGameInfoFromCCD")):
                self.assertIn(f'lower.endsWith("{ext}") -> GameInfo.{fn}(path)', out)
            self.assertIn("else -> GameInfo.genGameInfoFromIso(path)", out)
            # A name with nothing before its extension still gets a settings key, and F6 restores the
            # frame limit of the settings that were read.
            self.assertIn('nameWithoutExtension.ifEmpty { "default" }', out)
            self.assertIn("val gamecode = thimsyPrefsKey ?: YabauseRunnable.getCurrentGameCode()", out)
            r = subprocess.run(["bash", script, top], capture_output=True, text=True)
            self.assertNotEqual(r.returncode, 0, "a second run refuses")
        finally:
            shutil.rmtree(top, ignore_errors=True)

    def test_square_screen_centres_the_picture(self):
        """0008: the OpenGL renderer centres the picture on a square screen (the RG Cube's), as on a
        wide one; a tall one still puts it at the top. Only that comparison changes."""
        body = read("patches", "0008-center-on-a-square-screen.sh")
        self.assertIn('b"              if (GlWidth > GlHeight) {\\r\\n"', body)
        self.assertIn('b"              if (GlWidth >= GlHeight) {   /* Thimsy: a square screen centres too */\\r\\n"', body)
        self.assertIn('assert data.count(old) == 1', body)


FF_PATCH = "0009-fast-forward-as-fast-as-the-cpu.sh"
KT_DIR = "yabause/src/android/app/src/main/java/org/uoyabause/android"

# Stand-ins with the lines 0009 anchors on, as the source has them (CRLF). Yabause.kt is 0005's
# stand-in, patched by 0005 first.
FF_STANDINS = {
    "yabause/src/vdp2.h": [
        "void VdpResume(void);",
        "",
        "void VDP2SetFrameLimit(int mode);",
        "",
        "Vdp2 * Vdp2RestoreRegs(int line, Vdp2* lines);",
    ],
    "yabause/src/vdp2.cpp": [
        "static s64 onesecondticks = 0;",
        "static int enableFrameLimit = 1;",
        "static int frameLimitShift = 0;",
        "",
        "void VDP2SetFrameLimit(int mode) {",
        "  switch (mode) {",
        "  default:",
        "    break;",
        "  }",
        "  VideoSetSetting(VDP_SETTING_FRAMELIMIT_MODE, mode);",
        "}",
        "",
        "void frameSkipAndLimit() {",
        "  if (FrameAdvanceVariable == 0 && enableFrameLimit )",
        "  {",
        "    diffticks = curticks - lastticks;",
        "",
        "    if ( autoframeskipenab && (onesecondticks + diffticks) > targetTime )",
        "    {",
        "    }",
        "  }",
        "}",
        "",
        "void vdp2VBlankOUT(void) {",
        "  // Async: the swap flag itself is consumed by vdp2Vdp1FrameOps() below,",
        "  // so the skip heuristics read the per-field value the latch recorded.",
        "  const u32 cur_swap = VdpIsAsyncRendering() ? vdp1_latched_swap",
        "                                             : Vdp1External.swap_frame_buffer;",
        "  if (pre_swap_frame_buffer == 0 && skipnextframe && cur_swap ){",
        "  }",
        "",
        "  if (previous_skipped != 0 && skipnextframe != 0) {",
        "  }",
        "   if ( skipnextframe == 0)",
        "   {",
        "      framesskipped = 0;",
        "   }",
        "}",
    ],
    "yabause/src/android/jni/yui.cpp": [
        "extern \"C\" void YuiSwapBuffers(void)",
        "{",
        "#if HAVE_VULKAN",
        "    if (s_vidcoretype == VIDCORE_VULKAN)",
        "    {",
        "        VIDVulkan::getInstance()->present();",
        "        SetOSDToggle(g_EnagleFPS);",
        "        return;",
        "    }",
        "#endif",
        "    if (g_Display == EGL_NO_DISPLAY)",
        "    {",
        "        return;",
        "    }",
        "    if (s_vidcoretype == VIDCORE_SOFT)",
        "    {",
        "        YuidrawSoftwareBuffer();",
        "    }",
        "    eglSwapBuffers(g_Display, g_Surface);",
        "    SetOSDToggle(g_EnagleFPS);",
        "}",
        "",
        "void initViewport() {",
        "            g_msg = MSG_WINDOW_CHG;",
        "        YUI_LOG(\"Releasing window\");",
        "}",
        "",
        "extern \"C\" JNIEXPORT int JNICALL Java_org_uoyabause_android_YabauseRunnable_pause(JNIEnv *env)",
        "{",
        "    g_msg = MSG_PAUSE;",
        "}",
        "",
        "extern \"C\" JNIEXPORT int JNICALL Java_org_uoyabause_android_YabauseRunnable_setFrameLimitMode(JNIEnv *env, jobject obj, int mode)",
        "{",
        "    frameLimitMode = mode;",
        "    VDP2SetFrameLimit(mode);",
        "    return 0;",
        "}",
        "",
        "void deinit() {",
        "        g_msg = MSG_RENDER_LOOP_EXIT;",
        "}",
    ],
    KT_DIR + "/YabauseRunnable.kt": [
        "        @JvmStatic",
        "        external fun setFrameLimitMode(mode: Int)",
        "",
    ],
    KT_DIR + "/Yabause.kt": [
        "class Yabause {",
        "    override fun dispatchKeyEvent(event: KeyEvent): Boolean {",
        "        if (menuShowing) {",
        "            return super.dispatchKeyEvent(event)",
        "        }",
        "",
        "        return super.dispatchKeyEvent(event)",
        "    }",
        "",
        "    private var menuShowing = false",
        "",
        "    fun settingsClosed() {",
        "        YabauseRunnable.setFrameLimitMode(frameLimitMode)",
        "    }",
        "",
        "    private fun readPreferences() {",
        "        YabauseRunnable.setFrameLimitMode(frameLimitMode)",
        "    }",
        "}",
    ],
}

# The limiter's clock on Android (yabause.c): microseconds; an NTSC frame as YabauseSetVideoFormat sets it.
TICKFREQ = 1000000
ONE_FRAME = TICKFREQ * 10000 // 600000
FPS = 60
FF_MAX_SKIPS = 3


class Limiter:
    """frameSkipAndLimit (vdp2.cpp, at VBlank-IN after the frame's present) and vdp2VBlankOUT's frame
    skip rules, as upstream has them or as 0009 patches them (the expressions are pinned against the
    patch in YabaSanshiro2FastForward.test_model_is_the_patch). The VDP1 swap-edge rule is left out:
    with a frame buffer change every frame (one cycle mode) it never fires after the first frame."""

    def __init__(self, patched, frameskip=True):
        self.patched = patched
        self.frameskip = frameskip
        self.framecount = 0
        self.onesecond = 0
        self.last = 0
        self.skipnext = 0
        self.framestoskip = 0
        self.prev_skipped = 0
        self.saved = False

    def vblank_out(self):
        """Start of a frame: whether it is skipped (VDP2 not drawn, nothing presented)."""
        if self.prev_skipped and self.skipnext:
            self.skipnext, self.prev_skipped, self.framestoskip = 0, 0, 1
        skipped = bool(self.skipnext)
        if self.skipnext and not self.saved:
            self.saved, self.prev_skipped = True, 1
        elif self.saved and not self.skipnext:
            self.saved, self.prev_skipped = False, 0
        if self.skipnext == 0:
            if self.framestoskip > 0:
                self.skipnext = 1
        else:
            self.framestoskip -= 1
            self.skipnext = 1 if self.framestoskip >= 1 else 0
        return skipped

    def vblank_in(self, now):
        """The limiter at NOW; the time it returns (after its wait)."""
        self.framecount += 1
        cur = now
        if self.framecount > FPS:
            self.onesecond -= TICKFREQ
            if self.onesecond > ONE_FRAME * 4:
                self.onesecond = 0
            self.framecount = 1
            self.last = cur
        target = ONE_FRAME * self.framecount
        if self.framecount == FPS:
            target = TICKFREQ
        diff = cur - self.last
        if self.patched:
            if (self.onesecond + diff) - target > ONE_FRAME * 4:
                self.onesecond = target - diff
            late = (self.onesecond + diff) > target + ONE_FRAME
        else:
            late = (self.onesecond + diff) > target
        if self.frameskip and late:
            self.skipnext, self.framestoskip = 1, 1
        target -= 1000
        if self.onesecond + diff < target:
            cur = self.last + (target - self.onesecond)   # the sleep and spin end at the target
            diff = cur - self.last
        self.onesecond += diff
        self.last = cur
        return cur


def run_limiter(limiter, work, vsync_phase=None, gaps=None):
    """Frames taking WORK[k] microseconds of emulation each; a drawn frame's present waits for the next
    vsync of a 60 Hz panel at VSYNC_PHASE (None: no wait); GAPS {k: microseconds} adds a pause before
    frame k. Returns ([skipped], [time each frame's limiter returned])."""
    period = TICKFREQ / 60.0
    t, skips, times = 0, [], []
    for k, e in enumerate(work):
        skipped = limiter.vblank_out()
        t += (gaps or {}).get(k, 0) + e
        if vsync_phase is not None and not skipped:
            n = -(-(t - vsync_phase) // period)
            t = int(vsync_phase + n * period)
        t = limiter.vblank_in(t)
        skips.append(skipped)
        times.append(t)
    return skips, times


class FastForward:
    """thimsyFastForwardFrame (0009): with fast forward on, whether the frame starting at NOW is skipped."""

    def __init__(self):
        self.skips = 0
        self.last_draw = 0

    def frame(self, now):
        if self.skips < FF_MAX_SKIPS and now - self.last_draw < ONE_FRAME:
            self.skips += 1
            return True
        self.skips = 0
        self.last_draw = now
        return False


class VulkanPresent:
    """The Vulkan core's VDP_SETTING_FRAMELIMIT_MODE (VIDVulkan::SetSettingValue: FIFO for 0, MAILBOX
    otherwise, a swapchain rebuild on a change) driven by VDP2SetFrameLimit and 0009's
    thimsyFastForwardFrame transition (expressions pinned in test_vulkan_present_mode_is_the_patch).
    Steps run in the order given, so a test can interleave the app's thread and the render thread."""

    def __init__(self):
        self.core_mode = 0          # VIDVulkan::frameLimitMode, 0 at init
        self.present = "fifo"
        self.rebuilds = 0
        self.game_mode = 0          # thimsy_game_limit_mode
        self.wanted = 0             # thimsy_ff_wanted
        self.active = 0             # thimsy_ff_active
        self.seen = None            # the change the render thread saw, before it acts on it

    def video_set(self, value):
        if self.core_mode != value:
            self.core_mode = value
            self.present = "fifo" if value == 0 else "mailbox"
            self.rebuilds += 1

    # The app's thread.
    def set_frame_limit(self, mode):   # VDP2SetFrameLimit
        self.game_mode = mode
        self.wanted = 0
        self.video_set(mode)

    def f6(self, on):
        self.wanted = on

    # The render thread, split where another thread can run between its read and its call.
    def render_read(self):
        want = self.wanted
        if want != self.active:
            self.active = want
            self.seen = want
        else:
            self.seen = None

    def render_act(self):
        if self.seen is not None:
            want = self.seen
            if self.game_mode == 0:     # read at the call, as the C reads it after want
                self.video_set(1 if want else 0)
            self.seen = None

    def frame(self):
        self.render_read()
        self.render_act()


class YabaSanshiro2FastForward(util.TestCase):
    """0009 (owner 2026-12-16): F6 runs as fast as the CPU allows (limiter off, a frame drawn at most
    once a frame time with at most 3 skipped in a row, swap interval 0), ended on every way out; at
    normal speed frame skip only catches up."""

    @classmethod
    def setUpClass(cls):
        import shutil
        import subprocess
        import tempfile
        cls.out = None
        if not shutil.which("python3") or not shutil.which("bash"):
            return
        top = tempfile.mkdtemp(prefix="thimsy-yaba9-")
        try:
            write_standins(top)
            for name in ("0005-thimsy-hotkeys.sh", FF_PATCH):
                r = subprocess.run(["bash", os.path.join(PATCHES, name), top], capture_output=True, text=True)
                assert r.returncode == 0, (name, r.stderr)
            cls.raw = {}
            for rel in FF_STANDINS:
                with open(os.path.join(top, rel), "rb") as f:
                    cls.raw[rel] = f.read()
            cls.out = {rel: raw.decode().replace("\r\n", "\n") for rel, raw in cls.raw.items()}
            cls.second = subprocess.run(["bash", os.path.join(PATCHES, FF_PATCH), top], capture_output=True, text=True)
        finally:
            shutil.rmtree(top, ignore_errors=True)

    def setUp(self):
        super().setUp()
        if self.out is None:
            self.skipTest("needs bash and python3")

    def vdp2(self):
        return self.out["yabause/src/vdp2.cpp"]

    def yui(self):
        return self.out["yabause/src/android/jni/yui.cpp"]

    def test_only_crlf_and_a_second_run_refuses(self):
        for rel, raw in self.raw.items():
            self.assertNotIn(b"\n", raw.replace(b"\r\n", b""), rel)
        self.assertNotEqual(self.second.returncode, 0)
        self.assertIn("already patched", self.second.stderr)

    def test_a_source_not_as_expected_is_refused_and_left_alone(self):
        import shutil
        import subprocess
        import tempfile
        top = tempfile.mkdtemp(prefix="thimsy-yaba9b-")
        try:
            write_standins(top)
            r = subprocess.run(["bash", os.path.join(PATCHES, "0005-thimsy-hotkeys.sh"), top], capture_output=True)
            self.assertEqual(r.returncode, 0)
            # Without 0005's F6 (an app built without it) and with an unknown limiter: refused.
            for rel, old in ((KT_DIR + "/Yabause.kt", b"    // Double speed (2 in entryValuesFrameLimit"),
                             ("yabause/src/vdp2.cpp", b"  if (FrameAdvanceVariable == 0 && enableFrameLimit )")):
                path = os.path.join(top, rel)
                with open(path, "rb") as f:
                    keep = f.read()
                with open(path, "wb") as f:
                    f.write(keep.replace(old, b"    // something else"))
                h = os.path.join(top, "yabause/src/vdp2.h")
                with open(h, "rb") as f:
                    before = f.read()
                r = subprocess.run(["bash", os.path.join(PATCHES, FF_PATCH), top], capture_output=True, text=True)
                self.assertNotEqual(r.returncode, 0, rel)
                with open(h, "rb") as f:
                    self.assertEqual(f.read(), before, "nothing written when a file is refused")
                with open(path, "wb") as f:
                    f.write(keep)
        finally:
            shutil.rmtree(top, ignore_errors=True)

    def test_f6_toggles_the_cores_state(self):
        kt = self.out[KT_DIR + "/Yabause.kt"]
        ff = kt[kt.index("private fun thimsyToggleFastForward()"):kt.index("private fun thimsyExit()")]
        self.assertIn("YabauseRunnable.thimsySetFastForward(if (YabauseRunnable.thimsyIsFastForward() == 0) 1 else 0)", ff)
        self.assertNotIn("setFrameLimitMode", ff)
        self.assertNotRegex(kt, r"\bthimsyFastForward\b")   # 0005's own flag and its two resets are gone
        self.assertEqual(kt.count("YabauseRunnable.setFrameLimitMode(frameLimitMode)\n    }"), 2)
        self.assertIn("KeyEvent.KEYCODE_F6 -> thimsyToggleFastForward()", kt)
        runnable = self.out[KT_DIR + "/YabauseRunnable.kt"]
        self.assertIn("        @JvmStatic\n        external fun thimsySetFastForward(on: Int)", runnable)
        self.assertIn("        @JvmStatic\n        external fun thimsyIsFastForward(): Int", runnable)
        yui = self.yui()
        self.assertIn("Java_org_uoyabause_android_YabauseRunnable_thimsySetFastForward(JNIEnv *env, jobject obj, jint on)\n{\n"
                      "    VDP2ThimsySetFastForward(on, \"F6\");", yui)
        self.assertIn("Java_org_uoyabause_android_YabauseRunnable_thimsyIsFastForward(JNIEnv *env, jobject obj)\n{\n"
                      "    return VDP2ThimsyFastForward();", yui)
        h = self.out["yabause/src/vdp2.h"]
        self.assertIn("void VDP2ThimsySetFastForward(int on, const char *why);\nint VDP2ThimsyFastForward(void);", h)

    def test_fast_forward_turns_the_limiter_off(self):
        v = self.vdp2()
        self.assertIn("  if (FrameAdvanceVariable == 0 && enableFrameLimit && !thimsy_ff_active)\n", v)
        # The game's own frame limit setting is not touched: VDP2SetFrameLimit is not called for it.
        fn = v[v.index("void VDP2ThimsySetFastForward("):v.index("void frameSkipAndLimit()")]
        self.assertNotIn("VDP2SetFrameLimit(", fn)
        self.assertNotIn("enableFrameLimit", fn)
        self.assertNotRegex(fn, r"thimsy_game_limit_mode = ")

    def test_fast_forward_draws_at_most_once_a_frame_time_and_never_more_than_three_skipped(self):
        v = self.vdp2()
        out = v[v.index("void vdp2VBlankOUT(void) {"):]
        call = out.index("  thimsyFastForwardFrame();\n")
        # Decided before the app's skip rules, which apply only without fast forward.
        self.assertLess(call, out.index("if (!thimsy_ff_active && pre_swap_frame_buffer == 0 && skipnextframe && cur_swap ){"))
        self.assertLess(call, out.index("if (!thimsy_ff_active && previous_skipped != 0 && skipnextframe != 0) {"))
        self.assertIn("   if (thimsy_ff_active)\n   {\n      // Thimsy: fast forward decides at the start of the next frame.\n"
                      "   }\n   else if ( skipnextframe == 0)\n", out)
        self.assertIn("#define THIMSY_FF_MAX_SKIPS 3\n", v)

    def test_fast_forward_presents_without_waiting_for_the_panel(self):
        y = self.yui()
        swap = y[y.index('extern "C" void YuiSwapBuffers(void)'):]
        self.assertIn("    thimsyApplySwapInterval();\n    eglSwapBuffers(g_Display, g_Surface);\n", swap)
        helper = y[y.index("static void thimsyApplySwapInterval(void)"):y.index('extern "C" void YuiSwapBuffers(void)')]
        self.assertIn("const int want = VDP2ThimsyFastForward() ? 0 : 1;", helper)
        self.assertIn("eglSwapInterval(g_Display, want);", helper)
        # A new surface (a window change) starts at EGL's default 1, so 0 is set again only if wanted.
        self.assertIn("if (g_Surface != s_thimsyIntervalSurface)\n    {\n        s_thimsyIntervalSurface = g_Surface;\n"
                      "        s_thimsyInterval = 1;", helper)
        self.assertIn('YUI_LOG("Thimsy: fast forward swap interval %d %s"', helper)

    def test_vulkan_present_mode_is_the_patch(self):
        """Vulkan presents before eglSwapInterval is reached; its present mode follows the frame limit
        mode, which 0009 sets on the render thread for a game at mode 0 (the VulkanPresent model)."""
        y = self.yui()
        swap = y[y.index('extern "C" void YuiSwapBuffers(void)'):]
        self.assertLess(swap.index("VIDVulkan::getInstance()->present();"), swap.index("thimsyApplySwapInterval();"))
        v = self.vdp2()
        frame = v[v.index("static void thimsyFastForwardFrame(void) {"):v.index("void frameSkipAndLimit()")]
        change = frame[frame.index("if (want != thimsy_ff_active) {"):frame.index("if (!thimsy_ff_active) return;")]
        self.assertIn("    if (thimsy_game_limit_mode == 0) {\n"
                      "      VideoSetSetting(VDP_SETTING_FRAMELIMIT_MODE, want ? 1 : 0);\n"
                      '      yprintf("Thimsy: fast forward video core present mode %s", want ? "mailbox" : "fifo");\n'
                      "    }\n", change)
        self.assertIn("static volatile int thimsy_game_limit_mode = 0;\n", v)
        setff = v[v.index("void VDP2ThimsySetFastForward("):v.index("int VDP2ThimsyFastForward(void)")]
        self.assertLess(setff.index("__sync_synchronize();"), setff.index("thimsy_ff_wanted = on;"))

    def test_vulkan_fast_forward_gets_mailbox_and_fifo_back(self):
        m = VulkanPresent()
        m.set_frame_limit(0)
        m.f6(1); m.frame()
        self.assertEqual(m.present, "mailbox")
        for _ in range(10):
            m.frame()
        self.assertEqual(m.rebuilds, 1, "one rebuild per change, none per frame")
        m.f6(0); m.frame()
        self.assertEqual(m.present, "fifo")
        self.assertEqual(m.rebuilds, 2)

    def test_vulkan_game_at_another_mode_keeps_its_mailbox(self):
        for mode in (1, 2):
            m = VulkanPresent()
            m.set_frame_limit(mode)
            rebuilds = m.rebuilds
            m.f6(1); m.frame(); m.f6(0); m.frame()
            self.assertEqual((m.present, m.core_mode, m.rebuilds), ("mailbox", mode, rebuilds), mode)

    def test_vulkan_settings_applied_during_fast_forward_end_at_the_games_mode(self):
        """The game's settings closed (VDP2SetFrameLimit on the app's thread) at every point of the
        render thread's transition: the present mode always ends as the game's mode says."""
        for new_mode in (0, 1, 2):
            for where in ("before_read", "between", "after_act"):
                m = VulkanPresent()
                m.set_frame_limit(0)
                m.f6(1)
                if where == "before_read":
                    m.set_frame_limit(new_mode); m.frame()
                elif where == "between":
                    m.render_read(); m.set_frame_limit(new_mode); m.render_act()
                else:
                    m.frame(); m.set_frame_limit(new_mode)
                for _ in range(3):
                    m.frame()
                want = "fifo" if new_mode == 0 else "mailbox"
                self.assertEqual((m.present, m.active), (want, 0), (new_mode, where))

    def test_every_way_out_ends_fast_forward_and_logs_it(self):
        y = self.yui()
        self.assertIn("YabauseRunnable_pause(JNIEnv *env)\n{\n    VDP2ThimsySetFastForward(0, \"pause\");\n", y)
        self.assertIn('VDP2ThimsySetFastForward(0, "window change");\n            g_msg = MSG_WINDOW_CHG;', y)
        self.assertIn('YUI_LOG("Releasing window");\n        VDP2ThimsySetFastForward(0, "window released");', y)
        self.assertIn('VDP2ThimsySetFastForward(0, "exit");\n        g_msg = MSG_RENDER_LOOP_EXIT;', y)
        v = self.vdp2()
        # The game's frame limit applied again (in-game settings closed, settings read, a game started).
        self.assertIn('void VDP2SetFrameLimit(int mode) {\n  thimsy_game_limit_mode = mode;\n'
                      '  VDP2ThimsySetFastForward(0, "frame limit set");\n', v)
        self.assertIn('yprintf("Thimsy: fast forward %s (%s)", on ? "on" : "off", why);', v)
        # Off: the skip state is cleared and the limiter starts its second from now (no catch-up burst).
        frame = v[v.index("static void thimsyFastForwardFrame(void) {"):v.index("void frameSkipAndLimit()")]
        off = frame[frame.index("if (!want) {"):frame.index("if (!thimsy_ff_active) return;")]
        for line in ("framecount = 0;", "onesecondticks = 0;", "lastticks = YabauseGetTicks();"):
            self.assertIn(line, off)
        for line in ("skipnextframe = 0;", "framestoskip = 0;", "previous_skipped = 0;"):
            self.assertIn(line, frame[:frame.index("if (!want) {")])

    def test_model_is_the_patch(self):
        """The Limiter and FastForward models above use the patch's expressions."""
        v = self.vdp2()
        self.assertIn("const s64 thimsyFrameTime = (s64)(yabsys.OneFrameTime >> frameLimitShift);", v)
        self.assertIn("if ((onesecondticks + diffticks) - targetTime > thimsyFrameTime * 4) {\n"
                      "      onesecondticks = targetTime - diffticks;", v)
        self.assertIn("if ( autoframeskipenab && (onesecondticks + diffticks) > targetTime + thimsyFrameTime )", v)
        self.assertIn("if (thimsy_ff_skips < THIMSY_FF_MAX_SKIPS && now - thimsy_ff_last_draw < (s64)yabsys.OneFrameTime) {\n"
                      "    skipnextframe = 1;\n    thimsy_ff_skips++;", v)
        self.assertIn("skipnextframe = 0;\n    thimsy_ff_skips = 0;\n    thimsy_ff_last_draw = now;", v)

    def test_full_speed_game_never_skips_whatever_the_vsync_phase(self):
        """A game emulating in 10 ms of its 16.7 ms frame, each present waiting for the 60 Hz panel's
        vsync: upstream skipped every other frame at some phases of the panel against the limiter's
        clock; with 0009 no phase skips."""
        upstream_skipped = False
        for phase in range(0, ONE_FRAME, 250):
            skips, _ = run_limiter(Limiter(patched=True), [10000] * 600, vsync_phase=phase)
            self.assertEqual(sum(skips), 0, phase)
            skips, _ = run_limiter(Limiter(patched=False), [10000] * 600, vsync_phase=phase)
            upstream_skipped = upstream_skipped or sum(skips) > 100
        self.assertTrue(upstream_skipped, "the case the fix is for")

    def test_one_slow_frame_among_fast_ones_does_not_skip(self):
        work = [10000] * 240
        work[90] = 25000
        self.assertEqual(sum(run_limiter(Limiter(patched=True), work)[0]), 0)
        self.assertGreater(sum(run_limiter(Limiter(patched=False), work)[0]), 0)

    def test_after_a_pause_the_game_is_paced_at_once_without_skips(self):
        """2 s in the app's menu after frame 40: upstream ran unthrottled (and skipping) to the second's
        end; 0009 forgets the paused time at once."""
        work, gaps = [5000] * 240, {40: 2000000}
        skips, times = run_limiter(Limiter(patched=True), work, gaps=gaps)
        self.assertEqual(sum(skips), 0)
        paced = [b - a for a, b in zip(times[41:59], times[42:60])]
        self.assertTrue(all(ONE_FRAME - 1100 <= d <= ONE_FRAME + 1100 for d in paced), paced)
        skips, times = run_limiter(Limiter(patched=False), work, gaps=gaps)
        self.assertGreater(sum(skips[41:60]), 0)
        self.assertLess(times[50] - times[45], 5 * ONE_FRAME // 2)

    def test_a_game_behind_by_more_than_a_frame_still_catches_up(self):
        skips, _ = run_limiter(Limiter(patched=True), [25000] * 240)
        self.assertGreater(sum(skips), 0)
        self.assertEqual(sum(run_limiter(Limiter(patched=True, frameskip=False), [25000] * 240)[0]), 0)

    def test_fast_forward_draw_pattern(self):
        """Emulating at 4 ms a frame (about 4x): 3 frames skipped, then one drawn (the cap); at 8 ms:
        2 skipped, the third drawn once a frame time has passed; never more than 3 in a row."""
        for work, pattern in ((2000, [True, True, True, False]), (4000, [True, True, True, False]),
                              (8000, [True, True, False]), (20000, [False])):
            ff, t, drawn = FastForward(), 1000000, []
            ff.last_draw = t - ONE_FRAME   # the frame before was drawn a frame time ago
            for _ in range(120):
                drawn.append(ff.frame(t))
                t += work
            self.assertEqual(drawn[1:1 + 4 * len(pattern)], (pattern * 4)[:4 * len(pattern)], work)
            run = longest = 0
            for skipped in drawn:
                run = run + 1 if skipped else 0
                longest = max(longest, run)
            self.assertLessEqual(longest, FF_MAX_SKIPS)

    def test_docs(self):
        hotkeys = util.slurp(os.path.join(util.ROOT, "HOTKEYS.md"), text=True)
        row = next(line for line in hotkeys.splitlines() if line.startswith("| YabaSanshiro 2"))
        self.assertIn("as fast as the CPU allows", row)
        self.assertIn(FF_PATCH, row)
        todo = util.slurp(os.path.join(util.ROOT, "TODO.md"), text=True)
        self.assertIn("(yabaff53, build 5", todo)
        self.assertIn("Thimsy: fast forward on (F6)", todo)
        self.assertIn("Vulkan", row)
        self.assertIn("video core present mode mailbox", todo)
        # Nano's Quick Menu freezes the app (cgroup freezer), it does not pause it: fast forward stays on.
        self.assertNotIn("Thimsy's Quick Menu or Home (\"pause\")", todo)
        self.assertIn("Quick Menu freezes", todo)


def write_standins(top):
    for rel, ls in FF_STANDINS.items():
        path = os.path.join(top, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write("".join(l + "\r\n" for l in ls).encode())
