"""The catch-up's registries (CU-REG-NANO; docs/linux/IMPLEMENTATION.md "Catch-up registries"): the hot
registries are split into per-package fragments, so work packages that run side by side never edit the
same file. This test checks, without a compiler, that:

  - every nano/platform/linux/settings.d/*.inc is named in Settings.cpp's __has_include list, and its
    rows are well formed X-macro rows (a known kind and encoding, a real Cap in a gated row), each
    kept in a property no other setting is kept in;
  - every nano/platform/linux/controlkeys.d/*.inc is named in ControlKeys.cpp's list;
  - every nano/platform/linux/tests/*_test.cpp is registered once, in platform.mk or a mk.d fragment,
    and the mk.d fragments only add to the test list;
  - every capability of nano/NanoPlatform.h has the firmware's answer, a Linux rule and a host name,
    every device key a rule reads has a producer in IMPLEMENTATION.md B.9's "Device keys" table, and
    every marker and runtime key has a writer in the tree, or is one of NOT_WRITTEN's;
  - the fragment folders of tools/nano-tree (prefs.d, control-keys.d, split_decisions.d) hold JSON in
    the form their loaders read, and nano/build/sources.d's text files add to hand sections only;
  - nano/Android.bp compiles the firmware platform by glob, so a new seam adds no line there.

Fork-only, standard library only; run with

  py -3.12 -B -m unittest discover -s tools/nano-tree/tests -t tools/nano-tree/tests -p test_registries.py
"""
from __future__ import annotations

import json
import os
import re
import sys
import unittest
from typing import List

TOOL_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(TOOL_DIR))
sys.path.insert(0, TOOL_DIR)

from nanotree.config import NanoTreeError  # noqa: E402
from nanotree.sources import HAND_SECTIONS, SourceList, fragment_paths  # noqa: E402

NANO = os.path.join(ROOT, "nano")
LINUX = os.path.join(NANO, "platform", "linux")
TESTS = os.path.join(LINUX, "tests")
PLATFORM_H = os.path.join(NANO, "NanoPlatform.h")
HAVE = os.path.isfile(PLATFORM_H) and os.path.isdir(LINUX)

KINDS = ("Prop", "PropReadOnly", "PropPrefix", "Global", "Secure", "System")
ENCODINGS = ("AsIs", "Clock12", "BuildNumber")
SETTING_ROW = re.compile(r'^THIMSY_SETTING\((\w+),\s*"([^"]*)",\s*"([^"]*)",\s*(\w+)\)$')
SETTING_IF_ROW = re.compile(r'^THIMSY_SETTING_IF\((\w+),\s*(\w+),\s*"([^"]*)",\s*"([^"]*)",\s*(\w+)\)$')


def _read(path: str) -> str:
    with open(path, "r", encoding="utf-8") as f:
        return f.read()


def _listdir(path: str, suffix: str) -> List[str]:
    if not os.path.isdir(path):
        return []
    return sorted(n for n in os.listdir(path) if n.endswith(suffix))


def caps() -> List[str]:
    """The Cap enumerators of NanoPlatform.h, in order, without Count."""
    text = _read(PLATFORM_H)
    body = text[text.index("enum class Cap {"):]
    body = body[:body.index("};")]
    names = []
    for line in body.splitlines():
        code = line.split("//", 1)[0].strip()
        m = re.match(r"^([A-Z][A-Za-z0-9]*),?$", code)
        if m:
            names.append(m.group(1))
    return [n for n in names if n != "Count"]


def has_include_names(cpp: str, folder: str) -> List[str]:
    return re.findall(r'#if __has_include\("%s/([^"]+)"\)' % re.escape(folder), cpp)


