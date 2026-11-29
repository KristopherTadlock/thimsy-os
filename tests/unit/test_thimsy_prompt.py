"""Nano mode without SystemUI (nano_systemui_plan.md 5.2-5.6): Nano's pop-ups for Android's debugging
confirmations, SystemUI and Seedvault never started in Nano mode, System > Backup without the backup
service, and gammapad's log.

Runs PromptCheck (tests/fixtures/nano_prompt) against ThimsyPromptCodec, ThimsyPromptPolicy and
NanoProcessGuard as patches/thimsy/0001-thimsy.patch creates them: who may answer, the fresh-press rule,
timeouts and lost Nanos all end in deny. Builds Nano's side (NanoPrompt.cpp) with g++ to check that
each side reads what the other writes, and that every language's pop-up text fits at 640x480, 720x720,
1280x720, 1920x1080 and 480x640 with the longest values. Text checks on the patch cover the hooks,
the SELinux types and Android mode (no change there).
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

PATCH = arrangement.PATCH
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
          "newer_requests", "time_left")
# The pop-up texts (NanoMenuPrompt.cpp's renderPrompt) and the dual screen card.
WIFI = ("Allow wireless debugging on this network?", "Network name (SSID)", "Wi-Fi address (BSSID)",
        "Always allow on this network")
USBT = ("Allow USB debugging?", "The computer's RSA key fingerprint is:", "Always allow from this computer")
COMMON = ("Deny", "Allow", "%d s left", "Answer on the other screen")
SCREENS = ((640, 480), (720, 720), (1280, 720), (1920, 1080), (480, 640))


class Java(util.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.error = None
        if not (shutil.which("javac") and shutil.which("java")):
            cls.error = "javac isn't on PATH"
            return
        patch = util.slurp(PATCH, text=True)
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
        proc = util.run(["javac", "-nowarn", "-encoding", "UTF-8", "-d", cls.classes] + srcs, timeout=300)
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
        return self.assertOk(util.run(["java", "-Dfile.encoding=UTF-8", "-cp", self.classes,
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
        test = arrangement.shipped_text(util.slurp(PATCH, text=True), f"{NANO}/test/unit/NanoPrompt_test.cpp")
        self.assertIsNotNone(test)
        replies = sorted(set(re.findall(r'"([0-9]+\.[0-9]+\|(?:-|[0-9a-f]{16})\|[^"]+)"', test)))
        self.assertGreaterEqual(len(replies), 4)
        out = self.java("reply", input="".join(r + "\n" for r in replies)).stdout.splitlines()
        self.assertEqual(len(out), len(replies))
        for r, o in zip(replies, out):
            self.assertNotEqual(o, "-", r)
        ready = re.findall(r'"([0-9]+\|1\|adb_wifi,adb_usb\|home)"', test)
        self.assertEqual(ready, ["77|1|adb_wifi,adb_usb|home"])
        self.assertEqual(self.java("ready", input=ready[0] + "\n").stdout, "77 1 adb_wifi,adb_usb home\n")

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
        finally:
            util.rmtree(work)


def build_driver(case, gxx):
    """tests/fixtures/nano_prompt/fit.cpp with NanoPrompt.cpp, NanoJson.cpp and NanoTextWrap.cpp as the
    patch ships them."""
    patch = util.slurp(PATCH, text=True)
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
                            os.path.join(FIX, "fit.cpp")] + srcs + ["-o", exe], timeout=300))
    return exe, work


class Fit(util.TestCase):
    """Every language's pop-up fits without cutting Nano's own text (NanoPrompt's layout: smaller text
    first, untrusted values cut with "..."), with a 32-character SSID of the widest letter."""

    @classmethod
    def setUpClass(cls):
        cls.sections = monaudio.sections(util.slurp(PATCH, text=True))
        paths = [os.path.join(util.AOSP, rel) for rel in textfit.FONTS]
        cls.chain = [textfit.Font(p) for p in paths] if all(map(os.path.isfile, paths)) else None

    def setUp(self):
        super().setUp()
        if self.chain is None:
            self.skipTest("the device fonts aren't in the AOSP tree ($AOSP)")

    def texts(self, key):
        found = textfit.translations(self.sections, key)
        return [("en", key)] + sorted((lang, text) for lang, text in found.items() if text)

    def test_every_language_translates_them(self):
        langs = [p for p in self.sections if p.startswith(textfit.REL_I18N) and p.endswith(".json")]
        self.assertEqual(len(langs), 21)
        for key in WIFI + USBT + COMMON:
            found = textfit.translations(self.sections, key)
            self.assertEqual(len(found), 21)
            for lang, text in found.items():
                self.assertTrue(text and text.strip(), f"{lang}: {key!r}")
                self.assertEqual(text.count("%d"), key.count("%d"), (lang, key))
                self.assertEqual(text.count("%"), key.count("%"), (lang, key))

    def test_the_prompt_uses_them(self):
        added = textfit.literals(monaudio.added(self.sections[f"{NANO}/NanoMenuPrompt.cpp"]))
        for key in WIFI + USBT + COMMON:
            self.assertIn(key, added)

    def test_it_fits(self):
        gxx = shutil.which("g++")
        if not gxx:
            self.skipTest("g++ isn't on PATH")
        exe, work = build_driver(self, gxx)
        try:
            langs = {}
            for key in WIFI + USBT + COMMON:
                for lang, text in self.texts(key):
                    langs.setdefault(lang, {})[key] = text
            cases = []
            ssid = "W" * 32
            fp = ":".join(["DD"] * 16)
            for lang, tr in sorted(langs.items()):
                g = lambda k: tr.get(k, k)
                foot = g("%d s left").replace("%d", "60")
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
                face = next((f for f in self.chain if cp in f.cmap), None)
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
        cls.patch = util.slurp(PATCH, text=True)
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
        """No added line anywhere calls a grant API but the two pop-up callbacks in
        AdbDebuggingManager, and those only for an allowed answer."""
        grants = re.compile(r"\b(allowDebugging|allowWirelessDebugging|grantDevicePermission|grantAccessoryPermission|"
                            r"setDevicePackage|setAccessoryPackage|setDevicePersistentPermission|"
                            r"setAccessoryPersistentPermission|setPowerSaveModeEnabled)\(")
        found = {}
        for rel, lines in self.sections.items():
            for l in lines:
                if l.startswith("+") and not l.startswith("+++") and grants.search(l):
                    found.setdefault(rel, []).append(l[1:].strip())
        self.assertEqual(sorted(found), [ADB])
        self.assertEqual(found[ADB], ["allowWirelessDebugging(always, bssid);", "allowDebugging(always, key);"])
        adb = self.added(ADB)
        self.assertIn("if (allowed) {\n                            allowWirelessDebugging(always, bssid);", adb)
        self.assertIn("if (allowed) {\n                            allowDebugging(always, key);", adb)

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
        self.assertEqual(ov.count("mPromptSwallowUp.clear();"), 2)   # overlayShow and overlayHide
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
