"""padmerge56 round 2, "outside" cluster: the files the original PR did not list.

SetupWizard's controller list, the TvSettings Toolbox, the Merge Controllers description as real string
resources with translations, gammapad's README and gammapad.rc, BrowserMode's pad layout, and the one rule
for the Merge key and Controller Enable that every reader applies.

What can run on the host runs: the Toolbox's own decision code is cut out of the shipped fragments and
compiled with javac against a stub of SystemProperties, then held to the same case table as
GamepadTriggerTargets/NanoSlots.h (test_padmerge56_fix_javafw); SetupWizard's filter is cut out the same way and
run on the names gammapad gives its slots (PadSlots.h compiled with g++). The resources and init.rc are
parsed from the patch's sections. BrowserMode itself needs the daemon's libraries, so it is held to the
fixed identity's axis list in PadAxes.h as text (a note at that test says so).
"""
import pathlib
import re
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET

from tests import util
from tests.unit import test_screen_arrangement as arrangement
from tests.unit.padmerge56_tier import slow_tier

ROOT = pathlib.Path(__file__).resolve().parents[2]
PATCH = ROOT / "patches/thimsy/0001-thimsy.patch"
GP = "frameworks/native/services/gammapad"
SETUP = "packages/apps/SetupWizard/src/org/lineageos/setupwizard/LineageSettingsActivity.java"
TB_SETTINGS = "packages/apps/Settings/src/com/android/settings/handheld/GammaOSToolboxFragment.java"
TB_TV = "packages/apps/TvSettings/Settings/src/com/android/tv/settings/gammaos/GammaOSToolboxFragment.java"
LP_JAVA = "packages/apps/LineageParts/src/org/lineageos/lineageparts/input/GamepadSettings.java"
TV_JAVA = "packages/apps/TvSettings/Settings/src/com/android/tv/settings/gammaos/GamepadSettingsFragment.java"

# The old Merge text, English: false since padmerge56 (not one virtual gamepad).
OLD_LP_EN = "Combine all controllers into one virtual gamepad"
OLD_SETTINGS_EN = "Combine multiple physical input devices into a single virtual gamepad."
# Locales whose old Merge text was a real translation (the rest were English copies, or all of them
# translated in Settings): they get a new translation, the English copies are removed to fall back.
LP_TRANSLATED = {"ar", "de", "es", "fr", "it", "ja", "ko", "nl", "pl", "pt-rBR", "ru", "tr", "uk", "vi",
                 "zh-rCN", "zh-rTW"}
SETTINGS_LOCALES = set(
    "af am ar as az be ca cs cy da de el es-rUS es fa fi fr-rCA fr gl gu hi hr hu hy in is it ja km kn ko ku ky "
    "lo mn mr ms my nb ne nl or pt-rBR ru si sk sl sq sr sv te th uz vi zh-rCN zh-rHK zh-rTW zu".split())

# (stored new key, stored old key) -> Merge on; and stored Controller Enable -> on (the same tables as
# test_padmerge56_fix_javafw, which hold GamepadTriggerTargets and NanoSlots.h to them).
MERGE_CASES = [("", "", True), ("1", "", True), ("0", "", False), ("", "0", False), ("", "false", False),
               ("", "off", False), ("", "1", True), ("1", "0", True), ("0", "1", False), ("garbage", "0", True),
               ("", "garbage", True), ("true", "", True), ("no", "", False)]
ENABLE_CASES = [("", True), ("1", True), ("0", False), ("false", False), ("true", False), ("2", False),
                ("on", False)]


def j(s):
    return '"' + s + '"'


def sections(patch, prefixes):
    """rel -> (removed lines, added lines) of every section of PATCH whose path starts with a prefix."""
    out = {}
    for chunk in patch.split("\ndiff --git a/")[1:]:
        rel = chunk.split(" b/", 1)[0]
        if not rel.startswith(prefixes):
            continue
        removed, added = [], []
        for line in chunk.split("\n"):
            if line.startswith("+++") or line.startswith("---"):
                continue
            if line.startswith("-"):
                removed.append(line[1:])
            elif line.startswith("+"):
                added.append(line[1:])
        out[rel] = (removed, added)
    return out


