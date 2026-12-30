"""Nano mode without SystemUI (nano_systemui_plan.md 5.2-5.6): Nano's pop-ups for Android's debugging
confirmations, SystemUI and Seedvault never started in Nano mode, System > Backup without the backup
service, and gammapad's log.

Runs PromptCheck (tests/fixtures/nano_prompt) against ThimsyPromptCodec, ThimsyPromptPolicy and
NanoProcessGuard as the Thimsy patch creates them: who may answer, the fresh-press rule,
timeouts and lost Nanos all end in deny. Builds Nano's side (NanoPrompt.cpp) with g++ to check that
each side reads what the other writes, and that every language's pop-up text fits at 640x480, 720x720,
1280x720, 1920x1080 and 480x640 with the longest values, in the fonts test_text_fit.py finds. Text
checks on the patch cover the hooks, the SELinux types and Android mode (no change there).
"""
import json
import os
import re
import shutil
import subprocess
import tempfile

from tests import util
from tests.unit import test_monitor_audio as monaudio
from tests.unit import test_nano_units as units
from tests.unit import test_screen_arrangement as arrangement
from tests.unit import test_text_fit as textfit

FIX = os.path.join(util.TESTS, "fixtures", "nano_prompt")
GAMMAOS = "frameworks/base/services/core/java/com/android/server/gammaos"
JAVA = ("NanoProcessGuard.java", "ThimsyPromptCodec.java", "ThimsyPromptPolicy.java")
NANO = "frameworks/base/cmds/gammaos-nano"
ADB = "frameworks/base/services/core/java/com/android/server/adb/AdbDebuggingManager.java"
USB = "frameworks/base/services/usb/java/com/android/server/usb/UsbUserPermissionManager.java"
STARTER = "frameworks/base/services/core/java/com/android/server/wm/ActivityStarter.java"
PROCLIST = "frameworks/base/services/core/java/com/android/server/am/ProcessList.java"
SYSSERVER = "frameworks/base/services/java/com/android/server/SystemServer.java"
SERVICE = GAMMAOS + "/ThimsyPromptService.java"
BACKUP = "packages/apps/Settings/src/com/android/settings/backup/BackupSettingsHelper.java"
PRIVACY = "packages/apps/Settings/src/com/android/settings/backup/PrivacySettingsUtils.java"
GAMMAPAD = "frameworks/native/services/gammapad/InputTransformer.cpp"
SEPOLICY = "system/sepolicy/private/"
CHECKS = ("guard", "clean", "json", "replies", "allow_needs_a_fresh_press", "replies_for_another_request_are_ignored",
          "timeouts_deny", "busy_is_asked_again", "no_reply_in_3_s", "no_nano", "handoff_waits_10_s", "nano_lost",
          "newer_requests", "time_left", "phase2_to_5_types", "usb_requests_merge_and_queue", "refused_starts",
          "battery_warning", "banners")
# The pop-up texts (NanoMenuPrompt.cpp's renderPrompt) and the dual screen card.
WIFI = ("Allow wireless debugging on this network?", "Network name (SSID)", "Wi-Fi address (BSSID)",
        "Always allow on this network")
USBT = ("Allow USB debugging?", "The computer's RSA key fingerprint is:", "Always allow from this computer")
COMMON = ("Deny", "Allow", "%d s left", "Answer on the other screen")
# Phases 2-5: USB permission (no box, D21), Battery Saver, the brightness bar, and the banners' notices.
USBPERM = ("Allow an app to use a USB device?", "Allow an app to use a USB accessory?", "App", "USB device",
           "USB accessory", "It could record audio through this device.")
SAVER = ("Turn on Battery Saver?",
         "Battery Saver limits background activity and some visual effects so the battery lasts longer.",
         "Cancel", "Turn on")
# Settings' Battery Saver schedule, the first time (SystemUI's confirmOnly dialog).
SCHEDULE = ("Turn on the Battery Saver schedule?", "It turns on by itself when the battery is at %d%%.")
BRIGHT = ("Brightness", "Done", "Left and Right change it")
NOTICES = ("Screen capture isn't available in Nano mode", "Not available in Nano mode",
           "The microphone or camera is blocked. Unblock it in Android mode.",
           "An app can't read the system log in Nano mode", "Battery low: %d%% left",
           "Internal storage failed. Changes made now are lost at restart.",
           "Storage space running out. Some system functions may not work.",
           "Internal storage is full. Changes to settings may be lost.",
           "The device did not wake up. It now uses a lighter sleep, which needs more battery.",
           "Can't use this card or drive: wrong partition table. Copy its files to a computer, then repartition it.",
           "This drive is read-only: it was not removed safely last time. Let a Windows computer check it, then eject it there.",
           "This drive is read-only: Windows on it is only asleep. Start that Windows and shut it down fully.",
           "The app did not start", "The game did not start",
           "All 16 players are taken. This controller waits for a free player.")
# "Mouse Mode: On" over a game or app (CU-ARCD-PAD-MENUS-5), of words the menus have already.
MOUSE = ("Mouse Mode", "On", "Off")
NEW_KEYS = USBPERM + SAVER + SCHEDULE + BRIGHT + NOTICES
# Keys Nano had before (their translations are checked where they were added).
OLD_KEYS = ("App", "Cancel", "Done", "Brightness")
SCREENS = ((640, 480), (720, 720), (1280, 720), (1920, 1080), (480, 640))
TOAST = "frameworks/base/services/core/java/com/android/server/notification/toast/TextToastRecord.java"
USBGROUP = "frameworks/base/services/usb/java/com/android/server/usb/UsbProfileGroupSettingsManager.java"
AMS = "frameworks/base/services/core/java/com/android/server/am/ActivityManagerService.java"
LOGCAT = "frameworks/base/services/core/java/com/android/server/logcat/LogcatManagerService.java"
AUDIO = "frameworks/base/services/core/java/com/android/server/audio/AudioService.java"
PWM = "frameworks/base/services/core/java/com/android/server/policy/PhoneWindowManager.java"
WMPOLICY = "frameworks/base/services/core/java/com/android/server/policy/WindowManagerPolicy.java"


