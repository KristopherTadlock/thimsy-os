"""tools/gpu-lock-test and scripts/build_gpu_lock_test.sh (PLAN.md section 6)."""
import os
import re
import subprocess
import xml.etree.ElementTree as ET
import zipfile

from tests import util

APP = os.path.join(util.ROOT, "tools", "gpu-lock-test")
SCRIPT = os.path.join(util.SCRIPTS, "build_gpu_lock_test.sh")
ANDROID = "{http://schemas.android.com/apk/res/android}"
MODES = ("hog", "hang", "stall", "ui-freeze", "probe")
TOOLS = ("javac", "keytool", "aapt2", "d8", "zipalign", "apksigner", "zip")


def java_sources():
    src = os.path.join(APP, "src")
    out = {}
    for d, _, files in os.walk(src):
        for name in files:
            if name.endswith(".java"):
                out[os.path.relpath(os.path.join(d, name), src)] = util.slurp(os.path.join(d, name), text=True)
    return out


def android_jar():
    """ANDROID_JAR, THIMSY_ANDROID_JAR, the AOSP tree's API 34 public android.jar, or the oldest one from
    API 34 on in the Android SDK (ANDROID_HOME, as on GitHub's runners); None if none."""
    jars = [os.environ.get("ANDROID_JAR"), os.environ.get("THIMSY_ANDROID_JAR"),
            os.path.join(util.AOSP, "prebuilts/sdk/34/public/android.jar")]
    platforms = os.path.join(os.environ.get("ANDROID_HOME") or os.devnull, "platforms")
    found = []
    for name in os.listdir(platforms) if os.path.isdir(platforms) else ():
        m = re.fullmatch(r"android-(\d+)(?:\.\d+)?", name)
        if m and int(m.group(1)) >= 34:
            found.append((int(m.group(1)), name))
    jars += [os.path.join(platforms, name, "android.jar") for _, name in sorted(found)]
    return next((jar for jar in jars if jar and os.path.isfile(jar)), None)