@unittest.skipUnless(HAVE, "no nano/ here")
class SettingsFragments(unittest.TestCase):
    def test_every_fragment_is_included(self):
        cpp = _read(os.path.join(LINUX, "Settings.cpp"))
        named = has_include_names(cpp, "settings.d")
        self.assertEqual(len(named), len(set(named)))
        for n in named:
            self.assertIn('#include "settings.d/%s"' % n, cpp, n)
        for n in _listdir(os.path.join(LINUX, "settings.d"), ".inc"):
            self.assertIn(n, named, "settings.d/%s: name it in Settings.cpp's __has_include list" % n)
        self.assertIn("reg-nano.inc", named)

    def test_rows_are_well_formed(self):
        known_caps = set(caps())
        for n in _listdir(os.path.join(LINUX, "settings.d"), ".inc"):
            for i, line in enumerate(_read(os.path.join(LINUX, "settings.d", n)).splitlines(), 1):
                s = line.strip()
                if not s or s.startswith("//"):
                    continue
                where = "settings.d/%s:%d" % (n, i)
                m = SETTING_ROW.match(s)
                if m:
                    kind, key, linux_key, enc = m.groups()
                else:
                    m = SETTING_IF_ROW.match(s)
                    self.assertIsNotNone(m, "%s: not a THIMSY_SETTING row: %s" % (where, s))
                    cap, kind, key, linux_key, enc = m.groups()
                    self.assertIn(cap, known_caps, where)
                self.assertIn(kind, KINDS, where)
                self.assertIn(enc, ENCODINGS, where)
                self.assertTrue(key, where)
                if kind in ("Global", "Secure", "System"):
                    self.assertTrue(linux_key, "%s: an Android table's row names the property it is kept in" % where)
                if kind == "PropPrefix":
                    self.assertTrue(key.endswith("."), where)

    def test_each_row_keeps_its_value_in_a_property_of_its_own(self):
        # Two rows kept in one property would move together, and a row kept in a radio's switch or in
        # Screen Orientation's key would change it without the action that goes with it. A setting
        # outside persist.* would be gone after a restart. Settings.cpp's fragmentProblems() looks at
        # the settings' names, not at the properties they are kept in.
        cpp = _read(os.path.join(LINUX, "Settings.cpp"))
        owner = {}
        for table in ("kNanoPreferences", "kSessionSettings", "kNative", "kRadios"):
            body = cpp.split(" %s[] = {" % table, 1)[1].split("\n};", 1)[0]
            for line in body.splitlines():
                for prop in re.findall(r'"(persist\.[^"]+)"', line.split("//", 1)[0]):
                    owner[prop] = table
        for prop in ("persist.gammaos.nano.nav_sounds", "persist.gammaos.display.audio",
                     "persist.gammaos.nano.fontscale", "persist.thimsy.wifi.enabled"):
            self.assertIn(prop, owner)   # one of each table: the tables were read
        prefixes = []
        for n in _listdir(os.path.join(LINUX, "settings.d"), ".inc"):
            for i, line in enumerate(_read(os.path.join(LINUX, "settings.d", n)).splitlines(), 1):
                m = SETTING_ROW.match(line.strip()) or SETTING_IF_ROW.match(line.strip())
                if m is None:
                    continue   # a comment (test_rows_are_well_formed)
                kind, key, linux_key, _enc = m.groups()[-4:]
                where = "settings.d/%s:%d" % (n, i)
                prop = linux_key or key
                if kind == "PropPrefix":
                    prefixes.append((prop, where))
                    continue
                self.assertIsNone(owner.get(prop), "%s: %s is already another setting's" % (where, prop))
                owner[prop] = where
                if kind != "PropReadOnly":
                    self.assertTrue(prop.startswith("persist."), "%s: %s is lost at a restart" % (where, prop))
        for prefix, where in prefixes:
            covered = [p for p in owner if p.startswith(prefix)]
            self.assertEqual(covered, [], "%s: the prefix covers settings with rows of their own" % where)

    def test_reg_nano_rows(self):
        text = _read(os.path.join(LINUX, "settings.d", "reg-nano.inc"))
        for want in ('"persist.gammaos.nano.neogeo_layout"', '"persist.gammaos.qs.blacklist"',
                     '"persist.gammaos.qs.blacklist_4"', 'THIMSY_SETTING(System, "time_12_24", '
                     '"persist.gammaos.nano.clock12", Clock12)', '"ro.build.display.id", "ro.thimsy.build.version"',
                     '"ro.gammaos.kernel.version", "ro.thimsy.kernel"'):
            self.assertIn(want, text)
        self.assertIn('"persist.gammaos.shader.bp_grace_frames"', _read(os.path.join(LINUX, "Settings.cpp")))