def string_of(lines, name):
    """The body of <string name="NAME">...</string> among LINES, or None."""
    for line in lines:
        m = re.search(r'<string name="%s"[^>]*>(.*)</string>' % re.escape(name), line)
        if m:
            return m.group(1)
    return None


def locale_of(rel):
    folder = rel.split("/")[-2]
    return None if folder == "values" else folder[len("values-"):]


class Resources(util.TestCase):
    """The Merge Controllers description is a string resource, translated where it was, and the identity
    rows are gone from the XML (they were hidden in Java, which left a bare category header on two pages
    and the rows in Settings search)."""

    @classmethod
    def setUpClass(cls):
        cls.patch = PATCH.read_text(errors="replace")
        cls.lp = sections(cls.patch, ("packages/apps/LineageParts/res/values",))
        cls.st = sections(cls.patch, ("packages/apps/Settings/res/values",))
        cls.tv = sections(cls.patch, ("packages/apps/TvSettings/Settings/res/values",))

    def lp_files(self):
        return {rel: v for rel, v in self.lp.items() if rel.endswith("/gamepad_strings.xml")
                and string_of(v[0], "gamepad_merge_summary") is not None}

    def st_files(self):
        return {rel: v for rel, v in self.st.items() if rel.endswith("/gammaos_toolbox_strings.xml")
                and string_of(v[0], "gammaos_toolbox_gamepad_merge_summary") is not None}

    def english(self):
        """The new English text, from the three default resource files; they must agree."""
        lp = string_of(self.lp["packages/apps/LineageParts/res/values/gamepad_strings.xml"][1],
                       "gamepad_merge_summary")
        st = string_of(self.st["packages/apps/Settings/res/values/strings.xml"][1],
                       "gammaos_toolbox_gamepad_merge_summary")
        tv_pad = string_of(self.tv["packages/apps/TvSettings/Settings/res/values/strings.xml"][1],
                           "gamepad_merge_summary")
        tv_tb = string_of(self.tv["packages/apps/TvSettings/Settings/res/values/strings.xml"][1],
                          "gammaos_toolbox_gamepad_merge_summary")
        self.assertTrue(lp, "LineageParts default has no new Merge text")
        self.assertEqual({lp, st, tv_pad, tv_tb}, {lp}, "the four default Merge texts differ")
        return lp

    def test_the_default_text_says_what_merge_does(self):
        en = self.english()
        self.assertTrue(en.startswith("On: ") and " Off: " in en, en)
        for old in (OLD_LP_EN, OLD_SETTINGS_EN):
            self.assertNotIn(old, en)
        # The old text is removed from all three default files.
        self.assertEqual(string_of(self.lp["packages/apps/LineageParts/res/values/gamepad_strings.xml"][0],
                                   "gamepad_merge_summary"), OLD_LP_EN)
        self.assertEqual(string_of(self.st["packages/apps/Settings/res/values/strings.xml"][0],
                                   "gammaos_toolbox_gamepad_merge_summary"), OLD_SETTINGS_EN)

    def test_lineageparts_locales(self):
        """Each locale that translated the old text has a new translation; each English copy is dropped
        so it falls back to the new English; nothing keeps the old text."""
        en = self.english()
        files = {locale_of(rel): v for rel, v in self.lp_files().items()}
        self.assertIn(None, files)
        self.assertEqual(len(files), 66, "every LineageParts values folder carries the Merge text")
        got = set()
        for loc, (removed, added) in files.items():
            if loc is None:
                continue
            old = string_of(removed, "gamepad_merge_summary")
            new = string_of(added, "gamepad_merge_summary")
            if old == OLD_LP_EN:
                self.assertIsNone(new, f"{loc}: an English copy was replaced instead of removed")
            else:
                self.assertIsNotNone(new, f"{loc}: a translated text was dropped")
                self.assertNotEqual(new, en, loc)
                self.assertNotEqual(new, old, loc)
                got.add(loc)
        self.assertEqual(got, LP_TRANSLATED)

    def test_settings_locales_and_one_text_per_locale(self):
        """The 58 Settings locales (all machine-translated before) each get a new translation, and a locale in
        both modules has the same words in both."""
        files = {locale_of(rel): v for rel, v in self.st_files().items()}
        self.assertEqual({loc for loc in files}, SETTINGS_LOCALES)
        en = self.english()
        lp = {locale_of(rel): string_of(v[1], "gamepad_merge_summary") for rel, v in self.lp_files().items()}
        for loc, (removed, added) in files.items():
            new = string_of(added, "gammaos_toolbox_gamepad_merge_summary")
            self.assertTrue(new, loc)
            self.assertNotEqual(new, en, loc)
            self.assertNotEqual(new, string_of(removed, "gammaos_toolbox_gamepad_merge_summary"), loc)
            if lp.get(loc):
                self.assertEqual(new, lp[loc], f"{loc}: LineageParts and Settings differ")

    def test_added_strings_are_valid_android_xml(self):
        """Every added Merge line is one well-formed <string>, and a quote in the text is escaped the way
        aapt2 needs (an unescaped apostrophe fails the resource build)."""
        names = ("gamepad_merge_summary", "gammaos_toolbox_gamepad_merge_summary")
        n = 0
        for table in (self.lp, self.st, self.tv):
            for rel, (_, added) in table.items():
                for line in added:
                    if not any(f'name="{x}"' in line for x in names):
                        continue
                    n += 1
                    node = ET.fromstring(f"<resources>{line}</resources>")[0]
                    body = node.text or ""
                    self.assertTrue(body.strip(), rel)
                    self.assertIsNone(re.search(r"(?<!\\)'", body), f"{rel}: unescaped apostrophe")
                    self.assertNotIn("\n", body, rel)
        # LineageParts: the default and 16 translations; Settings: the default and 58; TvSettings: 2
        self.assertEqual(n, (1 + 16) + (1 + 58) + 2)

    def test_identity_rows_are_out_of_the_xml(self):
        """No Device Identity category or Virtual device name row in any page, so none can be hidden,
        searched or shown empty."""
        xml = sections(self.patch, ("packages/apps/LineageParts/res/xml/gamepad_settings.xml",
                                    "packages/apps/TvSettings/Settings/res/xml/gamepad_settings.xml",
                                    "packages/apps/Settings/res/xml/gammaos_toolbox.xml",
                                    "packages/apps/TvSettings/Settings/res/xml/gammaos_toolbox.xml"))
        self.assertEqual(len(xml), 4)
        for rel, (removed, added) in xml.items():
            text = "\n".join(added)
            for gone in ("gamepad_identity_category", "gamepad_device_preset", "gamepad.device_name"):
                self.assertNotIn(gone, text, rel)
            if "gammaos_toolbox.xml" in rel:
                self.assertIn('android:key="persist.gammaos.gamepad.device_name"', "\n".join(removed), rel)
            else:
                self.assertIn('android:key="gamepad_identity_category"', "\n".join(removed), rel)

    def test_toolbox_enable_row_defaults_on(self):
        for rel in ("packages/apps/Settings/res/xml/gammaos_toolbox.xml",
                    "packages/apps/TvSettings/Settings/res/xml/gammaos_toolbox.xml"):
            text = arrangement.section_post(self.patch, rel)
            m = re.search(r'android:key="persist\.gammaos\.gamepad\.enable"[^>]*?android:defaultValue="(\w+)"',
                          text, re.S)
            self.assertIsNotNone(m, rel)
            self.assertEqual(m.group(1), "true", rel)

    def test_java_no_longer_carries_the_text_or_the_hidden_rows(self):
        for rel in (LP_JAVA, TV_JAVA, TB_SETTINGS, TB_TV):
            text = arrangement.section_post(self.patch, rel)
            self.assertIsNotNone(text, rel)
            self.assertNotIn("MERGE_SUMMARY", text, rel)
            self.assertNotIn("player 1 alone and the first controller you connect is player 2.\";", text, rel)
            self.assertNotIn("mDevicePresetPref", text, rel)
            self.assertNotIn("deviceName.setVisible", text, rel)
            self.assertNotIn("DEVICE_NAME_KEY", text, rel)


