"""A monitor plugged in is display 0, with the panel switched off (docked) or on beside it (dual screen
mode), or shows the panel's display 0 (mirror mode); unplugged, the panel is display 0 again
(GammaosScreenArrangement, applied by LogicalDisplayMapper), and the old external display modes are
cleared once. A monitor runs at Auto, its stored mode or a trial (monitorMode; the store and what
gammaos-monitor-mode try refuses). Runs GammaosScreenArrangementCheck on the host, compiled from the
files the Thimsy patch creates: what the release ships, whatever state the AOSP tree
is in (a tree synced to an older patch would otherwise test the old code and pass). Nano's files
(the check itself) come from nano/ first, where the fork's linux branch keeps Nano's source as files
and generates the patch's Nano block from them.
"""
import hashlib
import json
import os
import re
import tempfile

from tests import util

REL_DISPLAY = "frameworks/base/services/core/java/com/android/server/display"
REL_CHECK = "frameworks/base/cmds/gammaos-nano/test/java/GammaosScreenArrangementCheck.java"
# Nano's source as files (the fork's linux branch), the patch's Nano block generated from them;
# absent on nano-144.
NANO = "frameworks/base/cmds/gammaos-nano"
NANO_FILES = os.path.join(util.ROOT, "nano")
SOURCES = (REL_DISPLAY + "/GammaosScreenArrangement.java", REL_DISPLAY + "/GammaosEdid.java", REL_CHECK)
# How many checks GammaosScreenArrangementCheck runs at least: fewer means some were lost, in a merge or
# by a main that ends early. Raise it when checks are added.
MIN_CHECKS = 429


def new_file(patch, rel):
    """The text of the file PATCH creates at REL, or None when it doesn't create one there."""
    lines = None
    for line in patch.split("\n"):
        if line.startswith("diff --git "):
            if lines is not None:
                break
            if line == f"diff --git a/{rel} b/{rel}":
                lines = []
        elif lines is not None:
            lines.append(line)
    if not lines or lines[0] != "new file mode 100644":
        return None
    at = next(i for i, line in enumerate(lines) if line.startswith("@@ "))
    text = "\n".join(line[1:] for line in lines[at + 1:] if line.startswith("+"))
    return text if "\\ No newline at end of file" in lines else text + "\n"


def post_blob(patch, rel):
    """The (abbreviated) git blob id PATCH's section for REL leaves, from its index line; None when
    the patch has no section for REL, or the section has no index line."""
    inside = False
    for line in patch.split("\n"):
        if line.startswith("diff --git "):
            if inside:
                return None
            inside = line == f"diff --git a/{rel} b/{rel}"
        elif inside and line.startswith("index "):
            return line.split()[1].split("..")[1]
    return None


def blob_id(data):
    """git's blob id for the bytes DATA."""
    return hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()


def nano_file(rel):
    """The text of REL (relative to the AOSP tree) from nano/, when REL is one of Nano's files and
    nano/ has it (the fork's linux branch); else None. nano/ is what the patch's Nano block is
    generated from (tools/nano-tree/nano_tree.py regen), so it is what the release ships."""
    if not rel.startswith(NANO + "/"):
        return None
    path = os.path.join(NANO_FILES, *rel[len(NANO) + 1:].split("/"))
    if not os.path.isfile(path):
        return None
    return util.slurp(path).decode("utf-8")


def section(patch, rel):
    """REL's section of PATCH, from its `diff --git` line to the next one, or None."""
    head = f"diff --git a/{rel} b/{rel}\n"
    at = 0 if patch.startswith(head) else patch.find("\n" + head) + 1
    if at == 0 and not patch.startswith(head):
        return None
    end = patch.find("\ndiff --git ", at)
    return patch[at:] if end < 0 else patch[at:end + 1]


_FROM_BASE = {}