@unittest.skipUnless(HAVE, "no nano/ here")
class ControlKeyFragments(unittest.TestCase):
    def test_every_fragment_is_included(self):
        cpp = _read(os.path.join(LINUX, "ControlKeys.cpp"))
        named = has_include_names(cpp, "controlkeys.d")
        self.assertEqual(len(named), len(set(named)))
        for n in _listdir(os.path.join(LINUX, "controlkeys.d"), ".inc"):
            self.assertIn(n, named, "controlkeys.d/%s: name it in ControlKeys.cpp's __has_include list" % n)
        # The fragments sit outside the BEGIN/END block test_control_keys.py reads as the base table.
        body = cpp.split("// BEGIN control-keys", 1)[1].split("// END control-keys", 1)[0]
        self.assertNotIn("controlkeys.d", body)


@unittest.skipUnless(HAVE, "no nano/ here")
class PlatformTests(unittest.TestCase):
    def registered(self) -> List[str]:
        out: List[str] = []
        texts = [_read(os.path.join(TESTS, "platform.mk"))]
        texts += [_read(os.path.join(TESTS, "mk.d", n)) for n in _listdir(os.path.join(TESTS, "mk.d"), ".mk")]
        for t in texts:
            for m in re.finditer(r"^PLAT_TESTS\s*:?\+?=\s*([^#\n]*)", t, re.M):
                out.extend(m.group(1).split())
        return out

    def test_every_test_is_registered_once(self):
        tests = [n[:-len(".cpp")] for n in _listdir(TESTS, "_test.cpp")]
        reg = self.registered()
        for t in tests:
            self.assertEqual(reg.count(t), 1, "%s.cpp: register it once (platform.mk or mk.d/<package>.mk)" % t)
        for t in reg:
            self.assertIn(t, tests, "%s is registered but has no %s.cpp" % (t, t))

    def test_platform_mk_includes_the_fragments(self):
        mk = _read(os.path.join(TESTS, "platform.mk"))
        inc = mk.index("include $(sort $(wildcard $(PLAT_TEST_DIR)/mk.d/*.mk))")
        self.assertLess(inc, mk.index("PLAT_TEST_BINS :="))
        self.assertLess(inc, mk.index("$(foreach t,$(PLAT_TESTS),$(eval $(call PLAT_TEST_RULE,$(t))))"))

    def test_fragments_only_add(self):
        for n in _listdir(os.path.join(TESTS, "mk.d"), ".mk"):
            text = _read(os.path.join(TESTS, "mk.d", n))
            self.assertNotRegex(text, r"(?m)^PLAT_TESTS\s*:?=", n)
            self.assertNotRegex(text, r"(?m)^PLAT_(CPPFLAGS|WRAPS|O|DIR|TEST_DIR|NANO_DIR)\s*:?=", n)

    def test_storage_names_users_link_the_seam(self):
        # CU-W40-C1-6 (#105 review): platform.mk derives StorageNames.cpp for every target that
        # links a nano/ file calling nanoseam::storage::names(), after the fragments and before
        # the test rules, so no fragment keeps that per-target list by hand.
        mk = _read(os.path.join(TESTS, "platform.mk"))
        m = re.search(r"(?m)^PLAT_STORAGE_NAMES_USERS\s*:=\s*([^#\n]*)$", mk)
        self.assertIsNotNone(m, "platform.mk: PLAT_STORAGE_NAMES_USERS")
        users = m.group(1).split()
        derive = mk.index("$(eval PLAT_SRCS_$(t) += StorageNames.cpp)")
        self.assertLess(mk.index("include $(sort $(wildcard $(PLAT_TEST_DIR)/mk.d/*.mk))"), m.start())
        self.assertLess(m.start(), derive)
        self.assertLess(derive, mk.index("$(foreach t,$(PLAT_TESTS),$(eval $(call PLAT_TEST_RULE,$(t))))"))
        callers = [n for n in _listdir(NANO, ".cpp") if "storage::names()" in _read(os.path.join(NANO, n))]
        self.assertIn("NanoLaunch.cpp", callers)
        self.assertEqual(sorted(users), callers, "PLAT_STORAGE_NAMES_USERS: the nano/*.cpp that call storage::names()")


