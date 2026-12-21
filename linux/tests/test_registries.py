# SPDX-License-Identifier: MIT
"""The package-owned registries of CU-REG-BUILD (docs/linux/DECISIONS.md): a package adds a file, and
no shared file changes. Features fragments and linux.d are in test_defconfig.py; the ALSA conf.d in
test_asound.py; the build properties in test_rcs.py. Here: device.json's block schemas
(schema/device.d/), kernel-critical.d, thimsy-nano's deps.d and padd_settings.d.

Standard library only; nothing is built."""

import json
import re
import sys
import tempfile
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parents[1]
REPO = LINUX.parent
sys.path.insert(0, str(LINUX / "tools" / "thimsy-import"))

from thimsy_import import devicejson, kconfig  # noqa: E402
from thimsy_import.rocknix import ImportError_  # noqa: E402

SCHEMA = LINUX / "schema" / "device.schema.json"
DEVICE_D = LINUX / "schema" / "device.d"
# The blocks the plan names (linux-catchup-plan-v2, REG-BUILD (4)): moved, then stubs.
MOVED = ("pad", "panel", "audio", "power", "leds")
STUBS = ("fan", "sensors", "slide", "usb", "outputs", "gpu", "panels")
# Stubs their packages have filled; test_<package>.py checks each (fan: test_session_sys.py;
# usb: test_mtp.py; sensors: test_iio_accel.py).
FILLED = ("fan", "usb", "sensors")