def from_base(patch, rel):
    """The text of REL, a file AOSP has in one of upstream.json's test_dirs, as PATCH leaves it: the base's file
    from the cache `nano_tree.py fetch` makes (work/nano-base; GitHub's jobs have it, but no AOSP tree) with
    PATCH's section applied. None without the cache or the file, or when PATCH deletes it; a section that does
    not apply to the base is an error."""
    util.thimsy_patch()   # puts tools/nano-tree on sys.path
    from nanotree.compose import patched_file
    from nanotree.config import Layout, Upstream
    from nanotree.gitcache import Cache
    from nanotree.patchfile import Section
    cfg = Upstream.load(util.ROOT)
    if not rel.startswith(tuple(d + "/" for d in cfg.test_dirs)):
        return None
    cache = Cache(Layout(util.ROOT).cache)
    text = section(patch, rel)
    key = (cache.path, rel, text)
    if key not in _FROM_BASE:
        made = None
        if cache.exists() and cache.has_commit(cfg.base):
            blob = cache.ls_tree(f"{cfg.base}:{os.path.dirname(rel)}").get(os.path.basename(rel))
            if blob is not None and cache.has_object(blob[1]):
                made = patched_file(cfg, cache, rel, Section(rel, text.encode("utf-8")) if text else None)
        _FROM_BASE[key] = None if made is None else made[1].decode("utf-8")
    return _FROM_BASE[key]


def shipped_text(patch, rel):
    """The text of REL (relative to the AOSP tree) as the release ships it: nano/'s copy of one of
    Nano's files (nano_file, the fork's linux branch); else the file PATCH creates; else the base's
    file with PATCH's section applied (from_base); else the AOSP tree's copy, but only when it is exactly what PATCH leaves there (its git blob matches the
    section's index line) or PATCH doesn't touch REL; else None. A tree synced to an older patch,
    or edited since, is never used in place of the patch."""
    text = nano_file(rel)
    if text is not None:
        return text
    text = new_file(patch, rel)
    if text is not None:
        return text
    text = from_base(patch, rel)
    if text is not None:
        return text
    path = os.path.join(util.AOSP, rel)
    if not os.path.isfile(path):
        return None
    data = util.slurp(path)
    want = post_blob(patch, rel)
    if want is not None and not blob_id(data).startswith(want):
        return None
    return data.decode("utf-8")


