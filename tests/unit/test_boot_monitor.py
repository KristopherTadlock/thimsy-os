"""A boot with a monitor attached comes up once (test 42 crash-looped system_server 158 times in 13
minutes: dp_dock_findings.md section 12). AudioDeviceBroker registers the monitor's audio device from
its constructor, while AudioService is still being built, and the accessory-plug unmute that follows
hit a null audio handler, or a null NotificationManager before onSystemReady(). That unmute now waits
for the service to be ready (GammaosEarlyUnmutes). And a system_server crash in the audio service no
longer counts against the monitor mode being applied, so such a crash loop can't drop a stored mode
or leave a permanent 'nonative' (GammaosScreenArrangement.knownCrash); another crash outside the
display code is let off at most CRASH_KEEPS starts in a row (MonitorModes.settle). Runs
GammaosEarlyUnmutesCheck on the host, compiled from the files patches/thimsy/0001-thimsy.patch
creates, and checks that AudioService and DisplayManagerService use both.
"""
import os
import re
import tempfile

from tests import util
from tests.unit import test_monitor_audio as monaudio
from tests.unit import test_screen_arrangement as arrangement

PATCH = arrangement.PATCH
REL_AUDIO = "frameworks/base/services/core/java/com/android/server/audio"
REL_JAVA = REL_AUDIO + "/GammaosEarlyUnmutes.java"
REL_CHECK = "frameworks/base/cmds/gammaos-nano/test/java/GammaosEarlyUnmutesCheck.java"
REL_SERVICE = REL_AUDIO + "/AudioService.java"
REL_DMS = arrangement.REL_DISPLAY + "/DisplayManagerService.java"
REL_ARRANGEMENT = arrangement.REL_DISPLAY + "/GammaosScreenArrangement.java"
REL_SA_CHECK = arrangement.REL_CHECK
REL_README = "frameworks/base/cmds/gammaos-nano/test/README.md"


def hunks(section_lines):
    """The section's hunks, each as the text of its lines (context and + lines, without the
    leading column), so code can be found in the order the file has it."""
    out = []
    for line in section_lines:
        if line.startswith("@@ "):
            out.append([])
        elif out and line[:1] in (" ", "+"):
            out[-1].append(line[1:])
    return ["\n".join(h) for h in out]