# The markers no image installs and the runtime keys nothing writes, so their capability is false on
# every device: why. Whoever builds the feature takes its line out.
NOT_WRITTEN = {
    "cpu-quick-menu": "no row reads the cap: CPU Quick Menu is a preference thimsy-rescue reads",
    "lock-sounds": "Android's Nano mode plays no lock sounds (parity-12)",
    "pad-transforms": "no row reads the cap: the rows are padd's settings (xform.inc)",
    "screen-map": "not built (FEATURE-GAPS C-6)",
    "screen-saver": "not built, after the Cube check (OQ-IDLE)",
    "swap": "until the checks on devices pass (CU-MEMORY-13)",
    "sys.thimsy.display.mirror": "not built (OQ-MIRROR)",
    "sys.thimsy.usb.role_switch": "no device's port can switch (CU-PARITY-14-4)",
    "sys.thimsy.usb.typec": "no device has a Type-C controller (CU-PARITY-14-4)",
}


def installed_markers() -> set:
    """The features/<name> markers a rootfs overlay holds or a recipe's command makes."""
    out = set()
    for folder, dirs, files in os.walk(os.path.join(ROOT, "linux")):
        dirs[:] = [d for d in dirs if d not in ("tests", "docs", "configs")]
        if folder.replace(os.sep, "/").endswith("rootfs-overlay/usr/share/thimsy/features"):
            out.update(files)
        for name in files:
            if name.endswith(".mk"):
                out.update(re.findall(r"^\t[^#\n]*\$\(TARGET_DIR\)/usr/share/thimsy/features/([\w-]+)$",
                                      _read(os.path.join(folder, name)), re.M))
                # thimsy-rust's, one for each program that has one: a list it touches, and what is added to it.
                for names in re.findall(r"^\ttouch \$\(addprefix \$\(TARGET_DIR\)/usr/share/thimsy/features/,"
                                        r"\$\((\w+)\)\)$", _read(os.path.join(folder, name)), re.M):
                    for more in re.findall(r"^%s \+?= (.*)$" % names, _read(os.path.join(folder, name)), re.M):
                        out.update(more.split())
    return out


def named_runtime_keys() -> set:
    """The sys.thimsy.* keys named by the image's programs, the session's modules above all, and by Nano's Linux
    sources, the rule table aside."""
    out = set()
    for top in (os.path.join(ROOT, "linux", "src"), os.path.join(ROOT, "rust", "crates"), LINUX):
        for folder, dirs, files in os.walk(top):
            dirs[:] = [d for d in dirs if d != "tests"]
            for name in files:
                if name.endswith((".h", ".cpp", ".rs")) and name not in ("Capabilities.cpp", "tests.rs", "testing.rs"):
                    out.update(re.findall(r'^[^/\n]*"(sys\.thimsy\.[\w.]+)"', _read(os.path.join(folder, name)), re.M))
    return out