TOOLBOX_MERGE_HARNESS = """
import java.util.HashMap;
import java.util.Map;
public class ToolboxMerge {
    static class SystemProperties {
        static final Map<String, String> store = new HashMap<>();
        static String get(String k, String d) { String v = store.get(k); return v == null || v.isEmpty() ? d : v; }
    }
    %(consts)s
    static boolean on(String stored, String storedOld) {
        SystemProperties.store.clear();
        SystemProperties.store.put(MERGE_KEY, stored);
        SystemProperties.store.put(MERGE_XML_KEY, storedOld);
        %(body)s
        return on;
    }
    public static void main(String[] a) {
%(calls)s
    }
}
"""

TOOLBOX_ENABLE_HARNESS = """
import java.util.HashMap;
import java.util.Map;
public class ToolboxEnable {
    static class SystemProperties {
        static final Map<String, String> store = new HashMap<>();
        static String get(String k, String d) { String v = store.get(k); return v == null || v.isEmpty() ? d : v; }
    }
    %(consts)s
    static final Map<String, String> DEFAULTS = new HashMap<>();
    static { %(default)s }
    static boolean shows(String stored) {
        SystemProperties.store.clear();
        SystemProperties.store.put(ENABLE_KEY, stored);
        String key = ENABLE_KEY;
        String def = DEFAULTS.getOrDefault(key, "false");
        %(body)s
        return current;
    }
    public static void main(String[] a) {
%(calls)s
    }
}
"""