class Java(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.error = None
        cls.javac, cls.java_bin = util.java_tools()
        if not (cls.javac and cls.java_bin):
            cls.error = "no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts"
            return
        patch = util.thimsy_patch(text=True)
        cls.work = tempfile.mkdtemp(prefix="thimsy-prompt-")
        cls.classes = os.path.join(cls.work, "classes")
        os.makedirs(cls.classes)
        srcs = [os.path.join(FIX, "PromptCheck.java")]
        for name in JAVA:
            text = arrangement.new_file(patch, f"{GAMMAOS}/{name}")
            assert text is not None, f"the patch doesn't create {name}"
            srcs.append(os.path.join(cls.work, name))
            with open(srcs[-1], "w", encoding="utf-8") as f:
                f.write(text)
        proc = util.run([cls.javac, "-nowarn", "-encoding", "UTF-8", "-d", cls.classes] + srcs, timeout=300)
        if proc.returncode:
            raise AssertionError("javac failed:\n" + proc.stdout + proc.stderr)

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "work", None):
            util.rmtree(cls.work)

    def setUp(self):
        super().setUp()
        if self.error:
            self.skipTest(self.error)

    def java(self, *args, input=None):
        return self.assertOk(util.run([self.java_bin, "-Dfile.encoding=UTF-8", "-cp", self.classes,
                                       "com.android.server.gammaos.PromptCheck"] + list(args), input=input))

    def test_checks_pass(self):
        """The guard, the codec and the policy: see PromptCheck.java for each check."""
        out = self.java().stdout
        for name in CHECKS:
            self.assertIn(f"PASS {name}\n", out)
        self.assertNotIn("FAIL", out)
        self.assertTrue(out.endswith("ALL PASSED\n"), out)

    def test_java_reads_what_nano_writes(self):
        """Every reply and ready line NanoPrompt_test.cpp expects Nano to write is read by system_server."""
        test = arrangement.shipped_text(util.thimsy_patch(text=True), f"{NANO}/test/unit/NanoPrompt_test.cpp")
        self.assertIsNotNone(test)
        replies = sorted(set(re.findall(r'"([0-9]+\.[0-9]+\|(?:-|[0-9a-f]{16})\|[^"]+)"', test)))
        self.assertGreaterEqual(len(replies), 4)
        out = self.java("reply", input="".join(r + "\n" for r in replies)).stdout.splitlines()
        self.assertEqual(len(out), len(replies))
        for r, o in zip(replies, out):
            self.assertNotEqual(o, "-", r)
        types = "adb_wifi,adb_usb,usb_permission,battery_saver,brightness"
        ready = re.findall(r'"([0-9]+\|1\|' + types + r'\|home)"', test)
        self.assertEqual(ready, ["77|1|" + types + "|home"])
        self.assertEqual(self.java("ready", input=ready[0] + "\n").stdout, f"77 1 {types} home\n")
        # Every type Nano lists is one system_server asks for.
        codec = arrangement.new_file(util.thimsy_patch(text=True), f"{GAMMAOS}/ThimsyPromptCodec.java")
        for t in types.split(","):
            self.assertIn(f'= "{t}";', codec)

    def test_nano_reads_what_java_writes(self):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        exe, work = build_driver(self, gxx)
        try:
            request = self.java("json").stdout
            proc = self.assertOk(util.run([exe, "parse", "4242"], input=request))
            # Ok, adb_wifi; the quotes, the bidi override, the line break and the isolate are gone.
            self.assertEqual(proc.stdout, "0 1 Café WiFi|aa:bb:cc:dd:ee:ff||1|60000\n")
            proc = self.assertOk(util.run([exe, "parse", "4243"], input=request))
            self.assertTrue(proc.stdout.startswith("3 "), "another id is refused: " + proc.stdout)
            # usb_permission (type 3): the label and device cleaned, no box (D21), 30 s.
            request = self.java("json_usb").stdout
            proc = self.assertOk(util.run([exe, "parse_usb", "4244"], input=request))
            self.assertEqual(proc.stdout, "0 3 DolphinEmu|org.dolphinemu.dolphinemu|WUP-028|0|0|0|30000\n")
            # The banners: an app's toast (cleaned) and a notice by its key.
            proc = self.assertOk(util.run([exe, "toast", "77"], input=self.java("toast").stdout))
            self.assertEqual(proc.stdout, "0 0 You are now a developer!|com.android.settings|||2000\n")
            proc = self.assertOk(util.run([exe, "toast", "78"], input=self.java("notice").stdout))
            self.assertEqual(proc.stdout, "0 1 ||battery_low|15|4000\n")
        finally:
            util.rmtree(work)


def build_driver(case, gxx):
    """tests/fixtures/nano_prompt/fit.cpp with NanoPrompt.cpp, NanoJson.cpp and NanoTextWrap.cpp as the
    patch ships them."""
    patch = util.thimsy_patch(text=True)
    rels = ("NanoPrompt.h", "NanoPrompt.cpp", "NanoJson.h", "NanoJson.cpp", "NanoTextWrap.h", "NanoTextWrap.cpp")
    texts = units.sources_or_skip(case, rels, patch)
    work = tempfile.mkdtemp(prefix="thimsy-promptfit-")
    # Goes even when the compile below fails (before the callers' own clean-up gets the folder).
    case.addCleanup(util.rmtree, work)
    srcs = []
    for rel, text in zip(rels, texts):
        with open(os.path.join(work, rel), "w", encoding="utf-8") as f:
            f.write(text)
        if rel.endswith(".cpp"):
            srcs.append(os.path.join(work, rel))
    exe = os.path.join(work, "fit")
    case.assertOk(util.run([gxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I", work,
                            os.path.join(FIX, "fit.cpp")] + srcs + util.nano_rust(work) + ["-o", exe], timeout=300))
    return exe, work