@unittest.skipUnless(HAVE, "no nano/ here")
class Capabilities(unittest.TestCase):
    def test_every_cap_has_every_platforms_answer(self):
        names = caps()
        self.assertIn("DualScreen", names)
        self.assertIn("AppButtonMappings", names)
        self.assertEqual(len(names), len(set(names)))
        firmware = _read(os.path.join(NANO, "platform", "firmware", "Capabilities.cpp"))
        linux = _read(os.path.join(LINUX, "Capabilities.cpp"))
        host = _read(os.path.join(NANO, "platform", "host", "FakeCapabilities.cpp"))
        rules = re.findall(r"^\s*\{Cap::(\w+),", linux, re.M)
        self.assertEqual(rules, names, "platform/linux/Capabilities.cpp's kRules must list every Cap, in order")
        for n in names:
            self.assertIn("case Cap::%s:" % n, firmware, "the firmware's answer for %s" % n)
            self.assertIn('case Cap::%s: return "%s";' % (n, n), host, "the host's name for %s" % n)

    def test_the_rules_the_plan_names(self):
        linux = _read(os.path.join(LINUX, "Capabilities.cpp"))
        for cap, cond in (("DualScreen", 'runtimeKey("sys.thimsy.display.dual")'),
                          ("QuickResume", 'marker("quick-resume")'),
                          ("BluetoothAudio", 'marker("bluetooth-audio")'),
                          ("KeepRunning", 'marker("keep-running")'),
                          ("CpuProfiles", 'hookAction("perf-max")'),
                          ("Mtp", 'runtimeKey("sys.thimsy.usb.supported")'),
                          ("Leds", 'deviceFlag("leds")'),
                          ("Fan", 'deviceFlag("fan")'),
                          ("UsbDebugging", 'marker("usb-debugging")'),
                          ("OtaUpdate", 'marker("ota-update")'),
                          ("MediaPlayback", 'define("NANO_FEATURE_MEDIA"'),
                          ("ArchiveBrowsing", 'define("NANO_FEATURE_ARCHIVE"'),
                          ("ManualViewer", 'define("NANO_FEATURE_PDF"'),
                          ("Notifications", "never()"),
                          ("AppButtonMappings", "never()"),
                          ("BatterySaver", "never()"),
                          ("EmulatorFilesMove", "never()"),
                          ("DebugPassword", 'marker("usb-debugging")'),
                          ("PadActions", 'marker("pad-actions")'),
                          ("PadActionActivity", "never()"),
                          ("PadActionLaunch", 'marker("pad-actions")'),
                          ("PerAppPadActions", 'marker("pad-actions")'),
                          ("SecondScreenApps", "never()"),
                          ("AppOrientation", 'marker("app-orientation")'),
                          ("Wifi", 'runtimeKeyNotOff("sys.thimsy.net.wifi")'),
                          ("Bluetooth", 'deviceFlag("bluetooth")'),
                          ("WirelessDebugging", 'marker("usb-debugging"), runtimeKeyNotOff("sys.thimsy.net.wifi")'),
                          ("ControlCenter", 'deviceCount("panels"), runtimeKey("sys.thimsy.display.panels_split")'),
                          ("DualStack", 'deviceCount("panels"), runtimeKey("sys.thimsy.display.panels_split")')):
            self.assertRegex(linux, r"\{Cap::%s, %s" % (cap, re.escape(cond)), cap)
        # The defines the rules read are the ones the feature fragments set.
        for d in re.findall(r'define\("(NANO_FEATURE_\w+)"', linux):
            self.assertIn("#ifdef %s" % d, linux)

    def test_every_device_key_has_a_producer(self):
        # A device key is no device.json scalar: B.9's "Device keys" table names the block thimsy-prop
        # derives it from (CU-REG-NANO-16), so a rule cannot read a key nothing writes.
        impl = os.path.join(ROOT, "docs", "linux", "IMPLEMENTATION.md")
        if not os.path.isfile(impl):
            self.skipTest("no docs/linux/IMPLEMENTATION.md here")
        linux = _read(os.path.join(LINUX, "Capabilities.cpp"))
        keys = set(re.findall(r'device(?:Flag|Count)\("([^"]+)"\)', linux))
        self.assertTrue(keys)
        documented = set(re.findall(r"^\| `ro\.thimsy\.device\.([\w.]+)` \|", _read(impl), re.M))
        self.assertEqual(keys - documented, set(), "a device key with no row in B.9's Device keys table")

    @unittest.skipUnless(os.path.isdir(os.path.join(ROOT, "linux", "package")), "no linux/ here")
    def test_every_marker_and_runtime_key_has_a_writer(self):
        # A marker or key nobody writes hides its rows on every device, and nothing else says so.
        linux = _read(os.path.join(LINUX, "Capabilities.cpp"))
        table = linux[linux.index("constexpr Rule kRules[]"):linux.index("constexpr size_t kRuleCount")]
        read = set(re.findall(r'marker\("([^"]+)"\)', table))
        read |= set(re.findall(r'(?:runtimeKey|runtimeKeyNotOff|anyRadio)\("([^"]+)"\)', table))
        self.assertIn("quick-resume", read)
        self.assertIn("sys.thimsy.net.wifi", read)
        written = installed_markers() | named_runtime_keys()
        self.assertEqual(sorted(read - written), sorted(NOT_WRITTEN),
                         "nothing writes it, or NOT_WRITTEN is out of date")