def between(text, start, end, include_end=False):
    at = text.index(start)
    stop = text.index(end, at) + (len(end) if include_end else 0)
    return text[at:stop]


@slow_tier
class ToolboxDecisions(util.TestCase):
    """The Toolbox's own Merge and Controller Enable switches (both the Settings and the TvSettings one) run
    the shared rule: cut out of the shipped fragments, compiled, and run on the table the other readers
    (GamepadTriggerTargets, nanoslots::mergeOn/enableOn) are held to."""

    @classmethod
    def setUpClass(cls):
        cls.patch = PATCH.read_text(errors="replace")

    def compile_and_run(self, name, sources):
        javac, java = util.java_tools()
        if not (javac and java):
            self.skipTest("no javac/java (set JAVA_HOME)")
        work = pathlib.Path(tempfile.mkdtemp(prefix="pad56-out-"))
        try:
            for fname, text in sources.items():
                (work / fname).write_text(text)
            classes = work / "classes"
            self.assertOk(util.run([javac, "-nowarn", "-encoding", "UTF-8", "-d", str(classes)]
                                   + [str(work / f) for f in sources], timeout=300))
            return self.assertOk(util.run([java, "-cp", str(classes), name])).stdout
        finally:
            util.rmtree(str(work))

    def consts(self, text, names):
        out = []
        for n in names:
            m = re.search(r'private static final String %s = "[^"]*";' % n, text)
            self.assertIsNotNone(m, n)
            out.append(m.group(0).replace("private ", ""))
        return "\n    ".join(out)

    def test_merge_switch_decision(self):
        for rel in (TB_SETTINGS, TB_TV):
            text = arrangement.section_post(self.patch, rel)
            self.assertIsNotNone(text, rel)
            body = between(text, 'String raw = SystemProperties.get(MERGE_KEY, "");', "sw.setChecked(on);")
            body = body.replace("sw.setChecked(on);", "")
            calls = "\n".join(
                f'        System.out.println("{n}|{o}|" + (on({j(n)}, {j(o)}) ? 1 : 0));' for n, o, _ in MERGE_CASES)
            src = TOOLBOX_MERGE_HARNESS % {"consts": self.consts(text, ("MERGE_KEY", "MERGE_XML_KEY")),
                                           "body": body, "calls": calls}
            out = self.compile_and_run("ToolboxMerge", {"ToolboxMerge.java": src})
            self.assertEqual(out.split("\n")[:-1], [f"{n}|{o}|{int(w)}" for n, o, w in MERGE_CASES], rel)

    def test_merge_switch_writes_only_the_shared_key(self):
        for rel in (TB_SETTINGS, TB_TV):
            text = arrangement.section_post(self.patch, rel)
            body = between(text, "private void bindMergeSwitch(", "\n    }\n")
            self.assertIn('SystemProperties.set(MERGE_KEY, (Boolean) newValue ? "1" : "0");', body, rel)
            self.assertNotIn("SystemProperties.set(MERGE_XML_KEY", text, rel)

    def test_enable_switch_decision(self):
        """Stored nothing: on (Q1). Stored 1: on. A stored Off stays Off. An older build's stored "true" shows Off,
        which is what gammapad.rc's =1 trigger and EventHub already make of it."""
        for rel in (TB_SETTINGS, TB_TV):
            text = arrangement.section_post(self.patch, rel)
            self.assertIsNotNone(text, rel)
            # (bindSwitch's first line, String def = DEFAULTS.getOrDefault(key, "false"), is the harness's)
            body = between(text, "String raw = SystemProperties.get(key, def);", "sw.setChecked(current);")
            body = body.replace("sw.setChecked(current);", "")
            default = re.search(r'DEFAULTS\.put\("persist\.gammaos\.gamepad\.enable", "[^"]*"\);', text)
            self.assertIsNotNone(default, rel)
            calls = "\n".join(
                f'        System.out.println("{v}|" + (shows({j(v)}) ? 1 : 0));' for v, _ in ENABLE_CASES)
            src = TOOLBOX_ENABLE_HARNESS % {
                "consts": self.consts(text, ("ENABLE_KEY",)), "default": default.group(0), "body": body,
                "calls": calls}
            out = self.compile_and_run("ToolboxEnable", {"ToolboxEnable.java": src})
            self.assertEqual(out.split("\n")[:-1], [f"{v}|{int(w)}" for v, w in ENABLE_CASES], rel)