class Fit(textfit.TextCase):
    """Every language's pop-up fits without cutting Nano's own text (NanoPrompt's layout: smaller text
    first, untrusted values cut with "..."), with a 32-character SSID of the widest letter."""

    def test_every_language_translates_them(self):
        for key in WIFI + USBT + COMMON + NEW_KEYS:
            self.assertTranslated(key, same_ok=key in OLD_KEYS)

    def test_the_prompt_uses_them(self):
        """These are all the texts NanoMenuPrompt.cpp shows: a new one is measured below too."""
        added = monaudio.added(self.sections[f"{NANO}/NanoMenuPrompt.cpp"])
        calls = re.findall(r'\btrDyn\(((?:"(?:[^"\\\n]|\\.)*"|[^")])*)\)', added)
        shown = {text for call in calls for text in textfit.literals(call)}
        # "app" and "on": the arguments of launch_failed and mouse_mode.
        self.assertEqual(shown - {"app", "on"}, set(WIFI + USBT + COMMON + NEW_KEYS + MOUSE))

    def test_it_fits(self):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        chain = self.chain
        exe, work = build_driver(self, gxx)
        try:
            langs = {}
            for key in WIFI + USBT + COMMON + NEW_KEYS + MOUSE:
                for lang, text in self.texts(key):
                    langs.setdefault(lang, {})[key] = text
            cases = []
            ssid = "W" * 32
            fp = ":".join(["DD"] * 16)
            label = "W" * 64   # the longest app label and device name system_server sends
            pkg = "org.example." + "w" * 60
            for lang, tr in sorted(langs.items()):
                g = lambda k: tr[k]
                foot = g("%d s left").replace("%d", "60")
                for w, h in SCREENS:
                    for acc in (0, 1):
                        cases.append((f"{lang}-usbperm{acc}-{w}x{h}",
                                      [("TITLE", g(USBPERM[acc])), ("ROW", "0\t" + g("App")), ("ROW", "1\t" + label),
                                       ("ROW", "1\t" + pkg), ("ROW", "0\t" + g(USBPERM[3 + acc])),
                                       ("ROW", "1\t" + label), ("ROW", "0\t" + g(USBPERM[5])),
                                       ("DENY", g("Deny")), ("ALLOW", g("Allow")), ("FOOT", foot)], w, h))
                    cases.append((f"{lang}-saver-{w}x{h}",
                                  [("TITLE", g(SAVER[0])), ("ROW", "0\t" + g(SAVER[1])), ("DENY", g("Cancel")),
                                   ("ALLOW", g("Turn on")), ("FOOT", foot)], w, h))
                    cases.append((f"{lang}-schedule-{w}x{h}",
                                  [("TITLE", g(SCHEDULE[0])), ("ROW", "0\t" + g(SAVER[1])),
                                   ("ROW", "0\t" + g(SCHEDULE[1]).replace("%d%%", "75%").replace("%%%d", "%75")),
                                   ("DENY", g("Cancel")), ("ALLOW", g("Turn on")), ("FOOT", foot)], w, h))
                    cases.append((f"{lang}-bright-{w}x{h}",
                                  [("TITLE", g("Brightness")), ("BAR", "0.5"), ("DENY", g("Done")),
                                   ("FOOT", g("Left and Right change it"))], w, h))
                    for state in MOUSE[1:]:
                        cases.append((f"{lang}-mouse{state}-{w}x{h}", [("BANNER", f"{g(MOUSE[0])}: {g(state)}")], w, h))
                    for i, key in enumerate(NOTICES):
                        cases.append((f"{lang}-notice{i}-{w}x{h}",
                                      [("BANNER", g(key).replace("%d%%", "100%").replace("%%%d", "%100"))], w, h))
                for w, h in SCREENS:
                    cases.append((f"{lang}-wifi-{w}x{h}",
                                  [("TITLE", g(WIFI[0])), ("ROW", "0\t" + g(WIFI[1])), ("ROW", "1\t" + ssid),
                                   ("ROW", "0\t" + g(WIFI[2])), ("ROW", "1\taa:bb:cc:dd:ee:ff"), ("CHECK", g(WIFI[3])),
                                   ("DENY", g("Deny")), ("ALLOW", g("Allow")), ("FOOT", foot)], w, h))
                    cases.append((f"{lang}-usb-{w}x{h}",
                                  [("TITLE", g(USBT[0])), ("ROW", "0\t" + g(USBT[1])), ("ROW", "1\t" + fp[:23]),
                                   ("ROW", "1\t" + fp[24:]), ("CHECK", g(USBT[2])), ("DENY", g("Deny")),
                                   ("ALLOW", g("Allow")), ("FOOT", foot)], w, h))
            cps = sorted({ord(c) for _n, rows, _w, _h in cases for _t, v in rows for c in v} | {ord("?"), ord(".")})
            lines = []
            for cp in cps:
                face = next((f for f in chain if cp in f.cmap), None)
                if face is None:
                    continue
                lines.append(f"{cp} {face.advance(cp)} {face.upem}")
            body = [str(len(lines))] + lines
            for name, rows, w, h in cases:
                body.append(f"CASE {w} {h} {name}")
                body += [f"{t}\t{v}" for t, v in rows]
                body.append("END")
            path = os.path.join(work, "cases.txt")
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write("\n".join(body) + "\n")
            out = self.assertOk(util.run([exe, "layout", path])).stdout.split("\n")
            self.assertEqual(len(out), len(cases) + 1)
            bad = [row for row in out if row and row.split()[1] != "1"]
            self.assertEqual(bad, [])
        finally:
            util.rmtree(work)


