"""tools/yabasanshiro2 (YabaSanshiro 2 from source in Docker) against the build mods/added-apps.txt installs.

tools/yabasanshiro2/build.sh pins the source distribution, its two submodules and the build number
(THIMSY_BUILD); YabaSanshiro 2's line in mods/added-apps.txt must be that build. These check the two
agree, check the pins and the patch series, and that the image installs what the build uses."""
import ast
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

from tests import util

TOOL = os.path.join(util.ROOT, "tools", "yabasanshiro2")
PATCHES = os.path.join(TOOL, "patches")
PACKAGE = "org.devmiyax.yabasanshioro2"
# By its full path: Windows finds its own bash.exe (WSL's) for the bare name, whatever PATH says.
BASH = shutil.which("bash") or "bash"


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
        # Build 8 (0012, THIMSY_BUILD=8) is in series but not yet
        # built/signed/mirrored, so added-apps pins exactly the complete
        # thimsy7 until the owner mirrors build 8; then this expectation
        # moves to thimsy8 with its real sha256 (no relaxed n/n-1 check).
        self.assertEqual(n, 8)
        self.assertEqual(file, f"YabaSanshiro2-{version}-thimsy7.apk")
        n = 7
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
        # padmerge56 phase 9: 0012 checked against the pinned source and in
        # the series as build 8 (owner 2026-12-20, Q13).
        self.assertEqual(names, sorted(f for f in os.listdir(PATCHES)
                                       if f != "series"))
        self.assertEqual(names[-1], "0012-players-follow-their-device.sh")
        self.assertEqual(len(names), len(set(names)))
        for i, name in enumerate(names, 1):
            self.assertTrue(name.startswith(f"{i:04d}-"), name)
            self.assertTrue(name.endswith((".patch", ".sh")), name)

    def test_build_sh_accepts_every_series_name(self):
        # build.sh refuses a series entry that is not NNNN-<slug>.patch/.sh before
        # applying anything; every name the real series lists must pass that
        # check (a slug may hold "_": 0002-memory-ww_check-... does), while
        # a path out of the folder still may not.
        self.assertIn("*[!a-z0-9_-]*", build_sh())
        self.assertNotIn("*[!a-z0-9-]*", build_sh())
        for name, _ in series():
            self.assertRegex(name, r"^\d{4}-[a-z0-9][a-z0-9_-]*\.(patch|sh)$", name)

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
        self.assertEqual([name for name, _ in series()][4:],
                         [self.PATCH, "0006-one-render-request-at-a-time.sh", "0007-game-code-from-the-file.sh",
                          "0008-center-on-a-square-screen.sh", "0009-fast-forward-as-fast-as-the-cpu.sh",
                          SHADER_PATCH, LIST_PATCH, "0012-players-follow-their-device.sh"])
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
            r = subprocess.run([BASH, script, top], capture_output=True, text=True)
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
            r = subprocess.run([BASH, script, top], capture_output=True, text=True)
            self.assertNotEqual(r.returncode, 0)
            with open(kt, "w", encoding="utf-8", newline="") as f:
                f.write("class Yabause {\r\n}\r\n")
            r = subprocess.run([BASH, script, top], capture_output=True, text=True)
            self.assertNotEqual(r.returncode, 0)
        finally:
            shutil.rmtree(top, ignore_errors=True)

    def test_0012_patch_applies_to_the_expected_shape_and_refuses_twice(self):
        """0012 on a stand-in Yabause.kt with every anchor it edits (CRLF, as
        the source), like 0005's test: the filter, the held-key release,
        the player-1 fallback attach, and the no-stored-device-present
        allow-through are all in the result; a second run and a file
        without the anchors are refused."""
        import shutil
        import subprocess
        import tempfile
        if not shutil.which("python3") or not shutil.which("bash"):
            self.skipTest("needs bash and python3")
        top = tempfile.mkdtemp(prefix="thimsy-yaba0012-")
        try:
            d = os.path.join(top, "yabause/src/android/app/src/main/java/org/uoyabause/android")
            os.makedirs(d)
            kt = os.path.join(d, "Yabause.kt")
            src = ("class Yabause {\r\n"
                   "    override fun onInputDeviceAdded(i: Int) {\r\n"
                   "        updateInputDevice()\r\n"
                   "    }\r\n"
                   "\r\n"
                   "    override fun onInputDeviceRemoved(i: Int) {\r\n"
                   "        updateInputDevice()\r\n"
                   "    }\r\n"
                   "\r\n"
                   "    override fun onInputDeviceChanged(i: Int) {}\r\n"
                   "\r\n"
                   "    override fun onGenericMotionEvent(event: MotionEvent): Boolean {\r\n"
                   "        return super.onGenericMotionEvent(event)\r\n"
                   "    }\r\n"
                   "\r\n"
                   "    override fun dispatchKeyEvent(event: KeyEvent): Boolean {\r\n"
                   "        val action = event.action\r\n"
                   "        val keyCode = event.keyCode\r\n"
                   "\r\n"
                   "        return super.dispatchKeyEvent(event)\r\n"
                   "    }\r\n"
                   "\r\n"
                   "    private var menuShowing = false\r\n"
                   "\r\n"
                   "    fun updateInputDevice() {\r\n"
                   "        if (padManager.getDeviceCount() > 0 && selInputdevice != \"-1\") {\r\n"
                   "            pad.show(false)\r\n"
                   "            Log.d(TAG, \"ScreenPad Disable\")\r\n"
                   "            padManager.setPlayer1InputDevice(selInputdevice)\r\n"
                   "            for (inputType in 0 until padManager.getDeviceCount()) {\r\n"
                   "                if (padManager.getId(inputType) == selInputdevice) {\r\n"
                   "                    navPadDevice.title = padManager.getName(inputType)\r\n"
                   "                }\r\n"
                   "            }\r\n"
                   "        }\r\n"
                   "    }\r\n"
                   "}\r\n")
            with open(kt, "w", encoding="utf-8", newline="") as f:
                f.write(src)
            script = os.path.join(PATCHES, "0012-players-follow-their-device.sh")
            r = subprocess.run([BASH, script, top], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)
            out = util.slurp(kt, text=True)
            with open(kt, "rb") as f:
                raw = f.read()
            self.assertNotIn(b"\n", raw.replace(b"\r\n", b""), "only CRLF line ends")
            # The filter is at the top of both dispatch paths, held
            # releases pass, and removal releases before re-attaching.
            self.assertLess(out.index("val thimsyHeld"), out.index("return super.dispatchKeyEvent(event)"))
            self.assertIn("if (!thimsyAllowInput(event.deviceId)) return true", out)
            self.assertLess(out.index("thimsyReleaseHeld(i)"), out.index("override fun onInputDeviceChanged"))
            self.assertIn("override fun onInputDeviceChanged(i: Int) {\n"
                          "        thimsyDescriptorsAt = 0", out)
            # No stored device connected: input is allowed through
            # (Controller Enable Off), and player 1 attaches to the
            # fallback pad without the preference being written.
            self.assertIn("!thimsyAnyStoredPresent", out)
            self.assertIn('pads.firstOrNull { it.name == "Thimsy Player 1" }', out)
            self.assertIn("val thimsyEffectiveP1 = thimsyFallbackP1(selInputdevice) ?: selInputdevice", out)
            self.assertIn("padManager.setPlayer1InputDevice(thimsyEffectiveP1)", out)
            self.assertNotIn("putString(\"pref_player1_inputdevice\"", out)
            # Helpers land before the menu state, as 0005's do.
            self.assertLess(out.index("private fun thimsyAllowInput"),
                            out.index("private var menuShowing = false"))
            # A second run refuses (already patched), and a file without
            # the anchors is refused.
            r = subprocess.run([BASH, script, top], capture_output=True, text=True)
            self.assertNotEqual(r.returncode, 0)
            with open(kt, "w", encoding="utf-8", newline="") as f:
                f.write("class Yabause {\r\n}\r\n")
            r = subprocess.run([BASH, script, top], capture_output=True, text=True)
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
            r = subprocess.run([BASH, script, top], capture_output=True, text=True)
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
            r = subprocess.run([BASH, script, top], capture_output=True, text=True)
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
                r = subprocess.run([BASH, os.path.join(PATCHES, name), top], capture_output=True, text=True)
                assert r.returncode == 0, (name, r.stderr)
            cls.raw = {}
            for rel in FF_STANDINS:
                with open(os.path.join(top, rel), "rb") as f:
                    cls.raw[rel] = f.read()
            cls.out = {rel: raw.decode().replace("\r\n", "\n") for rel, raw in cls.raw.items()}
            cls.second = subprocess.run([BASH, os.path.join(PATCHES, FF_PATCH), top], capture_output=True, text=True)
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
            r = subprocess.run([BASH, os.path.join(PATCHES, "0005-thimsy-hotkeys.sh"), top], capture_output=True)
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
                r = subprocess.run([BASH, os.path.join(PATCHES, FF_PATCH), top], capture_output=True, text=True)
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


SHADER_PATCH = "0010-custom-shader.sh"
SRC = "yabause/src/"
APP = SRC + "android/app/src/main/"

# Stand-ins with the lines 0010 anchors on, as the source (after 0001-0009) has them (CRLF).
SHADER_STANDINS = {
    SRC + "crt/crt_gl.c": [
        "#include \"../ygl.h\"",
        "#include \"crt_gl.h\"",
        "#include \"crt_layout.h\"",
        "#include \"crt_shaders.h\"",
        "",
        "static void crt_reset_state(void)",
        "{",
        "  crt_inner_internal = GL_RGBA16F;",
        "  crt_inner_type = GL_HALF_FLOAT;",
        "}",
        "",
        "void YglCrtDeInit(void)",
        "{",
        "  if (crt_src_fbo) glDeleteFramebuffers(1, &crt_src_fbo);",
        "  crt_reset_state();",
        "}",
        "",
        "int YglCrtUnavailable(int filter)",
        "{",
        "  const int shader = filter - AA_CRT_HYLLIAN;",
        "  return shader >= 0 && shader < CRT_SHADERS && crt_built[shader] < 0;",
        "}",
        "",
        "int YglCrtPresent(int filter, unsigned int src_tex, int src_w, int src_h, int field, int rotate,",
        "                  unsigned int target_fbo, int win_x, int win_y, int win_w, int win_h,",
        "                  int top)",
        "{",
        "  const int shader = filter - AA_CRT_HYLLIAN;",
        "  if (shader < 0 || shader >= CRT_SHADERS || src_w <= 0 || src_h <= 0 || win_w <= 0 || win_h <= 0)",
        "    return -1;",
        "  return 0;",
        "}",
    ],
    SRC + "crt/crt_gl.h": [
        "int YglCrtUnavailable(int filter);",
        "",
        "#ifdef __cplusplus",
        "}",
        "#endif",
    ],
    SRC + "ygl.h": [
        "typedef enum",
        "{",
        "  AA_NONE = 0,",
        "  AA_FXAA,",
        "  AA_SCANLINE_FILTER,",
        "  AA_BILNEAR_FILTER,",
        "  AA_CRT_HYLLIAN,",
        "  AA_CRT_LOTTES,",
        "  AA_CRT_NEWPIXIE,",
        "} AAMODE;",
        "",
        "#define YGL_IS_CRT_MODE(m) ((m) >= AA_CRT_HYLLIAN && (m) <= AA_CRT_NEWPIXIE)",
    ],
    SRC + "vulkan/CrtPresenter.cpp": [
        "bool CrtPresenter::unavailable(int filter) const {",
        "  const int shader = filter - AA_CRT_HYLLIAN;",
        "  return shader >= 0 && shader < kShaders && (p->shared < 0 || p->built[shader] < 0);",
        "}",
    ],
    SRC + "CMakeLists.txt": [
        "\tsh2cache.c",
        "\tcrt/crt_layout.c )",
        "\tadd_definitions(-DIMPROVED_SAVESTATES)",
    ],
    SRC + "android/jni/yui.cpp": [
        "extern \"C\"",
        "{",
        "    void",
        "    Java_org_uoyabause_android_YabauseRunnable_setFilter(JNIEnv *env, jobject obj, jint filter)",
        "    {",
        "        g_VideoFilter = filter;",
        "        SetVideoSetting(VDP_SETTING_FILTERMODE, g_VideoFilter);",
        "    }",
        "}",
    ],
    KT_DIR + "/YabauseRunnable.kt": [
        "        @JvmStatic",
        "        external fun setFilter(filter: Int)",
        "",
        "        @JvmStatic",
        "        external fun setVolume(volume: Int)",
    ],
    KT_DIR + "/Yabause.kt": [
        "class Yabause {",
        "    fun settingsClosed() {",
        "                    val filterSetting = gamePreference.getStringSafe(VideoFilter.KEY, VideoFilter.NONE).toInt()",
        "                    YabauseRunnable.setFilter(filterSetting)",
        "    }",
        "    private fun readPreferences() {",
        "        val ifilter =",
        "            gamePreference",
        "                .getStringSafe(VideoFilter.KEY, sharedPref.getStringSafe(VideoFilter.KEY, VideoFilter.NONE))",
        "                .toInt()",
        "        YabauseRunnable.setFilter(ifilter)",
        "    }",
        "}",
    ],
    KT_DIR + "/VideoFilter.kt": [
        "/**",
        " * values (ygl.h): 0 none, 1 FXAA, 2 scanline, 3 bilinear, 4 CRT Hyllian,",
        " * 5 CRT Lottes, 6 CRT NewPixie.",
        " */",
        "object VideoFilter {",
        "    const val KEY = \"pref_filter\"",
        "    const val NONE = \"0\"",
        "",
        "    private val VULKAN_VALUES = setOf(NONE, \"4\", \"5\", \"6\")",
        "}",
    ],
    KT_DIR + "/InGamePreference.kt": [
        "val IN_GAME_PREFS =",
        "    listOf(",
        "        InGamePref.Str(VideoFilter.KEY, VideoFilter.NONE),",
        "        InGamePref.Str(VideoCore.KEY, VideoCore.OPENGL),",
        "    )",
    ],
    APP + "res/values/arrays.xml": [
        "    <string-array name=\"entries_video_filte_list_preference\">",
        "        <item>@string/video_filter_crt_newpixie</item>",
        "    </string-array>",
        "    <string-array name=\"entryvalues_video_filte_list_preference\" translatable=\"false\">",
        "        <item>6</item>",
        "    </string-array>",
        "    <string-array name=\"entries_polygon_generation_type\" translatable=\"false\">",
        "    </string-array>",
    ],
    APP + "res/values/strings.xml": [
        "<resources>",
        "    <string name=\"video_filter_crt_newpixie\">CRT (NewPixie)</string>",
        "</resources>",
    ],
    APP + "res/xml/preferences.xml": [
        "        <ListPreference",
        "            android:key=\"pref_filter\"",
        "            android:entryValues=\"@array/entryvalues_video_filte_list_preference\"",
        "            android:defaultValue=\"0\" />",
    ],
    APP + "res/xml/in_game_preferences.xml": [
        "    <ListPreference",
        "        app:key=\"pref_filter\"",
        "        app:entryValues=\"@array/entryvalues_video_filte_list_preference\"",
        "        app:defaultValue=\"0\" />",
    ],
}
SHADER_NEW = [SRC + "crt/crt_preset.h", SRC + "crt/crt_preset.c",
              KT_DIR + "/ThimsyShaderPreference.kt"]