@unittest.skipUnless(os.path.isdir(TOOL_DIR), "no tools/nano-tree here")
class ToolFragments(unittest.TestCase):
    def test_json_fragments(self):
        for folder, key in (("prefs.d", "rows"), ("control-keys.d", "rows"), ("split_decisions.d", "decisions")):
            for n in _listdir(os.path.join(TOOL_DIR, folder), ".json"):
                doc = json.loads(_read(os.path.join(TOOL_DIR, folder, n)))
                self.assertIsInstance(doc, dict, "%s/%s" % (folder, n))
                self.assertIn(key, doc, "%s/%s" % (folder, n))

    def test_split_decisions_fragment_rules(self):
        import include_census  # noqa: E402  (tools/nano-tree, on the path above)
        base = include_census.split_decisions(os.path.join(ROOT, "no-such-dir"))
        self.assertEqual(list(base), list(include_census.SPLIT_DECISIONS))
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            d = os.path.join(tmp, include_census.SPLIT_DECISIONS_DIR)
            os.makedirs(d)
            with open(os.path.join(d, "a.json"), "w", encoding="utf-8") as f:
                json.dump({"decisions": {"LibretroRunner.cpp": {"section": "census"},
                                         "NanoNew.cpp": {"section": "firmware", "reason": "r"}}}, f)
            got = include_census.split_decisions(tmp)
            self.assertNotIn("LibretroRunner.cpp", got)
            self.assertEqual(got["NanoNew.cpp"], ("firmware", "r"))
            with open(os.path.join(d, "b.json"), "w", encoding="utf-8") as f:
                json.dump({"decisions": {"NanoNew.cpp": {"section": "core", "reason": "r"}}}, f)
            with self.assertRaises(NanoTreeError):
                include_census.split_decisions(tmp)

    def test_sources_fragments_add_to_hand_sections(self):
        src = os.path.join(NANO, "build", "sources.txt")
        if not os.path.isfile(src):
            self.skipTest("no sources.txt")
        for p in fragment_paths(src):
            sl = SourceList.load(p, fragments=False)
            for sec in sl.sections:
                self.assertIn(sec, HAND_SECTIONS, "%s: [%s]" % (p, sec))
        SourceList.load(src)   # no path twice, no generated section

    def test_android_bp_globs_the_firmware_platform(self):
        bp = _read(os.path.join(NANO, "Android.bp"))
        self.assertIn('"platform/firmware/*.cpp",', bp)
        # gammaos-nano globs the firmware platform; gammaos_nano_unit_tests links the one
        # firmware file its tests need (StorageNames.cpp, CU-W40-C1-6) by name.
        nano_mod = bp[bp.index('name: "gammaos-nano"'):bp.index('name: "gammaos_nano_unit_tests"')]
        self.assertNotRegex(nano_mod, r'"platform/firmware/[A-Za-z]+\.cpp"')


if __name__ == "__main__":
    unittest.main()