SLOT_NAMES_CPP = """
#include <cstdio>
#include "PadSlots.h"
int main() {
    for (int n = 1; n <= android::padslots::kMaxPlayers; ++n)
        std::printf("%s\\n", android::padslots::slotName(n).c_str());
    return 0;
}
"""

SETUP_HARNESS = """
public class SetupFilter {
    static boolean skipped(String name) {
        %(cond)s
        return false;
    }
    public static void main(String[] a) throws Exception {
        java.io.BufferedReader r = new java.io.BufferedReader(new java.io.InputStreamReader(System.in));
        for (String line; (line = r.readLine()) != null; ) System.out.println(line + "|" + (skipped(line) ? 1 : 0));
    }
}
"""


@slow_tier
class SetupWizardList(util.TestCase):
    """The controller list of SetupWizard skips gammapad's own pads (all sixteen, whatever their number) and
    nothing else, with no device_name property to read."""

    @classmethod
    def setUpClass(cls):
        cls.patch = PATCH.read_text(errors="replace")

    def test_the_filter_skips_every_slot_name_and_no_real_pad(self):
        javac, java = util.java_tools()
        if not (javac and java and shutil.which("g++")):
            self.skipTest("needs javac/java and g++")
        text = arrangement.section_post(self.patch, SETUP)
        self.assertIsNotNone(text)
        self.assertNotIn("persist.gammaos.gamepad.device_name", text)
        self.assertNotIn("daemonDevName", text)
        m = re.search(r'if \((name\.[^;]*)\) continue;\s*\n\s*\n\s*Button btn', text)
        self.assertIsNotNone(m, "the skip line of the controller list")
        header = arrangement.new_file(self.patch, f"{GP}/PadSlots.h")
        self.assertIsNotNone(header)
        work = pathlib.Path(tempfile.mkdtemp(prefix="pad56-out-"))
        try:
            (work / "PadSlots.h").write_text(header)
            (work / "slots.cpp").write_text(SLOT_NAMES_CPP)
            built = subprocess.run(["g++", "-std=c++17", "-I", str(work), str(work / "slots.cpp"),
                                    "-o", str(work / "slots")], capture_output=True, text=True)
            self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
            slot_names = subprocess.run([str(work / "slots")], capture_output=True, text=True).stdout.split("\n")[:-1]
            self.assertEqual(len(slot_names), 16)
            real = ["Xbox Wireless Controller", "Microsoft X-Box 360 pad", "8BitDo Pro 2", "retrogame_joypad",
                    "Thimsy Player", "My Thimsy Player 3 clone"]
            (work / "SetupFilter.java").write_text(SETUP_HARNESS % {"cond": f"if ({m.group(1)}) return true;"})
            classes = work / "classes"
            self.assertOk(util.run([javac, "-nowarn", "-d", str(classes), str(work / "SetupFilter.java")]))
            proc = subprocess.run([java, "-cp", str(classes), "SetupFilter"], input="\n".join(slot_names + real) + "\n",
                                  capture_output=True, text=True)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            answers = dict(line.rsplit("|", 1) for line in proc.stdout.split("\n") if line)
            for n in slot_names:
                self.assertEqual(answers[n], "1", f"{n} is listed as a controller to pick")
            for n in real:
                self.assertEqual(answers[n], "0", f"{n} is skipped but is not a gammapad pad")
        finally:
            util.rmtree(str(work))