def write_shader_standins(top):
    for rel, ls in SHADER_STANDINS.items():
        path = os.path.join(top, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write("".join(l + "\r\n" for l in ls).encode())


class YabaSanshiro2CustomShader(util.TestCase):
    """0010 (owner 2026-12-16): a custom RetroArch shader or preset as a saved setting (global and per
    game), drawn by the OpenGL ES core with the CRT modes' machinery."""

    @classmethod
    def setUpClass(cls):
        import shutil
        import subprocess
        import tempfile
        cls.out = None
        if not shutil.which("python3") or not shutil.which("bash"):
            return
        cls.top = tempfile.mkdtemp(prefix="thimsy-yaba10-")
        write_shader_standins(cls.top)
        r = subprocess.run([BASH, os.path.join(PATCHES, SHADER_PATCH), cls.top], capture_output=True, text=True)
        assert r.returncode == 0, r.stderr
        cls.raw = {}
        for rel in list(SHADER_STANDINS) + SHADER_NEW:
            with open(os.path.join(cls.top, rel), "rb") as f:
                cls.raw[rel] = f.read()
        cls.out = {rel: raw.decode().replace("\r\n", "\n") for rel, raw in cls.raw.items()}
        cls.second = subprocess.run([BASH, os.path.join(PATCHES, SHADER_PATCH), cls.top], capture_output=True, text=True)

    @classmethod
    def tearDownClass(cls):
        import shutil
        if getattr(cls, "top", None):
            shutil.rmtree(cls.top, ignore_errors=True)

    def setUp(self):
        super().setUp()
        if self.out is None:
            self.skipTest("needs bash and python3")

    def kt(self, name):
        return self.out[KT_DIR + "/" + name]

    def test_only_crlf_and_a_second_run_refuses(self):
        for rel, raw in self.raw.items():
            self.assertNotIn(b"\n", raw.replace(b"\r\n", b""), rel)
        self.assertNotEqual(self.second.returncode, 0)
        self.assertIn("already patched", self.second.stderr)

    def test_a_source_not_as_expected_is_refused_and_left_alone(self):
        import shutil
        import subprocess
        import tempfile
        top = tempfile.mkdtemp(prefix="thimsy-yaba10b-")
        try:
            for rel, old in ((KT_DIR + "/Yabause.kt", b"        YabauseRunnable.setFilter(ifilter)"),
                             (SRC + "crt/crt_gl.c", b"  crt_reset_state();"),
                             (APP + "res/xml/in_game_preferences.xml", b"app:defaultValue=\"0\" />")):
                write_shader_standins(top)
                for new in SHADER_NEW:
                    if os.path.exists(os.path.join(top, new)):
                        os.remove(os.path.join(top, new))
                path = os.path.join(top, rel)
                with open(path, "rb") as f:
                    keep = f.read()
                with open(path, "wb") as f:
                    f.write(keep.replace(old, b"something else"))
                before = {r: open(os.path.join(top, r), "rb").read() for r in SHADER_STANDINS}
                r = subprocess.run([BASH, os.path.join(PATCHES, SHADER_PATCH), top], capture_output=True, text=True)
                self.assertNotEqual(r.returncode, 0, rel)
                self.assertIn("not the expected source", r.stderr, rel)
                for other in SHADER_STANDINS:
                    with open(os.path.join(top, other), "rb") as f:
                        self.assertEqual(f.read(), before[other], f"{other}: nothing written when {rel} is refused")
                for new in SHADER_NEW:
                    self.assertFalse(os.path.exists(os.path.join(top, new)), new)
        finally:
            shutil.rmtree(top, ignore_errors=True)

    def test_filter_value_is_the_aamode(self):
        """The app stores 7, the core's AA_CRT_CUSTOM (the eighth AAMODE), a CRT mode (rendered at the
        Saturn's own resolution, VIDOGLApplyEffectiveResolution); appended after NewPixie."""
        y = self.out[SRC + "ygl.h"]
        enum = y[y.index("{\n") + 2:y.index("} AAMODE;")]
        names = [l.strip().rstrip(",").split()[0] for l in enum.splitlines() if l.strip().startswith("AA_")]
        self.assertEqual(names.index("AA_CRT_CUSTOM"), 7)
        self.assertEqual(names[-2:], ["AA_CRT_NEWPIXIE", "AA_CRT_CUSTOM"])
        self.assertIn("#define YGL_IS_CRT_MODE(m) ((m) >= AA_CRT_HYLLIAN && (m) <= AA_CRT_CUSTOM)", y)
        arr = self.out[APP + "res/values/arrays.xml"]
        self.assertIn("<item>@string/video_filter_crt_newpixie</item>\n        <item>@string/video_filter_custom</item>", arr)
        self.assertIn("<item>6</item>\n        <item>7</item>\n    </string-array>", arr)
        vf = self.kt("VideoFilter.kt")
        self.assertIn('const val CUSTOM = "7"', vf)
        # The Vulkan core has no custom filter (and is not in Thimsy's build): not offered there.
        self.assertIn('private val VULKAN_VALUES = setOf(NONE, "4", "5", "6")', vf)
        self.assertIn('<string name="video_filter_custom" translatable="false">Custom shader</string>',
                      self.out[APP + "res/values/strings.xml"])

    def test_the_file_is_a_saved_setting_global_and_per_game(self):
        igp = self.kt("InGamePreference.kt")
        self.assertIn("InGamePref.Str(VideoFilter.KEY, VideoFilter.NONE),\n        InGamePref.Str(ThimsyShaderPreference.KEY, \"\"),", igp)
        for rel, ns in (("res/xml/preferences.xml", "android"), ("res/xml/in_game_preferences.xml", "app")):
            xml = self.out[APP + rel]
            block = xml[xml.index("<org.uoyabause.android.ThimsyShaderPreference"):]
            self.assertIn(f'{ns}:key="pref_custom_shader"', block)
            self.assertIn(f'{ns}:defaultValue="" />', block)
            self.assertLess(xml.index('key="pref_filter"'), xml.index("ThimsyShaderPreference"), rel)
        pref = self.kt("ThimsyShaderPreference.kt")
        self.assertIn('const val KEY = "pref_custom_shader"', pref)
        self.assertIn('const val FOLDER = "/storage/emulated/0/GammaShader"', pref)
        self.assertIn('setOf("glslp", "slangp", "glsl", "slang")', pref)
        self.assertIn(") : ListPreference(context, attrs) {", pref)
        # The current choice stays listed (and selectable) when it is not in the folder.
        self.assertIn("if (current.isNotEmpty() && current !in values) {", pref)

    def test_the_app_sends_the_file_before_the_filter(self):
        k = self.kt("Yabause.kt")
        closed = k[k.index("fun settingsClosed()"):k.index("private fun readPreferences()")]
        self.assertLess(closed.index("YabauseRunnable.setCustomShader(gamePreference.getStringSafe(ThimsyShaderPreference.KEY, \"\"))"),
                        closed.index("YabauseRunnable.setFilter(filterSetting)"))
        read = k[k.index("private fun readPreferences()"):]
        self.assertLess(read.index("YabauseRunnable.setCustomShader("), read.index("YabauseRunnable.setFilter(ifilter)"))
        self.assertIn("sharedPref.getStringSafe(ThimsyShaderPreference.KEY, \"\")", read)
        # The path goes as UTF-8 bytes: JNI's GetStringUTFChars is modified UTF-8 (wrong for emoji).
        self.assertIn("        @JvmStatic\n        fun setCustomShader(path: String) = "
                      "setCustomShaderPath(path.toByteArray(Charsets.UTF_8))\n\n"
                      "        @JvmStatic\n        external fun setCustomShaderPath(path: ByteArray)",
                      self.kt("YabauseRunnable.kt"))
        yui = self.out[SRC + "android/jni/yui.cpp"]
        self.assertIn("Java_org_uoyabause_android_YabauseRunnable_setCustomShaderPath(JNIEnv *env, jobject obj, jbyteArray path)", yui)
        self.assertIn("env->GetByteArrayRegion(path, 0, n, reinterpret_cast<jbyte *>(p));\n        p[n] = 0;\n"
                      "        YglCrtSetCustomPath(p);", yui)
        self.assertNotIn("env->GetStringUTFChars", yui)
        self.assertIn("void YglCrtSetCustomPath(const char* path);", self.out[SRC + "crt/crt_gl.h"])
        self.assertIn("\tcrt/crt_layout.c\n\tcrt/crt_preset.c )", self.out[SRC + "CMakeLists.txt"])

    def test_no_cost_when_off_and_no_lookups_per_frame(self):
        """The custom code runs only for AA_CRT_CUSTOM (YglCrtPresent's first test after its locals);
        with it on, a frame sets uniforms from the list made at build: no name lookups at all, the
        copy pass's two included (found in crt_custom_load)."""
        g = self.out[SRC + "crt/crt_gl.c"]
        present = g[g.index("int YglCrtPresent("):g.index(" * Thimsy (patch 0010)")]
        self.assertIn("  if (filter == AA_CRT_CUSTOM)\n    return crt_custom_present(", present)
        self.assertEqual(g.count("crt_custom_present("), 3)   # the prototype, the call, the definition
        frame = g[g.rindex("static int crt_custom_present(GLuint src_tex"):]   # the definition, not the prototype
        frame = frame[frame.index("{"):]
        self.assertNotIn("glGetUniformLocation(", frame)
        self.assertNotIn("glGetAttribLocation(", frame)
        self.assertIn("glUniform1i(crt_ccut_img, 0);", frame)
        self.assertIn("glUniform4iv(crt_ccut_cut, 1, cut);", frame)
        load = g[g.index("static void crt_custom_load(void)"):g.index("static void crt_custom_size(")]
        self.assertIn('crt_ccut_img = glGetUniformLocation(crt_cut_prog, "u_img");', load)
        self.assertIn('crt_ccut_cut = glGetUniformLocation(crt_cut_prog, "u_cut");', load)
        self.assertIn("crt_ccut_img = crt_ccut_cut = -1;", g)   # forgotten with the context
        self.assertNotIn("glGetActiveUniform", frame)
        self.assertNotIn("CrtPresetLoad", frame)
        self.assertNotIn("CrtPresetPrefix", frame)
        self.assertNotIn("glGetStringi", frame)
        self.assertIn("if (crt_custom_loaded != crt_custom_gen) crt_custom_load();", frame)
        # Unavailable only for the file that failed: a new choice is tried again.
        self.assertIn("return crt_custom_built < 0 && crt_custom_loaded == crt_custom_gen;", g)
        self.assertIn("  if (filter == AA_CRT_CUSTOM) return crt_custom_unavailable();", g)
        # The GL objects go with the context, like the CRT modes'.
        self.assertIn("  crt_inner_type = GL_HALF_FLOAT;\n  crt_custom_forget();\n}", g)
        self.assertIn("  crt_custom_free_gl();\n  crt_reset_state();", g)

    def test_refusals_are_logged_and_fall_back(self):
        g = self.out[SRC + "crt/crt_gl.c"]
        for text in ("refused: %s; the plain picture is shown",
                     "which this app does not give",
                     "does not compile: %s",
                     "target cannot be made"):
            self.assertIn(text, g)
        self.assertGreaterEqual(g.count("crt_custom_built = -1;"), 6)
        # A path too long for the core is refused as such, not cut and then "cannot open".
        self.assertIn("crt_custom_too_long = n >= sizeof(crt_custom_path);", g)
        self.assertIn("the path is too long (%d characters or more)", g)

    def test_the_file_is_read_again_each_time_the_app_sends_it(self):
        """A file edited or replaced under the same name is picked up when a game starts or its
        settings close (no "same path: keep" shortcut, which also read crt_custom_built off the
        render thread)."""
        g = self.out[SRC + "crt/crt_gl.c"]
        setter = g[g.index("void YglCrtSetCustomPath(const char* path)"):g.index("static int crt_custom_has_implicit(void)")]
        self.assertNotIn("strcmp", setter)
        self.assertNotIn("crt_custom_built", setter)
        self.assertIn("  crt_custom_gen++;\n  pthread_mutex_unlock(&crt_custom_mtx);", setter)

    def test_vulkan_core_reports_the_custom_filter_unavailable(self):
        """Not in Thimsy's build, but should a stored 7 reach the Vulkan core it gets the normal
        resolution and output instead of a native-resolution blit every frame."""
        vk = self.out[SRC + "vulkan/CrtPresenter.cpp"]
        self.assertIn("  const int shader = filter - AA_CRT_HYLLIAN;\n"
                      "  // Thimsy (0010): the custom shader (AA_CRT_CUSTOM) is drawn by the OpenGL core only\n"
                      "  if (shader >= kShaders) return true;\n"
                      "  return shader >= 0 && shader < kShaders", vk)

    def test_targets_bool_uniforms_and_limits(self):
        g = self.out[SRC + "crt/crt_gl.c"]
        targets = g[g.index("static int crt_custom_targets("):g.rindex("static int crt_custom_present(GLuint src_tex")]
        # RGBA8 unless the pass asks for a float framebuffer (as RetroArch); half float only then.
        self.assertIn("    if (ps->float_fb) {\n", targets)
        self.assertIn("} else if (!crt_target(&s->tex[k], &s->fbo[k], GL_RGBA8, GL_UNSIGNED_BYTE, w, h)) {", targets)
        self.assertEqual(targets.count("crt_inner_target("), 1)
        self.assertIn("  else if (u->type == GL_BOOL) glUniform1i(u->loc, v != 0.0f);", g)
        self.assertIn("#define CRT_CUSTOM_MAX_UNI 256", g)
        self.assertIn("#define CRT_PRESET_MAX_PARAMS 256", self.out[SRC + "crt/crt_preset.h"])

    def test_int_float_mixing_where_the_gpu_allows_it(self):
        """GLSL ES 3.00 has no int-to-float conversion; slang (Vulkan GLSL) has. Where the GPU has
        GL_EXT_shader_implicit_conversions the passes compile as 3.10 with it on (checked once per
        build, not per frame); the built line and a compile failure say which."""
        g = self.out[SRC + "crt/crt_gl.c"]
        self.assertIn('if (e && !strcmp(e, "GL_EXT_shader_implicit_conversions")) return 1;', g)
        self.assertIn("glGetIntegerv(GL_NUM_EXTENSIONS, &n);", g)
        load = g[g.index("static void crt_custom_load(void)"):g.index("static void crt_custom_size(")]
        self.assertIn("crt_custom_implicit = crt_custom_has_implicit();", load)
        self.assertIn("char* prefix = CrtPresetPrefix(ps, 1, crt_custom_implicit);", g)
        self.assertIn("int/float mixing %s", g)
        self.assertIn("so a slang shader \"\n", g)
        # The custom passes no longer use the built-in shaders' #version prefix.
        custom = g[g.index(" * Thimsy (patch 0010)"):]
        self.assertNotIn("crt_version", custom)

    def test_shader_list_is_read_off_the_main_thread_and_sorted_before_the_cap(self):
        pref = self.kt("ThimsyShaderPreference.kt")
        lst = pref[pref.index("fun list(root: File)"):pref.index("fun label(")]
        self.assertLess(lst.index(".sortedWith("), lst.index(".take(MAX_FILES)"))
        scan = pref[pref.index("private fun scan()"):pref.index("override fun onAttached()")]
        self.assertIn('thread(name = "ThimsyShaderList", isDaemon = true) {', scan)
        self.assertIn("Handler(Looper.getMainLooper()).post {", scan)
        refresh = pref[pref.index("private fun refresh()"):pref.index("private fun scan()")]
        self.assertNotIn("list(", refresh)   # the walk is only in scan()
        self.assertEqual(pref.count("list(File(FOLDER))"), 1)

    def build_preset_test(self):
        import shutil
        import subprocess
        gcc = shutil.which("gcc")
        if not gcc:
            if os.environ.get("CI"):
                self.fail("no gcc: nothing compiles the patches' C")
            self.skipTest("needs gcc")
        crt = os.path.join(self.top, SRC, "crt")
        exe = self.path("test_preset")
        if os.path.exists(exe):
            return exe
        driver = self.write("test_preset.c", PRESET_TEST_C)
        # -Wno-restrict: gcc 11 at -O1 warns falsely on match_varyings' two snprintf calls between fields of
        # one struct (the NDK's clang builds the app; review53).
        base = [gcc, "-std=c99", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror", "-Wno-restrict", "-O1",
                "-g", "-I", crt,
                os.path.join(crt, "crt_preset.c"), driver, "-o", exe]
        r = subprocess.run(base[:1] + ["-fsanitize=address,undefined"] + base[1:], capture_output=True, text=True)
        if r.returncode != 0 and not os.environ.get("CI") and any(
                w in r.stderr for w in ("sanitize", "libasan", "libubsan")):
            r = subprocess.run(base, capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        return exe

    def test_preset_parser_compiled_on_the_host(self):
        """crt/crt_preset.c as the patch writes it, compiled with gcc and run on concrete cases."""
        import subprocess
        exe = self.build_preset_test()
        os.makedirs(self.path("fx"))
        r = subprocess.run([exe, self.path("fx")], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("OK (0 failures)", r.stdout)

    def test_converted_shaders_compile_with_glslang(self):
        """The converted vertex and fragment shaders, with CrtPresetPrefix in front, as the Cube
        compiles them (GLSL ES 3.00, and 3.10 with GL_EXT_shader_implicit_conversions), through
        Khronos' glslangValidator: stock-style RetroArch layouts (comments with ';' and '}' in a
        uniform block, a member named like a function, a local named like a member, varyings named
        differently per stage, an #extension line, a legacy .glsl, #include, a 3-pass preset)."""
        import shutil
        import subprocess
        validator = os.environ.get("THIMSY_GLSLANG") or shutil.which("glslangValidator")
        if not validator and os.path.exists("/root/yshader/glslangValidator"):
            validator = "/root/yshader/glslangValidator"
        if not validator:
            if os.environ.get("CI"):
                self.fail("glslangValidator is missing: scripts/ci_host_libraries.sh installs glslang-tools")
            self.skipTest("needs glslangValidator (THIMSY_GLSLANG or on PATH)")
        exe = self.build_preset_test()
        fx = self.path("fxg")
        os.makedirs(fx)
        r = subprocess.run([exe, fx], capture_output=True, text=True, timeout=120)   # writes the fixtures
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

        def compile_all(rel, implicit):
            out = self.path("glsl-" + rel.replace("/", "_") + "-" + str(implicit))
            d = subprocess.run([exe, "--dump", os.path.join(fx, rel), out, str(implicit)],
                               capture_output=True, text=True, timeout=60)
            self.assertEqual(d.returncode, 0, rel + ": " + d.stdout + d.stderr)
            npasses = int(d.stdout.split()[0])
            errors = []
            for i in range(npasses):
                for stage in ("vert", "frag"):
                    f = f"{out}.{i}.{stage}"
                    v = subprocess.run([validator, f], capture_output=True, text=True, timeout=60)
                    if v.returncode != 0:
                        errors.append(f"{rel} pass {i} {stage}: {v.stdout}{v.stderr}")
            return npasses, errors

        for rel, passes in (("legacy.glsl", 1), ("a.slang", 1), ("multi/crt.slangp", 3), ("comments.slang", 1),
                            ("clash.slang", 1), ("vary.slang", 1), ("glob.slang", 1)):
            for implicit in (0, 1):
                n, errors = compile_all(rel, implicit)
                self.assertEqual(n, passes, rel)
                self.assertEqual(errors, [], f"{rel} (implicit {implicit})")
        # int mixed with float (a loop to a float parameter, 1 - x, FrameCount % 2): 3.10 with the
        # extension compiles it; plain 3.00 does not (refused on a GPU without the extension).
        n, errors = compile_all("implicit.slang", 1)
        self.assertEqual(errors, [])
        n, errors = compile_all("implicit.slang", 0)
        self.assertTrue(errors)
        self.assertRegex("".join(errors), "no operation|wrong operand")

    def test_docs(self):
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        sec = readme[readme.index("YabaSanshiro 2 (package `org.devmiyax.yabasanshioro2`"):]
        sec = sec[:sec.index("\n\nThe [MaliSX2]")]
        for text in ("Custom shader", "/storage/emulated/0/GammaShader", ".slangp", "per game",
                     "Thimsy: custom shader", "GL_EXT_shader_implicit_conversions", "at most 2000"):
            self.assertIn(text, sec)
        todo = util.slurp(os.path.join(util.ROOT, "TODO.md"), text=True)
        self.assertIn("(yabashader53, build 6", todo)
        self.assertIn("Thimsy: custom shader", todo)
        self.assertIn("int/float mixing on: GL_EXT_shader_implicit_conversions", todo)
        decisions = util.slurp(os.path.join(util.ROOT, "OWNER_DECISIONS_45.md"), text=True)
        self.assertIn("### yabashader53-2: how .slang shaders become OpenGL ES", decisions)
        self.assertIn(SHADER_PATCH, util.slurp(os.path.join(PATCHES, "series"), text=True))
        self.assertGreaterEqual(int(var("THIMSY_BUILD")), 6)


# The host test of crt/crt_preset.c (0010): makes its fixtures in the folder it is given.
PRESET_TEST_C = r'''/* Host test of crt_preset.c (Thimsy patch 0010). usage: test_preset <empty folder> */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "crt_preset.h"

static int failures;
static char dir[512];

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static const char* at(const char* rel)
{
  static char buf[4][1024];
  static int k;
  k = (k + 1) & 3;
  snprintf(buf[k], sizeof(buf[k]), "%s/%s", dir, rel);
  return buf[k];
}

static void put(const char* rel, const char* text)
{
  FILE* f = fopen(at(rel), "wb");
  if (!f) { printf("cannot write %s\n", at(rel)); exit(2); }
  fputs(text, f);
  fclose(f);
}

static float param(const CrtPreset* p, const char* name)
{
  int i;
  for (i = 0; i < p->nparams; i++)
    if (!strcmp(p->param[i].name, name)) return p->param[i].value;
  return -999.0f;
}

static const char kGlsl[] =
    "#version 130\r\n"
    "#pragma parameter SHARP \"Sharpness\" 0.5 0.0 1.0 0.1\r\n"
    "#if defined(VERTEX)\r\n"
    "uniform mat4 MVPMatrix;\r\n"
    "void main() { gl_Position = MVPMatrix * VertexCoord; }\r\n"
    "#elif defined(FRAGMENT)\r\n"
    "uniform sampler2D Texture;\r\n"
    "#ifdef PARAMETER_UNIFORM\r\n"
    "uniform COMPAT_PRECISION float SHARP;\r\n"
    "#endif\r\n"
    "vec2 half_px = vec2(0.5) / vec2(SHARP);\r\n"
    "const vec2 k = vec2(1.0, 2.0);\r\n"
    "vec2 table = vec2(1.0, 2.0);\r\n"
    "void main() {\r\n"
    "float local = SHARP * 2.0;\r\n"
    "FragColor = texture(Texture, TEX0.xy);\r\n"
    "}\r\n"
    "#endif\r\n";

static const char kSlangA[] =
    "#version 450\n"
    "#pragma name First\n"
    "#pragma format R16G16B16A16_SFLOAT\n"
    "#pragma parameter GLOW \"Glow\" 0.25 0.0 1.0 0.05\n"
    "#pragma parameter SHARED \"Shared\" 1.0 0.0 2.0 0.1\n"
    "layout(push_constant) uniform Push\n"
    "{\n"
    "   vec4 SourceSize;\n"
    "   uint FrameCount;\n"
    "   float GLOW;\n"
    "} params;\n"
    "layout(std140, set = 0, binding = 0) uniform UBO\n"
    "{\n"
    "   mat4 MVP;\n"
    "   vec4 OutputSize;\n"
    "} global;\n"
    "float glow_x2 = params.GLOW * 2.0;\n"
    "#define gl_FragCoord (vTexCoord * global.OutputSize.xy)\n"
    "#pragma stage vertex\n"
    "layout(location = 0) in vec4 Position;\n"
    "layout(location = 1) in vec2 TexCoord;\n"
    "layout(location = 0) out vec2 vTexCoord;\n"
    "void main() { gl_Position = global.MVP * Position; vTexCoord = TexCoord; }\n"
    "#pragma stage fragment\n"
    "layout(location = 0) in vec2 vTexCoord;\n"
    "layout(location = 0) out vec4 FragColor;\n"
    "layout(set = 0, binding = 2) uniform sampler2D Source;\n"
    "#include \"inc/common.inc\"\n"
    "void main() { float t = mod(params.FrameCount, 640) * 2 + mod(params.FrameCount, 8.0);\n"
    "  FragColor = texture(Source, vTexCoord) * params.GLOW * float(params.FrameCount) * t + gl_FragCoord.x; }\n";

static const char kSlangB[] =
    "#version 450\n"
    "#pragma parameter SHARED \"Shared again\" 7.0 0.0 9.0 1.0\n"
    "#pragma parameter MASK \"Mask\" 0.3 0.0 1.0 0.1\n"
    "layout(push_constant) uniform Push { vec4 SourceSize; float MASK; float SHARED; } params;\n"
    "layout(std140, set = 0, binding = 0) uniform UBO { mat4 MVP; } global;\n"
    "#pragma stage vertex\n"
    "layout(location = 0) in vec4 Position;\n"
    "layout(location = 1) in vec2 TexCoord;\n"
    "layout(location = 0) out vec2 vTexCoord;\n"
    "void main() { gl_Position = global.MVP * Position; vTexCoord = TexCoord; }\n"
    "#pragma stage fragment\n"
    "layout(location = 0) in vec2 vTexCoord;\n"
    "layout(location = 0) out vec4 FragColor;\n"
    "layout(set = 0, binding = 2) uniform sampler2D Source;\n"
    "layout(set = 0, binding = 3) uniform sampler2D First;\n"
    "layout(set = 0, binding = 4) uniform sampler2D PassFeedback0;\n"
    "void main() { FragColor = texture(Source, vTexCoord) + texture(First, vTexCoord) * params.MASK; }\n";

static void test_single_glsl(void)
{
  char err[512];
  CrtPreset* p;
  put("one.glsl", kGlsl);
  p = CrtPresetLoad(at("one.glsl"), err, sizeof(err));
  CHECK(p != NULL);
  if (!p) { printf("  err: %s\n", err); return; }
  CHECK(p->npasses == 1);
  CHECK(p->pass[0].slang == 0);
  CHECK(p->pass[0].filter == 0);
  CHECK(!strncmp(p->pass[0].vs, "#define PARAMETER_UNIFORM\n#define VERTEX\n", 41));
  CHECK(!strncmp(p->pass[0].fs, "#define PARAMETER_UNIFORM\n#define FRAGMENT\n", 43));
  CHECK(strstr(p->pass[0].vs, "#version") == NULL);
  CHECK(strstr(p->pass[0].fs, "#pragma parameter") == NULL);
  CHECK(strchr(p->pass[0].fs, '\r') == NULL);
  /* a global read from a uniform becomes a #define; constant ones and locals stay */
  CHECK(strstr(p->pass[0].fs, "#define half_px (vec2(0.5) / vec2(SHARP))\n") != NULL);
  CHECK(strstr(p->pass[0].fs, "const vec2 k = vec2(1.0, 2.0);") != NULL);
  CHECK(strstr(p->pass[0].fs, "vec2 table = vec2(1.0, 2.0);") != NULL);
  CHECK(strstr(p->pass[0].fs, "float local = SHARP * 2.0;") != NULL);
  CHECK(p->nparams == 1 && param(p, "SHARP") == 0.5f);
  CHECK(p->notes[0] == 0);
  {
    int w, h;
    CrtPresetPassSize(p, 0, 320, 224, 720, 540, &w, &h);
    CHECK(w == 720 && h == 540);
  }
  CrtPresetFree(p);
}

static void test_single_slang(void)
{
  char err[512];
  CrtPreset* p;
  mkdir(at("inc"), 0755);
  put("inc/common.inc", "vec3 crt_helper(vec3 c) { return c * c; }\n");
  put("a.slang", kSlangA);
  p = CrtPresetLoad(at("a.slang"), err, sizeof(err));
  CHECK(p != NULL);
  if (!p) { printf("  err: %s\n", err); return; }
  CHECK(p->pass[0].slang == 1);
  CHECK(!strcmp(p->pass[0].alias, "First"));
  CHECK(p->pass[0].float_fb == 1);
  /* blocks to plain uniforms, uint as float, instance prefixes and layouts gone */
  CHECK(strstr(p->pass[0].vs, "uniform vec4 SourceSize;\n") != NULL);
  CHECK(strstr(p->pass[0].vs, "uniform float FrameCount;\n") != NULL);
  CHECK(strstr(p->pass[0].vs, "uniform mat4 MVP;\n") != NULL);
  CHECK(strstr(p->pass[0].vs, "gl_Position = MVP * Position;") != NULL);
  CHECK(strstr(p->pass[0].vs, "in vec4 Position;") != NULL);
  CHECK(strstr(p->pass[0].vs, "layout") == NULL);
  CHECK(strstr(p->pass[0].vs, "params.") == NULL && strstr(p->pass[0].vs, "global.") == NULL);
  CHECK(strstr(p->pass[0].vs, "FragColor") == NULL);   /* the fragment stage is not in the vertex one */
  CHECK(strstr(p->pass[0].fs, "uniform sampler2D Source;") != NULL);
  CHECK(strstr(p->pass[0].fs, "out vec4 FragColor;") != NULL);
  CHECK(strstr(p->pass[0].fs, "crt_helper") != NULL);   /* #include, relative to the file */
  CHECK(strstr(p->pass[0].fs, "#define glow_x2 (GLOW * 2.0)") != NULL);
  CHECK(strstr(p->pass[0].fs, "#define crt_FragCoord (vTexCoord * OutputSize.xy)") != NULL);
  CHECK(strstr(p->pass[0].fs, "+ crt_FragCoord.x;") != NULL);
  /* GLSL ES: no int next to the float FrameCount */
  CHECK(strstr(p->pass[0].fs, "float t = mod(FrameCount, 640.0) * 2.0 + mod(FrameCount, 8.0);") != NULL);
  CHECK(strstr(p->pass[0].fs, "#pragma") == NULL && strstr(p->pass[0].fs, "#version") == NULL);
  CHECK(param(p, "GLOW") == 0.25f && param(p, "SHARED") == 1.0f);
  CrtPresetFree(p);
}

static void test_multi_pass(void)
{
  char err[512];
  CrtPreset* p;
  int w, h, k, idx;
  mkdir(at("multi"), 0755);
  mkdir(at("multi/shaders"), 0755);
  put("multi/shaders/a.slang", kSlangA);
  mkdir(at("multi/shaders/inc"), 0755);
  put("multi/shaders/inc/common.inc", "vec3 crt_helper(vec3 c) { return c; }\n");
  put("multi/shaders/b.slang", kSlangB);
  put("multi/shaders/c.slang", kSlangB);
  put("multi/crt.slangp",
      "# a comment line\r\n"
      "shaders = \"3\"\r\n"
      "\r\n"
      "shader0 = \"shaders/a.slang\"   # trailing comment\r\n"
      "filter_linear0 = true\r\n"
      "scale_type0 = source\r\n"
      "scale0 = 2.0\r\n"
      "wrap_mode0 = \"mirrored_repeat\"\r\n"
      "frame_count_mod0 = 2\r\n"
      "shader1 = shaders\\b.slang\r\n"
      "filter_linear1 = false\r\n"
      "scale_type_x1 = viewport\r\n"
      "scale_x1 = 0.5\r\n"
      "scale_type_y1 = absolute\r\n"
      "scale_y1 = 100\r\n"
      "alias1 = \"Second\"\r\n"
      "shader2 = shaders/c.slang\r\n"
      "scale_type2 = source\r\n"
      "parameters = \"GLOW;MASK;NOPE\"\r\n"
      "GLOW = 0.75\r\n"
      "MASK = \"0.9\"\r\n");
  p = CrtPresetLoad(at("multi/crt.slangp"), err, sizeof(err));
  CHECK(p != NULL);
  if (!p) { printf("  err: %s\n", err); return; }
  CHECK(p->npasses == 3);
  CHECK(!strcmp(p->pass[0].path, at("multi/shaders/a.slang")));
  CHECK(!strcmp(p->pass[1].path, at("multi/shaders/b.slang")));   /* Windows separator */
  CHECK(p->pass[0].filter == 1 && p->pass[1].filter == 0 && p->pass[2].filter == 0);
  CHECK(p->pass[0].wrap == CRT_WRAP_MIRRORED && p->pass[1].wrap == CRT_WRAP_EDGE);
  CHECK(p->pass[0].frame_count_mod == 2);
  CHECK(!strcmp(p->pass[0].alias, "First"));    /* #pragma name */
  CHECK(!strcmp(p->pass[1].alias, "Second"));   /* aliasN */
  /* parameters: first declaration's default, preset overrides */
  CHECK(param(p, "GLOW") == 0.75f);
  CHECK(param(p, "MASK") == 0.9f);
  CHECK(param(p, "SHARED") == 1.0f);
  CHECK(strstr(p->notes, "NOPE") != NULL);
  CHECK(strstr(p->notes, "last pass") != NULL);
  /* sizes: source x2, then viewport x0.5 by absolute 100, then the picture */
  CrtPresetPassSize(p, 0, 320, 224, 720, 540, &w, &h);
  CHECK(w == 640 && h == 448);
  CrtPresetPassSize(p, 1, 640, 448, 720, 540, &w, &h);
  CHECK(w == 360 && h == 100);
  CrtPresetPassSize(p, 2, 360, 100, 720, 540, &w, &h);
  CHECK(w == 720 && h == 540);
  /* uniforms by RetroArch's names */
  CHECK(CrtPresetUniform(p, 1, "Source", 1, &idx) == CRT_U_TEX_SOURCE);
  CHECK(CrtPresetUniform(p, 1, "First", 1, &idx) == CRT_U_TEX_PASS && idx == 0);
  CHECK(CrtPresetUniform(p, 2, "Second", 1, &idx) == CRT_U_TEX_PASS && idx == 1);
  CHECK(CrtPresetUniform(p, 1, "Second", 1, &idx) == CRT_U_UNSUPPORTED);   /* its own output */
  CHECK(CrtPresetUniform(p, 1, "PassFeedback0", 1, &idx) == CRT_U_TEX_FEEDBACK && idx == 0);
  CHECK(CrtPresetUniform(p, 0, "SecondFeedback", 1, &idx) == CRT_U_TEX_FEEDBACK && idx == 1);
  CHECK(CrtPresetUniform(p, 1, "PassFeedback2", 1, &idx) == CRT_U_UNSUPPORTED);   /* the last pass */
  CHECK(CrtPresetUniform(p, 2, "PassOutput1", 1, &idx) == CRT_U_TEX_PASS && idx == 1);
  CHECK(CrtPresetUniform(p, 2, "OriginalHistory1", 1, &idx) == CRT_U_UNSUPPORTED);
  CHECK(CrtPresetUniform(p, 2, "OriginalHistory0", 1, &idx) == CRT_U_TEX_ORIGINAL);
  CHECK(CrtPresetUniform(p, 2, "SomeLut", 1, &idx) == CRT_U_UNSUPPORTED);
  CHECK(CrtPresetUniform(p, 2, "SecondSize", 0, &idx) == CRT_U_SIZE_PASS && idx == 1);
  CHECK(CrtPresetUniform(p, 2, "PassOutputSize0", 0, &idx) == CRT_U_SIZE_PASS && idx == 0);
  CHECK(CrtPresetUniform(p, 2, "FinalViewportSize", 0, &idx) == CRT_U_SIZE_FINAL);
  CHECK(CrtPresetUniform(p, 0, "FrameCount", 0, &idx) == CRT_U_FRAMECOUNT);
  CHECK(CrtPresetUniform(p, 0, "MVP", 0, &idx) == CRT_U_MVP);
  CHECK(CrtPresetUniform(p, 0, "MASK", 0, &idx) == CRT_U_PARAM && !strcmp(p->param[idx].name, "MASK"));
  CHECK(CrtPresetUniform(p, 0, "Whatever", 0, &idx) == CRT_U_UNKNOWN);
  /* RetroArch GLSL names */
  CHECK(CrtPresetUniform(p, 1, "Texture", 1, &idx) == CRT_U_TEX_SOURCE);
  CHECK(CrtPresetUniform(p, 0, "OrigTexture", 1, &idx) == CRT_U_TEX_ORIGINAL);
  CHECK(CrtPresetUniform(p, 2, "Pass1Texture", 1, &idx) == CRT_U_TEX_PASS && idx == 0);
  CHECK(CrtPresetUniform(p, 2, "PassPrev2Texture", 1, &idx) == CRT_U_TEX_PASS && idx == 0);
  CHECK(CrtPresetUniform(p, 1, "PassPrev2Texture", 1, &idx) == CRT_U_TEX_ORIGINAL);
  CHECK(CrtPresetUniform(p, 1, "PrevTexture", 1, &idx) == CRT_U_UNSUPPORTED);
  CHECK(CrtPresetUniform(p, 1, "TextureSize", 0, &idx) == CRT_U_SIZE_SOURCE);
  CHECK(CrtPresetUniform(p, 2, "PassPrev1TextureSize", 0, &idx) == CRT_U_SIZE_PASS && idx == 1);
  CHECK(CrtPresetUniform(p, 0, "MVPMatrix", 0, &idx) == CRT_U_MVP);
  CHECK(CrtPresetUniform(p, 0, "FrameDirection", 0, &idx) == CRT_U_FRAMEDIRECTION);
  CHECK(CrtPresetUniform(p, 0, "MVPMatrix[0]", 0, &idx) == CRT_U_MVP);
  for (k = 0; k < 3; k++) CHECK(p->pass[k].vs && p->pass[k].fs);
  CrtPresetFree(p);
}

static void test_reference(void)
{
  char err[512];
  CrtPreset* p;
  mkdir(at("ref"), 0755);
  put("ref/mine.slangp", "#reference \"../multi/crt.slangp\"\nMASK = 0.1\nscale0 = 3.0\n");
  p = CrtPresetLoad(at("ref/mine.slangp"), err, sizeof(err));
  CHECK(p != NULL);
  if (!p) { printf("  err: %s\n", err); return; }
  CHECK(p->npasses == 3);
  CHECK(!strcmp(p->pass[0].path, at("ref/../multi/shaders/a.slang")));   /* relative to the preset that names it */
  CHECK(param(p, "MASK") == 0.1f && param(p, "GLOW") == 0.75f);
  CHECK(p->pass[0].scale_x == 3.0f);
  CrtPresetFree(p);
}

static void refused(const char* rel, const char* why)
{
  char err[512];
  CrtPreset* p = CrtPresetLoad(at(rel), err, sizeof(err));
  CHECK(p == NULL);
  if (p) { CrtPresetFree(p); return; }
  if (!strstr(err, why)) { printf("FAIL %s: \"%s\" does not say \"%s\"\n", rel, err, why); failures++; }
}

static void test_refusals(void)
{
  char err[64];
  refused("missing.slangp", "cannot open");
  put("lut.slangp", "shaders = 1\nshader0 = multi/shaders/b.slang\ntextures = \"mask\"\nmask = \"mask.png\"\n");
  refused("lut.slangp", "LUT textures");
  put("gone.glslp", "shaders = 2\nshader0 = one.glsl\nshader1 = nothere.glsl\n");
  refused("gone.glslp", "nothere.glsl");
  put("noshader1.glslp", "shaders = 2\nshader0 = one.glsl\n");
  refused("noshader1.glslp", "shader1 is missing");
  put("count.glslp", "shader0 = one.glsl\n");
  refused("count.glslp", "shaders = N");
  put("many.glslp", "shaders = 17\n");
  refused("many.glslp", "at most 16");
  put("badscale.glslp", "shaders = 1\nshader0 = one.glsl\nscale_type0 = huge\n");
  refused("badscale.glslp", "scale_type0 = huge");
  put("fmt.slang", "#pragma format R32G32B32A32_SFLOAT\n#pragma stage vertex\n#pragma stage fragment\n");
  refused("fmt.slang", "R32G32B32A32_SFLOAT");
  put("nostage.slang", "void main() {}\n");
  refused("nostage.slang", "#pragma stage");
  put("inc_missing.slang", "#include \"nope.inc\"\n#pragma stage vertex\n#pragma stage fragment\n");
  refused("inc_missing.slang", "nope.inc");
  put("loop.slangp", "#reference \"loop.slangp\"\n");
  refused("loop.slangp", "nested too deep");
  put("x.txt", "hello\n");
  refused("x.txt", "is not a RetroArch shader");
  CHECK(CrtPresetLoad("", err, sizeof(err)) == NULL && strstr(err, "no shader file"));
  CHECK(CrtPresetLoad(NULL, err, sizeof(err)) == NULL);
  /* more parameters than kept: refused (a parameter left at 0 could turn the picture black) */
  {
    static char big[64 * 1024];
    size_t n = 0;
    int k;
    for (k = 0; k < CRT_PRESET_MAX_PARAMS + 1; k++)
      n += (size_t)snprintf(big + n, sizeof(big) - n, "#pragma parameter P%d \"p\" 1.0 0.0 2.0 0.1\n", k);
    snprintf(big + n, sizeof(big) - n, "#pragma stage vertex\nvoid main() {}\n#pragma stage fragment\nvoid main() {}\n");
    put("params.slang", big);
    refused("params.slang", "more than 256 parameters");
  }
}

/* RetroArch-style legacy GLSL (one file, VERTEX / FRAGMENT) */
static const char kLegacyGlsl[] =
    "// Legacy RetroArch GLSL\n"
    "#pragma parameter BRIGHT \"Brightness\" 1.2 0.0 2.0 0.05\n"
    "#if defined(VERTEX)\n"
    "#if __VERSION__ >= 130\n"
    "#define COMPAT_VARYING out\n"
    "#define COMPAT_ATTRIBUTE in\n"
    "#else\n"
    "#define COMPAT_VARYING varying\n"
    "#define COMPAT_ATTRIBUTE attribute\n"
    "#endif\n"
    "#ifdef GL_ES\n"
    "#define COMPAT_PRECISION mediump\n"
    "#else\n"
    "#define COMPAT_PRECISION\n"
    "#endif\n"
    "COMPAT_ATTRIBUTE vec4 VertexCoord;\n"
    "COMPAT_ATTRIBUTE vec4 COLOR;\n"
    "COMPAT_ATTRIBUTE vec4 TexCoord;\n"
    "COMPAT_VARYING vec4 COL0;\n"
    "COMPAT_VARYING vec4 TEX0;\n"
    "uniform mat4 MVPMatrix;\n"
    "uniform COMPAT_PRECISION int FrameCount;\n"
    "uniform COMPAT_PRECISION vec2 TextureSize;\n"
    "void main()\n"
    "{\n"
    "    gl_Position = MVPMatrix * VertexCoord;\n"
    "    COL0 = COLOR;\n"
    "    TEX0.xy = TexCoord.xy;\n"
    "}\n"
    "#elif defined(FRAGMENT)\n"
    "#ifdef GL_ES\n"
    "precision highp float;\n"
    "#define COMPAT_PRECISION mediump\n"
    "#else\n"
    "#define COMPAT_PRECISION\n"
    "#endif\n"
    "#if __VERSION__ >= 130\n"
    "#define COMPAT_VARYING in\n"
    "#define COMPAT_TEXTURE texture\n"
    "out COMPAT_PRECISION vec4 FragColor;\n"
    "#else\n"
    "#define COMPAT_VARYING varying\n"
    "#define FragColor gl_FragColor\n"
    "#define COMPAT_TEXTURE texture2D\n"
    "#endif\n"
    "uniform COMPAT_PRECISION vec2 TextureSize;\n"
    "uniform sampler2D Texture;\n"
    "COMPAT_VARYING vec4 TEX0;\n"
    "#ifdef PARAMETER_UNIFORM\n"
    "uniform COMPAT_PRECISION float BRIGHT;\n"
    "#else\n"
    "#define BRIGHT 1.2\n"
    "#endif\n"
    "void main()\n"
    "{\n"
    "    FragColor = vec4(COMPAT_TEXTURE(Texture, TEX0.xy).rgb * BRIGHT, 1.0);\n"
    "}\n"
    "#endif\n";

#define STD_VERTEX \
    "#pragma stage vertex\n" \
    "layout(location = 0) in vec4 Position;\n" \
    "layout(location = 1) in vec2 TexCoord;\n" \
    "layout(location = 0) out vec2 vTexCoord;\n" \
    "void main()\n" \
    "{\n" \
    "   gl_Position = global.MVP * Position;\n" \
    "   vTexCoord = TexCoord;\n" \
    "}\n"

/* comments in the uniform blocks, with a ';' and a '}' inside them */
static const char kComments[] =
    "#version 450\n"
    "// a header comment; with a ; and a }\n"
    "layout(push_constant) uniform Push\n"
    "{\n"
    "\tvec4 SourceSize;   // source size; xy = size }\n"
    "\tvec4 OutputSize;   /* output; size } */\n"
    "\tuint FrameCount;\n"
    "\tfloat SHARP;       // sharpness\n"
    "} params;\n"
    "#pragma parameter SHARP \"Sharpness // not a comment\" 1.5 0.0 5.0 0.1\n"
    "#define SHARP params.SHARP\n"
    "layout(std140, set = 0, binding = 0) uniform UBO\n"
    "{\n"
    "\tmat4 MVP; /* the\n"
    "\t matrix; } */\n"
    "} global;\n"
    STD_VERTEX
    "#pragma stage fragment\n"
    "layout(location = 0) in vec2 vTexCoord;\n"
    "layout(location = 0) out vec4 FragColor;\n"
    "layout(set = 0, binding = 2) uniform sampler2D Source;\n"
    "void main()\n"
    "{\n"
    "   FragColor = vec4(texture(Source, vTexCoord).rgb * SHARP, 1.0); /* ; } */\n"
    "}\n";

/* a member named like a function, a local named like a member, an #extension line */
static const char kClash[] =
    "#version 450\n"
    "#extension GL_ARB_separate_shader_objects : enable\n"
    "layout(push_constant) uniform Push { vec4 SourceSize; vec4 OutputSize; float scanline; float GLOW; } params;\n"
    "#pragma parameter scanline \"Scanline\" 3.0 0.0 9.0 1.0\n"
    "#pragma parameter GLOW \"Glow\" 0.5 0.0 1.0 0.1\n"
    "layout(std140, set = 0, binding = 0) uniform UBO { mat4 MVP; } global;\n"
    "float scanline(float y) { return sin(y * params.scanline); }\n"
    STD_VERTEX
    "#pragma stage fragment\n"
    "layout(location = 0) in vec2 vTexCoord;\n"
    "layout(location = 0) out vec4 FragColor;\n"
    "layout(set = 0, binding = 2) uniform sampler2D Source;\n"
    "void main()\n"
    "{\n"
    "   float GLOW = params.GLOW;\n"
    "   vec2 v = vTexCoord;\n"
    "   v.x = v.y;\n"
    "   FragColor = texture(Source, v) * scanline(vTexCoord.y) * GLOW;\n"
    "}\n";

/* varyings named differently in the two stages (Vulkan matches them by location) */
static const char kVary[] =
    "#version 450\n"
    "layout(push_constant) uniform Push { vec4 SourceSize; vec4 OutputSize; } params;\n"
    "layout(std140, set = 0, binding = 0) uniform UBO { mat4 MVP; } global;\n"
    "#pragma stage vertex\n"
    "layout(location = 0) in vec4 Position;\n"
    "layout(location = 1) in vec2 TexCoord;\n"
    "layout(location = 0) out vec2 tc_out;\n"
    "layout(location = 1) out vec2 other;\n"
    "layout(location = 2) flat out float k;\n"
    "void main() { gl_Position = global.MVP * Position; tc_out = TexCoord; other = TexCoord; k = 1.0; }\n"
    "#pragma stage fragment\n"
    "layout(location = 0) in vec2 tc_in;\n"
    "layout(location = 1) in vec2 tc_out;\n"
    "layout(location = 2) flat in float kk;\n"
    "layout(location = 0) out vec4 FragColor;\n"
    "layout(set = 0, binding = 2) uniform sampler2D Source;\n"
    "void main() { FragColor = texture(Source, tc_in + tc_out * 0.0) * kk; }\n";

/* int mixed with float, as Vulkan GLSL allows: needs GL_EXT_shader_implicit_conversions */
static const char kImplicit[] =
    "#version 450\n"
    "layout(push_constant) uniform Push\n"
    "{\n"
    "\tvec4 SourceSize;\n"
    "\tvec4 OutputSize;\n"
    "\tuint FrameCount;\n"
    "\tfloat TAPS;\n"
    "} params;\n"
    "#pragma parameter TAPS \"Taps\" 4.0 1.0 8.0 1.0\n"
    "layout(std140, set = 0, binding = 0) uniform UBO { mat4 MVP; } global;\n"
    STD_VERTEX
    "#pragma stage fragment\n"
    "layout(location = 0) in vec2 vTexCoord;\n"
    "layout(location = 0) out vec4 FragColor;\n"
    "layout(set = 0, binding = 2) uniform sampler2D Source;\n"
    "void main()\n"
    "{\n"
    "   vec3 c = vec3(0.0);\n"
    "   for (int i = 0; i < params.TAPS; i++)\n"
    "      c += texture(Source, vTexCoord + vec2(i, 0) * params.SourceSize.zw).rgb;\n"
    "   float odd = float(params.FrameCount % 2);\n"
    "   FragColor = vec4(c / params.TAPS * (1 - 0.5 * odd), 1.0);\n"
    "}\n";

/* a global read from a uniform (a #define in GLSL ES) next to a constant one */
static const char kGlob[] =
    "#version 450\n"
    "layout(push_constant) uniform Push { vec4 SourceSize; vec4 OutputSize; float GAMMA; } params;\n"
    "#pragma parameter GAMMA \"Gamma\" 2.2 1.0 3.0 0.1\n"
    "layout(std140, set = 0, binding = 0) uniform UBO { mat4 MVP; } global;\n"
    "vec2 ps = params.SourceSize.zw;\n"
    "const float k = 1.0;\n"
    STD_VERTEX
    "#pragma stage fragment\n"
    "layout(location = 0) in vec2 vTexCoord;\n"
    "layout(location = 0) out vec4 FragColor;\n"
    "layout(set = 0, binding = 2) uniform sampler2D Source;\n"
    "void main() { vec3 c = texture(Source, vTexCoord + ps * k).rgb; FragColor = vec4(pow(c, vec3(1.0 / params.GAMMA)), 1.0); }\n";

static CrtPreset* load_ok(const char* rel)
{
  char err[512];
  CrtPreset* p = CrtPresetLoad(at(rel), err, sizeof(err));
  if (!p) { printf("FAIL %s: refused: %s\n", rel, err); failures++; }
  return p;
}

static void test_conversions(void)
{
  CrtPreset* p;
  char* pre;
  put("legacy.glsl", kLegacyGlsl);
  put("comments.slang", kComments);
  put("clash.slang", kClash);
  put("vary.slang", kVary);
  put("implicit.slang", kImplicit);
  put("glob.slang", kGlob);

  /* comments: gone before the blocks are read (no "uniform //", no block cut at a '}' in one) */
  if ((p = load_ok("comments.slang")) != NULL) {
    const char* v = p->pass[0].vs;
    CHECK(strstr(v, "uniform vec4 SourceSize;\n") != NULL);
    CHECK(strstr(v, "uniform vec4 OutputSize;\n") != NULL);
    CHECK(strstr(v, "uniform float FrameCount;\n") != NULL);
    CHECK(strstr(v, "uniform float SHARP;\n") != NULL);
    CHECK(strstr(v, "uniform mat4 MVP;\n") != NULL);
    CHECK(strstr(v, "//") == NULL && strstr(v, "/*") == NULL);
    CHECK(strstr(v, "gl_Position = MVP * Position;") != NULL);
    /* "#define SHARP params.SHARP": the macro is another use of the member's name */
    CHECK(strstr(p->pass[0].fs, "#define thimsy_SHARP SHARP\n") != NULL);
    CHECK(strstr(p->pass[0].fs, ".rgb * thimsy_SHARP, 1.0);") != NULL);
    CHECK(param(p, "SHARP") == 1.5f);   /* the "//" inside the description is not a comment */
    CrtPresetFree(p);
  }

  /* a function and a local named like members, renamed; fields (v.x) left alone; #extension lifted */
  if ((p = load_ok("clash.slang")) != NULL) {
    const char* f = p->pass[0].fs;
    CHECK(strstr(f, "uniform float scanline;\n") != NULL);
    CHECK(strstr(f, "uniform float GLOW;\n") != NULL);
    CHECK(strstr(f, "float thimsy_scanline(float y) { return sin(y * scanline); }") != NULL);
    CHECK(strstr(f, "* thimsy_scanline(vTexCoord.y) * thimsy_GLOW;") != NULL);
    CHECK(strstr(f, "float thimsy_GLOW = GLOW;") != NULL);
    CHECK(strstr(f, "v.x = v.y;") != NULL);
    CHECK(strstr(f, "#extension") == NULL && strstr(p->pass[0].vs, "#extension") == NULL);
    CHECK(p->pass[0].ext && !strcmp(p->pass[0].ext, "#extension GL_ARB_separate_shader_objects : enable\n"));
    pre = CrtPresetPrefix(&p->pass[0], 1, 0);
    CHECK(pre && !strcmp(pre, "#version 300 es\n#extension GL_ARB_separate_shader_objects : enable\n"
                              "precision highp float;\nprecision highp int;\nprecision highp sampler2D;\n"));
    free(pre);
    CrtPresetFree(p);
  }

  /* fragment inputs take the vertex outputs' names at their locations (all at once) */
  if ((p = load_ok("vary.slang")) != NULL) {
    const char* f = p->pass[0].fs;
    CHECK(strstr(f, "in vec2 tc_out;\n") != NULL);
    CHECK(strstr(f, "in vec2 other;\n") != NULL);
    CHECK(strstr(f, "flat in float k;\n") != NULL);
    CHECK(strstr(f, "tc_in") == NULL && strstr(f, "kk") == NULL);
    CHECK(strstr(f, "texture(Source, tc_out + other * 0.0) * k;") != NULL);
    CHECK(strstr(p->pass[0].vs, "out vec2 tc_out;") != NULL);
    CrtPresetFree(p);
  }

  /* FrameCount % 2 (FrameCount a float here) -> mod() */
  if ((p = load_ok("implicit.slang")) != NULL) {
    CHECK(strstr(p->pass[0].fs, "float odd = float(mod(FrameCount, 2.0));") != NULL);
    CrtPresetFree(p);
  }

  if ((p = load_ok("glob.slang")) != NULL) {
    CHECK(strstr(p->pass[0].fs, "#define ps (SourceSize.zw)\n") != NULL);
    CHECK(strstr(p->pass[0].fs, "const float k = 1.0;") != NULL);
    CrtPresetFree(p);
  }

  /* an #extension inside an #if stays where it is */
  put("extif.slang", "#version 450\n#extension GL_A : enable\n#if defined(X)\n#extension GL_B : enable\n#endif\n"
                     "#pragma stage vertex\nvoid main() {}\n#pragma stage fragment\nvoid main() {}\n");
  if ((p = load_ok("extif.slang")) != NULL) {
    CHECK(!strcmp(p->pass[0].ext, "#extension GL_A : enable\n"));
    CHECK(strstr(p->pass[0].fs, "#extension GL_B : enable") != NULL);
    CrtPresetFree(p);
  }

  /* the prefixes: 3.10 with the extension, 3.00 without, desktop 3.30 */
  pre = CrtPresetPrefix(NULL, 1, 1);
  CHECK(pre && !strcmp(pre, "#version 310 es\n#extension GL_EXT_shader_implicit_conversions : enable\n"
                            "precision highp float;\nprecision highp int;\nprecision highp sampler2D;\n"));
  free(pre);
  pre = CrtPresetPrefix(NULL, 0, 1);
  CHECK(pre && !strcmp(pre, "#version 330\n"));
  free(pre);
}

/* the referencing preset's own keys win even when they stand before its #reference line */
static void test_reference_order(void)
{
  CrtPreset* p;
  mkdir(at("ref2"), 0755);
  put("ref2/mine.slangp", "MASK = 0.2\nscale0 = 4.0\n#reference \"../multi/crt.slangp\"\n");
  if ((p = load_ok("ref2/mine.slangp")) != NULL) {
    CHECK(param(p, "MASK") == 0.2f);
    CHECK(p->pass[0].scale_x == 4.0f);
    CHECK(param(p, "GLOW") == 0.75f);   /* from the referenced preset */
    CrtPresetFree(p);
  }
}

/* --dump <file> <out> <implicit>: each pass as <out>.<i>.vert / .frag with its OpenGL ES prefix */
static int dump(const char* file, const char* out, int implicit)
{
  char err[512];
  char name[1100];
  int i;
  CrtPreset* p = CrtPresetLoad(file, err, sizeof(err));
  if (!p) { printf("refused: %s\n", err); return 1; }
  for (i = 0; i < p->npasses; i++) {
    char* pre = CrtPresetPrefix(&p->pass[i], 1, implicit);
    FILE* f;
    snprintf(name, sizeof(name), "%s.%d.vert", out, i);
    if (!(f = fopen(name, "wb"))) return 2;
    fputs(pre, f);
    fputs(p->pass[i].vs, f);
    fclose(f);
    snprintf(name, sizeof(name), "%s.%d.frag", out, i);
    if (!(f = fopen(name, "wb"))) return 2;
    fputs(pre, f);
    fputs(p->pass[i].fs, f);
    fclose(f);
    free(pre);
  }
  printf("%d passes\n", p->npasses);
  CrtPresetFree(p);
  return 0;
}

int main(int argc, char** argv)
{
  if (argc == 5 && !strcmp(argv[1], "--dump")) return dump(argv[2], argv[3], atoi(argv[4]));
  if (argc != 2) return 2;
  snprintf(dir, sizeof(dir), "%s", argv[1]);
  test_single_glsl();
  test_single_slang();
  test_multi_pass();
  test_reference();
  test_refusals();
  test_conversions();
  test_reference_order();
  printf("%s (%d failures)\n", failures ? "FAILED" : "OK", failures);
  return failures ? 1 : 0;
}
'''


# ---- 0011: every game in the list (owner 2026-12-16: "yabasanshiro's game library is not preseeded") ----
# Shipped in build 7 (owner decision 2026-12-17: "Yes remove the cap"; OWNER_DECISIONS_45.md romseed53-7).
# Held outside the series from review53 until then, as lifting the free build's three-game limit was the
# owner's call.

LIST_PATCH = "0011-every-game-in-the-list.sh"
LIST_DIR = PATCHES
GRADLE = "yabause/src/android/app/build.gradle"
SLOTS = KT_DIR + "/FreeGameSlots.kt"
# The lines 0011 anchors on, as the 1.20.55 source has them (CRLF); no earlier patch changes them.
LIST_STANDINS = {
    GRADLE: [
        "        versionName '1.20.55'",
        "        multiDexEnabled true",
        "        vectorDrawables.useSupportLibrary = true",
        "        signingConfig signingConfigs.pro",
        '        buildConfigField "int", "MAX_FREE_GAMES", "3"',
        "        // OAuth client of type \"TVs and Limited Input devices\" used for Google sign-in on",
    ],
    SLOTS: [
        "    fun lockedCount(games: List<GameInfo>, unlocked: Set<String>?): Int {",
        "        if (unlocked == null) return 0",
        "    }",
        "",
        "    private fun hasNoLimit(isSubscribed: Boolean): Boolean = isSubscribed || YabauseApplication.isPro()",
        "",
        "    /**",
    ],
}
# The pristine source (the 1.20.55 tarball, unpacked), where the build machine keeps one.
REAL_SOURCE = os.environ.get("THIMSY_YABA_SRC", "/root/ysrc55/tree/yabasanshiro-1.20.55")


def write_list_standins(top):
    for rel, lines in LIST_STANDINS.items():
        path = os.path.join(top, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(("\r\n".join(lines) + "\r\n").encode())


def run_list_patch(top):
    import subprocess
    return subprocess.run([BASH, os.path.join(LIST_DIR, LIST_PATCH), top], capture_output=True, text=True)


class YabaSanshiro2EveryGame(util.TestCase):
    """0011, build 7: the free build plays only the first three games of its list (by arrival) and shows the
    rest locked; the patch makes FreeGameSlots unlimited and MAX_FREE_GAMES Integer.MAX_VALUE."""

    def setUp(self):
        super().setUp()
        import shutil
        if not shutil.which("python3") or not shutil.which("bash"):
            self.skipTest("needs bash and python3")

    def patched(self, top):
        r = run_list_patch(top)
        self.assertEqual(0, r.returncode, r.stderr)
        raw = {}
        for rel in LIST_STANDINS:
            with open(os.path.join(top, rel), "rb") as f:
                raw[rel] = f.read()
        return raw

    def test_lifts_the_cap_only_crlf_and_a_second_run_refuses(self):
        import shutil
        import tempfile
        top = tempfile.mkdtemp(prefix="thimsy-yaba11-")
        try:
            write_list_standins(top)
            raw = self.patched(top)
            for rel, data in raw.items():
                self.assertNotIn(b"\n", data.replace(b"\r\n", b""), rel)
            g = raw[GRADLE].decode()
            self.assertIn('        // Thimsy (0011): no cap on the games the free build lists and plays.\r\n'
                          '        buildConfigField "int", "MAX_FREE_GAMES", "Integer.MAX_VALUE"\r\n', g)
            self.assertNotIn('"MAX_FREE_GAMES", "3"', g)
            k = raw[SLOTS].decode()
            self.assertIn("    private fun hasNoLimit(isSubscribed: Boolean): Boolean = true\r\n", k)
            self.assertNotIn("isSubscribed || YabauseApplication.isPro()", k)
            # Every other line as it was.
            for rel, lines in LIST_STANDINS.items():
                out = raw[rel].decode()
                for line in lines:
                    if "MAX_FREE_GAMES" not in line and "hasNoLimit" not in line:
                        self.assertIn(line + "\r\n", out, rel)
            second = run_list_patch(top)
            self.assertNotEqual(0, second.returncode)
            self.assertIn("already patched", second.stderr)
            self.assertEqual(raw, {rel: open(os.path.join(top, rel), "rb").read() for rel in LIST_STANDINS})
        finally:
            shutil.rmtree(top, ignore_errors=True)

    def test_a_source_not_as_expected_is_refused_and_left_alone(self):
        import shutil
        import tempfile
        for rel, old in ((GRADLE, b'"MAX_FREE_GAMES", "3"'), (SLOTS, b"isSubscribed || YabauseApplication.isPro()")):
            top = tempfile.mkdtemp(prefix="thimsy-yaba11b-")
            try:
                write_list_standins(top)
                path = os.path.join(top, rel)
                with open(path, "rb") as f:
                    data = f.read()
                with open(path, "wb") as f:
                    f.write(data.replace(old, b"something else"))
                before = {r: open(os.path.join(top, r), "rb").read() for r in LIST_STANDINS}
                r = run_list_patch(top)
                self.assertNotEqual(0, r.returncode, rel)
                self.assertIn("not the expected source", r.stderr, rel)
                self.assertEqual(before, {r: open(os.path.join(top, r), "rb").read() for r in LIST_STANDINS},
                                 f"nothing written when {rel} is refused")
            finally:
                shutil.rmtree(top, ignore_errors=True)
        # LF line ends (not the source's): refused too.
        top = tempfile.mkdtemp(prefix="thimsy-yaba11c-")
        try:
            write_list_standins(top)
            for rel in LIST_STANDINS:
                p = os.path.join(top, rel)
                data = open(p, "rb").read().replace(b"\r\n", b"\n")
                open(p, "wb").write(data)
            self.assertNotEqual(0, run_list_patch(top).returncode)
        finally:
            shutil.rmtree(top, ignore_errors=True)

    def test_applies_to_the_real_source(self):
        """The two files of the 1.20.55 tarball (unpacked on the build machine; THIMSY_YABA_SRC elsewhere): 0011's
        anchors are there once, and no earlier patch touches them."""
        import shutil
        import tempfile
        if not os.path.isdir(REAL_SOURCE):
            self.skipTest(f"no unpacked YabaSanshiro 1.20.55 source at {REAL_SOURCE}")
        names = [n for n, _ in series()]
        # 0012 (players follow their device, padmerge56) follows it and edits Yabause.kt only.
        self.assertEqual(LIST_PATCH, names[-2])
        self.assertEqual("0012-players-follow-their-device.sh", names[-1])
        for name in names[:-2] + names[-1:]:
            body = read("patches", name)
            for word in ("MAX_FREE_GAMES", "FreeGameSlots", "hasNoLimit"):
                self.assertNotIn(word, body, name)
        top = tempfile.mkdtemp(prefix="thimsy-yaba11r-")
        try:
            for rel in LIST_STANDINS:
                dest = os.path.join(top, rel)
                os.makedirs(os.path.dirname(dest), exist_ok=True)
                shutil.copyfile(os.path.join(REAL_SOURCE, rel), dest)
            raw = self.patched(top)
            self.assertIn(b'"MAX_FREE_GAMES", "Integer.MAX_VALUE"\r\n', raw[GRADLE])
            self.assertIn(b"Boolean = true\r\n", raw[SLOTS])
            # The only uses of the number: comparisons, take() and max minus a count (nothing that could wrap).
            uses = []
            for root, _dirs, files in os.walk(os.path.join(REAL_SOURCE, "yabause/src/android/app/src/main")):
                for f in files:
                    if f.endswith((".kt", ".java")):
                        text = open(os.path.join(root, f), encoding="utf-8", errors="replace").read()
                        uses += [l.strip() for l in text.splitlines() if "MAX_FREE_GAMES" in l and "*" not in l.strip()[:2]]
            self.assertTrue(uses)
            for u in uses:
                self.assertNotRegex(u, r"MAX_FREE_GAMES\s*[+*]|[+*]\s*(?:BuildConfig\.)?MAX_FREE_GAMES", u)
        finally:
            shutil.rmtree(top, ignore_errors=True)

    def test_in_the_series_last_in_build_7(self):
        """Owner decision 2026-12-17 ("Yes remove the cap"): in the series (0012 follows it since
        padmerge56 phase 9), the file in patches/ (no held/ folder left), and the header says so."""
        names = [n for n, _ in series()]
        self.assertEqual(LIST_PATCH, names[-2])
        self.assertEqual(1, names.count(LIST_PATCH))
        self.assertIn(LIST_PATCH, os.listdir(PATCHES))
        self.assertFalse(os.path.exists(os.path.join(TOOL, "held")))
        self.assertEqual("8", var("THIMSY_BUILD"))
        body = read("patches", LIST_PATCH)
        self.assertIn('# Shipped in Thimsy build 7 (owner decision 2026-12-17: "Yes remove the cap";', body)
        self.assertIn("romseed53-7", body)
        self.assertNotIn("# HELD", body)
        self.assertIn("set -euo pipefail", body)
        self.assertIn("for s in (g, f):\n    s.save()", body)   # both checked before either is written
        reason = dict(series())[LIST_PATCH]
        self.assertIn('"Yes remove the cap"', reason)
        self.assertIn("Integer.MAX_VALUE", reason)

    def test_docs(self):
        readme = util.slurp(os.path.join(util.ROOT, "README.md"), text=True)
        sec = readme[readme.index("YabaSanshiro 2 (package `org.devmiyax.yabasanshioro2`"):]
        sec = sec[:sec.index("\n\nThe [MaliSX2]")]
        for text in ("Saturn folders", "first three games", "Thimsy's build 7 lifts that limit", LIST_PATCH,
                     "owner's decision of 2026-12-17", "lists\nand plays every game in its list"):
            self.assertIn(text, sec)
        for text in ("not taken yet", "held/"):
            self.assertNotIn(text, sec)
        todo = util.slurp(os.path.join(util.ROOT, "TODO.md"), text=True)
        self.assertIn("YabaSanshiro 2 build 7 lists every Saturn game", todo)
        self.assertIn("every Saturn game in the list is playable (none locked)", todo)
        self.assertIn("Nano's library seeding still lists them", todo)
        self.assertNotIn("yabasanshiro2/held", todo)
        decisions = util.slurp(os.path.join(util.ROOT, "OWNER_DECISIONS_45.md"), text=True)
        entry = decisions[decisions.index("### romseed53-7"):]
        entry = entry[:entry.index("\n### ")]
        self.assertIn(LIST_PATCH, entry)
        self.assertIn('answered 2026-12-17', entry)
        self.assertIn('"Yes remove the cap"', entry)
        self.assertIn("Chosen: `hasNoLimit` is true", entry)
        self.assertNotIn("Open owner question (review53), not decided: lift that limit", entry)
        self.assertNotIn("yabasanshiro2/held", entry)


# The other files the series edits, and the two the stand-ins above each have a part of, whole: the
# lines every patch anchors on, together, as the 1.20.55 source has them. The callers' and the loop's
# shape is what 0006 asserts of yui.cpp.
def _answered(name, message, after=()):
    """A yui.cpp function that posts a request and waits for its answer."""
    return [
        f"extern \"C\" JNIEXPORT int JNICALL Java_org_uoyabause_android_YabauseRunnable_{name}(JNIEnv *env, jobject obj)",
        "{",
        "    pthread_mutex_lock(&g_mtxGlLock);",
        f"    g_msg = {message};",
        "    pthread_mutex_unlock(&g_mtxGlLock);",
        "    pthread_mutex_lock(&g_mtxFuncSync);",
        *after,
        "    pthread_cond_wait(&g_cndFuncSync, &g_mtxFuncSync);",
        "    pthread_mutex_unlock(&g_mtxFuncSync);",
        "    return s_status;",
        "}",
        "",
    ]


ANSWERED = {"record": "MSG_RECORD", "play": "MSG_PLAY", "savestate_1compress": "MSG_SAVE_STATE_COMPRESS",
            "loadstate_1compress": "MSG_LOAD_STATE_COMPRESS", "savestate": "MSG_SAVE_STATE",
            "loadstate": "MSG_LOAD_STATE", "screenshot": "MSG_SCREENSHOT"}
YUI = SRC + "android/jni/yui.cpp"
YABAUSE_KT = KT_DIR + "/Yabause.kt"
WHOLE = {
    SRC + "android/app/build.gradle": LIST_STANDINS[GRADLE] + [
        "repositories {",
        "        google()",
        "        jcenter()",
        "        maven { url \"https://oss.sonatype.org/content/repositories/snapshots/\" }",
        "}",
    ],
    SRC + "memory.c": [
        "#if CACHE_ENABLE",
        "void FASTCALL MappedMemoryWriteByte(u32 addr, u8 val, u32 * cycle){",
        "\tcache_memory_write_b(cycle, addr, val);",
        "}",
        "#endif",
    ],
    "yabause/CMake/Packages/external_libpng.cmake": ["        -DPNG_NO_STDIO:BOOL=OFF", "    )"],
    APP + "res/values/local_security.xml": [
        "    <string name=\"ad_app_id\" translatable=\"false\" >REPLACE_WITH_YOUR_OWN_VALUE</string>",
        "    <string name=\"banner_ad_unit_id\" translatable=\"false\" >REPLACE_WITH_YOUR_OWN_VALUE</string>",
    ],
    SRC + "vidogl.c": [
        "            if (  (GlHeight * wrate) > GlWidth) {",
        "              if (GlWidth > GlHeight) {",
        "              }",
        "            }",
    ],
    YUI: ["volatile int g_msg = MSG_NONE;"] + FF_STANDINS[YUI] + SHADER_STANDINS[YUI] + [
        line for name, message in ANSWERED.items()
        for line in _answered(name, message, ["    s_status = -1;"] if name == "screenshot" else [])
    ] + [
        "void renderLoop()",
        "{",
        "        pthread_mutex_lock(&g_mtxGlLock);",
        "        // process incoming messages",
        "        switch (g_msg)",
        "        {",
        *[line for message in ANSWERED.values() for line in (
            f"            case {message}:",
            "                pthread_mutex_lock(&g_mtxFuncSync);",
            "                pthread_cond_signal(&g_cndFuncSync);",
            "                pthread_mutex_unlock(&g_mtxFuncSync);",
            "                break;")],
        "        }",
        "        g_msg = MSG_NONE;",
        "        pthread_mutex_unlock(&g_mtxGlLock);",
        "}",
    ],
    KT_DIR + "/YabauseRunnable.kt": FF_STANDINS[KT_DIR + "/YabauseRunnable.kt"]
    + SHADER_STANDINS[KT_DIR + "/YabauseRunnable.kt"],
    YABAUSE_KT: [
        "class Yabause {",
        "    fun onCreate() {",
        "        testCase = intent.getStringExtra(\"TestCase\")",
        "        if (gameCode != null) {",
        "            setupGameContext(gameCode!!)",
        "        }",
        "    }",
        "",
        "    override fun onInputDeviceAdded(i: Int) {",
        "        updateInputDevice()",
        "    }",
        "",
        "    override fun onInputDeviceRemoved(i: Int) {",
        "        updateInputDevice()",
        "    }",
        "",
        "    override fun onInputDeviceChanged(i: Int) {}",
        "",
        "    override fun onGenericMotionEvent(event: MotionEvent): Boolean {",
        "        return super.onGenericMotionEvent(event)",
        "    }",
        "",
        "    override fun dispatchKeyEvent(event: KeyEvent): Boolean {",
        "        val action = event.action",
        "        val keyCode = event.keyCode",
        "",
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
        "                    val filterSetting = gamePreference.getStringSafe(VideoFilter.KEY, VideoFilter.NONE).toInt()",
        "                    YabauseRunnable.setFilter(filterSetting)",
        "        YabauseRunnable.setFrameLimitMode(frameLimitMode)",
        "    }",
        "",
        "    private fun readPreferences() {",
        "        YabauseRunnable.setFilter(ifilter)",
        "        YabauseRunnable.setFrameLimitMode(frameLimitMode)",
        "    }",
        "",
        "    fun updateInputDevice() {",
        "        if (padManager.getDeviceCount() > 0 && selInputdevice != \"-1\") {",
        "            pad.show(false)",
        "            Log.d(TAG, \"ScreenPad Disable\")",
        "            padManager.setPlayer1InputDevice(selInputdevice)",
        "            for (inputType in 0 until padManager.getDeviceCount()) {",
        "                if (padManager.getId(inputType) == selInputdevice) {",
        "                }",
        "            }",
        "        }",
        "    }",
        "}",
    ],
}
for _standins in (FF_STANDINS, SHADER_STANDINS, LIST_STANDINS):
    WHOLE = {**_standins, **WHOLE}


class YabaSanshiro2WholeSeries(util.TestCase):
    """The series as build.sh and the Linux package run it: every script, in order, on one tree, so a
    patch that moves what a later one anchors on, or undoes it, fails here."""

    @classmethod
    def setUpClass(cls):
        cls.out = None
        if not shutil.which("python3") or not shutil.which("bash"):
            return
        cls.failed = None
        top = tempfile.mkdtemp(prefix="thimsy-yaba-all-")
        try:
            for rel, ls in WHOLE.items():
                path = os.path.join(top, rel)
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "wb") as f:
                    f.write("".join(l + "\r\n" for l in ls).encode())
            for name, _ in series():
                r = subprocess.run([BASH, os.path.join(PATCHES, name), top], capture_output=True, text=True, timeout=60)
                if r.returncode != 0:
                    cls.failed = f"{name}: {r.stderr}"
                    break
            cls.raw = {}
            for rel in WHOLE:
                with open(os.path.join(top, rel), "rb") as f:
                    cls.raw[rel] = f.read()
            cls.out = {rel: raw.decode().replace("\r\n", "\n") for rel, raw in cls.raw.items()}
        finally:
            shutil.rmtree(top, ignore_errors=True)

    def setUp(self):
        super().setUp()
        if self.out is None:
            self.skipTest("needs bash and python3")
        self.assertIsNone(self.failed)

    def test_every_file_is_changed_and_keeps_its_line_ends(self):
        for rel, raw in self.raw.items():
            self.assertNotIn(b"\n", raw.replace(b"\r\n", b""), rel)
            self.assertNotEqual(raw.decode(), "".join(l + "\r\n" for l in WHOLE[rel]), rel)

    def test_what_the_build_needs(self):
        """0001-0004 and 0008, which no test of their own runs."""
        gradle = self.out[SRC + "android/app/build.gradle"]
        self.assertIn("        google()\n", gradle)
        self.assertNotIn("jcenter", gradle)
        self.assertNotIn("sonatype", gradle)
        self.assertRegex(self.out[SRC + "memory.c"],
                         r"#if !CACHE_ENABLE\n.*\nstatic void ww_check\(.*\n#endif\n#if CACHE_ENABLE\n")
        self.assertIn("        -DPNG_NO_STDIO:BOOL=OFF\n        -DCMAKE_POLICY_DEFAULT_CMP0057:STRING=NEW\n",
                      self.out["yabause/CMake/Packages/external_libpng.cmake"])
        ids = self.out[APP + "res/values/local_security.xml"]
        self.assertRegex(ids, r'name="ad_app_id" translatable="false" >ca-app-pub-\d{16}~\d{10}<')
        self.assertEqual(ids.count("REPLACE_WITH_YOUR_OWN_VALUE"), 1, "the ad unit is left alone")
        self.assertIn("> GlWidth) {\n              if (GlWidth >= GlHeight) {", self.out[SRC + "vidogl.c"])

    def test_keys_reach_the_filter_then_the_menu_then_the_hotkeys(self):
        """0012's filter comes before 0005's hotkeys in dispatchKeyEvent, and one press acts once."""
        kt = self.out[YABAUSE_KT]
        keys = kt[kt.index("override fun dispatchKeyEvent"):kt.index("private var menuShowing")]
        order = [keys.index(s) for s in (
            "!thimsyAllowInput(event.deviceId)) return true", "if (menuShowing) {",
            "if (benchmarkDisc == 0 && event.deviceId == android.view.KeyCharacterMap.VIRTUAL_KEYBOARD &&",
            "if (action == KeyEvent.ACTION_DOWN && event.repeatCount == 0) thimsyHotkey(keyCode)",
            "            return true\n        }\n\n        return super.dispatchKeyEvent(event)")]
        self.assertEqual(order, sorted(order))
        is_hotkey = kt[kt.index("private fun thimsyIsHotkey"):kt.index("private fun thimsyHotkey(")]
        self.assertEqual(re.findall(r"KEYCODE_(F\d)", is_hotkey), ["F2", "F4", "F6", "F8"])

    def test_the_last_fast_forward_is_the_one_left(self):
        """0007 edits 0005's F6 and 0009 then replaces it: one function, on the core's state."""
        kt = self.out[YABAUSE_KT]
        self.assertEqual(kt.count("private fun thimsyToggleFastForward()"), 1)
        ff = kt[kt.index("private fun thimsyToggleFastForward()"):kt.index("private fun thimsyExit()")]
        self.assertIn("YabauseRunnable.thimsySetFastForward(", ff)
        self.assertNotIn("setFrameLimitMode", ff)
        self.assertNotRegex(kt, r"\bthimsyFastForward\b")

    def test_the_shader_file_is_sent_before_each_filter(self):
        lines = [l.strip() for l in self.out[YABAUSE_KT].splitlines()]
        sent = [i for i, l in enumerate(lines) if l.startswith("YabauseRunnable.setCustomShader(")]
        filters = [i for i, l in enumerate(lines) if l.startswith("YabauseRunnable.setFilter(")]
        self.assertEqual((len(sent), len(filters)), (2, 2))
        self.assertTrue(sent[0] < filters[0] < sent[1] < filters[1])

    def body(self, name):
        cpp = self.out[YUI]
        start = cpp.index(f"YabauseRunnable_{name}(JNIEnv *env")
        return cpp[start:cpp.index("\n}\n", start)]

    def test_each_answered_request_waits_for_its_slot_and_its_own_answer(self):
        """0006: posted under the lock once the slot is free, numbered, and waited for by that number."""
        for name, message in ANSWERED.items():
            with self.subTest(name):
                self.assertEqual([l.strip() for l in self.body(name).splitlines()[2:-1]], [
                    "pthread_mutex_lock(&g_mtxGlLock);",
                    "while (s_req != MSG_NONE)",
                    "pthread_cond_wait(&g_cndReqFree, &g_mtxGlLock);",
                    f"s_req = {message};",
                    "const unsigned long thimsyTicket = ++s_replyAsked;",
                    *(["s_status = -1;"] if name == "screenshot" else []),
                    "pthread_mutex_unlock(&g_mtxGlLock);",
                    "pthread_mutex_lock(&g_mtxFuncSync);",
                    "while (s_replyDone < thimsyTicket)",
                    "pthread_cond_wait(&g_cndFuncSync, &g_mtxFuncSync);",
                    "pthread_mutex_unlock(&g_mtxFuncSync);"])

    def test_the_loop_answers_by_number_and_keeps_the_other_request(self):
        cpp = self.out[YUI]
        loop = cpp[cpp.index("void renderLoop()"):]
        self.assertEqual(loop.count("pthread_mutex_lock(&g_mtxFuncSync);\n                s_replyDone++;\n"
                                    "                pthread_cond_broadcast(&g_cndFuncSync);\n"
                                    "                pthread_mutex_unlock(&g_mtxFuncSync);"), len(ANSWERED))
        self.assertNotIn("pthread_cond_signal(&g_cndFuncSync)", cpp)
        order = [loop.index(s) for s in (
            "pthread_mutex_lock(&g_mtxGlLock);", "thimsyHeld = g_msg;", "g_msg = s_req;", "s_req = MSG_NONE;",
            "switch (g_msg)", "g_msg = thimsyHeld;", "pthread_cond_broadcast(&g_cndReqFree);",
            "        pthread_mutex_unlock(&g_mtxGlLock);")]
        self.assertEqual(order, sorted(order))
        # Pause and exit keep the old slot (0009 only ends fast forward before them).
        self.assertIn('VDP2ThimsySetFastForward(0, "pause");\n    g_msg = MSG_PAUSE;', cpp)
        self.assertIn('VDP2ThimsySetFastForward(0, "exit");\n        g_msg = MSG_RENDER_LOOP_EXIT;', cpp)


class YabaSanshiro2Build(util.TestCase):
    """build.sh's own steps that run without the image, and the pins it shares with other files."""

    def read_series(self, text):
        """build.sh's loop over patches/series, run on TEXT beside the real patches."""
        loop = re.search(r'(?ms)^patches=\(\)\nwhile .*?^done < "\$HERE/patches/series"$', build_sh()).group(0)
        here = self.path("here")
        shutil.copytree(PATCHES, os.path.join(here, "patches"), dirs_exist_ok=True)
        self.write("here/evil.sh", "exit 0\n")
        self.write("here/patches/series", text)
        script = self.write("loop.sh", 'set -euo pipefail\nHERE="$1"\n' + loop + '\nprintf "%s\\n" "${patches[@]}"\n')
        return subprocess.run([BASH, script, here], capture_output=True, text=True, timeout=60)

    def test_the_series_loop(self):
        if not shutil.which("bash"):
            self.skipTest("needs bash")
        r = self.read_series(read("patches", "series"))
        self.assertEqual((r.returncode, r.stdout.split()), (0, [name for name, _ in series()]), r.stderr)
        for name in ("../evil.sh", "0001-../../evil.sh", "0001-x.py", "evil.sh"):
            r = self.read_series(name + "  why\n")
            self.assertNotEqual(r.returncode, 0, name)
            self.assertIn("is not a patch name", r.stderr, name)
        r = self.read_series("0099-not-there.sh  why\n")
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("is missing", r.stderr)

    def test_the_manifest(self):
        """manifest.py on a source tree with the lines it reads: every patch and pin is in its output."""
        app = "src/yabause/src/android/"
        self.write(app + "app/build.gradle", "applicationId \"%s\"\nversionName '1.20.55'\nversionCode 372\n"
                                             "compileSdkVersion 36\nbuildToolsVersion '36.0.0'\n" % PACKAGE)
        self.write(app + "build.gradle", "classpath 'com.android.tools.build:gradle:8.13.0'\n"
                                         "classpath \"org.jetbrains.kotlin:kotlin-gradle-plugin:2.1.0\"\n")
        self.write(app + "gradle/wrapper/gradle-wrapper.properties", "distributionUrl=gradle-8.13-bin.zip\n")
        self.write(app + "gradle/wrapper/gradle-wrapper.jar", "jar")
        self.write("out/Y-source.tar.xz", "source")
        out = self.path("m.json")
        r = subprocess.run([sys.executable, "-B", os.path.join(TOOL, "manifest.py"), out, self.path("src"), TOOL,
                            self.path("out"), var("YABA_URL"), var("YABA_SHA256"), var("THIMSY_BUILD"), "arm64-v8a", "24",
                            "libs"] + [" ".join(s) for s in submodules()],
                           env=dict(os.environ, YABA_NAME="Y"), capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(out, encoding="utf-8") as f:
            m = json.load(f)
        self.assertEqual([(p["file"], p["sha256"]) for p in m["patches"]],
                         [(name, util.sha256_file(os.path.join(PATCHES, name))) for name, _ in series()])
        self.assertEqual([s["commit"] for s in m["submodules"]], [s[2] for s in submodules()])
        self.assertEqual((m["yabasanshiro2"]["applicationId"], m["yabasanshiro2"]["thimsy_build"]),
                         (PACKAGE, int(var("THIMSY_BUILD"))))
        self.assertEqual(list(m["outputs"]), ["Y-source.tar.xz"])

    def test_the_pins_are_the_same_everywhere(self):
        """The source, libchdr and libpng are pinned in more than one file: Android and Linux build
        the same ones, and the mirror holds the source of what was built."""
        linux = os.path.join(util.ROOT, "linux", "package", "yabasanshiro2")
        mk = util.slurp(os.path.join(linux, "yabasanshiro2.mk"), text=True)
        hashes = util.slurp(os.path.join(linux, "extra-downloads.hash"), text=True)
        self.assertIn(f"\nYABASANSHIRO2_VERSION = {var('YABA_VERSION')}\n", mk)
        self.assertIn(f"\nsha256  {var('YABA_SHA256')}  {var('YABA_URL').rsplit('/', 1)[1]}\n", hashes)
        chdr, png = re.search(r'^DOWNLOADED_BY_CMAKE="libchdr (\S+ [0-9a-f]{40}); libpng (\S+ sha256 [0-9a-f]{64})"$',
                              build_sh(), re.M).groups()
        mirror = dict(re.findall(r"(?m)^([A-Z0-9_]+)=(\S+)$", read("mirror-cmake-deps.sh")))
        self.assertEqual(f"{mirror['LIBCHDR_URL']} {mirror['LIBCHDR_REV']}", chdr)
        self.assertEqual(f"{mirror['LIBPNG_URL']} sha256 {mirror['LIBPNG_SHA256']}", png)
        self.assertIn(f"\nYABASANSHIRO2_LIBCHDR_VERSION = {mirror['LIBCHDR_REV']}\n", mk)
        # The archive is named after the build it belongs to.
        name = re.search(r'(?m)^name=.*$', read("mirror-cmake-deps.sh")).group(0)
        self.assertNotRegex(name, r"thimsy\d")
