# SPDX-License-Identifier: MIT
"""The Mali drivers of the Linux image (docs/linux/DECISIONS.md CU-GPU-LINUX-1 to CU-GPU-LINUX-4).

- every Panfrost tier builds Panfrost's OpenGL ES driver, PanVK and the Vulkan loader, and packs
  them, and the RK3566's kernel has the Panfrost driver built in;
- Mesa's version is the one buildroot-overrides.mk pins, with its hash and the patch the recipe
  needs, and every defconfig reads that file;
- PanVK's opt-in for the Mali-G52 is set for one program at a time, never for all;
- a card's root is refused, by name, when a part of the driver set is missing
  (board/common/post-image.d/lib/gpu_check.py).

Nothing here runs Buildroot or a compiler.
"""
from __future__ import annotations

import io
import json
import os
import re
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from typing import List, Tuple

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
REPO = LINUX.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(LINUX / "tools"))
sys.path.insert(0, str(LINUX / "board" / "common" / "post-image.d" / "lib"))
sys.path.insert(0, str(LINUX / "package" / "thimsy-gpu-pack" / "src"))

import defconfig  # noqa: E402
import gpu_check  # noqa: E402
import gpu_pack  # noqa: E402
import test_post_image  # noqa: E402

OPT_IN = "PAN_I_WANT_A_BROKEN_VULKAN_DRIVER"
MESA = "26.3.3"


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8")


class TierTest(unittest.TestCase):
    def test_every_panfrost_tier_has_both_drivers_and_the_loader(self) -> None:
        tree = defconfig.Tree(LINUX)
        seen = []
        for name, t in tree.targets.items():
            if "gpu-panfrost" not in t.fragments:
                continue
            seen.append(name)
            for merged in (tree.merge(name), tree.build_merge(name)):
                self.assertEqual(merged.errors, [], name)
                for s in ("BR2_PACKAGE_MESA3D", "BR2_PACKAGE_MESA3D_GALLIUM_DRIVER_PANFROST",
                          "BR2_PACKAGE_MESA3D_VULKAN_DRIVER_PANFROST", "BR2_PACKAGE_MESA3D_OPENGL_EGL",
                          "BR2_PACKAGE_MESA3D_OPENGL_ES", "BR2_PACKAGE_MESA3D_GBM", "BR2_PACKAGE_VULKAN_LOADER",
                          "BR2_PACKAGE_THIMSY_GPU_PACK_PANFROST"):
                    self.assertTrue(merged.is_y(s), (name, s))
            lines = read(LINUX / "configs" / (name + "_defconfig")).splitlines()
            for s in ("BR2_PACKAGE_MESA3D_GALLIUM_DRIVER_PANFROST=y", "BR2_PACKAGE_MESA3D_VULKAN_DRIVER_PANFROST=y",
                      "BR2_PACKAGE_VULKAN_LOADER=y"):
                self.assertIn(s, lines, name)
        self.assertEqual(sorted(seen), ["thimsy_v8_0", "thimsy_v8_0_release", "thimsy_v8_2", "thimsy_v8_2_release"])

    def test_rk3566_card_takes_the_panfrost_pack_of_such_a_tier(self) -> None:
        self.assertRegex(read(LINUX / "board" / "rk3566" / "card.conf"), r"(?m)^CARD_GPU_PACK=panfrost$")
        tree = defconfig.Tree(LINUX)
        self.assertIn("gpu-panfrost", tree.targets[tree.targets["thimsy_rk3566_hw"].sdk_from].fragments)

    def test_rk3566_kernel_loads_panfrost_after_the_display(self) -> None:
        # CU-FIRST-BOOT-16: built in, the GPU can take card0, which everything opens as the display.
        frag = read(LINUX / "board" / "rk3566" / "linux.d" / "00-base.fragment").splitlines()
        values = [l for l in frag if re.match(r"(CONFIG_DRM_PANFROST=|# CONFIG_DRM_PANFROST is)", l)]
        self.assertEqual(values, ["CONFIG_DRM_PANFROST=m"])
        # And the importer refuses a kernel config that loses it.
        critical = read(LINUX / "tools" / "thimsy-import" / "kernel-critical.conf").splitlines()
        rk = critical[critical.index("[RK3566]"):critical.index("[H700]")]
        self.assertIn("CONFIG_DRM_PANFROST=m", rk)
        self.assertIn("CONFIG_DRM_ROCKCHIP=y", rk)
        # Nothing loads modules on hotplug, so every device of the family names it, first.
        devices = sorted((LINUX / "board" / "rk3566" / "devices").glob("*.json"))
        self.assertTrue(devices)
        for p in devices:
            self.assertEqual(json.loads(read(p)).get("modules", [None])[0], "panfrost", p.name)