class InitRc(util.TestCase):
    """/data/misc/gammapad belongs to gammapad: nobody else may create or replace the slots file in it."""

    @classmethod
    def setUpClass(cls):
        cls.patch = PATCH.read_text(errors="replace")
        cls.rc = arrangement.section_post(cls.patch, f"{GP}/gammapad.rc")

    def mkdirs(self):
        out = {}
        for m in re.finditer(r"^\s*mkdir (\S+) (\d+) (\w+) (\w+)\s*$", self.rc, re.M):
            out[m.group(1)] = (int(m.group(2), 8), m.group(3), m.group(4))
        return out

    def test_the_directory_is_not_writable_by_others(self):
        dirs = self.mkdirs()
        mode, owner, group = dirs["/data/misc/gammapad"]
        self.assertEqual(mode, 0o755)
        self.assertEqual((owner, group), ("system", "system"))   # the daemon's `user system`
        self.assertEqual(mode & 0o022, 0, "group or others can write: any app could replace the slots file")

    def test_the_screen_mapper_directory_is_the_mapper_apps_and_gammapads(self):
        # GammaScreenMapper (uid system) writes its configuration there and gammapad reads it; it was open
        # to every app until lockdown58-3.
        self.assertEqual(self.mkdirs()["/data/misc/gammapad/screenmap"], (0o770, "system", "input"))

    def test_nothing_outside_gammapad_writes_there(self):
        """Every mention of the directory or the slots file outside gammapad (Nano, drastic-nano, system_server,
        Settings) is a reader's: no write, create, rename or delete call on the same line."""
        write = re.compile(r"ofstream|fopen\([^)]*\"[wa]|O_WRONLY|O_RDWR|O_CREAT|rename\(|unlink\(|chmod|"
                           r"write\(|FileOutputStream|FileWriter|Files\.write")
        n = 0
        for chunk in self.patch.split("\ndiff --git a/")[1:]:
            rel = chunk.split(" b/", 1)[0]
            if rel.startswith(GP + "/") or rel.startswith("patches/") or "/test/" in rel or rel.endswith(".te"):
                continue
            for line in chunk.split("\n"):
                if not line.startswith("+") or line.startswith("+++"):
                    continue
                if ("/data/misc/gammapad" in line or "kSlotsFile" in line) and not line.lstrip("+ ").startswith(("//", "*")):
                    n += 1
                    self.assertIsNone(write.search(line), f"{rel}: {line.strip()}")
        self.assertGreater(n, 0, "no reader of the slots file found: the check looks at nothing")