class Patch(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.sections = monaudio.sections(cls.patch)

    def added(self, rel):
        self.assertIn(rel, self.sections, rel)
        return monaudio.added(self.sections[rel])

    def post(self, rel):
        """The section's hunks as the patch leaves them: its context and + lines."""
        self.assertIn(rel, self.sections, rel)
        return "\n".join(l[1:] for l in self.sections[rel]
                         if l[:1] in " +" and not l.startswith("+++"))

    def test_android_mode_keeps_systemuis_pop_ups(self):
        """The components that name SystemUI's pop-ups are not changed (they are the same in both
        modes), and every Nano mode path is behind the mode SystemServer reads once from
        sys.gammaos.minimal_boot, never a persist property."""
        for rel, lines in self.sections.items():
            if rel.endswith("core/res/res/values/config.xml"):
                changed = [l for l in lines if l[:1] in "+-" and not l.startswith(("+++", "---"))]
                self.assertFalse([l for l in changed if "config_customAdb" in l or "config_usb" in l])
        ss = self.added(SYSSERVER)
        self.assertIn('NanoProcessGuard.setNanoMode(\n                SystemProperties.getBoolean("sys.gammaos.minimal_boot", false));', ss)
        self.assertIn("if (minimalBoot) {\n                t.traceBegin(\"StartThimsyPromptService\");", ss)
        post = self.post(SYSSERVER)
        self.assertLess(post.index("StartThimsyPromptService"), post.index("// Start ADB Debugging Service"))
        guard = arrangement.new_file(self.patch, f"{GAMMAOS}/NanoProcessGuard.java")
        self.assertNotIn("persist.", guard)
        self.assertIn("NanoProcessGuard.nanoMode() && SystemProperties.getBoolean(PROP_ENABLE, true)",
                      arrangement.new_file(self.patch, SERVICE))
        adb = self.added(ADB)
        self.assertEqual(adb.count("if (NanoProcessGuard.nanoMode()) {"), 2)
        self.assertEqual(adb.count("if (prompt == null || !prompt.isActive()) {"), 2)

    def test_systemui_is_never_started_in_nano_mode(self):
        starter = self.added(STARTER)
        self.assertIn("NanoProcessGuard.refusesNow(\n                aInfo.packageName)) {", starter)
        self.assertIn("abort = true;", starter)
        proc = self.added(PROCLIST)
        self.assertIn("NanoProcessGuard.refusesNow(info.packageName)) {", proc)
        self.assertIn("return null;", proc)
        # ProcessList's check is the first thing the start does.
        self.assertRegex(self.post(PROCLIST), r"Runnable crashHandler\) \{\n\s+// Thimsy")

    def test_the_stock_requests_are_answered_without_the_pop_ups(self):
        """Without Nano's pop-ups (kill switch off), a new USB key is refused at once and a USB
        permission request gets granted=false, so neither waits for an answer that never comes."""
        adb = self.post(ADB)
        key = adb[adb.index("private void startConfirmationForKey"):]
        self.assertRegex(key, r"if \(prompt == null \|\| !prompt\.isActive\(\)\) \{\n[^}]*denyDebugging\(\);\n\s+return;")
        usb = self.added(USB)
        self.assertIn("if (NanoProcessGuard.nanoMode()) {", usb)
        self.assertIn("denied.putExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false);", usb)
        self.assertIn("pi.send(mContext, 0, denied);", usb)
        self.assertNotIn("EXTRA_PERMISSION_GRANTED, true", usb)

    def test_only_system_server_callbacks_grant(self):
        """No added line anywhere calls a grant API but the pop-up callbacks (AdbDebuggingManager's two,
        UsbUserPermissionManager's USB permission, ThimsyPromptService's Battery Saver), and those only for
        an allowed answer. No persistent USB permission or default app is ever set (D21)."""
        grants = re.compile(r"\b(allowDebugging|allowWirelessDebugging|grantDevicePermission|grantAccessoryPermission|"
                            r"setDevicePackage|setAccessoryPackage|setDevicePersistentPermission|"
                            r"setAccessoryPersistentPermission|setPowerSaveModeEnabled)\(")
        found = {}
        for rel, lines in self.sections.items():
            for l in lines:
                if l.startswith("+") and not l.startswith("+++") and grants.search(l):
                    found.setdefault(rel, []).append(l[1:].strip())
        self.assertEqual(sorted(found), sorted([ADB, USB, SERVICE]))
        self.assertEqual(found[ADB], ["allowWirelessDebugging(always, bssid);", "allowDebugging(always, key);"])
        self.assertEqual(found[USB], ["grantDevicePermission(device, uid);", "grantAccessoryPermission(accessory, uid);"])
        self.assertEqual(found[SERVICE], ["if (pm != null) pm.setPowerSaveModeEnabled(true);"])
        adb = self.added(ADB)
        self.assertIn("if (allowed) {\n                            allowWirelessDebugging(always, bssid);", adb)
        self.assertIn("if (allowed) {\n                            allowDebugging(always, key);", adb)
        usb = self.added(USB)
        self.assertIn("final boolean pending = mNanoAsks.remove(mine);\n"
                      "                        granted = allowed && pending;\n"
                      "                        if (granted) {\n"
                      "                            if (device != null) {\n"
                      "                                grantDevicePermission(device, uid);\n"
                      "                            } else {\n"
                      "                                grantAccessoryPermission(accessory, uid);", usb)
        service = arrangement.new_file(self.patch, SERVICE)
        saver = service[service.index("private void requestBatterySaver()"):]
        self.assertRegex(saver, r"\(id, allowed, always, reason\) -> \{\n\s+if \(allowed\) \{")
        self.assertLess(saver.index("if (allowed) {"), saver.index("setPowerSaveModeEnabled(true)"))
        # The schedule's settings are written only for Turn on (an allowed answer).
        schedule = service[service.index("private void requestBatterySaverSchedule(int level)"):]
        schedule = schedule[:schedule.index("private static ThimsyPromptPolicy.Nano readNano()")]
        self.assertRegex(schedule, r"\(id, allowed, always, reason\) -> \{\n\s+if \(!allowed\) return;")
        for write in ("Settings.Global.AUTOMATIC_POWER_SAVE_MODE", "Settings.Global.LOW_POWER_MODE_TRIGGER_LEVEL, level",
                      "Settings.Secure.LOW_POWER_WARNING_ACKNOWLEDGED"):
            self.assertLess(schedule.index("if (!allowed) return;"), schedule.index(write), write)

    def test_usb_permission_pop_up(self):
        """Phase 2: in Nano mode an app's USB request is Nano's pop-up when it is on; the grant is for the
        asking uid only, until unplugged (no "Always", D21); every end answers the app's PendingIntent;
        unplugging the device or the app going ends it."""
        usb = self.added(USB)
        self.assertIn("if (prompt != null && prompt.isActive()) {\n"
                      "                requestNanoPermission(prompt, device, accessory, packageName, uid, pi);\n"
                      "                return;", usb)
        self.assertIn("prompt.request(ThimsyPromptCodec.TYPE_USB_PERMISSION, args, false, ask,", usb)
        self.assertIn("result.putExtra(UsbManager.EXTRA_PERMISSION_GRANTED, granted);", usb)
        self.assertIn("pi.send(mContext, 0, result);", usb)
        # The ask is recorded before the request (its answer can come first), and taken away in the same
        # mLock hold as the detach's own permission removal (an Allow after it grants nothing).
        self.assertLess(usb.index("mNanoAsks.add(mine);"), usb.index("prompt.request(ThimsyPromptCodec.TYPE_USB_PERMISSION"))
        upost = self.post(USB)
        self.assertIn("mDevicePermissionMap.remove(device.getDeviceName());\n"
                      "            // In the same hold: an Allow answered from now on grants nothing (requestNanoPermission).\n"
                      "            nanoIds = takeNanoAsksLocked(nanoDeviceKey(device), -1);", upost)
        self.assertIn("mAccessoryPermissionMap.remove(accessory);\n"
                      "            // In the same hold: an Allow answered from now on grants nothing (requestNanoPermission).\n"
                      "            nanoIds = takeNanoAsksLocked(nanoAccessoryKey(accessory), -1);", upost)
        self.assertIn('cancelNanoIds(nanoIds, "device detached");', usb)
        self.assertIn('cancelNanoIds(nanoIds, "accessory detached");', usb)
        self.assertIn('cancelNanoAsks(null, uid, "app gone");', usb)
        self.assertIn('if (cancelNow) prompt.cancel(id, "gone while asking");', usb)
        self.assertIn('args.put("app_pkg", appPkg);', usb)
        # Nano shows the audio row for exactly this "1" (NanoPrompt.cpp): another spelling would lose it.
        self.assertIn('args.put("audio_warning", audioWarning ? "1" : "0");', usb)
        # D13: a device plugged in opens no app and grants no default in Nano mode.
        # The first thing resolveActivity does: before the default app's grant and launch and the dialogs.
        group = self.post(USBGROUP)
        self.assertIn("@Nullable UsbAccessory accessory) {\n        // Thimsy: in Nano mode a USB device or "
                      "accessory plugged in opens no app", group)
        self.assertIn("            return;\n        }\n        // Remove all matches which are on the denied list",
                      group)

    def test_toasts_and_notices(self):
        """Phase 3: a text toast shows as a Nano banner in Nano mode, and hide() no longer reaches the
        checkNotNull(mStatusBar) that would throw; the app's callback is called from the prompt service's
        thread, not under the toast lock. The banner number has the request's SELinux type."""
        toast = self.post(TOAST)
        show = toast[toast.index("if (mStatusBar == null) {"):toast.index("public void hide()")]
        self.assertIn("if (prompt != null && prompt.isActive()) {\n                mNanoShown = true;", show)
        self.assertIn("return true;", show)
        hide = toast[toast.index("// Thimsy: shown by Nano (show() above)"):]
        self.assertLess(hide.index("if (mNanoShown) {"), hide.index("checkNotNull(mStatusBar"))
        self.assertIn("if (prompt != null) prompt.hideToast(pkg, token);\n            return;", hide)
        # A queued toast cancelled before Nano showed it (cancelToastLocked hides every record it
        # cancels): nothing to hide, never the checkNotNull.
        self.assertLess(hide.index("if (mNanoShown) {"), hide.index("if (mStatusBar == null) return;"))
        self.assertLess(hide.index("if (mStatusBar == null) return;"), hide.index("checkNotNull(mStatusBar"))
        service = arrangement.new_file(self.patch, SERVICE)
        st = service[service.index("public void showToast("):service.index("public void hideToast(")]
        self.assertIn("mHandler.post(() -> {", st)
        self.assertLess(st.index("mHandler.post("), st.index("callback.onToastShown()"))
        self.assertIn("SystemProperties.set(PROP_TOAST, ThimsyPromptCodec.toastHide(mToastGen));", service)
        self.assertIn("sys.gammaos.prompt.toast  u:object_r:gammaos_prompt_req_prop:s0    exact",
                      self.added(SEPOLICY + "property_contexts"))
        # The log access request is declined at once, with a notice (D20).
        logcat = self.added(LOGCAT)
        self.assertIn("onAccessDeclinedForClient(client);", logcat)
        self.assertIn("prompt.showNotice(com.android.server.gammaos.ThimsyPromptCodec.NOTICE_LOG_ACCESS", logcat)

    def test_refused_starts_are_reported(self):
        """Phase 4: the refused SystemUI starts (activities, processes) and broadcasts addressed to SystemUI
        are reported to the prompt service, which only posts (the WM and AMS locks are held)."""
        starter = self.added(STARTER)
        self.assertIn('com.android.server.gammaos.ThimsyPromptService.reportRefused("activity", component,\n'
                      "                        intent, callingUid, callingPid);", starter)
        self.assertIn("com.android.server.gammaos.ThimsyPromptService.reportRefused(kind, component, null,",
                      self.added(PROCLIST))
        ams = self.added(AMS)
        self.assertIn("if (com.android.server.gammaos.NanoProcessGuard.nanoMode()) {", ams)
        self.assertIn('com.android.server.gammaos.ThimsyPromptService.reportRefused("broadcast",', ams)
        service = arrangement.new_file(self.patch, SERVICE)
        on = service[service.index("public void onRefusedSystemUi("):service.index("private void handleRefused(")]
        self.assertIn("mHandler.post(() -> handleRefused(", on)
        # Battery Saver needs DEVICE_POWER of its sender; the Internet panel is Settings' Wi-Fi page (D20).
        self.assertIn("android.Manifest.permission.DEVICE_POWER", service)
        self.assertIn("new Intent(Settings.ACTION_WIFI_SETTINGS)", service)
        self.assertIn("Settings.Secure.LOW_POWER_WARNING_ACKNOWLEDGED, 1,", service)
        self.assertIn("Settings.Secure.EXTRA_LOW_POWER_WARNING_ACKNOWLEDGED, 1,", service)
        # The schedule's confirmation (Settings' "Based on percentage") is a pop-up with its level, kept to
        # Settings' range by scheduleLevel; only a percentage schedule.
        self.assertIn("} else if (act.equals(ThimsyPromptPolicy.ACT_BATTERY_SAVER_SCHEDULE)) {", service)
        self.assertIn('args.put("level", Integer.toString(level));', service)

    def test_app_volume_changes(self):
        """Phase 5: an app's volume change with FLAG_SHOW_UI shows Nano's volume bar in Nano mode, never
        while a DRM renderer owns the panels."""
        audio = self.added(AUDIO)
        self.assertIn("if ((flags & AudioManager.FLAG_SHOW_UI) != 0\n"
                      "                && com.android.server.gammaos.NanoProcessGuard.nanoMode()) {", audio)
        self.assertIn("if (policy != null) policy.showNanoVolumeUi();", audio)
        self.assertIn("default void showNanoVolumeUi() {}", self.added(WMPOLICY))
        pwm = self.added(PWM)
        self.assertIn('if (android.os.SystemProperties.getBoolean("sys.gammaos.nano.drm_active", false)) return;\n'
                      "        mHandler.post(() -> showNanoVolumeIndicator());", pwm)

    def test_banners_and_the_quick_menu(self):
        """Nano's side of phases 2-5: banners never take the controller (no show_overlay, no drop_input),
        are drawn only on a shown layer and never over the Quick Menu; the Quick Menu stays above a pop-up
        (it waits, busy) and the Anbernic button still reaches it; in Dual Screen a pop-up alone stays on
        the main screen."""
        prompt = self.added(f"{NANO}/NanoMenuPrompt.cpp")
        # A pop-up's raise is no launcher raise: over an app Nano didn't start, it goes over that app.
        self.assertIn("(!launched && summon == 0 && (!mPromptRaise || coldBootHome))", self.added(f"{NANO}/NanoMenuOverlay.cpp"))
        # The Anbernic button: a lone press and release opens the Quick Menu (over a pop-up raised alone,
        # here); a chord or a hold does nothing through a pop-up.
        f10 = prompt[prompt.index("if (type == EV_KEY && code == KEY_F10) {"):]
        f10 = f10[:f10.index("return false;\n    }")]
        self.assertIn("if (value == 0 && mAnbernicArmed) {", f10)
        self.assertIn("mAnbernicHomeDownMs = 0;", f10)
        self.assertLess(f10.index('promptYield("Quick Menu");'), f10.index("if (!quickMenuOpen()) toggleQuickMenu();"))
        self.assertIn("if (mAnbernicArmed && ((type == EV_KEY && value == 1) ||", prompt)
        self.assertIn("if (mPromptUp) mAnbernicHomeDownMs = 0;", self.added(f"{NANO}/NanoMenuInput.cpp"))
        # The Quick Menu counts only when it is on screen over an app: a parked overlay keeps its place
        # from the last raise, a layer raised for a pop-up alone has not set it up, and at the home it
        # is the XMB's first column, where pop-ups don't wait.
        self.assertIn("return mOverlayMode && mOverlayShown && !mOverlayWallpaper && !mPromptStandalone && "
                      "!mOverlayXmbDeferred;", prompt)
        self.assertIn('if (mPromptUp && quickMenuShowing()) promptYield("Quick Menu");', prompt)
        self.assertIn('if (quickMenuShowing()) return "Quick Menu";', prompt)
        # Nor under the CPU Quick Menu, which takes the raise and the controller.
        self.assertIn('if (property_get_bool("sys.gammaos.nano.rescue_active", false)) return "CPU Quick Menu";', prompt)
        self.assertNotIn('if (quickMenuOpen()) return "Quick Menu";', prompt)
        self.assertIn('promptBusy(d.req.id, d.seq);', prompt)
        self.assertIn('promptReply(nanoprompt::replyState(id, seq, "busy", 0));', prompt)
        render = prompt[prompt.index("void NanoMenu::renderBanner()"):prompt.index("nanoprompt::Rect NanoMenu::drawBanner()")]
        self.assertIn("if (!mBanner.up || quickMenuShowing()) return;", render)
        # The brightness bar by touch.
        self.assertIn("if (downEdge && nanoprompt::barHit(mPromptLayout.bar, px, py)) mPromptDlg.barDrag = true;", prompt)
        self.assertIn("const int level = nanoprompt::barLevel(mPromptLayout.bar, px);", prompt)
        self.assertIn("if (mOverlayMode && (!mOverlayShown || mOverlayPendingShow)) return;", render)
        rend = self.added(f"{NANO}/NanoMenuRender.cpp")
        parked = rend[rend.index("void NanoMenu::bannerParkedTick()"):]
        parked = parked[:parked.index("mBannerDrawnGen = mBanner.cur.gen;")]
        for forbidden in ("show_overlay", "drop_input", "qs_summon"):
            self.assertNotIn(forbidden, parked)
        # Shown only after its frame is drawn. The fork's linux branch draws and shows through the
        # overlay layer seam (CU-OVERLAY-SEAM: present, then setCrop with Show), whose firmware file
        # makes nano-144's calls; nano-144 calls eglSwapBuffers and SurfaceFlinger's transaction itself.
        seam = "nanoseam::overlaylayer::present(" in parked
        if seam:
            self.assertLess(parked.index("nanoseam::overlaylayer::present("),
                            parked.index("nanoseam::overlaylayer::Visibility::Show"))
        else:
            self.assertLess(parked.index("eglSwapBuffers"), parked.index("t.show(mFlingerSurfaceControl)"))
        # Dual Screen: the parked layer is the monitor's, whatever screen the menu was last on.
        self.assertIn("if (show && mUiOnPanel) uiToPanel(false);", parked)
        self.assertNotIn("!mUiOnPanel && mDisplayShown", parked)
        # The focus ring's layer is never hidden for a banner; its crop goes when the ring takes it.
        ring = parked[parked.index("if (mTopRingShown) {"):]
        self.assertIn("if (mBannerLayerShown) bannerLayerRelease(false);\n        return;", ring)
        rpost = self.post(f"{NANO}/NanoMenuRender.cpp")
        ringdraw = rpost[rpost.index("void NanoMenu::renderTopFocusRing()"):]
        swap = "nanoseam::overlaylayer::present(" if seam else "eglSwapBuffers"
        self.assertLess(ringdraw.index("if (mBannerLayerShown) bannerLayerRelease(false);"), ringdraw.index(swap))
        # Cropped to the banner (upright only), and the crop reset when the layer stops being the banner's.
        release = rend[rend.index("void NanoMenu::bannerLayerRelease(bool hide)"):]
        if seam:
            self.assertIn("nanoseam::overlaylayer::setCrop(l, tp, r, b,", parked)
            self.assertIn("nanoseam::overlaylayer::setCrop(0, 0, 0, 0,   // empty: no crop", release)
            sf = self.added(f"{NANO}/platform/firmware/OverlayLayerSf.cpp")
            self.assertIn("t.setCrop(gLayer, right > left && bottom > top ? android::Rect(left, top, right, bottom) "
                          ": android::Rect());", sf)
        else:
            self.assertIn("t.setCrop(mFlingerSurfaceControl, r > l && b > tp ? android::Rect(l, tp, r, b) : android::Rect());", parked)
            self.assertIn("t.setCrop(mFlingerSurfaceControl, android::Rect());   // empty: no crop", release)
        self.assertIn("renderBanner();       // an app's toast", rend)
        self.assertIn("bannerParkedTick();", self.added(f"{NANO}/NanoMenu.cpp"))
        ov = self.added(f"{NANO}/NanoMenuOverlay.cpp")
        # (dualfocus48: the game's keyboard alone stays on the main screen too)
        # (review 49: a pop-up that is not the main screen's app's own goes to the second screen)
        self.assertIn("((!mPromptStandalone && !mPromptRaise) || mPromptToSecond) && !mOskOverApp;", ov)
        self.assertIn("bannerLayerRelease(false);", ov)

    def test_a_usb_deny_answers_only_its_own_key(self):
        """adbd's NO carries no key: a pop-up a newer one replaced says nothing, nor one for a key adbd
        no longer asks about; the deny is sent on adb's handler right after that check."""
        adb = self.added(ADB)
        self.assertIn('if ("SUPERSEDED".equals(reason) || !fingerprints.equals(mFingerprints)) {\n'
                      '                            return;', adb)
        self.assertIn('mThread.sendResponse("NO");', adb)
        self.assertIn("(id, allowed, always, reason) -> mHandler.post(() -> {", adb)
        service = arrangement.new_file(self.patch, SERVICE)
        # The unplug cancel holds only while adb does not listen on the network.
        self.assertIn('final String port = SystemProperties.get("service.adb.tcp.port", "0");\n'
                      '            if (!port.isEmpty() && !"0".equals(port)) return;', service)
        self.assertIn("ThimsyPromptCodec.REQ_CANCEL_ALL", service)

    def test_selinux_types(self):
        """The request is set by system_server only, the reply and ready line by Nano (bootanim) only;
        init and vendor_init may set any property here. The request file has its own type."""
        ctx = self.added(SEPOLICY + "property_contexts")
        self.assertIn("sys.gammaos.prompt.req    u:object_r:gammaos_prompt_req_prop:s0    exact", ctx)
        self.assertIn("sys.gammaos.prompt.reply  u:object_r:gammaos_prompt_reply_prop:s0  exact", ctx)
        self.assertIn("sys.gammaos.prompt.ready  u:object_r:gammaos_prompt_reply_prop:s0  exact", ctx)
        prop = self.added(SEPOLICY + "property.te")
        self.assertIn("type gammaos_prompt_req_prop, property_type;", prop)
        self.assertIn("type gammaos_prompt_reply_prop, property_type;", prop)
        self.assertIn("neverallow { domain -init -vendor_init -system_server } gammaos_prompt_req_prop:property_service set;",
                      prop)
        self.assertIn("neverallow { domain -init -vendor_init -bootanim } gammaos_prompt_reply_prop:property_service set;",
                      prop)
        setters = {}
        for rel, lines in self.sections.items():
            if not rel.startswith("system/sepolicy/"):
                continue
            for l in lines:
                m = re.match(r"\+\s*set_prop\((\w+),\s*(gammaos_prompt_\w+)\)", l)
                if m:
                    setters.setdefault(m.group(2), set()).add(m.group(1))
        self.assertEqual(setters, {"gammaos_prompt_req_prop": {"system_server"}, "gammaos_prompt_reply_prop": {"bootanim"}})
        ss = self.added(SEPOLICY + "system_server.te")
        self.assertIn("get_prop(system_server, gammaos_prompt_reply_prop)", ss)
        self.assertIn('type_transition system_server system_data_file:dir gammaos_prompt_data_file "nano_prompt";', ss)
        self.assertIn("get_prop(bootanim, gammaos_prompt_req_prop)", self.added(SEPOLICY + "bootanim.te"))
        self.assertIn("/data/system/nano_prompt(/.*)?\tu:object_r:gammaos_prompt_data_file:s0",
                      self.added(SEPOLICY + "file_contexts"))
        self.assertIn("type gammaos_prompt_data_file, file_type, data_file_type, core_data_file_type;",
                      self.added(SEPOLICY + "file.te"))

    def test_nano_side(self):
        """Nano polls in both of its processes, takes every key but power and volume while a pop-up is
        up (before the pickers that swallow keys), drops scripted nav, denies when the layer goes down,
        and the home hands the pop-ups to the overlay when it exits for an app, or while it is parked
        behind one (it reads no requests then), taking them back once in front if nobody took them. The
        keys a closed pop-up took the press of are forgotten wherever held keys are."""
        inp = self.added(f"{NANO}/NanoMenuInput.cpp")
        self.assertIn("if (!mOverlayMode) promptPoll();", inp)
        self.assertIn("if (mGpCaptureActive && !mPromptUp && !touchEv &&", inp)
        self.assertIn("if (promptKey(ev.type, pc, ev.value)) continue;", inp)
        self.assertIn('if (mPromptUp) property_set("sys.gammaos.nano.nav", "");', inp)
        self.assertIn("if (mPromptUp) promptTouchFrame();", inp)
        ov = self.added(f"{NANO}/NanoMenuOverlay.cpp")
        self.assertIn("promptPoll();", ov)
        self.assertIn("promptOnOverlayHidden();", ov)
        menu = self.added(f"{NANO}/NanoMenu.cpp")
        self.assertIn("if (mExitRequested && !mOverlayMode) promptHandoff();", menu)
        # The parked branch hands them off before it skips pollInput (and so promptPoll).
        post = self.post(f"{NANO}/NanoMenu.cpp")
        parked = post[post.index("propEdge(mScreenSwapEdge);"):]
        self.assertLess(parked.index("promptPark();"), parked.index("continue;"))
        self.assertIn("if (pid == me && handoff && !mPromptHandedOff && !mOverlayMode) {", self.added(f"{NANO}/NanoMenuPrompt.cpp"))
        self.assertEqual(ov.count("mPromptSwallowUp.clear();"), 3)   # overlayShow, overlayHide and overlayGoToLauncher (Back held 3 s)
        self.assertIn("mPromptSwallowUp.clear();", inp)                 # inputEventsLost
        prompt = self.added(f"{NANO}/NanoMenuPrompt.cpp")
        self.assertIn("if (type == EV_KEY && (code == KEY_POWER || code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN)) return false;",
                      prompt)
        self.assertIn("if (mKeyReplaying) return true;", prompt)
        # Two panels: touch does not answer (the other panel shows only the card, or an app).
        self.assertIn("if (mPromptOtherScreen || hasSecondaryDisplay()) { mTouchWasDown = mTouchDown; return; }", prompt)
        self.assertIn("mPromptOtherScreen = true;", prompt)
        # The Nano that owns the pop-ups is checked by its command line, as system_server does.
        self.assertIn("(pid == 0 || handoff || !pidIsNano(pid))", prompt)
        self.assertIn("nanoprompt::nanoCmdline(", prompt)
        self.assertNotIn("kill(", prompt)
        # A deny carries no nonce.
        self.assertIn('allow ? nonce.c_str() : "-"', self.added(f"{NANO}/NanoPrompt.cpp"))
        # The countdown is what is left of the answer timeout; a watcher that fails is tried again.
        service = arrangement.new_file(self.patch, SERVICE)
        self.assertIn("ThimsyPromptPolicy.timeLeftMs(e), 0, e.args, e.checkbox));", service)
        self.assertNotIn("answerTimeoutMs(e.type), 0", service)
        self.assertIn("mWifiWatched = true;", service)
        self.assertIn("mUsbWatched = true;", service)
        bp = self.added(f"{NANO}/Android.bp")
        self.assertEqual(bp.count('"NanoPrompt.cpp",'), 2)   # the binary and the unit tests
        self.assertIn('"NanoMenuPrompt.cpp",', bp)

    def test_smaller_fixes(self):
        """System > Backup without the backup service (the helper, and the default backup screen it
        opens then), and gammapad's "Device maps set" only on change."""
        backup = self.added(BACKUP)
        self.assertEqual(backup.count("if (mBackupManager == null) return null;"), 3)
        self.assertEqual(backup.count("} catch (RemoteException | RuntimeException e) {"), 3)
        privacy = self.added(PRIVACY)
        self.assertIn("isServiceActive = backupManager != null\n", privacy)
        self.assertIn("if (backupManager == null) {\n", privacy)
        self.assertIn("data.setBackupGray(true);\n            return;", privacy)
        self.assertEqual(privacy.count("} catch (RemoteException | RuntimeException e) {"), 2)
        self.assertIn("if (absMap == mDeviceAbsMap && keyMap == mDeviceKeyMap) return;", self.added(GAMMAPAD))