class ScreenArrangement(util.TestCase):
    def test_check_passes(self):
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac on PATH, in JAVA_HOME or in the AOSP tree's prebuilts")
        work = tempfile.mkdtemp(prefix="thimsy-screens-")
        try:
            patch = util.thimsy_patch(text=True)
            sources = []
            for rel in SOURCES:
                text = nano_file(rel)
                if text is None:
                    text = new_file(patch, rel)
                self.assertIsNotNone(text, f"neither nano/ nor the patch creates {rel}")
                sources.append(os.path.join(work, os.path.basename(rel)))
                with open(sources[-1], "w", encoding="utf-8") as f:
                    f.write(text)
            classes = os.path.join(work, "classes")
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", classes]
                                   + sources, timeout=300))
            proc = self.assertOk(util.run([java, "-cp", classes,
                                           "com.android.server.display.GammaosScreenArrangementCheck"]))
            ran = re.search(r"all passed, (\d+) checks", proc.stdout)
            self.assertIsNotNone(ran, proc.stdout)
            self.assertGreaterEqual(int(ran.group(1)), MIN_CHECKS)
        finally:
            util.rmtree(work)

    def test_new_file_from_patch(self):
        patch = ("diff --git a/x/A.java b/x/A.java\nnew file mode 100644\nindex 0000000..1111111\n"
                 "--- /dev/null\n+++ b/x/A.java\n@@ -0,0 +1,2 @@\n+class A {\n+}\n"
                 "diff --git a/x/B.java b/x/B.java\nindex 2222222..3333333 100644\n"
                 "--- a/x/B.java\n+++ b/x/B.java\n@@ -1 +1 @@\n-a\n+b\n")
        self.assertEqual(new_file(patch, "x/A.java"), "class A {\n}\n")
        self.assertIsNone(new_file(patch, "x/B.java"))
        self.assertIsNone(new_file(patch, "x/C.java"))
        self.assertEqual(post_blob(patch, "x/A.java"), "1111111")
        self.assertEqual(post_blob(patch, "x/B.java"), "3333333")
        self.assertIsNone(post_blob(patch, "x/C.java"))

    def test_blob_id(self):
        # git hash-object of an empty file and of a file holding "a" and a newline.
        self.assertEqual(blob_id(b""), "e69de29bb2d1d6434b8b29ae775ad8c2e48c5391")
        self.assertEqual(blob_id(b"a\n"), "78981922613b2afb6025042ff6bd878ac1994e85")

    def test_shipped_text_ignores_a_stale_tree(self):
        """A file the patch creates comes from the patch even when the tree has another copy; a file
        it changes comes from the tree only when the tree's copy is the patch's result."""
        rel_new, rel_mod = "x/New.java", "x/Mod.java"
        tree = tempfile.mkdtemp(prefix="thimsy-tree-")
        old_aosp = util.AOSP
        try:
            os.makedirs(os.path.join(tree, "x"))
            for rel, text in ((rel_new, "stale\n"), (rel_mod, "b\n")):
                with open(os.path.join(tree, rel), "w", newline="\n") as f:
                    f.write(text)
            good = blob_id(b"b\n")[:11]
            patch = ("diff --git a/x/New.java b/x/New.java\nnew file mode 100644\nindex 0000000..1111111\n"
                     "--- /dev/null\n+++ b/x/New.java\n@@ -0,0 +1 @@\n+fresh\n"
                     f"diff --git a/x/Mod.java b/x/Mod.java\nindex 2222222..{good} 100644\n"
                     "--- a/x/Mod.java\n+++ b/x/Mod.java\n@@ -1 +1 @@\n-a\n+b\n")
            util.AOSP = tree
            self.assertEqual(shipped_text(patch, rel_new), "fresh\n")
            self.assertEqual(shipped_text(patch, rel_mod), "b\n")
            with open(os.path.join(tree, rel_mod), "w", newline="\n") as f:
                f.write("a\n")
            self.assertIsNone(shipped_text(patch, rel_mod))
            self.assertIsNone(shipped_text(patch, "x/Missing.java"))
        finally:
            util.AOSP = old_aosp
            util.rmtree(tree)

    def test_shipped_text_takes_nano_first(self):
        """On the fork's linux branch one of Nano's files comes from nano/, which the patch's Nano
        block is generated from; a file nano/ lacks, or one outside Nano, still comes from the patch."""
        global NANO_FILES
        files = tempfile.mkdtemp(prefix="thimsy-nano-files-")
        old_files = NANO_FILES
        try:
            os.makedirs(os.path.join(files, "test", "java"))
            with open(os.path.join(files, "test", "java", "A.java"), "w", newline="\n") as f:
                f.write("nano\n")
            patch = "".join(f"diff --git a/{rel} b/{rel}\nnew file mode 100644\nindex 0000000..1111111\n"
                            f"--- /dev/null\n+++ b/{rel}\n@@ -0,0 +1 @@\n+patch\n"
                            for rel in (f"{NANO}/test/java/A.java", f"{NANO}/B.java", "x/A.java"))
            NANO_FILES = files
            self.assertEqual(shipped_text(patch, f"{NANO}/test/java/A.java"), "nano\n")
            self.assertEqual(shipped_text(patch, f"{NANO}/B.java"), "patch\n")
            self.assertEqual(shipped_text(patch, "x/A.java"), "patch\n")
            self.assertIsNone(nano_file("x/A.java"))
        finally:
            NANO_FILES = old_files
            util.rmtree(files)

    def test_from_base_applies_the_hunks_whatever_the_index_line_says(self):
        """A file of gammapad's that AOSP has is read from the base cache with the patch's section applied:
        GitHub has no AOSP tree, and a section edited by hand keeps its old index line (GamepadManager.cpp's
        did, so every check that reads the whole file skipped, with a synced AOSP tree too)."""
        util.thimsy_patch()   # nanotree on sys.path
        from nanotree import config, gitcache
        rel = "x/pad/Mod.cpp"
        root = tempfile.mkdtemp(prefix="thimsy-base-")
        old_root, old_aosp = util.ROOT, util.AOSP
        try:
            cache = gitcache.init_cache(config.Layout(root).cache)
            blob = cache.git("hash-object", "-w", "--stdin", input=b"one\ntwo\nthree\n").decode().strip()
            index = cache.temp_index()
            cache.index_info(index, [("100644", blob, rel), ("100644", blob, "x/other/Mod.cpp")])
            tree = cache.git("write-tree", index=index).decode().strip()
            cache.cleanup()
            base = cache.git("commit-tree", tree, "-m", "base").decode().strip()
            os.makedirs(os.path.join(root, "tools", "nano-tree"))
            with open(os.path.join(root, "tools", "nano-tree", "upstream.json"), "w") as f:
                json.dump({"repo": "none", "base": base, "path": "x/nano", "test_dirs": ["x/pad"]}, f)
            util.ROOT, util.AOSP = root, os.path.join(root, "no-aosp")

            def patch(path, old="two"):
                return (f"diff --git a/{path} b/{path}\nindex 2222222..3333333 100644\n--- a/{path}\n"
                        f"+++ b/{path}\n@@ -1,3 +1,3 @@\n one\n-{old}\n+2\n three\n")
            other = patch("x/pad/Else.cpp")
            self.assertEqual(shipped_text(other + patch(rel) + other, rel), "one\n2\nthree\n")
            self.assertEqual(shipped_text(other, rel), "one\ntwo\nthree\n")   # not in the patch: the base's
            self.assertIsNone(shipped_text(patch("x/other/Mod.cpp"), "x/other/Mod.cpp"))
            with self.assertRaises(config.NanoTreeError):
                shipped_text(patch(rel, old="not there"), rel)
        finally:
            util.ROOT, util.AOSP = old_root, old_aosp
            util.rmtree(root)