class MergeKeyAgreement(util.TestCase):
    """persist.gammaos.gamepad.merge_external is the one key anything writes; the old key is read as a
    fallback until it is stored (and copied once by gammapad), never written."""

    OLD = '"persist.gammaos.gamepad.merge"'

    @classmethod
    def setUpClass(cls):
        cls.patch = PATCH.read_text(errors="replace")

    def test_the_old_key_is_only_read(self):
        write = re.compile(r"SystemProperties\.set\(|SetProperty\(|property_set\(|writeSettingValue\(|setprop")
        allowed_files = {
            "frameworks/native/services/gammapad/GamepadManager.cpp",      # the watch list, the one-time copy
            "frameworks/base/cmds/gammaos-nano/NanoPadMerge.h",            # kMergeOldKey
            "frameworks/base/cmds/gammaos-nano/NanoSlots.h",
            "packages/apps/LineageParts/src/org/lineageos/lineageparts/input/GamepadSettings.java",
            "packages/apps/TvSettings/Settings/src/com/android/tv/settings/gammaos/GamepadSettingsFragment.java",
            TB_SETTINGS, TB_TV,
        }
        seen = set()
        for chunk in self.patch.split("\ndiff --git a/")[1:]:
            rel = chunk.split(" b/", 1)[0]
            if rel.startswith(("patches/", "tests/")):
                continue
            for line in chunk.split("\n"):
                if not line.startswith("+") or line.startswith("+++") or self.OLD not in line:
                    continue
                if line.lstrip("+ ").startswith(("//", "*", "#")):
                    continue
                self.assertIn(rel, allowed_files, f"a new user of the old Merge key: {rel}: {line.strip()}")
                seen.add(rel)
                if rel.endswith("GamepadManager.cpp") and "GetProperty" in line:
                    continue   # the migration's read, and the one write below it names the new key
                self.assertIsNone(write.search(line), f"{rel} writes the old Merge key: {line.strip()}")
        self.assertEqual(seen, allowed_files)

    def test_every_page_writes_the_shared_key(self):
        for rel in (LP_JAVA, TV_JAVA):
            text = arrangement.section_post(self.patch, rel)
            self.assertIn('PROP_MERGE = "persist.gammaos.gamepad.merge_external"', text, rel)
            self.assertNotRegex(text, r"SystemProperties\.set\(PROP_MERGE_OLD", rel)
        for rel in (TB_SETTINGS, TB_TV):
            text = arrangement.section_post(self.patch, rel)
            self.assertIn('DEFAULTS.put("persist.gammaos.gamepad.merge_external", "1");', text, rel)
            self.assertNotIn('DEFAULTS.put("persist.gammaos.gamepad.merge",', text, rel)


class BrowserModeLayout(util.TestCase):
    """BrowserMode lays the pad out as the fixed 045e:0b13 identity, whatever device_pid is stored.

    The daemon's libraries are not on the host, so BrowserMode.cpp itself is not run: its codes are
    held to PadAxes.h's list for the identity, and its source to not reading device_pid at all (a stored
    0x02fd, which an Xbox 360 identity used to be, must not matter)."""

    NAMES = {"ABS_X": 0, "ABS_Y": 1, "ABS_Z": 2, "ABS_RX": 3, "ABS_RY": 4, "ABS_RZ": 5, "ABS_GAS": 9,
             "ABS_BRAKE": 10, "ABS_HAT0X": 16, "ABS_HAT0Y": 17}

    @classmethod
    def setUpClass(cls):
        cls.patch = PATCH.read_text(errors="replace")

    def test_it_does_not_read_the_retired_identity(self):
        cpp = arrangement.new_file(self.patch, f"{GP}/BrowserMode.cpp")
        self.assertIsNotNone(cpp)
        code = re.sub(r"//[^\n]*", "", cpp)   # the comment explaining why is allowed to name it
        self.assertNotIn("device_pid", code)
        self.assertNotIn("0x02fd", code)
        self.assertNotRegex(code, r"persist\.gammaos\.gamepad\.device_")

    def test_its_layout_is_what_the_identity_declares(self):
        cpp = arrangement.new_file(self.patch, f"{GP}/BrowserMode.cpp")
        m = re.search(r"mRxCode = (\w+), mRyCode = (\w+), mLtCode = (\w+), mRtCode = (\w+);", cpp)
        self.assertIsNotNone(m)
        codes = [self.NAMES[n] for n in m.groups()]
        header = arrangement.new_file(self.patch, f"{GP}/BrowserMode.h")
        d = re.search(r"int mRxCode = (\w+), mRyCode = (\w+), mLtCode = (\w+), mRtCode = (\w+);", header)
        self.assertIsNotNone(d)
        self.assertEqual([self.NAMES[n] for n in d.groups()], codes, "the header default is another layout")
        axes = arrangement.new_file(self.patch, f"{GP}/PadAxes.h")
        ident = re.search(r"inline std::set<int> identityAxes\(int devicePid\) \{.*?\n    return \{([^}]*)\};\n\}",
                          axes, re.S)
        self.assertIsNotNone(ident)
        declared = {self.NAMES[n.strip()] for n in ident.group(1).split(",")}
        for code in codes:
            self.assertIn(code, declared, f"BrowserMode uses axis {code}, which the pad does not declare")
        self.assertNotIn(self.NAMES["ABS_RX"], codes)
        self.assertNotIn(self.NAMES["ABS_RY"], codes)
        # triggers on BRAKE/GAS (LT, RT), right stick on Z/RZ: the real 0b13 layout
        self.assertEqual(codes, [self.NAMES["ABS_Z"], self.NAMES["ABS_RZ"], self.NAMES["ABS_BRAKE"],
                                 self.NAMES["ABS_GAS"]])