class MesaVersionTest(unittest.TestCase):
    PKG = LINUX / "package" / "mesa3d"

    def test_pinned_version_folder(self) -> None:
        mk = read(LINUX / "buildroot-overrides.mk")
        self.assertIn("override MESA3D_VERSION = %s\n" % MESA, mk)
        for var in ("MESA3D_PKGDIR", "HOST_MESA3D_PKGDIR"):
            self.assertIn("override %s = $(BR2_EXTERNAL_THIMSY_PATH)/package/mesa3d/\n" % var, mk)
        # Only this version's folder, and nothing beside it: Buildroot falls back to the package
        # folder itself when the version's is missing.
        self.assertEqual([p.name for p in self.PKG.iterdir()], [MESA])
        h = read(self.PKG / MESA / "mesa3d.hash")
        for algo, n in (("sha256", 64), ("sha512", 128)):
            self.assertRegex(h, r"(?m)^%s  [0-9a-f]{%d}  mesa-%s\.tar\.xz$" % (algo, n, re.escape(MESA)))
        for f in ("docs/license.rst", "licenses/MIT", "licenses/SGI-B-2.0"):
            self.assertRegex(h, r"(?m)^sha256  [0-9a-f]{64}  %s$" % re.escape(f))
        # gpl/patches is a global patch folder: a mesa3d folder there would be applied as well.
        self.assertFalse((LINUX / "gpl" / "patches" / "mesa3d").exists())

    def test_the_compiler_fixes_parallel_rdp_needs(self) -> None:
        """Without either one the Mali-G52 stops at an invalid instruction and Joey64 shows garbage (CU-GPU-LINUX-8)."""
        fixes = {"0004-": ("bi_schedule.c", "two writes in the last tuple"),
                 "0005-": ("bi_opt_copy_prop.c", "swizzle pairs")}
        for start, (source, subject) in fixes.items():
            found = list((self.PKG / MESA).glob(start + "*.patch"))
            self.assertEqual(len(found), 1, start)
            text = read(found[0])
            self.assertIn(subject, text.split("\ndiff --git", 1)[0])
            self.assertIn(source, text.split("\ndiff --git", 1)[1])

    def test_the_option_the_recipe_always_passes(self) -> None:
        # Buildroot's recipe gives Mesa -Dgallium-vc4-neon, which only its own patch defines.
        patches = sorted((self.PKG / MESA).glob("*.patch"))
        self.assertEqual([p.name[:4] for p in patches], ["0001", "0002", "0003", "0004", "0005", "0006"])
        self.assertIn("+  'gallium-vc4-neon',", read(patches[0]))

    def test_wayland_protocols_new_enough_for_mesa(self) -> None:
        # The web browser selects Wayland, and Mesa 26.3's meson.build then asks for >= 1.49;
        # Buildroot 2026.08.2 has 1.48.
        mk = read(LINUX / "buildroot-overrides.mk")
        version = re.search(r"(?m)^override WAYLAND_PROTOCOLS_VERSION = (\d+)\.(\d+)$", mk)
        self.assertIsNotNone(version)
        self.assertGreaterEqual(tuple(map(int, version.groups())), (1, 49))
        self.assertIn("override WAYLAND_PROTOCOLS_PKGDIR = "
                      "$(BR2_EXTERNAL_THIMSY_PATH)/package/wayland-protocols/\n", mk)
        name = "%s.%s" % version.groups()
        pkg = LINUX / "package" / "wayland-protocols"
        self.assertEqual([p.name for p in pkg.iterdir()], [name])
        h = read(pkg / name / "wayland-protocols.hash")
        for algo, n in (("sha256", 64), ("sha512", 128)):
            self.assertRegex(h, r"(?m)^%s  [0-9a-f]{%d}  wayland-protocols-%s\.tar\.xz$" % (algo, n, re.escape(name)))
        self.assertRegex(h, r"(?m)^sha256  [0-9a-f]{64}  COPYING$")

    def test_every_defconfig_reads_the_overrides(self) -> None:
        line = 'BR2_PACKAGE_OVERRIDE_FILE="$(BR2_EXTERNAL_THIMSY_PATH)/buildroot-overrides.mk"'
        for d in sorted((LINUX / "configs").glob("*_defconfig")):
            self.assertIn(line, read(d).splitlines(), d.name)
        # Buildroot reads it with -include, silent when it is missing: external.mk is not.
        ext = read(LINUX / "external.mk")
        self.assertIn("ifneq ($(origin MESA3D_VERSION):$(MESA3D_PKGDIR),"
                      "override:$(BR2_EXTERNAL_THIMSY_PATH)/package/mesa3d/)\n$(error ", ext)


