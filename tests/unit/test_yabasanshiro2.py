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
        self.assertEqual([name for name, _ in series()][-4:],
                         [self.PATCH, "0006-one-render-request-at-a-time.sh", "0007-game-code-from-the-file.sh",
                          "0008-center-on-a-square-screen.sh"])
        self.assertGreaterEqual(int(var("THIMSY_BUILD")), 4)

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

    def test_fast_forward_is_double_speed(self):
        """F6 uses the app's Double mode (2): Unlimited (1) only drops the 60 Hz pacing, and each frame
        still waits for the screen's refresh (build 51 test)."""
        body = read("patches", self.PATCH)
        ff = body[body.index("private fun thimsyToggleFastForward()"):body.index("private fun thimsyExit()")]
        self.assertRegex(ff, r'"            if \(thimsyFastForward\) \{",\n\s*"                2",')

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