def section_post(patch, rel):
    """REL's section of PATCH as it reads after the patch: its + and context lines without their
    first column, hunk by hunk (a hunk starts a new line), or None when PATCH has no section for REL."""
    lines, inside, found = [], False, False
    for line in patch.split("\n"):
        if line.startswith("diff --git "):
            if inside:
                break
            inside = found = line == f"diff --git a/{rel} b/{rel}"
        elif inside and not line.startswith(("+++", "---")) and line[:1] in ("+", " "):
            lines.append(line[1:])
        elif inside and line.startswith("@@ "):
            lines.append("")
    return "\n".join(lines) + "\n" if found else None


def block(text, start, end):
    """TEXT from START up to the first END after it."""
    at = text.index(start)
    return text[at:text.index(end, at)]


class CrashGuardWiring(util.TestCase):
    """The monitor-mode crash guard's halves that no Java check sees: init's shutdown trigger writes
    CLEAN_END_FILE with the power-hold mark the display service reads; every power-button hold marks
    its shutdown first; system_server settles the markers before any monitor connects; and the
    changes that apply a new mode mark it."""

    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.arrangement = new_file(cls.patch, REL_DISPLAY + "/GammaosScreenArrangement.java")

    def constant(self, name):
        m = re.search(r'static final String %s = "([^"]*)";' % name, self.arrangement)
        self.assertIsNotNone(m, name)
        return m.group(1)

    def post(self, rel):
        text = section_post(self.patch, rel)
        self.assertIsNotNone(text, f"the patch has no section for {rel}")
        return text

    def test_init_writes_what_the_display_service_reads(self):
        name, clean, prop = (self.constant(n) for n in ("CLEAN_END_FILE", "CLEAN_END_TEXT", "POWER_HOLD_PROP"))
        self.assertEqual(clean, "power_hold=0")
        self.assertEqual(prop, "sys.gammaos.power_hold")
        init = self.post("system/core/rootdir/init.rc")
        # The default (no hold) is the clean text; a hold's 1 is not.
        self.assertIn(f"\non shutdown\n    write /data/system/{name} power_hold=${{{prop}:-0}}\n", init)
        self.assertIn("static boolean isCleanEnd(String text)", self.arrangement)
        dms = self.post(REL_DISPLAY + "/DisplayManagerService.java")
        settle = block(dms, "    private void gammaosSettleApplyingLocked() {", "\n    }\n")
        self.assertIn("GammaosScreenArrangement.CLEAN_END_FILE", settle)
        self.assertIn("GammaosScreenArrangement.isCleanEnd(text)", settle)
        # A clean end, or a crash known to be outside any mode, only clears the markers; another
        # crash outside the display code keeps them a bounded number of times (test_boot_monitor.py).
        # A power-button hold leaves no crash file, so it is neither.
        self.assertIn("store.settle(cleanEnd || knownCrash, crash != null)", settle)

    def test_the_display_service_can_read_what_init_writes(self):
        # init's write builtin creates the file root:root 0600 (WriteFile's fixed mode), and
        # system_server runs as uid system with no DAC capability: right after the write, the same
        # trigger hands the file to system, or every clean end reads as a crash.
        name = self.constant("CLEAN_END_FILE")
        init = self.post("system/core/rootdir/init.rc")
        path = f"/data/system/{name}"
        trigger = block(init, "\non shutdown\n", "\n\n")
        lines = [l.strip() for l in trigger.splitlines() if l.strip()]
        write = next(i for i, l in enumerate(lines) if l.startswith(f"write {path} "))
        self.assertEqual(lines[write + 1], f"chown system system {path}")
        self.assertEqual(lines[write + 2], f"chmod 0600 {path}")
        # Nothing else in the patch's init.rc touches it (a later chown or chmod to root would undo it).
        self.assertEqual(init.count(path), 3)
        # A file it cannot read is named as such (an AccessDeniedException), and still counts as a crash.
        dms = self.post(REL_DISPLAY + "/DisplayManagerService.java")
        settle = block(dms, "    private void gammaosSettleApplyingLocked() {", "\n    }\n")
        self.assertLess(settle.index("catch (java.nio.file.AccessDeniedException e)"),
                        settle.index("catch (java.io.IOException | RuntimeException e)"))

    def test_every_power_hold_marks_its_shutdown(self):
        pwm = block(self.post("frameworks/base/services/core/java/com/android/server/policy/PhoneWindowManager.java"),
                    "private final Runnable mNanoPowerOff = () -> {", "\n    };\n")
        self.assertLess(pwm.index('SystemProperties.set("sys.gammaos.power_hold", "1");'),
                        pwm.index("mWindowManagerFuncs.shutdown("))
        nano = block(self.post("frameworks/base/cmds/gammaos-nano/NanoMenuInput.cpp"),
                     "void NanoMenu::powerHoldTick() {", "\n}\n")
        self.assertLess(nano.index('property_set("sys.gammaos.power_hold", "1");'),
                        nano.index('prepareShutdown("shutdown");'))
        watch = new_file(self.patch, "frameworks/base/cmds/gammaos-nano/powerwatch/nano_powerwatch.cpp")
        self.assertLess(watch.index('SetProperty("sys.gammaos.power_hold", "1");'),
                        watch.index('SetProperty("sys.powerctl", "shutdown,powerkey");'))
        self.assertEqual(watch.count('SetProperty("sys.powerctl"'), 1)

    def test_markers_are_settled_before_any_monitor_connects(self):
        dms = self.post(REL_DISPLAY + "/DisplayManagerService.java")
        # onStart: loadStableDisplayValuesLocked is called there only. The framework-crash watch
        # (bootmonitor) is set up between the two, also before any monitor connects.
        self.assertIn("            loadStableDisplayValuesLocked();\n"
                      "            gammaosSettleApplyingLocked();\n"
                      "        }\n"
                      "        // GammaOS: before any monitor connects, so a crash after one does is seen.\n"
                      "        gammaosWatchFrameworkCrash();\n"
                      "        mHandler.sendEmptyMessage(MSG_REGISTER_DEFAULT_DISPLAY_ADAPTERS);\n", dms)

    def test_new_modes_are_marked(self):
        dms = self.post(REL_DISPLAY + "/DisplayManagerService.java")
        forget = block(dms, "    String gammaosForgetMonitorModes() {", "\n    }\n")
        self.assertIn("gammaosMarkApplyingLocked(device);", forget)
        auto = block(dms, "    String gammaosAutoMonitorMode() {", "\n    }\n")
        self.assertIn("gammaosMarkApplyingLocked(device);", auto)
        connected = block(dms, "    private void gammaosMonitorConnectedLocked(DisplayDevice device) {", "\n    }\n")
        self.assertIn("gammaosMarkApplyingLocked(device);", connected)
        listener = block(dms, "private final class GammaosMonitorListener", "\n    }\n")
        changed = block(listener, "public void onDisplayDeviceChangedLocked(DisplayDevice device, int diff) {",
                        "\n        }\n")
        self.assertIn("gammaosHeldChangedLocked(device);", changed)
        held = block(dms, "    private void gammaosHeldChangedLocked(DisplayDevice device) {", "\n    }\n")
        self.assertIn("gammaosMarkApplyingLocked(device);", held)

    def test_section_post(self):
        patch = ("diff --git a/x/B.java b/x/B.java\nindex 2222222..3333333 100644\n"
                 "--- a/x/B.java\n+++ b/x/B.java\n@@ -1,2 +1,2 @@\n keep\n-a\n+b\n@@ -9 +9 @@\n-c\n+d\n")
        self.assertEqual(section_post(patch, "x/B.java"), "\nkeep\nb\n\nd\n")
        self.assertIsNone(section_post(patch, "x/C.java"))