class OptInTest(unittest.TestCase):
    def test_never_for_every_program(self) -> None:
        self.assertEqual(gpu_pack.DRIVER_ENV["panfrost"], {})
        # generated/ holds ROCKNIX's facts, which nothing on a device reads. A file that sets it for
        # one program is that program's own (joey64-run, and hakuX's hakux-run, CU-HAKUX-LINUX-5).
        found = []
        for top in (LINUX / "board", LINUX / "configs", LINUX / "package", LINUX / "src", LINUX / "gpl",
                    REPO / "mods", REPO / "nano"):
            for d, dirs, files in os.walk(str(top)):
                for f in files:
                    p = Path(d) / f
                    if p.suffix == ".md":
                        continue
                    if OPT_IN.encode() in p.read_bytes():
                        found.append(p.relative_to(REPO).as_posix())
        self.assertEqual([p for p in found if not re.search("joey64|hakux", p.rsplit("/", 1)[1])], [])


class GpuCheckTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory(prefix="gpu-check-")
        self.root = Path(self.tmp.name)
        for rel, text in test_post_image.PANFROST_PACK.items():
            self.put(rel, text)
        self.put(test_post_image.VULKAN_LOADER, "loader\n")

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def put(self, rel: str, text: str) -> None:
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(text.encode("utf-8"))

    def icd(self, library_path: object) -> None:
        self.put(test_post_image.PANVK_ICD, json.dumps({"ICD": {"library_path": library_path}}))

    def check(self, driver: str = "panfrost") -> Tuple[int, List[str]]:
        out = io.StringIO()
        with redirect_stdout(out), redirect_stderr(out):
            rc = gpu_check.main(["gpu_check.py", str(self.root), driver])
        return rc, out.getvalue().splitlines()

    def test_complete(self) -> None:
        self.assertEqual(self.check(), (0, ["gpu_check: the panfrost driver set is complete"]))

    def test_each_missing_file_is_named(self) -> None:
        cases = [("usr/lib/libgallium-26.3.3.so", "Mesa's Gallium library (/usr/lib/libgallium*.so)"),
                 ("usr/lib/libEGL.so.1", "EGL (/usr/lib/libEGL.so.1)"),
                 ("usr/lib/libGLESv2.so.2", "OpenGL ES (/usr/lib/libGLESv2.so.2)"),
                 ("usr/lib/libgbm.so.1", "GBM (/usr/lib/libgbm.so.1)"),
                 ("usr/lib/gbm/dri_gbm.so", "GBM's backend (/usr/lib/gbm/dri_gbm.so)"),
                 ("usr/lib/libvulkan.so.1", "the Vulkan loader (/usr/lib/libvulkan.so.1)"),
                 (test_post_image.PANVK_ICD, "PanVK's ICD file (/usr/share/vulkan/icd.d/panfrost_icd*.json)")]
        for rel, says in cases:
            with self.subTest(rel):
                p = self.root / rel
                data = p.read_bytes()
                p.unlink()
                self.assertEqual(self.check(), (1, ["gpu_check: missing: " + says]))
                p.write_bytes(data)
        self.assertEqual(self.check()[0], 0)

    def test_missing_panvk_library_also_breaks_its_icd(self) -> None:
        (self.root / "usr/lib/libvulkan_panfrost.so").unlink()
        self.assertEqual(self.check(), (1, [
            "gpu_check: missing: PanVK (/usr/lib/libvulkan_panfrost.so)",
            "gpu_check: missing: /%s names /usr/lib/libvulkan_panfrost.so, which is not in the root"
            % test_post_image.PANVK_ICD]))

    def test_everything_missing_is_listed_at_once(self) -> None:
        with tempfile.TemporaryDirectory(prefix="gpu-check-") as empty:
            self.assertEqual(len(gpu_check.check_panfrost(empty)), 8)

    def test_gallium_library_without_panfrost(self) -> None:
        # A softpipe-only Mesa: the driver table still says "panfrost".
        self.put("usr/lib/libgallium-26.3.3.so", "swrast panfrost lima\n")
        self.assertEqual(self.check(), (1, [
            "gpu_check: missing: the Panfrost driver in /usr/lib/libgallium-26.3.3.so"]))

    def test_empty_library(self) -> None:
        self.put("usr/lib/libEGL.so.1", "")
        self.assertEqual(self.check()[0], 1)

    def test_icd_names(self) -> None:
        # Mesa's own names: with the CPU (Buildroot's cross file gives the compiler's: cortex-a53 for
        # the v8_0 tiers, cortex-a55 for v8_2) and without one.
        for name in ("panfrost_icd.cortex-a55.json", "panfrost_icd.aarch64.json", "panfrost_icd.json"):
            with self.subTest(name):
                old = next((self.root / "usr/share/vulkan/icd.d").iterdir())
                old.rename(old.parent / name)
                self.assertEqual(self.check()[0], 0)
        old = next((self.root / "usr/share/vulkan/icd.d").iterdir())
        old.rename(old.parent / "lvp_icd.cortex-a53.json")
        self.assertEqual(self.check()[0], 1)

    def test_icd_library_path(self) -> None:
        for good in ("/usr/lib/libvulkan_panfrost.so", "libvulkan_panfrost.so",
                     "../../../lib/libvulkan_panfrost.so"):
            with self.subTest(good):
                self.icd(good)
                self.assertEqual(self.check()[0], 0)
        for bad in ("/usr/lib/aarch64-linux-gnu/libvulkan_panfrost.so", "libvulkan_other.so",
                    "./libvulkan_panfrost.so", "", None, 3):
            with self.subTest(bad):
                self.icd(bad)
                rc, out = self.check()
                self.assertEqual((rc, len(out)), (1, 1))
                self.assertIn(test_post_image.PANVK_ICD, out[0])

    def test_icd_not_json(self) -> None:
        for text in ("{", "[]", "{}", '{"ICD": []}'):
            with self.subTest(text):
                self.put(test_post_image.PANVK_ICD, text)
                rc, out = self.check()
                self.assertEqual(rc, 1)
                self.assertIn("is not an ICD file", out[0])

    def test_symlinks_stay_in_the_root(self) -> None:
        lib = self.root / "usr/lib"
        try:
            (lib / "libEGL.so.1").rename(lib / "libEGL.so.1.0.0")
            os.symlink("libEGL.so.1.0.0", str(lib / "libEGL.so.1"))
        except OSError:
            self.skipTest("no symlinks here")
        self.assertEqual(self.check()[0], 0)
        # An absolute link is the card's own path, not the build machine's.
        (lib / "libEGL.so.1").unlink()
        os.symlink("/usr/lib/libEGL.so.1.0.0", str(lib / "libEGL.so.1"))
        self.assertEqual(self.check()[0], 0)
        (lib / "libEGL.so.1").unlink()
        os.symlink("libEGL.so.9", str(lib / "libEGL.so.1"))
        self.assertEqual(self.check(), (1, ["gpu_check: missing: EGL (/usr/lib/libEGL.so.1)"]))
        (lib / "libEGL.so.1").unlink()
        os.symlink("libEGL.so.1", str(lib / "libEGL.so.1"))
        self.assertEqual(self.check()[0], 1)

    def test_other_drivers_and_usage(self) -> None:
        self.assertEqual(self.check("swrast")[0], 0)
        self.root = self.root / "nothing-here"
        self.assertEqual(self.check()[0], 2)

    def test_the_pack_moves_what_the_check_asks_for(self) -> None:
        # Everything but the loader (D25: it stays in the tier root) goes with the GPU pack.
        regexes = [gpu_pack.pattern_regex(p) for p in gpu_pack.PATTERNS]

        def packed(rel: str) -> bool:
            return any(r.match(rel) for r in regexes)

        for rel in test_post_image.PANFROST_PACK:
            self.assertTrue(packed(rel), rel)
        self.assertFalse(packed(test_post_image.VULKAN_LOADER))


if __name__ == "__main__":
    unittest.main()