class Sources(util.TestCase):
    def test_manifest(self):
        root = ET.parse(os.path.join(APP, "AndroidManifest.xml")).getroot()
        self.assertEqual(root.get("package"), "org.thimsy.gpulocktest")
        sdk = root.find("uses-sdk")
        self.assertEqual(sdk.get(ANDROID + "minSdkVersion"), "25")
        self.assertEqual(sdk.get(ANDROID + "targetSdkVersion"), "34")
        activities = root.findall("application/activity")
        self.assertEqual([a.get(ANDROID + "name") for a in activities], [".Main"])
        main = activities[0]
        self.assertEqual(main.get(ANDROID + "exported"), "true")
        filters = [([a.get(ANDROID + "name") for a in f.findall("action")],
                    [c.get(ANDROID + "name") for c in f.findall("category")])
                   for f in main.findall("intent-filter")]
        self.assertIn((["android.intent.action.MAIN"], ["android.intent.category.LAUNCHER"]), filters)
        self.assertIn("Fullscreen", main.get(ANDROID + "theme"))
        # Built from the manifest alone: no resource references of its own.
        self.assertNotRegex(util.slurp(os.path.join(APP, "AndroidManifest.xml"), text=True), r'"@(?!android:)')
        self.assertFalse(os.path.exists(os.path.join(APP, "res")))

    def test_modes_everywhere(self):
        sources = java_sources()
        self.assertIn(os.path.join("org", "thimsy", "gpulocktest", "Main.java"), sources)
        java = "\n".join(sources.values())
        readme = util.slurp(os.path.join(APP, "README.md"), text=True)
        for mode in MODES:
            self.assertIn(f'"{mode}"', java, mode)
            self.assertIn(f"`{mode}`", readme, mode)
        self.assertIn('"GpuLockTest"', java)
        self.assertIn(
            '"Test app: locks up the graphics. Press the function button for the Quick Menu (the CPU Quick Menu when the graphics are stuck) and choose Close App."', java)
        for package in sources.values():
            self.assertTrue(package.startswith("package org.thimsy.gpulocktest;"))
        # No AndroidX, no NDK.
        self.assertNotIn("androidx.", java)
        self.assertNotIn("System.loadLibrary", java)
        # stall: the fence wait with no timeout, and the UI thread waiting on the GL thread.
        self.assertIn("GL_TIMEOUT_IGNORED", java)
        self.assertIn("CountDownLatch", java)
        self.assertIn("queueEvent", java)
        self.assertIn("0x7fffffff", java)
        self.assertIn("not** part of the image", readme)

    def test_an_intents_mode_waits_for_the_device(self):
        """The activity is exported (the launcher's), so any caller can name a mode: it only starts after
        Start on the device, with Cancel focused; the app's own buttons and keys start at once."""
        main = java_sources()[os.path.join("org", "thimsy", "gpulocktest", "Main.java")]
        ask = main[main.index("private void askFromIntent("):main.index("private void startPending(")]
        self.assertNotRegex(ask, r"choose\(m\);\s*\n\s*\}\s*$")
        self.assertIn("pendingMode = m;", ask)
        self.assertIn("cancelButton.requestFocus();", ask)
        self.assertIn('intent.removeExtra("mode");', ask)
        start = main[main.index("private void startPending("):main.index("private void cancelPending(")]
        self.assertIn("choose(m);", start)
        # Only the confirmation and the unknown-mode report call choose() from the intent's path.
        self.assertEqual(ask.count("choose(m);"), 1)
        self.assertIn("// only reports the unknown mode", ask)
        self.assertNotIn("chooseFromIntent", main)
        self.assertIn("askFromIntent(getIntent());", main)
        self.assertIn("if (state == null)", main)
        readme = util.slurp(os.path.join(APP, "README.md"), text=True)
        self.assertIn("choose Start", readme)
        self.assertIn("choose Start on the device", util.slurp(SCRIPT, text=True))

    def test_the_sources_compile(self):
        """The whole APK is only built by hand; a type error shows here (javac and an android.jar alone)."""
        javac, _ = util.java_tools()
        jar = android_jar()
        if not javac:
            self.skipTest("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts")
        if not jar:
            if os.environ.get("THIMSY_NEED_JAVA") == "1":
                self.fail("THIMSY_NEED_JAVA=1, but no android.jar of API 34 or later in ANDROID_HOME")
            self.skipTest("set ANDROID_JAR to an android.jar of API 34 or later")
        classes = self.path("classes")
        os.makedirs(classes)
        src = os.path.join(APP, "src")
        self.assertOk(util.run([javac, "-source", "11", "-target", "11", "-nowarn", "-encoding", "UTF-8",
                                "-classpath", jar, "-d", classes]
                               + [os.path.join(src, name) for name in sorted(java_sources())], timeout=300))

    def test_a_verdict_is_about_its_own_draw(self):
        """The probe's clock starts after the earlier draws have ended, on a context that still lives; a
        stall on a lost context goes back for a new one; each choice of a mode starts it."""
        java = java_sources()[os.path.join("org", "thimsy", "gpulocktest", "GpuRenderer.java")]

        def body(signature):
            b = java[java.index(signature):]
            return b[:b.index("\n    }\n")]

        def in_order(text, *parts):
            at = [text.index(p) for p in parts]
            self.assertEqual(at, sorted(at), parts)

        in_order(body("private void probe(long now) {"), "waitForEarlierDraws()", "checkErrors(now);",
                 "if (lossReported) {", "long t0 = System.nanoTime();", "draw(n);")
        in_order(body("private void stallForever() {"), "draw(HANG_ITERATIONS);", "int reset = resetStatus();",
                 "contextLost(", "if (lossReported) {\n                return;")
        in_order(body("public void onDrawFrame("), "if (want != requestSeen) {", "enter(want[0]);",
                 "if (lossReported) {", "switch (mode) {")

    def test_build_script(self):
        script = util.slurp(SCRIPT, text=True)
        self.assertIn("\nset -euo pipefail\n", script)
        self.assertIn('${ANDROID_JAR:?', script)
        loop = re.search(r"for tool in ([^;]+); do", script)
        self.assertEqual(tuple(loop.group(1).split()), TOOLS)
        self.assertIn("adb install -r", script)
        self.assertIn("adb shell am start -n org.thimsy.gpulocktest/.Main --es mode hog", script)

    def test_needs_android_jar(self):
        proc = util.run(["bash", SCRIPT, self.path("out.apk")], env={"ANDROID_JAR": ""})
        self.assertFails(proc, "ANDROID_JAR")
        self.assertFalse(os.path.exists(self.path("out.apk")))

    def test_usage(self):
        self.assertFails(util.run(["bash", SCRIPT]), "usage: build_gpu_lock_test.sh OUT_APK [KEYSTORE]")


def java_major(javac):
    """The major version javac reports (8 for "javac 1.8.0_x", 17 for "javac 17.0.x"); 0 if unknown."""
    proc = subprocess.run([javac, "-version"], capture_output=True, text=True)
    m = re.search(r"javac (\d+)(?:\.(\d+))?", proc.stdout + proc.stderr)
    if not m:
        return 0
    major = int(m.group(1))
    return int(m.group(2) or 0) if major == 1 else major


@util.slow
class Build(util.TestCase):
    def test_build(self):
        path = util.need(self, *TOOLS)
        if java_major(util.which("javac")) < 11:
            self.skipTest("javac is older than 11 (the build uses -source 11)")
        jar = android_jar()
        if not jar:
            self.skipTest("set ANDROID_JAR (or THIMSY_ANDROID_JAR) to an API 34 android.jar")
        apk = self.path("out", "gpu-lock-test.apk")
        keystore = self.path("ks", "test.keystore")
        env = {"ANDROID_JAR": jar}
        self.assertOk(util.run(["bash", SCRIPT, apk], env=env, path_prepend=path, timeout=600))
        with zipfile.ZipFile(apk) as z:
            names = z.namelist()
            self.assertIn("classes.dex", names)
            self.assertIn("AndroidManifest.xml", names)
            self.assertTrue(z.read("classes.dex").startswith(b"dex\n"))
        self.assertOk(util.run([util.which("apksigner"), "verify", apk], path_prepend=path))
        # A KEYSTORE that doesn't exist is made, and used again by the next build.
        self.assertOk(util.run(["bash", SCRIPT, apk, keystore], env=env, path_prepend=path, timeout=600))
        self.assertTrue(os.path.isfile(keystore))
        self.assertOk(util.run(["bash", SCRIPT, apk, keystore], env=env, path_prepend=path, timeout=600))
        self.assertOk(util.run([util.which("apksigner"), "verify", apk], path_prepend=path))