class BootMonitor(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.slurp(PATCH, text=True)
        cls.sections = monaudio.sections(cls.patch)

    def test_check_passes(self):
        tools = monaudio.java_tools()
        if not tools:
            self.skipTest("javac isn't on PATH or in the AOSP tree's prebuilts")
        javac, java = tools
        work = tempfile.mkdtemp(prefix="thimsy-bootmon-")
        try:
            sources = []
            for rel in (REL_JAVA, REL_CHECK):
                text = arrangement.new_file(self.patch, rel)
                self.assertIsNotNone(text, f"the patch doesn't create {rel}")
                sources.append(os.path.join(work, os.path.basename(rel)))
                with open(sources[-1], "w", encoding="utf-8") as f:
                    f.write(text)
            classes = os.path.join(work, "classes")
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", classes]
                                   + sources, timeout=300))
            proc = self.assertOk(util.run([java, "-cp", classes,
                                           "com.android.server.audio.GammaosEarlyUnmutesCheck"]))
            self.assertIn("all passed", proc.stdout)
        finally:
            util.rmtree(work)

    def test_helper_is_pure(self):
        java = arrangement.new_file(self.patch, REL_JAVA)
        self.assertIsNotNone(java)
        # Nothing from Android, so the check runs on the host.
        self.assertEqual(re.findall(r"(?m)^import (\S+);", java), ["java.util.ArrayList"])
        self.assertIn("synchronized boolean sendNow(int device) {", java)
        self.assertIn("synchronized int[] ready() {", java)

    def test_audio_service_waits_for_ready(self):
        section = self.sections.get(REL_SERVICE)
        self.assertIsNotNone(section, "the patch doesn't change AudioService")
        removed = [l for l in section if l.startswith("-") and not l.startswith("---")]
        self.assertEqual(removed, [], "AudioService's own lines stay as they are")
        hs = hunks(section)
        # The fifth: AudioManagerInternal's Thimsy pause and start around Nano's suspend (added only).
        # The sixth: an app's volume change shows Nano's volume bar in Nano mode (added only, popups45-6).
        self.assertLessEqual(len(hs), 6)
        text = "\n".join(hs)
        # A field with an initializer: the broker can ask before the constructor body runs.
        self.assertIn("    private final GammaosEarlyUnmutes mGammaEarlyUnmutes = "
                      "new GammaosEarlyUnmutes();", text)
        # The unmute waits until the service is ready, before it touches mAudioHandler.
        post = next(h for h in hs if "public void postAccessoryPlugMediaUnmute(int newDevice) {" in h)
        self.assertRegex(post, r"public void postAccessoryPlugMediaUnmute\(int newDevice\) \{\n"
                               r"(\s*//.*\n)+\s*if \(!mGammaEarlyUnmutes\.sendNow\(newDevice\)\) \{\n"
                               r"(.*\n){2}\s*return;\n\s*\}\n"
                               r"\s*sendMsg\(mAudioHandler, MSG_ACCESSORY_PLUG_MEDIA_UNMUTE")
        # The waiting ones are sent once mNm is there, on the audio handler.
        ready = next(h for h in hs if "mGammaEarlyUnmutes.ready()" in h)
        self.assertLess(ready.index("mNm = (NotificationManager) mContext.getSystemService("),
                        ready.index("for (int device : mGammaEarlyUnmutes.ready()) {"))
        self.assertIn("sendMsg(mAudioHandler, MSG_ACCESSORY_PLUG_MEDIA_UNMUTE, SENDMSG_QUEUE,\n"
                      "                    device, 0, null, 0);", ready)
        # And the unmute itself never reads a null NotificationManager.
        unmute = next(h for h in hs if "mNm.getZenMode()" in h)
        self.assertLess(unmute.index("if (mNm == null) {"), unmute.index("mNm.getZenMode()"))

    def test_audio_crash_doesnt_count_against_the_mode(self):
        java = arrangement.new_file(self.patch, REL_ARRANGEMENT)
        self.assertIsNotNone(java)
        self.assertIn('static final String FRAMEWORK_CRASH_FILE = "gammaos_framework_crash";', java)
        for prefix in ("com.android.server.display.", "com.android.server.wm.Display",
                       "android.hardware.display.", "android.view.Display",
                       "android.view.SurfaceControl"):
            self.assertIn(f'"{prefix}",', java)
        # The audio service is a known crash, never display code.
        display = java[java.index("String[] DISPLAY_CODE = {"):]
        display = display[:display.index("};")]
        self.assertNotIn('"com.android.server.audio', display)
        known = java[java.index("String[] KNOWN_OTHER_CODE = {"):]
        known = known[:known.index("};")]
        self.assertIn('"com.android.server.audio.",', known)
        self.assertIn("static final int CRASH_KEEPS = 2;", java)
        dms = monaudio.added(self.sections[REL_DMS])
        # The crash is noted before RuntimeInit's handler kills system_server, and only one
        # outside the display code (crashFileLine is null for a display crash).
        self.assertIn("final String line = GammaosScreenArrangement.crashFileLine(thread.getName(), e);", dms)
        self.assertIn("if (line != null) {", dms)
        self.assertIn("if (next != null) next.uncaughtException(thread, e);", dms)
        self.assertIn("Thread.setDefaultUncaughtExceptionHandler((thread, e) -> {", dms)
        # Installed once, at onStart, before the display adapters (so before any monitor).
        self.assertRegex("\n".join(hunks(self.sections[REL_DMS])), r"gammaosSettleApplyingLocked\(\);\n\s*\}\n(\s*//.*\n)*"
                              r"\s*gammaosWatchFrameworkCrash\(\);\n"
                              r"\s*mHandler\.sendEmptyMessage\(MSG_REGISTER_DEFAULT_DISPLAY_ADAPTERS\);")
        # The next start reads (and deletes) the note: after a known crash the markers only go,
        # as after a clean end, and nothing is dropped; after another one they go at most
        # CRASH_KEEPS starts in a row (review round 1).
        self.assertIn("final String crash = gammaosTakeFrameworkCrash();", dms)
        self.assertIn("&& crash.startsWith(GammaosScreenArrangement.KNOWN_CRASH_TAG);", dms)
        self.assertIn("for (String key : store.settle(cleanEnd || knownCrash, crash != null)) {", dms)
        self.assertIn("if (!file.delete()) Slog.w(TAG, \"GammaOS: can't delete \" + file);", dms)
        # The host check has test 42's two crashes and the loop.
        check = arrangement.new_file(self.patch, REL_SA_CHECK)
        self.assertIn('"com.android.server.audio.AudioService.postAccessoryPlugMediaUnmute"', check)
        self.assertIn('"com.android.server.audio.AudioService.onAccessoryPlugMediaUnmute"', check)
        self.assertIn('check("audio crash loop, mode and native step kept"', check)
        self.assertIn('check("other crash, one more, dropped"', check)

    def test_readme_has_the_command(self):
        readme = monaudio.added(self.sections[REL_README])
        self.assertIn("com.android.server.audio.GammaosEarlyUnmutesCheck", readme)
        self.assertIn("tests/unit/test_boot_monitor.py", readme)
        self.assertTrue(re.search(r"GammaosEarlyUnmutes\.java \\\n", readme))