class DeviceSchemaBlocks(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.raw = json.loads(SCHEMA.read_text(encoding="utf-8"))
        cls.schema = devicejson.load_schema(SCHEMA)

    def test_every_block_file_is_referenced_once(self):
        refs = re.findall(r'"\$ref": "(device\.d/[^"#]+)"', SCHEMA.read_text(encoding="utf-8"))
        files = sorted("device.d/" + p.name for p in DEVICE_D.glob("*.schema.json"))
        self.assertEqual(sorted(refs), files)
        self.assertEqual(sorted(p.name[:-len(".schema.json")] for p in DEVICE_D.glob("*.schema.json")),
                         sorted(MOVED + STUBS))

    def test_the_main_file_keeps_no_block_of_its_own(self):
        for name in MOVED + STUBS:
            with self.subTest(block=name):
                self.assertNotIn(name, self.raw["definitions"])
                self.assertEqual(self.raw["properties"][name], {"$ref": "device.d/%s.schema.json" % name})

    def test_every_ref_resolves_after_inlining(self):
        self.assertEqual(devicejson.unresolved_refs(self.schema), [])
        for name in MOVED + STUBS:
            self.assertEqual(self.schema["properties"][name]["$ref"], "#/definitions/%s" % name)
            self.assertIn(name, self.schema["definitions"])

    def test_board_files_still_valid(self):
        for f in sorted(LINUX.glob("board/*/devices/*.json")):
            with self.subTest(device=f.name):
                doc = json.loads(f.read_text(encoding="utf-8"))
                self.assertEqual(devicejson.check(doc, self.schema), [])

    def test_moved_blocks_keep_their_rules(self):
        doc = json.loads((LINUX / "board/rk3566/devices/anbernic-rg-arc-d.json").read_text(encoding="utf-8"))
        for field, value in (("panel", {"width": 480}),                     # height, rotation required
                             ("audio", {"card": 3}),
                             ("power", {"mem_sleep": "hibernate"}),
                             ("leds", "red")):
            bad = json.loads(json.dumps(doc))
            bad[field] = value
            with self.subTest(field=field):
                self.assertTrue(devicejson.check(bad, self.schema))
        # The importer's LED list still passes (ROCKNIX's quirks).
        ok = json.loads(json.dumps(doc))
        ok["leds"] = [{"name": "power", "path": "/sys/class/leds/power"}]
        self.assertEqual(devicejson.check(ok, self.schema), [])

    def test_stubs_take_any_object_until_their_package_fills_them(self):
        doc = json.loads((LINUX / "board/rk3566/devices/anbernic-rg-arc-d.json").read_text(encoding="utf-8"))
        for name in STUBS:
            if name in FILLED:
                continue
            with self.subTest(block=name):
                ok = json.loads(json.dumps(doc))
                ok[name] = {"anything": [1, 2]}
                self.assertEqual(devicejson.check(ok, self.schema), [])
                bad = json.loads(json.dumps(doc))
                bad[name] = "not an object"
                self.assertTrue(devicejson.check(bad, self.schema))
        # The fields the plan already names are typed: the GPU's devfreq node and thermal zone
        # (DEVINFO), the panel count (DISPLAY-2).
        bad = json.loads(json.dumps(doc))
        bad["gpu"] = {"devfreq": "fde60000.gpu"}
        self.assertTrue(devicejson.check(bad, self.schema))
        bad = json.loads(json.dumps(doc))
        bad["panels"] = {"count": 3}
        self.assertTrue(devicejson.check(bad, self.schema))

    def test_a_block_defining_a_name_twice_is_refused(self):
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            (base / "device.d").mkdir()
            (base / "device.d" / "a.schema.json").write_text(
                json.dumps({"type": "object", "definitions": {"x": {"type": "string"}}}), encoding="utf-8")
            (base / "device.d" / "b.schema.json").write_text(
                json.dumps({"type": "object", "definitions": {"x": {"type": "integer"}}}), encoding="utf-8")
            root = {"type": "object", "properties": {"a": {"$ref": "device.d/a.schema.json"},
                                                     "b": {"$ref": "device.d/b.schema.json"}}}
            with self.assertRaises(ImportError_):
                devicejson.bundle(root, base)
            root = {"properties": {"c": {"$ref": "device.d/missing.schema.json"}}}
            with self.assertRaises(ImportError_):
                devicejson.bundle(root, base)


class KernelCriticalD(unittest.TestCase):
    def write(self, path: Path, text: str) -> Path:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    def test_d_files_join_in_name_order(self):
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            main = self.write(base / "kernel-critical.conf", "[all]\nCONFIG_A=y\n[RK3566]\nCONFIG_B=y\n")
            self.write(base / "kernel-critical.d" / "20-cgroup.conf", "[all]\n# why\nCONFIG_CGROUPS=y\n")
            self.write(base / "kernel-critical.d" / "10-shares.conf", "[RK3566]\nCONFIG_CIFS=y\nCONFIG_A=y\n")
            self.write(base / "kernel-critical.d" / "README.md", "[all]\nnot read\n")
            self.assertEqual([p.name for p in kconfig.critical_files(main)],
                             ["kernel-critical.conf", "10-shares.conf", "20-cgroup.conf"])
            rk = kconfig.read_critical_set(main, "RK3566")
            self.assertEqual(list(rk), ["CONFIG_A", "CONFIG_B", "CONFIG_CIFS", "CONFIG_CGROUPS"])
            self.assertEqual(rk["CONFIG_CGROUPS"], ("y", "why"))
            self.assertNotIn("CONFIG_CIFS", kconfig.read_critical_set(main, "H700"))
            self.write(base / "kernel-critical.d" / "30-bad.conf", "[all]\nCONFIG_A=n\n")
            with self.assertRaises(ImportError_):
                kconfig.read_critical_set(main, "RK3566")

    def test_linux_d_fragments_merge_in_name_order(self):
        with tempfile.TemporaryDirectory() as d:
            ld = Path(d) / "linux.d"
            self.write(ld / "00-base.fragment", "CONFIG_A=y\nCONFIG_B=y\n")
            self.write(ld / "50-x.fragment", "# CONFIG_B is not set\nCONFIG_C=m\n")
            self.write(ld / "notes.txt", "CONFIG_D=y\n")
            files = kconfig.fragment_files(ld)
            self.assertEqual([p.name for p in files], ["00-base.fragment", "50-x.fragment"])
            self.assertEqual(dict(kconfig.read_fragments(files)), {"CONFIG_A": "y", "CONFIG_B": "n", "CONFIG_C": "m"})
            self.assertEqual(kconfig.fragment_files(ld / "00-base.fragment"), [ld / "00-base.fragment"])
            self.assertEqual(kconfig.fragment_files(ld / "absent"), [])

    def test_the_real_tree(self):
        crit = LINUX / "tools" / "thimsy-import" / "kernel-critical.conf"
        self.assertTrue((crit.parent / "kernel-critical.d").is_dir())
        for fam in ("RK3566", "H700"):
            self.assertTrue(kconfig.read_critical_set(crit, fam))
        for fam in ("rk3566", "qemu-aarch64-virt"):
            ld = LINUX / "board" / fam / "linux.d"
            self.assertEqual(kconfig.fragment_files(ld)[0].name, "00-base.fragment")
            self.assertFalse((LINUX / "board" / fam / "linux.fragment").exists())


class NanoDepsD(unittest.TestCase):
    """thimsy-nano.mk reads deps.d/*.mk; each -D a fragment passes is an option Nano declares."""

    def test_the_recipe_includes_deps_d(self):
        mk = (LINUX / "package" / "thimsy-nano" / "thimsy-nano.mk").read_text(encoding="utf-8")
        # read with $(file <), not include: Buildroot names the package after the folder of the
        # last makefile read, which an include of deps.d/x.mk would make "deps.d" (BUILD-14 review)
        self.assertIn("$(foreach f,$(sort $(wildcard $(BR2_EXTERNAL_THIMSY_PATH)/package/thimsy-nano/deps.d/*.mk)),"
                      "$(eval $(file <$(f))))", mk)
        self.assertNotRegex(mk, r"(?m)^\s*-?include\b")
        self.assertLess(mk.index("deps.d/*.mk"), mk.index("$(eval $(cmake-package))"))
        # external.mk reads package/*/*.mk only, so deps.d is read once, by thimsy-nano.mk.
        ext = (LINUX / "external.mk").read_text(encoding="utf-8")
        self.assertIn("package/*/*.mk", ext)
        self.assertNotIn("deps.d", ext)

    def test_every_option_a_fragment_passes_is_declared(self):
        declared = set()
        for f in [REPO / "nano" / "CMakeLists.txt"] + sorted((REPO / "nano" / "cmake").rglob("*.cmake")):
            if f.is_file():
                text = f.read_text(encoding="utf-8")
                declared.update(re.findall(r"option\(\s*(NANO_\w+)", text))
                declared.update(re.findall(r"set\(\s*(NANO_\w+)\s[^)]*CACHE", text))
        self.assertIn("NANO_WITH_MEDIA", declared)
        for f in sorted((LINUX / "package" / "thimsy-nano" / "deps.d").glob("*.mk")):
            text = f.read_text(encoding="utf-8").replace("\\\n", " ")
            for line in text.splitlines():
                s = line.strip()
                if s.startswith("#") or not s:
                    continue
                with self.subTest(fragment=f.name, line=s):
                    self.assertRegex(s, r"^THIMSY_NANO_(DEPENDENCIES|CONF_OPTS)\s*\+=|^ifeq|^ifneq|^else|^endif")
                    for name in re.findall(r"-D(\w+)(?::\w+)?=", s):
                        self.assertIn(name, declared)


class PaddSettingsD(unittest.TestCase):
    """padd_protocol.h takes padd_settings.d in three times; fragments hold only the three macros."""

    D = REPO / "libthimsy" / "include" / "thimsy" / "padd_settings.d"

    def test_fragments_hold_only_the_three_macros(self):
        allowed = re.compile(r'^(THIMSY_PADD_KEY\(\s*k\w+\s*,\s*"[^"]*"\s*\)'
                             r'|THIMSY_PADD_(SETTING|WATCH)\(\s*(k\w+|"[^"]*")\s*\))$')
        for f in sorted(self.D.glob("*.inc")):
            if f.name == "fragments.inc":
                continue
            for n, line in enumerate(f.read_text(encoding="utf-8").splitlines(), 1):
                s = line.strip()
                if not s or s.startswith("//"):
                    continue
                with self.subTest(fragment=f.name, line=n):
                    self.assertRegex(s, allowed)

    def test_the_list_names_the_packages(self):
        text = (self.D / "fragments.inc").read_text(encoding="utf-8")
        names = re.findall(r'__has_include\("thimsy/padd_settings\.d/(\w+)\.inc"\)', text)
        self.assertEqual(names, ["xform", "chords", "router", "mouse", "actions", "display", "leds"])
        self.assertNotIn("#pragma once", text)
        header = (self.D.parent / "padd_protocol.h").read_text(encoding="utf-8")
        self.assertEqual(header.count('#include "padd_settings.d/fragments.inc"'), 3)


if __name__ == "__main__":
    unittest.main()