class NanoSide(util.TestCase):
    """What Nano keeps a copy of by itself: the names it reads and the times it waits by. On Linux, Nano
    holds the monitor's mode itself with the copy in NanoMonitorPolicy.h (its answers are held to the
    Java's by tools/nano-tree/tests/test_monitor_policy.py; the times are in no answer)."""

    @classmethod
    def setUpClass(cls):
        cls.patch = util.thimsy_patch(text=True)
        cls.java = new_file(cls.patch, SOURCES[0])

    def nano(self, name):
        text = shipped_text(self.patch, f"{NANO}/{name}")
        self.assertIsNotNone(text, name)
        return text

    def value(self, text, pattern):
        m = re.search(pattern, text)
        self.assertIsNotNone(m, pattern)
        return m.group(1)

    def java_number(self, name):
        return float(self.value(self.java, r"static final (?:long|int|float) %s = ([\d.]+)f?;" % name))

    def cpp_number(self, text, name):
        return float(self.value(text, r"constexpr \w+ %s = ([\d.]+)f?;" % name))

    def test_nano_reads_the_names_system_server_writes(self):
        # The dock notice's two names are in test_dual_switch.py.
        def prop(name):
            return self.value(self.java, r'static final String %s = "([^"]+)";' % name)
        screens = self.nano("NanoMenuMonitorMode.cpp")
        self.assertIn(f'constexpr const char* kMonitorModeProp = "{prop("MONITOR_MODE_PROP")}";', screens)
        self.assertIn(f'constexpr const char* kMainNowProp = "{prop("MAIN_NOW_PROP")}";', screens)
        # External Display > Mode writes the value LogicalDisplayMapper arranges the screens by.
        self.assertIn(f'SettingSource::kProp, "{prop("MODE_PROP")}", "docked",',
                      self.nano("NanoMenuSettingsTree.cpp"))

    def test_linux_holds_a_monitor_by_the_same_times(self):
        policy = self.nano("NanoMonitorPolicy.h")
        for java, cpp in (("TRIAL_MS", "kTrialMs"), ("VERIFY_MS", "kVerifyMs"), ("APPLYING_MS", "kApplyingMs"),
                          ("CRASH_KEEPS", "kCrashKeeps"), ("MIN_DUAL_HZ", "kMinDualHz")):
            self.assertEqual(self.java_number(java), self.cpp_number(policy, cpp), java)

    def test_nano_waits_as_long_as_system_server_takes(self):
        # Keep This Resolution? and Keep This Main Screen? count down system_server's trial.
        self.assertEqual(self.java_number("TRIAL_MS"),
                         1000 * self.cpp_number(self.nano("NanoMenuMonitorMode.cpp"), "kTrialSecs"))
        # A revert right after a swap is applied once SWAP_GAP_MS is over, by a watch that looks once a
        # second: the game stays held until then, or the screens swap under it while it draws.
        self.assertLessEqual(self.java_number("SWAP_GAP_MS") + 1000,
                             self.cpp_number(self.nano("NanoScreenChoice.h"), "kSwapAfterRevertMs"))

    def test_the_texts_name_the_seconds_of_the_trial(self):
        # Output Resolution's and Main Screen's descriptions say how long the change shows: the number
        # is part of the text, so in every language it has to follow TRIAL_MS.
        said = r"(?<!\d)%d(?!\d)" % (self.java_number("TRIAL_MS") / 1000)
        folder = os.path.join(util.ROOT, "nano", "ps3xmb", "i18n")
        files = [n for n in sorted(os.listdir(folder)) if n.endswith(".json")]
        self.assertTrue(files)
        for name in files:
            table = json.loads(util.slurp(os.path.join(folder, name), text=True))
            keys = [k for k in table if re.search(r"shows for \d+ s; choose Keep", k)]
            self.assertEqual(len(keys), 2, name)
            for key in keys:
                self.assertRegex(key, said, name)
                self.assertRegex(table[key], said, (name, key))