class OtherReaders(util.TestCase):
    """Two LineageParts files outside the settings pages also read the retired or changed settings."""

    LPD = "packages/apps/LineageParts/src/org/lineageos/lineageparts/input/"

    @classmethod
    def setUpClass(cls):
        cls.patch = PATCH.read_text(errors="replace")

    def test_the_mouse_tile_reads_controller_enable_by_the_shared_rule(self):
        """On where nothing is stored, only "1" on (GamepadTriggerTargets.controllerEnableOn, held to the same table as
        nanoslots::enableOn in test_padmerge56_fix_javafw), not getInt(..., 0) != 0, which read unset as off."""
        text = arrangement.section_post(self.patch, self.LPD + "MouseModeTileService.java")
        self.assertIsNotNone(text)
        self.assertEqual(text.count('GamepadTriggerTargets.controllerEnableOn(\n'
                                    '                SystemProperties.get(PROP_GAMEPAD_ENABLE, ""))'), 2)
        self.assertNotIn("getInt(PROP_GAMEPAD_ENABLE", text)

    def test_the_calibration_wizard_does_not_read_the_retired_pid(self):
        """A stored device_pid 0x02fd (an Xbox 360 identity before padmerge56) must not send the wizard looking for
        RX/RY axes the fixed 0b13 pad does not have."""
        text = arrangement.section_post(self.patch, self.LPD + "GamepadCalibrationDialogFragment.java")
        self.assertIsNotNone(text)
        body = between(text, "private boolean usesStandardLayout() {", "\n    }\n")
        self.assertNotIn("SystemProperties", body)
        self.assertIn("return false;", body)
        self.assertNotIn("persist.gammaos.gamepad.device_pid", re.sub(r"//[^\n]*|/\*.*?\*/", "", text, flags=re.S))


class ReadmeMatchesTheCode(util.TestCase):
    """gammapad's README names the properties and the init.rc the code really has."""

    @classmethod
    def setUpClass(cls):
        cls.patch = PATCH.read_text(errors="replace")
        cls.readme = arrangement.new_file(cls.patch, f"{GP}/README.md") or \
            arrangement.section_post(cls.patch, f"{GP}/README.md")
        cls.contexts = arrangement.section_post(cls.patch, "system/sepolicy/private/property_contexts")

    def test_player_properties_are_exactly_the_ones_sepolicy_knows(self):
        """A property in the README's player table with no property_contexts entry (or the reverse) is a
        command nothing may set, or one nobody documents."""
        self.assertIsNotNone(self.readme)
        documented = set(re.findall(r"^\| `(sys\.gammaos\.gamepad\.\w+)` \|", self.readme, re.M))
        known = set(re.findall(r"^(sys\.gammaos\.gamepad\.\w+)\s+u:object_r:gammaos_gamepad_(?:cmd|state)_prop",
                               self.contexts, re.M))
        self.assertEqual(len(known), 7)
        self.assertEqual(documented, known)

    def test_the_lifecycle_block_is_the_rc(self):
        rc = arrangement.section_post(self.patch, f"{GP}/gammapad.rc")
        self.assertIsNotNone(rc)
        block = between(self.readme, "service gammapad /system/bin/gammapad", "\n```\n")
        for line in rc.split("\n"):
            s = line.strip()
            if s and not s.startswith("#"):
                self.assertIn(s, block, f"gammapad.rc line missing from the README: {s}")

    def test_retired_identity_is_not_documented_as_live(self):
        self.assertIsNone(re.search(r"^\| `device_(name|vid|pid)` \|", self.readme, re.M))
        self.assertIsNotNone(re.search(r"^\| `merge_external` \|", self.readme, re.M))
        self.assertIsNone(re.search(r"^\| `merge` \|", self.readme, re.M))
        self.assertNotIn("recreated with updated capabilities", self.readme)
