"""Tests of linux/tools/defconfig.py and the committed defconfigs (IMPLEMENTATION.md D.4).

Nothing here runs Buildroot. THIMSY_BUILDROOT=<a Buildroot tree at the pinned
version> adds the check of every upstream symbol the fragments name.
"""
from __future__ import annotations

import contextlib
import io
import json
import os
import re
import shutil
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

LINUX = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(LINUX / "tools"))
sys.path.insert(0, str(LINUX / "tools" / "thimsy-import"))

import defconfig  # noqa: E402
from thimsy_import import kconfig  # noqa: E402

# IMPLEMENTATION.md E.3: every package, and the cores of the alpha and v1 sets.
E3_PACKAGES = ["libthimsy", "thimsy-nano", "thimsy-data", "thimsy-session", "thimsy-padd",
               "thimsy-fonts", "thimsy-gpu-pack", "retroarch", "ppsspp", "scummvm"]
ALPHA_CORES = ["snes9x", "genesis_plus_gx", "picodrive", "mgba", "sameboy", "mesen", "fceumm",
               "pcsx_rearmed"]
# parity-03: the light profile's cores (features/emulators-light.fragment). The full MAME
# (mamearcade), the duplicate flycast/mupen64plus_next cores and yabasanshiro are left out;
# their packages stay in the tree, unselected.
LIGHT_CORES = ["fbneo", "mame2003_plus", "stella", "prosystem", "a5200", "gearcoleco",
               "bluemsx", "mednafen_vb", "mednafen_ngp", "mednafen_pce_fast", "mednafen_wswan",
               "mednafen_lynx", "fake08", "opera", "melondsds"]
LEFT_OUT = ["BR2_PACKAGE_LIBRETRO_MAMEARCADE", "BR2_PACKAGE_LIBRETRO_FLYCAST",
            "BR2_PACKAGE_LIBRETRO_MUPEN64PLUS_NEXT", "BR2_PACKAGE_LIBRETRO_YABASANSHIRO"]


def kernel_options(path: Path) -> dict:
    """A kernel fragment's options, or a linux.d directory's merged, as thimsy-import reads them;
    "# CONFIG_X is not set" gives "n". That each line is an option is defconfig.py's lint's."""
    return dict(kconfig.read_fragments(kconfig.fragment_files(path)))


CRITICAL = LINUX / "tools" / "thimsy-import" / "kernel-critical.conf"


def critical_options(family: str = "") -> dict:
    """The [all] options of kernel-critical.conf and kernel-critical.d/*.conf, and FAMILY's
    ("RK3566"), as the import's conformance check reads them."""
    return {opt: want for opt, (want, _) in kconfig.read_critical_set(CRITICAL, family).items()}


def run_main(*args: str):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = defconfig.main(list(args))
    return code, out.getvalue(), err.getvalue()


class CommittedTree(unittest.TestCase):
    """The real tree: fragments, targets.json, Config.in files and defconfigs."""

    @classmethod
    def setUpClass(cls):
        cls.tree = defconfig.Tree(LINUX)
        cls.merges = {n: cls.tree.merge(n) for n in cls.tree.targets}

    def test_check_passes(self):
        code, _, err = run_main("--check")
        self.assertEqual(code, 0, err)

    def test_each_defconfig_equals_its_merge(self):
        for name, m in self.merges.items():
            with self.subTest(target=name):
                self.assertEqual(m.errors, [])
                path = self.tree.defconfig_path(name)
                self.assertTrue(path.is_file(), "%s is not committed" % path.name)
                have = path.read_text(encoding="utf-8").replace("\r\n", "\n")
                self.assertEqual(have, self.tree.render(m), "run linux/tools/defconfig.py")

    def test_no_defconfig_without_a_target(self):
        for path in (LINUX / "configs").glob("*_defconfig"):
            self.assertIn(path.name[:-len("_defconfig")], self.tree.targets, path.name)

    def test_lint_is_clean(self):
        errors, _ = defconfig.lint(self.tree, self.merges)
        self.assertEqual(errors, [])

    def test_targets_of_section_e4(self):
        t = self.tree.targets
        want = {
            "thimsy_v8_0": ["common", "tier-v8_0", "userland", "bluetooth", "gpu-panfrost", "gpu-swrast",
                            "apps-alpha", "dev"],
            "thimsy_v8_2": ["common", "tier-v8_2", "userland", "gpu-panfrost", "apps-alpha", "dev"],
            "thimsy_qemu_aarch64_hw": ["common", "hw-common", "hw-qemu-aarch64"],
        }
        for name, frags in want.items():
            self.assertEqual(t[name].fragments, frags, name)
        self.assertEqual(t["thimsy_rk3566_hw"].fragments[:3], ["common", "hw-common", "hw-rk3566"])
        self.assertIn("generated/rk3566/defconfig.fragment", t["thimsy_rk3566_hw"].fragments)

    def test_the_dev_hardware_pack_is_the_release_ones_twin(self):
        # CU-FIRST-BOOT-15: a test card differs from a release card in its tier, and in one kernel
        # fragment (sleep debugging) and one U-Boot fragment (CU-BOOT-1500: a card without one of
        # the faster start's steps) after the release's own.
        dev, rel = self.tree.targets["thimsy_rk3566_hw_dev"], self.tree.targets["thimsy_rk3566_hw"]
        self.assertEqual(dev.fragments, rel.fragments + ["hw-rk3566-dev"])
        d, r = self.merges["thimsy_rk3566_hw_dev"], self.merges["thimsy_rk3566_hw"]
        differ = {s for s in set(d.settings) | set(r.settings) if d.value(s) != r.value(s)}
        more = {"BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES": "board/rk3566/linux-dev.fragment",
                "BR2_TARGET_UBOOT_CONFIG_FRAGMENT_FILES": "board/rk3566/uboot/uboot-dev.fragment"}
        self.assertEqual(differ, set(more))
        for key, path in more.items():
            self.assertEqual(d.value(key).strip('"').split(), r.value(key).strip('"').split() +
                             ["$(BR2_EXTERNAL_THIMSY_PATH)/" + path])
            self.assertTrue((LINUX / path).is_file(), path)
        have = kernel_options(LINUX / "board/rk3566/linux-dev.fragment")
        self.assertEqual((have.get("CONFIG_PM_DEBUG"), have.get("CONFIG_DPM_WATCHDOG")), ("y", "y"))
        # Both end before a person gives up on a dark screen and cuts the power, which loses the
        # record. The buddy detector sees a CPU stopped with its interrupts off, which DPM_WATCHDOG
        # (a timer on that CPU) cannot.
        self.assertLess(int(have["CONFIG_DPM_WATCHDOG_WARNING_TIMEOUT"]), int(have["CONFIG_DPM_WATCHDOG_TIMEOUT"]))
        self.assertLessEqual(int(have["CONFIG_DPM_WATCHDOG_TIMEOUT"]), 15)
        self.assertEqual((have.get("CONFIG_HARDLOCKUP_DETECTOR"), have.get("CONFIG_BOOTPARAM_HARDLOCKUP_PANIC")),
                         ("y", "y"))
        # S00devlog's sound.txt reads /proc/asound/card*/pcm*p/sub*/hw_params.
        self.assertEqual(have.get("CONFIG_SND_VERBOSE_PROCFS"), "y")
        self.assertEqual((dev.sdk_from + "_release", dev.publish), (rel.sdk_from, False))

    def board_devices(self):
        """board/<family>/devices/<id>.json, as {family: [(id, document)]}."""
        out = {}
        for p in sorted((LINUX / "board").glob("*/devices/*.json")):
            with open(str(p), encoding="utf-8") as f:
                out.setdefault(p.parent.parent.name, []).append((p.stem, json.load(f)))
        return out

    def test_every_board_device_states_bluetooth(self):
        # OA-15: "bluetooth" decides what goes into a device's root, so no descriptor leaves it
        # to the schema's default.
        devices = self.board_devices()
        self.assertTrue(devices)
        for fam, docs in devices.items():
            for dev, d in docs:
                with self.subTest(device=dev):
                    self.assertIsInstance(d.get("bluetooth"), bool, "%s/%s" % (fam, dev))

    def test_bluetooth_fragment_follows_the_cards(self):
        # OA-15: a tier lists bluetooth.fragment exactly when a card built from it, or from its
        # dev or release twin, is for a device whose device.json says "bluetooth": true. The
        # userland and the hardware packs carry no BlueZ or D-Bus.
        devices = self.board_devices()
        targets = self.tree.targets
        served = {n: set() for n, t in targets.items() if t.kind == "tier"}
        for t in targets.values():
            if t.kind != "hw":
                continue
            args = self.merges[t.name].value("BR2_ROOTFS_POST_SCRIPT_ARGS") or ""
            fams = re.findall(r"--family=([A-Za-z0-9_-]+)", args)
            self.assertEqual(len(fams), 1, t.name)
            self.assertIn(fams[0], devices, t.name)
            twin = t.sdk_from[:-len("_release")] if t.sdk_from.endswith("_release") else t.sdk_from + "_release"
            for tier in (t.sdk_from, twin):
                if tier in served:
                    served[tier].update(dev for dev, d in devices[fams[0]] if d.get("bluetooth") is True)
        self.assertTrue(any(served.values()), "no card has a device with Bluetooth: the test checks nothing")
        bt = ("BR2_PACKAGE_DBUS", "BR2_PACKAGE_BLUEZ5_UTILS", "BR2_PACKAGE_BLUEZ5_UTILS_CLIENT")
        for name, t in targets.items():
            m = self.merges[name]
            with self.subTest(target=name):
                want = bool(served.get(name))
                if t.kind == "tier":
                    self.assertEqual("bluetooth" in t.fragments, want, "devices with Bluetooth: %s"
                                     % sorted(served[name]))
                for sym in bt:
                    self.assertEqual(m.is_y(sym), want, sym)
        userland = {s.symbol for s in self.tree.parse("userland")}
        for sym in bt:
            self.assertNotIn(sym, userland)

    def test_qemu_kernel_is_buildroots_hashed_6_12(self):
        # BUILD-5: the QEMU kernel is Buildroot 2026.08.2's 6.12 point release, the tarball the
        # tiers fetch for their headers (6.12.58 had no hash anywhere). Its hash is ours, in
        # gpl/patches/linux/6.12.117/ (test_custom_kernel_and_uboot_versions_have_our_hash).
        for name in ("thimsy_qemu_aarch64_hw",):
            m = self.merges[name]
            self.assertEqual(m.value("BR2_LINUX_KERNEL_CUSTOM_VERSION_VALUE"), '"6.12.117"')

    def test_custom_kernel_and_uboot_versions_have_our_hash(self):
        # BUILD-5, P2A-3: the linux and uboot packages read, from their own folder, from
        # BR2_GLOBAL_PATCH_DIR/<pkg> and from /dl/thimsy-src/hash/<pkg>, <dir>/<version>/<pkg>.hash
        # when it exists, else <dir>/<pkg>.hash (pkg-generic.mk). Buildroot 2026.08.2's linux/
        # has no linux.hash, only version links (5.10.254-cip72 and 7.1.13; 6.12.117 is linked
        # for linux-headers alone), and boot/uboot/uboot.hash has 2026.07 only. Under
        # BR2_DOWNLOAD_FORCE_CHECK_HASHES a custom version with no line for its tarball stops
        # the download ("No hash found"), and --fetch cannot see it (with the forced checks off,
        # a package with no hash file only warns, and there is no placeholder to fill), so each
        # custom version has its own file under gpl/patches with a line for its tarball.
        checks = (("BR2_LINUX_KERNEL_CUSTOM_VERSION", "BR2_LINUX_KERNEL_CUSTOM_VERSION_VALUE", "linux",
                   "linux-%s.tar.xz"),
                  ("BR2_TARGET_UBOOT_CUSTOM_VERSION", "BR2_TARGET_UBOOT_CUSTOM_VERSION_VALUE", "uboot",
                   "u-boot-%s.tar.bz2"))
        seen = set()
        for name, m in self.merges.items():
            for on, sym, pkg, tar in checks:
                if not m.is_y(on):
                    continue
                version = (m.value(sym) or "").strip('"')
                with self.subTest(target=name, package=pkg):
                    self.assertTrue(version, "%s: %s is empty" % (name, sym))
                    self.assertIn("$(BR2_EXTERNAL_THIMSY_PATH)/gpl/patches",
                                  m.value("BR2_GLOBAL_PATCH_DIR") or "", name)
                    f = LINUX / "gpl" / "patches" / pkg / version / ("%s.hash" % pkg)
                    self.assertTrue(f.is_file(), "%s: %s is missing" % (name, f.relative_to(LINUX).as_posix()))
                    self.assertRegex(f.read_text(encoding="utf-8"),
                                     r"(?m)^sha256 +[0-9a-f]{64} +%s$" % re.escape(tar % version))
                seen.add((name, pkg))
        self.assertIn(("thimsy_qemu_aarch64_hw", "linux"), seen)
        self.assertIn(("thimsy_rk3566_hw", "linux"), seen)
        self.assertIn(("thimsy_rk3566_hw", "uboot"), seen)

    def test_swrast_pack_is_softpipe(self):
        # BUILD-6: Buildroot 2026.08.2's mesa3d has ..._SOFTPIPE and ..._LLVMPIPE, no
        # ..._SWRAST; make defconfig dropped the old symbol and, with it, the swrast pack.
        swrast = "BR2_PACKAGE_MESA3D_GALLIUM_DRIVER_SWRAST"
        softpipe = "BR2_PACKAGE_MESA3D_GALLIUM_DRIVER_SOFTPIPE"
        for name, m in self.merges.items():
            with self.subTest(target=name):
                self.assertIsNone(m.value(swrast))
                if m.is_y("BR2_PACKAGE_THIMSY_GPU_PACK_SWRAST"):
                    self.assertTrue(m.is_y(softpipe))
                    self.assertIsNone(m.value("BR2_PACKAGE_MESA3D_LLVM"))
        for name in ("thimsy_v8_0", "thimsy_v8_0_release"):
            self.assertTrue(self.merges[name].is_y("BR2_PACKAGE_THIMSY_GPU_PACK_SWRAST"), name)
        refs = {(f, s) for f, _, s in self.tree.config_references()}
        self.assertIn(("package/thimsy-gpu-pack/Config.in", softpipe), refs)
        self.assertNotIn(swrast, {s for _, s in refs})

    def test_qemu_kernel_has_the_launch_audio_shares_and_pads_options(self):
        # W40-D16a (DECISIONS.md CU-W40-D16-1): the test disk states the same options as RK3566
        # for the launch cgroups, the Bluetooth loopback card, the share clients, the pads and
        # the USB Ethernet adapters, and the critical ones are every family's.
        for name in ("cgroup", "bt-audio", "shares", "pads", "wired"):
            with self.subTest(fragment=name):
                rk = kernel_options(LINUX / "board" / "rk3566" / "linux.d" / (name + ".fragment"))
                qemu = kernel_options(LINUX / "board" / "qemu-aarch64-virt" / "linux.d" / (name + ".fragment"))
                # RK3566 has the pads' drivers, the adapters' and the share clients as modules that its
                # late-modules list loads (CU-BOOT-1S-KERNEL-SIZE); the test disk has no such list and
                # keeps them built in.
                if name in ("shares", "pads", "wired"):
                    rk = {o: "y" if v == "m" and o != "CONFIG_BT_HIDP" else v for o, v in rk.items()}
                if name == "shares":
                    # NFS 4.1 is an option of its own up to that kernel, 6.12; in 7.3.5 NFS_V4 is 4.1.
                    self.assertEqual(qemu.pop("CONFIG_NFS_V4_1", None), "y")
                self.assertTrue(rk)
                self.assertEqual(qemu, rk)
        every = critical_options()
        for opt, val in (("CONFIG_CGROUPS", "y"), ("CONFIG_SND_ALOOP", "m")):
            self.assertEqual(every.get(opt), val, opt)
        for opt in ("CONFIG_CIFS", "CONFIG_NFS_V4"):
            self.assertEqual(critical_options("RK3566").get(opt), "m", opt)

    def test_every_familys_kernel_fragments_meet_kernel_critical(self):
        # board/<family>/linux.d states every [all] and [<FAMILY>] option of kernel-critical.conf
        # and kernel-critical.d itself, so the conformance check holds whatever ROCKNIX's config
        # has (the hardware video decoders of OA-64's A59 among them). A new family is held to its
        # section from its first fragment on. The QEMU kernel is mainline's arm64 defconfig, which
        # that check never sees: its fragments state the [all] options themselves (OA-29's user
        # namespaces among them).
        for opt in ("CONFIG_USER_NS", "CONFIG_NAMESPACES"):
            self.assertEqual(critical_options().get(opt), "y", opt)
        for opt in ("CONFIG_VIDEO_HANTRO", "CONFIG_VIDEO_HANTRO_ROCKCHIP", "CONFIG_VIDEO_ROCKCHIP_VDEC"):
            self.assertEqual(critical_options("RK3566").get(opt), "y", opt)
        dirs = {d.parent.name: d for d in (LINUX / "board").glob("*/linux.d")}
        self.assertLessEqual({"rk3566", "qemu-aarch64-virt"}, set(dirs))
        common = kernel_options(dirs.pop("common"))
        for family, d in dirs.items():
            have = {**common, **kernel_options(d)}
            for k, v in critical_options(family.upper()).items():
                with self.subTest(family=family, option=k):
                    self.assertEqual(have.get(k), v)

    def test_every_board_takes_the_common_kernel_fragments_first(self):
        # CU-MEMORY: what every handheld's kernel needs stands once, in board/common/linux.d, and
        # each hardware pack names that folder before the family's.
        have = kernel_options(LINUX / "board/common/linux.d/swap.fragment")
        pinned = kconfig.read_critical(CRITICAL.parent / "kernel-critical.d" / "swap.conf", "")
        self.assertEqual(have, {opt: want for opt, (want, _) in pinned.items()})
        for opt in ("CONFIG_ZRAM", "CONFIG_BLK_DEV_DM", "CONFIG_DM_CRYPT", "CONFIG_CRYPTO_ADIANTUM"):
            self.assertEqual(have.get(opt), "m", opt)   # nothing of it is loaded before the menu
        # The programs' files on the games drive (linux/docs/programs.md 3.4).
        have = kernel_options(LINUX / "board/common/linux.d/programs.fragment")
        pinned = kconfig.read_critical(CRITICAL.parent / "kernel-critical.d" / "programs.conf", "")
        self.assertEqual(have, {opt: want for opt, (want, _) in pinned.items()})
        self.assertEqual(have.get("CONFIG_DM_VERITY"), "m")
        packs = [n for n, m in self.merges.items() if m.is_y("BR2_LINUX_KERNEL")]
        self.assertGreaterEqual(len(packs), 3)
        for name in packs:
            with self.subTest(target=name):
                dirs = self.merges[name].value("BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES").split()
                self.assertIn("/board/common/linux.d", dirs[0])
                built = self.tree.build_merge(name).value("BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES")
                self.assertIn("board/common/linux.d/swap.fragment", built)
                self.assertIn("board/common/linux.d/programs.fragment", built)

    def test_every_critical_section_is_a_familys(self):
        # A section no family has ("[rk3566]", "[RK3556]") would hold nobody to its options.
        with open(str(LINUX / "catalog" / "families.json"), encoding="utf-8") as f:
            families = {name.upper() for name in json.load(f)["families"]}
        self.assertIn("RK3566", families)
        for path in kconfig.critical_files(CRITICAL):
            for section in re.findall(r"(?m)^\s*\[(.*)\]\s*$", path.read_text(encoding="utf-8")):
                with self.subTest(file=path.name, section=section):
                    self.assertTrue(section == "all" or section in families)

    def test_rk3566_text_console_leaves_the_panel_alone(self):
        # The boot screen: fbcon neither takes the panel nor holds the start for its wake-up, the
        # kernel wakes it from a worker (patch 0106), and /dev/fb0 is there for the logo.
        have = kernel_options(LINUX / "board" / "rk3566" / "linux.d" / "bootscreen.fragment")
        for opt in ("CONFIG_FRAMEBUFFER_CONSOLE_DEFERRED_TAKEOVER", "CONFIG_FRAMEBUFFER_CONSOLE",
                    "CONFIG_DRM_FBDEV_EMULATION", "CONFIG_FB_DEVICE"):
            self.assertEqual(have.get(opt), "y", opt)
        self.assertTrue((LINUX / "gpl/board/rk3566/linux/patches/0106-drm-fbdev-client-commit-at-bind.patch").is_file())
        # What the option depends on (drivers/video/console/Kconfig), in ROCKNIX's config.
        base = kernel_options(LINUX / "gpl/generated/rk3566/linux/config")
        for opt in ("CONFIG_FB", "CONFIG_DUMMY_CONSOLE", "CONFIG_VT"):
            self.assertEqual(base.get(opt), "y", opt)
        # The build takes the fragment into both hardware packs.
        for target in ("thimsy_rk3566_hw", "thimsy_rk3566_hw_dev"):
            frags = self.tree.build_merge(target).value("BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES")
            self.assertIn("board/rk3566/linux.d/bootscreen.fragment", frags)

    def test_rk3566_sets_up_the_memory_beside_the_start(self):
        # BOOT-1500: the option, what it depends on in ROCKNIX's config, and that the build takes it. The
        # clearing of freed memory is the owner's to decide, so nothing here changes it.
        have = kernel_options(LINUX / "board" / "rk3566" / "linux.d")
        self.assertEqual(have.get("CONFIG_DEFERRED_STRUCT_PAGE_INIT"), "y")
        self.assertNotIn("CONFIG_INIT_ON_FREE_DEFAULT_ON", have)
        base = kernel_options(LINUX / "gpl/generated/rk3566/linux/config")
        for opt in ("CONFIG_SPARSEMEM", "CONFIG_64BIT", "CONFIG_INIT_ON_FREE_DEFAULT_ON"):
            self.assertEqual(base.get(opt), "y", opt)
        self.assertNotEqual(base.get("CONFIG_KMSAN"), "y")
        frags = self.tree.build_merge("thimsy_rk3566_hw").value("BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES")
        self.assertIn("board/rk3566/linux.d/boot-parallel.fragment", frags)

    def test_rk3566_has_no_development_aids_and_closes_two_doors(self):
        # CU-KERNEL-CLEAN-1, on test cards too: what each option needs, and what would turn one back on
        # behind the fragment's back (the "select" lines of 7.3.5's Kconfig files).
        off = ("DEBUG_SPINLOCK", "KALLSYMS_ALL", "KSM", "MMC_TEST", "DEBUG_DEVRES", "USB_MON",
               "USB_GADGET_DEBUG_FILES")
        on = ("BPF_UNPRIV_DEFAULT_OFF", "STRICT_DEVMEM")
        selectors = ("PROVE_LOCKING", "LOCK_STAT", "DEBUG_WW_MUTEX_SLOWPATH", "DEBUG_LOCK_ALLOC",   # DEBUG_SPINLOCK
                     "LATENCYTOP")                                                 # KALLSYMS_ALL, as LOCKDEP does
        needs = ("BPF_SYSCALL", "DEVMEM", "MMU")
        base = kernel_options(LINUX / "gpl/generated/rk3566/linux/config")
        release = dict(base, **kernel_options(LINUX / "board/rk3566/linux.d"))
        cards = {"thimsy_rk3566_hw": release,
                 "thimsy_rk3566_hw_dev": dict(release, **kernel_options(LINUX / "board/rk3566/linux-dev.fragment"))}
        for target, have in cards.items():
            with self.subTest(target=target):
                self.assertEqual({o: have.get("CONFIG_" + o) for o in off}, dict.fromkeys(off, "n"))
                self.assertEqual({o: have.get("CONFIG_" + o) for o in on + needs}, dict.fromkeys(on + needs, "y"))
                self.assertEqual([o for o in selectors + ("LIVEPATCH",) if have.get("CONFIG_" + o, "n") != "n"], [])
                # A crash log names functions, root's programs keep io_uring and bpf(), and a niced session
                # gives way (CU-KERNEL-CLEAN-3).
                for o in ("KALLSYMS", "PSTORE_CONSOLE", "IO_URING", "SCHED_AUTOGROUP", "USB_CONFIGFS_NCM"):
                    self.assertEqual(have.get("CONFIG_" + o), "y", o)
                frags = self.tree.build_merge(target).value("BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES")
                self.assertIn("board/rk3566/linux.d/release-clean.fragment", frags)

    # The kernel option behind each module a device.json names, and whether the menu waits for it.
    MODULE_OPTIONS = {"panfrost": "CONFIG_DRM_PANFROST", "goodix_ts": "CONFIG_TOUCHSCREEN_GOODIX",
                      "pwrseq_simple": "CONFIG_PWRSEQ_SIMPLE", "rtw88_8821cs": "CONFIG_RTW88_8821CS",
                      "hci_uart": "CONFIG_BT_HCIUART"}

    def test_rk3566_late_drivers_are_modules_that_the_devices_name(self):
        # BOOT-1S 1.3: what D12drivers loads after the menu is a module, and a device that has the hardware
        # names it, since nothing loads a module on hotplug.
        have = kernel_options(LINUX / "board" / "rk3566" / "linux.d")
        for path in sorted((LINUX / "board" / "rk3566" / "devices").glob("*.json")):
            dev = json.loads(path.read_text(encoding="utf-8"))
            with self.subTest(device=dev["id"]):
                for m in dev["modules"]:
                    self.assertEqual(have.get(self.MODULE_OPTIONS[m]), "m", m)
                touch = dev.get("touch", {})
                goodix = touch.get("present") and "Goodix" in touch.get("match", {}).get("name", "")
                self.assertEqual("goodix_ts" in dev["modules"], bool(goodix))
                self.assertEqual("pwrseq_simple" in dev["modules"], "rtw88_8821cs" in dev["modules"])
        # The other card slots do not wait for a module: the eMMC's power sequence stays built in.
        base = kernel_options(LINUX / "gpl/generated/rk3566/linux/config")
        self.assertEqual(have.get("CONFIG_PWRSEQ_EMMC", base.get("CONFIG_PWRSEQ_EMMC")), "y")
        frags = self.tree.build_merge("thimsy_rk3566_hw").value("BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES")
        self.assertIn("board/rk3566/linux.d/late-drivers.fragment", frags)

    def test_usb_ethernet_adapters_are_loaded(self):
        # CU-FIRST-BOOT-12, CU-BOOT-1S-KERNEL-SIZE: nothing loads a module when an adapter is plugged in, so
        # RK3566's are modules of the late-modules list (test_kernel_drivers.py holds the list), and the
        # test disk, which has no list, has them built in.
        for board, want in (("rk3566", "m"), ("qemu-aarch64-virt", "y")):
            have = kernel_options(LINUX / "board" / board / "linux.d")
            for opt in ("CONFIG_USB_RTL8152", "CONFIG_USB_NET_AX8817X", "CONFIG_USB_NET_AX88179_178A",
                        "CONFIG_USB_NET_CDCETHER", "CONFIG_USB_NET_CDC_NCM"):
                self.assertEqual(have.get(opt), want, (board, opt))

    def test_rk3566_portmaster_fragment_names_the_squashfs_choice_entry(self):
        # fs/squashfs/Kconfig since the threads= mount option: the user-settable name of the
        # per-CPU decompressor is the choice entry SQUASHFS_COMPILE_DECOMP_MULTI_PERCPU, and
        # SQUASHFS_DECOMP_MULTI_PERCPU has no prompt, so a fragment naming only the latter loses it.
        have = kernel_options(LINUX / "board" / "rk3566" / "linux.d" / "portmaster.fragment")
        self.assertEqual(have.get("CONFIG_SQUASHFS"), "y")
        self.assertEqual(have.get("CONFIG_SQUASHFS_COMPILE_DECOMP_MULTI_PERCPU"), "y")
        for other in ("CONFIG_SQUASHFS_CHOICE_DECOMP_BY_MOUNT", "CONFIG_SQUASHFS_COMPILE_DECOMP_SINGLE",
                      "CONFIG_SQUASHFS_COMPILE_DECOMP_MULTI", "CONFIG_SQUASHFS_DECOMP_SINGLE",
                      "CONFIG_SQUASHFS_DECOMP_MULTI"):
            self.assertNotEqual(have.get(other), "y", other)   # one entry of the choice only

    def test_rk3566_kernel_fragment_has_hardware_video_decode(self):
        # OA-64, A59 (docs/linux/video-decode.md): the V4L2 stateless decoders built in, since the
        # image loads only the modules device.json names; the media core (which carries the
        # request API) and the m2m menu they depend on; the IOMMU the VPU sits behind; the
        # DMA-BUF system heap.
        frag = LINUX / "board" / "rk3566" / "linux.d" / "00-base.fragment"
        have = kernel_options(frag)
        for opt in ("CONFIG_MEDIA_SUPPORT", "CONFIG_MEDIA_PLATFORM_SUPPORT", "CONFIG_MEDIA_CONTROLLER",
                    "CONFIG_VIDEO_DEV", "CONFIG_V4L_MEM2MEM_DRIVERS", "CONFIG_VIDEO_HANTRO",
                    "CONFIG_VIDEO_HANTRO_ROCKCHIP", "CONFIG_VIDEO_ROCKCHIP_VDEC", "CONFIG_ROCKCHIP_IOMMU",
                    "CONFIG_DMABUF_HEAPS", "CONFIG_DMABUF_HEAPS_SYSTEM"):
            with self.subTest(option=opt):
                self.assertEqual(have.get(opt), "y")
        # MEDIA_CONTROLLER_REQUEST_API left Kconfig in 2021: a line naming it would do nothing.
        self.assertNotIn("CONFIG_MEDIA_CONTROLLER_REQUEST_API", frag.read_text(encoding="utf-8"))
        # The fragments are the hardware pack's: the generated fragment (thimsy-import, Phase 2a)
        # names linux.d for Buildroot, hw-rk3566.fragment no longer repeats it, and the
        # build-time defconfig names each fragment in it (CU-REG-BUILD).
        hw = self.tree.parse("hw-rk3566")
        self.assertEqual([s for s in hw if s.symbol == "BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES"], [])
        frags = self.tree.merge("thimsy_rk3566_hw").value("BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES")
        self.assertIn("board/rk3566/linux.d", frags)
        self.assertNotIn("board/rk3566/linux.d", self.tree.pending)
        built = self.tree.build_merge("thimsy_rk3566_hw").value("BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES")
        self.assertIn("board/rk3566/linux.d/00-base.fragment", built)

    def test_kernel_critical_has_vfat_nls_options(self):
        # DEVICE-CATALOG.md 6.2: the info FAT's firmware pack is mounted (vfat, utf8) before
        # any module loads; vfat also loads its default I/O charset's NLS (iso8859-1).
        want = critical_options()
        for opt in ("CONFIG_FAT_FS", "CONFIG_VFAT_FS", "CONFIG_NLS", "CONFIG_NLS_CODEPAGE_437",
                    "CONFIG_NLS_ISO8859_1", "CONFIG_NLS_UTF8", "CONFIG_FW_LOADER"):
            with self.subTest(option=opt):
                self.assertEqual(want.get(opt), "y")

    def test_every_tier_has_ffmpeg_and_only_dev_has_its_programs(self):
        # OA-24 and OA-64 (A59): every tier carries thimsy-ffmpeg (the request-API hwaccels find
        # a decoder at run time; without one, software); Buildroot's ffmpeg never; the ffmpeg
        # and ffprobe programs only on dev images, for the on-device checks.
        tiers = [t for t in self.tree.targets.values() if t.kind == "tier"]
        self.assertTrue(tiers)
        for t in tiers:
            m = self.merges[t.name]
            with self.subTest(target=t.name):
                self.assertTrue(m.is_y("BR2_PACKAGE_THIMSY_FFMPEG"))
                self.assertFalse(m.is_y("BR2_PACKAGE_FFMPEG"))
                self.assertTrue(m.is_y("BR2_PACKAGE_LIBUDEV_ZERO"))
                self.assertEqual(m.is_y("BR2_PACKAGE_THIMSY_FFMPEG_TOOLS"), "dev" in t.fragments)

    def test_every_tier_builds_the_web_browser(self):
        # CU-BROWSER (parity item 18): features/web-browser.fragment puts WPE WebKit and Cog into
        # every tier's build-time defconfig. Cog depends on (does not select) thimsy-wpewebkit, so
        # both must be set or Kconfig drops Cog; the media go through thimsy-gst1-libav on
        # thimsy-ffmpeg, never Buildroot's ffmpeg.
        tiers = [t for t in self.tree.targets.values() if t.kind == "tier"]
        self.assertTrue(tiers)
        for t in tiers:
            m = self.tree.build_merge(t.name)
            with self.subTest(target=t.name):
                self.assertEqual(m.errors, [])
                for sym in ("BR2_PACKAGE_THIMSY_WPEWEBKIT", "BR2_PACKAGE_THIMSY_COG",
                            "BR2_PACKAGE_THIMSY_GST1_LIBAV"):
                    self.assertTrue(m.is_y(sym), sym)
                self.assertFalse(m.is_y("BR2_PACKAGE_FFMPEG"))

    def test_panfrost_tiers_build_panvk_and_the_vulkan_loader(self):
        # D11's amendment (CU-JOEY64-LINUX-9): every tier with the Panfrost pack builds PanVK and the loader
        # for Joey64's parallel-RDP; joey64-run is the only program that turns PanVK on, on RK3566 only.
        tiers = [t for t in self.tree.targets.values() if t.kind == "tier"]
        self.assertTrue(tiers)
        for t in tiers:
            m = self.merges[t.name]
            with self.subTest(target=t.name):
                self.assertEqual("gpu-panfrost" in t.fragments, m.is_y("BR2_PACKAGE_MESA3D_VULKAN_DRIVER_PANFROST"))
                self.assertEqual("gpu-panfrost" in t.fragments, m.is_y("BR2_PACKAGE_VULKAN_LOADER"))
                self.assertFalse(m.is_y("BR2_PACKAGE_MESA3D_LLVM"))

    def test_joey64_joins_every_tier_at_build_time(self):
        # CU-JOEY64-LINUX-1: features/joey64.fragment, no "# tiers:" line, so every tier (the light
        # profile's 1 GB devices too: the design's open question 1, decided (b)); the committed defconfigs
        # do not change for a features fragment.
        frag = (LINUX / "configs" / "fragments" / "features" / "joey64.fragment").read_text(encoding="utf-8")
        self.assertIn("BR2_PACKAGE_JOEY64=y\n", frag)
        self.assertNotIn("# tiers:", frag)
        for t in (t for t in self.tree.targets.values() if t.kind == "tier"):
            with self.subTest(target=t.name):
                feats = [r.rsplit("/", 1)[-1] for r in self.tree.features_for(t.name)]
                self.assertIn("joey64.fragment", feats)
                self.assertTrue(self.tree.merge(t.name, features=True).is_y("BR2_PACKAGE_JOEY64"))
                self.assertTrue(self.tree.merge(t.name, features=True).is_y("BR2_PACKAGE_THIMSY_SDL2"))

    def test_hakux_joins_every_tier_at_build_time(self):
        # CU-HAKUX-LINUX-1: as Joey64's; the Vulkan loader it depends on is the Panfrost pack's fragment's.
        for t in (t for t in self.tree.targets.values() if t.kind == "tier"):
            with self.subTest(target=t.name):
                m = self.tree.merge(t.name, features=True)
                self.assertTrue(m.is_y("BR2_PACKAGE_HAKUX"))
                self.assertTrue(m.is_y("BR2_PACKAGE_VULKAN_LOADER"))

    def test_release_targets_are_their_dev_twins_with_release(self):
        for tier in ("v8_0", "v8_2"):
            dev, rel = self.tree.targets["thimsy_" + tier], self.tree.targets["thimsy_%s_release" % tier]
            self.assertTrue(rel.publish)
            self.assertFalse(dev.publish)
            self.assertEqual([("release" if f == "dev" else f) for f in dev.fragments], rel.fragments)

    def test_no_publish_or_release_target_includes_dev(self):
        bound = [t for t in self.tree.targets.values() if t.release_bound()]
        self.assertGreaterEqual(len(bound), 2)
        for t in bound:
            with self.subTest(target=t.name):
                self.assertNotIn("dev", t.fragments)
                self.assertEqual(defconfig.release_problems(self.tree, self.merges[t.name]), [])

    def test_release_policy_values(self):
        for t in self.tree.targets.values():
            if not t.release_bound():
                continue
            m = self.merges[t.name]
            with self.subTest(target=t.name):
                login = m.settings.get("BR2_TARGET_ENABLE_ROOT_LOGIN")
                self.assertIsNotNone(login, "the root password must be locked explicitly")
                self.assertIsNone(login.value)
                self.assertFalse(m.is_y("BR2_PACKAGE_ANDROID_TOOLS_ADBD"))
                self.assertFalse(m.is_y("BR2_TARGET_GENERIC_GETTY"))
                self.assertFalse(m.is_y("BR2_THIMSY_FLAVOUR_DEV"))
                self.assertNotIn("rootfs-overlay-dev", m.value("BR2_ROOTFS_OVERLAY") or "")
                if t.kind == "tier":
                    self.assertTrue(m.is_y("BR2_THIMSY_FLAVOUR_RELEASE"))

    def test_dev_targets_are_never_published(self):
        for t in self.tree.targets.values():
            if "dev" in t.fragments:
                self.assertFalse(t.publish, t.name)
                self.assertFalse(t.name.endswith("_release"), t.name)
                self.assertTrue(self.merges[t.name].is_y("BR2_THIMSY_FLAVOUR_DEV"), t.name)

    def test_every_e3_package_has_a_config_in_and_its_symbol(self):
        symbols = self.tree.external_symbols()
        dirs = list(E3_PACKAGES) + ["libretro-" + c.replace("_", "-") for c in ALPHA_CORES + LIGHT_CORES]
        self.assertEqual(len(ALPHA_CORES) + len(LIGHT_CORES), 23)
        for d in dirs:
            with self.subTest(package=d):
                self.assertTrue((LINUX / "package" / d / "Config.in").is_file())
                self.assertIn("BR2_PACKAGE_" + d.upper().replace("-", "_"), symbols)
        for c in ALPHA_CORES + LIGHT_CORES:
            self.assertIn("BR2_PACKAGE_LIBRETRO_" + c.upper(), symbols)

    def test_seedlessds_is_in_every_tier(self):
        """parity-17 (CU-SEEDLESS-LINUX): the nds default ships in every tier's build-time defconfig."""
        ref = "configs/fragments/features/seedlessds.fragment"
        self.assertIn(ref, self.tree.feature_refs())
        self.assertIsNone(self.tree.feature_tiers(ref))
        self.assertIn("BR2_PACKAGE_SEEDLESSDS", self.tree.external_symbols())
        tiers = [n for n, t in self.tree.targets.items() if t.kind == "tier"]
        self.assertTrue(tiers)
        for name in tiers:
            with self.subTest(target=name):
                self.assertIn(ref, self.tree.features_for(name))
                m = self.tree.merge(name, features=True)
                self.assertEqual(m.errors, [])

    def test_cores_in_the_app_fragments(self):
        alpha = {s.symbol for s in self.tree.parse("apps-alpha")}
        light = {s.symbol for s in self.tree.parse("configs/fragments/features/emulators-light.fragment")}
        self.assertEqual({"BR2_PACKAGE_LIBRETRO_" + c.upper() for c in ALPHA_CORES},
                         {s for s in alpha if s.startswith("BR2_PACKAGE_LIBRETRO_")})
        self.assertEqual({"BR2_PACKAGE_LIBRETRO_" + c.upper() for c in LIGHT_CORES},
                         {s for s in light if s.startswith("BR2_PACKAGE_LIBRETRO_")})
        # apps-v1 is gone (parity-03): its content moved to the features fragment above.
        self.assertFalse((LINUX / "configs" / "fragments" / "apps-v1.fragment").exists())
        for target in self.tree.targets.values():
            self.assertNotIn("apps-v1", target.fragments, target.name)

    def test_every_tier_builds_the_light_set(self):
        # parity-03: the build-time defconfig (features fragments merged) of every tier
        # selects the light set and none of what the owner left out.
        for name, target in self.tree.targets.items():
            if target.kind != "tier":
                continue
            m = self.tree.merge(name, features=True)
            with self.subTest(target=name):
                for c in LIGHT_CORES:
                    self.assertTrue(m.is_y("BR2_PACKAGE_LIBRETRO_" + c.upper()), c)
                for symbol in ("BR2_PACKAGE_PPSSPP", "BR2_PACKAGE_SCUMMVM",
                               "BR2_PACKAGE_FLYCAST", "BR2_PACKAGE_MUPEN64PLUS"):
                    self.assertTrue(m.is_y(symbol), symbol)
                for symbol in LEFT_OUT:
                    self.assertFalse(m.is_y(symbol), symbol)

    def test_external_tree_files(self):
        desc = (LINUX / "external.desc").read_text(encoding="utf-8")
        self.assertRegex(desc, r"(?m)^name: THIMSY$")
        self.assertIn('source "$BR2_EXTERNAL_THIMSY_PATH/package/Config.in"',
                      (LINUX / "Config.in").read_text(encoding="utf-8"))
        mk = (LINUX / "external.mk").read_text(encoding="utf-8")
        macro = mk.index("package/libretro/libretro.mk")
        self.assertLess(macro, mk.index("package/*/*.mk"), "the core macro must be read first")

    def test_paths_exist_or_are_pending(self):
        for ref in self.tree.all_fragment_refs():
            if not self.tree.fragment_path(ref).is_file():
                self.assertIn(ref, self.tree.pending)
                continue
            for s in self.tree.parse(ref):
                for p in defconfig.ext_paths(s.value):
                    with self.subTest(path=p):
                        self.assertTrue((LINUX / p).exists() or p in self.tree.pending)

    def test_hw_toolchain_matches_its_sdk(self):
        for t in self.tree.targets.values():
            if t.kind != "hw":
                continue
            hw, tier = self.merges[t.name], self.merges[t.sdk_from]
            self.assertEqual(defconfig.y_symbol(hw, r"^BR2_TOOLCHAIN_EXTERNAL_GCC_(\d+)$"),
                             defconfig.y_symbol(tier, r"^BR2_GCC_VERSION_(\d+)_X$"))
            self.assertEqual(defconfig.y_symbol(hw, r"^BR2_TOOLCHAIN_EXTERNAL_HEADERS_(\d+_\d+)$"),
                             defconfig.y_symbol(tier, r"^BR2_KERNEL_HEADERS_(\d+_\d+)$"))
            self.assertFalse(hw.is_y("BR2_TOOLCHAIN_BUILDROOT_GLIBC"))
            # Buildroot takes RPC for granted in an external glibc; the SDK's has none.
            self.assertIn("# BR2_TOOLCHAIN_EXTERNAL_INET_RPC is not set",
                          (LINUX / "configs" / (t.name + "_defconfig")).read_text(encoding="utf-8"))

    def test_info_and_list(self):
        code, out, _ = run_main("--info", "thimsy_rk3566_hw")
        self.assertEqual(code, 0)
        self.assertIn("kind=hw\n", out)
        self.assertIn("publish=true\n", out)
        self.assertIn("sdk_from=thimsy_v8_0_release\n", out)
        code, out, _ = run_main("--list", "--publish")
        self.assertEqual(set(out.split()), {n for n, t in self.tree.targets.items() if t.publish})
        self.assertEqual(run_main("--info", "no_such_target")[0], 2)

    @unittest.skipUnless(os.environ.get("THIMSY_BUILDROOT"), "THIMSY_BUILDROOT not set")
    def test_upstream_symbols(self):
        code, _, err = run_main("--check", "--buildroot", os.environ["THIMSY_BUILDROOT"])
        self.assertEqual(code, 0, err)


class Scratch(unittest.TestCase):
    """Merge and lint rules on a small tree written for each test."""

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="thimsy-defconfig-"))
        self.addCleanup(shutil.rmtree, str(self.dir), True)
        self.write("Config.in", 'config BR2_THIMSY_FLAVOUR_DEV\n\tbool "dev"\n'
                                'config BR2_THIMSY_FLAVOUR_RELEASE\n\tbool "release"\n'
                                'source "$BR2_EXTERNAL_THIMSY_PATH/package/Config.in"\n')
        self.write("package/Config.in", 'source "$BR2_EXTERNAL_THIMSY_PATH/package/thimsy-foo/Config.in"\n')
        self.write("package/thimsy-foo/Config.in", 'config BR2_PACKAGE_THIMSY_FOO\n\tbool "foo"\n')
        self.write("board/overlay/etc/inittab", "::sysinit:/etc/init.d/rcS\n")
        self.fragments = {
            "base": """
                BR2_aarch64=y
                BR2_GCC_VERSION_14_X=y
                BR2_KERNEL_HEADERS_6_12=y
                # BR2_TARGET_ENABLE_ROOT_LOGIN is not set
                BR2_ROOTFS_OVERLAY="$(BR2_EXTERNAL_THIMSY_PATH)/board/overlay"
                """,
            "pkgs": "BR2_PACKAGE_THIMSY_FOO=y\n",
            "release": "BR2_THIMSY_FLAVOUR_RELEASE=y\n",
            "dev": """
                BR2_THIMSY_FLAVOUR_DEV=y
                # override: dev images allow root login
                BR2_TARGET_ENABLE_ROOT_LOGIN=y
                """,
        }
        self.targets = {
            "t_dev": {"kind": "tier", "fragments": ["base", "pkgs", "dev"]},
            "t_release": {"kind": "tier", "publish": True, "fragments": ["base", "pkgs", "release"]},
        }
        self.pending = {}

    def write(self, rel, text):
        p = self.dir / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        with open(p, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)

    def build(self, generate=True):
        for name, text in self.fragments.items():
            self.write("configs/fragments/%s.fragment" % name, textwrap.dedent(text).lstrip("\n"))
        self.write("configs/targets.json", json.dumps(
            {"targets": self.targets, "pending_paths": self.pending}, indent=2))
        if generate:
            code, _, err = run_main("--linux", str(self.dir))
            return code, err
        return None, None

    def check(self, *extra):
        return run_main("--linux", str(self.dir), "--check", *extra)

    def test_clean_tree_generates_and_checks(self):
        code, err = self.build()
        self.assertEqual(code, 0, err)
        self.assertEqual(self.check()[0], 0)
        text = (self.dir / "configs" / "t_dev_defconfig").read_text(encoding="utf-8")
        self.assertIn("# t_dev (tier): base + pkgs + dev\n", text)
        # The override moves the value into the later fragment's section.
        self.assertNotIn("# BR2_TARGET_ENABLE_ROOT_LOGIN is not set", text)
        self.assertRegex(text, r"# --- fragments/dev.fragment\n(.*\n)*BR2_TARGET_ENABLE_ROOT_LOGIN=y")
        rel = (self.dir / "configs" / "t_release_defconfig").read_text(encoding="utf-8")
        self.assertIn("# BR2_TARGET_ENABLE_ROOT_LOGIN is not set", rel)

    def test_change_without_override_is_an_error(self):
        self.fragments["pkgs"] += "# BR2_aarch64 is not set\n"
        code, err = self.build()
        self.assertEqual(code, 1)
        self.assertIn("BR2_aarch64 is y at fragments/base.fragment:1 and not set at "
                      "fragments/pkgs.fragment:2", err)
        self.assertFalse((self.dir / "configs" / "t_dev_defconfig").exists())

    def test_same_value_twice_is_allowed(self):
        self.fragments["pkgs"] += "BR2_aarch64=y\n"
        code, err = self.build()
        self.assertEqual(code, 0, err)
        text = (self.dir / "configs" / "t_dev_defconfig").read_text(encoding="utf-8")
        self.assertEqual(text.count("BR2_aarch64=y"), 1)

    def test_override_with_no_effect_is_an_error(self):
        self.fragments["pkgs"] = "# override: nothing to override\nBR2_PACKAGE_THIMSY_FOO=y\n"
        code, err = self.build()
        self.assertEqual(code, 1)
        self.assertIn("changes nothing in any target", err)

    def test_bad_fragment_lines(self):
        cases = {
            "BR2_FOO=bar\n": "value Kconfig does not read",
            "BR2_FOO=m\n": "value Kconfig does not read",   # Buildroot has no modules
            "# override: why\n\nBR2_FOO=y\n": "not followed by a setting",
            "# override: why\n": "not followed by a setting",
            "# override:\nBR2_FOO=y\n": "needs a reason",
            "BR2_FOO=y\nBR2_FOO=y\n": "already set at line 1",
            "#BR2_FOO is not set\n": "exactly",
            "FOO=y\n": "not a setting or a comment",
            "BR2_FOO=y \n": "trailing whitespace",
        }
        for text, message in cases.items():
            with self.subTest(text=text):
                self.write("x.fragment", text)
                with self.assertRaises(defconfig.FragmentError) as cm:
                    defconfig.parse_fragment(self.dir / "x.fragment", "x")
                self.assertIn(message, str(cm.exception))

    def test_publish_target_with_dev_is_refused(self):
        self.targets["t_release"]["fragments"] = ["base", "pkgs", "dev"]
        self.build()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("t_release (marked publish): includes dev.fragment", err)
        self.assertIn("BR2_THIMSY_FLAVOUR_DEV=y", err)

    def test_release_name_without_publish_is_held_to_the_policy(self):
        self.targets["t_release"]["publish"] = False
        self.targets["t_release"]["fragments"] = ["base", "pkgs", "dev"]
        self.build()
        code, _, err = self.check()
        self.assertIn("t_release (named *_release): includes dev.fragment", err)

    def test_release_needs_locked_root_and_no_dev_services(self):
        self.fragments["base"] = self.fragments["base"].replace(
            "# BR2_TARGET_ENABLE_ROOT_LOGIN is not set", "BR2_PACKAGE_ANDROID_TOOLS_ADBD=y")
        self.fragments["dev"] = "BR2_THIMSY_FLAVOUR_DEV=y\n"
        self.write("board/overlay/etc/inittab", "::sysinit:/etc/init.d/rcS\nttyS2::respawn:/sbin/getty -L ttyS2 0 vt100\n")
        self.build()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("root password not locked", err)
        self.assertIn("adbd is enabled", err)
        self.assertIn("etc/inittab:2 starts a getty", err)

    def test_removed_ssh_options_are_refused(self):
        """gfix2: the dead SSH_AT_BOOT / SSH_PASSWORD options are gone (D50ssh decides by
        ro.thimsy.build.type); a fragment that names one again fails the lint."""
        self.fragments["pkgs"] += ("BR2_PACKAGE_DROPBEAR=y\n"
                                   "BR2_PACKAGE_THIMSY_SESSION_SSH_AT_BOOT=y\n")
        self.build()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("BR2_PACKAGE_THIMSY_SESSION_SSH_AT_BOOT is not defined", err)

    def test_release_tier_needs_release_flavour(self):
        self.fragments["release"] = "# nothing\n"
        self.build()
        code, _, err = self.check()
        self.assertIn("must set BR2_THIMSY_FLAVOUR_RELEASE=y", err)

    def test_unknown_symbol_of_this_tree(self):
        self.fragments["pkgs"] += "BR2_PACKAGE_THIMSY_FOOO=y\nBR2_PACKAGE_THIMSY_FOO_EXTRA=y\n"
        self.build()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("BR2_PACKAGE_THIMSY_FOOO is not defined", err)
        self.assertIn("BR2_PACKAGE_THIMSY_FOO_EXTRA is not defined", err)

    def test_unknown_symbol_a_config_in_selects(self):
        # Kconfig ignores a select of a symbol that does not exist: the library would be missing.
        self.write("package/thimsy-foo/Config.in", 'config BR2_PACKAGE_THIMSY_FOO\n\tbool "foo"\n'
                                                   '\tselect BR2_PACKAGE_ZLIB\n'
                                                   '\tselect BR2_PACKAGE_THIMSY_FOO_EXTRA\n')
        self.build()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("package/thimsy-foo/Config.in:4: BR2_PACKAGE_THIMSY_FOO_EXTRA is not defined", err)
        self.assertNotIn("ZLIB", err)   # Buildroot's own: only --buildroot can tell

    def test_fragment_in_no_target(self):
        # Its packages would be in no image, and nothing would say so.
        self.fragments["emulators"] = "BR2_PACKAGE_THIMSY_FOO=y\n"
        self.build()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("configs/fragments/emulators.fragment is in no target", err)
        self.targets["t_dev"]["fragments"].append("configs/fragments/emulators.fragment")   # by path
        self.build()
        self.assertEqual(self.check()[0], 0)

    def test_fragment_file_nobody_reads(self):
        # Only *.fragment right in features/ is merged: the package would be in no image.
        self.build()
        for name in ("features/foo.frag", "features/foo.fragment.txt", "features/audio/foo.fragment",
                     "extra/foo.fragment", "foo.config"):
            with self.subTest(name=name):
                self.write("configs/fragments/" + name, "BR2_PACKAGE_THIMSY_FOO=y\n")
                code, _, err = self.check()
                self.assertEqual(code, 1)
                self.assertIn("configs/fragments/%s is in no target" % name, err)
                (self.dir / "configs/fragments" / name).unlink()
        for name in ("features/README.md", "features/.foo.fragment.swp", "features/foo.fragment~"):
            self.write("configs/fragments/" + name, "x\n")
        self.assertEqual(self.check()[0], 0)

    def test_target_kinds(self):
        # A tier under a mistyped kind takes no features fragment: an image without its emulators.
        self.targets["t_dev"]["kind"] = "teir"
        self.hw_target("")
        self.targets["t_hw"]["sdk_from"] = "t_hw"
        self.build()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("t_dev: kind must be tier or hw, not 'teir'", err)
        self.assertIn("t_hw: sdk_from must name a tier target, not 't_hw'", err)

    def test_targets_json_mistakes(self):
        # Each of these was read as something else: published, a target without fragments or
        # without its emulators, the settings of one fragment written twice, a file outside linux/.
        good = {"kind": "tier", "fragments": ["base", "pkgs", "dev"]}
        for change, message in (
                ({"publish": "false"}, "t_dev: publish must be true or false, not 'false'"),
                ({"fragments": "base"}, "t_dev: fragments must be a list"),
                ({"fragments": []}, "t_dev: fragments must be a list"),
                ({"fragments": ["base", "../other/x.fragment"]}, "t_dev: fragments must be a list"),
                ({"fragments": ["base", "/x.fragment"]}, "t_dev: fragments must be a list"),
                ({"fragments": ["base", "pkgs", "base"]}, "t_dev: names the fragment base twice"),
                ({"fragments": ["base", "pkgs", "configs/fragments/pkgs.fragment"]},
                 "t_dev: names the fragment pkgs twice"),
                ({"kind": None}, "t_dev: kind must be tier or hw, not None"),
                ({"fragment": ["dev"]}, "t_dev: unknown key fragment")):
            with self.subTest(change=change):
                self.targets["t_dev"] = dict(good, **change)
                self.build(generate=False)
                for mode in ("--check", "--list", "--info=t_dev", "--build=t_dev"):
                    code, out, err = run_main("--linux", str(self.dir), mode)
                    self.assertEqual((code, out), (1, ""), mode)
                    self.assertIn(message, err)
        for text in ('[]', '{}', '{"targets": []}', '{"targets": {"t_dev": "base"}}'):
            with self.subTest(text=text):
                self.write("configs/targets.json", text)
                self.assertEqual(self.check()[0], 1)

    def test_targets_json_with_a_key_twice(self):
        # A merge can leave both sides' target: json takes the last and says nothing.
        self.build(generate=False)
        text = (self.dir / "configs" / "targets.json").read_text(encoding="utf-8")
        self.write("configs/targets.json",
                   text.replace('"targets": {', '"targets": {"t_dev": {"kind": "tier", "fragments": ["base"]},'))
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("there twice in one object: t_dev", err)

    def test_shared_fragment_named_by_its_path(self):
        # It is the same fragment: the flavour's features join it.
        self.targets["t_dev"]["fragments"] = ["base", "pkgs", "configs/fragments/dev.fragment"]
        self.feature("tool", "# tiers: dev\nBR2_SOMETHING_DEV=y\n")
        code, err = self.build()
        self.assertEqual(code, 0, err)
        self.assertIn("BR2_SOMETHING_DEV=y", self.build_text("t_dev"))
        self.assertNotIn("BR2_SOMETHING_DEV", self.build_text("t_release"))

    def test_malformed_path(self):
        # Buildroot passes over a patch folder that does not exist without a word.
        pkgs = self.fragments["pkgs"]
        for path in ("$(BR2_EXTERNAL_THIMSY_PATH)gpl/patches", "$(BR2_EXTERNAL_THIMSY)/gpl/patches",
                     "$(BR2_EXTERNAL)/gpl/patches"):
            with self.subTest(path=path):
                self.fragments["pkgs"] = pkgs + 'BR2_GLOBAL_PATCH_DIR="%s"\n' % path
                self.build()
                code, _, err = self.check()
                self.assertEqual(code, 1)
                self.assertIn("malformed path in BR2_GLOBAL_PATCH_DIR", err)

    def test_unsourced_package(self):
        self.write("package/thimsy-bar/Config.in", 'config BR2_PACKAGE_THIMSY_BAR\n\tbool "bar"\n')
        self.build()
        code, _, err = self.check()
        self.assertIn("package/thimsy-bar/Config.in is not sourced", err)

    def test_unsourced_package_of_the_gpl_tree(self):
        # gpl/package/Config.in is written by hand: without its line there the option does not exist.
        foo = 'config BR2_PACKAGE_THIMSY_COG\n\tbool "cog"\n'
        line = 'source "$BR2_EXTERNAL_THIMSY_PATH/%s/Config.in"\n'
        top = (self.dir / "Config.in").read_text(encoding="utf-8")
        self.write("Config.in", top + line % "gpl/package")
        self.write("gpl/package/Config.in", "# nothing\n")
        self.write("gpl/package/thimsy-cog/Config.in", foo)
        self.fragments["pkgs"] += "BR2_PACKAGE_THIMSY_COG=y\n"
        self.build()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("gpl/package/thimsy-cog/Config.in is not sourced", err)
        self.assertIn("BR2_PACKAGE_THIMSY_COG is not defined in any Config.in", err)
        self.write("gpl/package/Config.in", line % "gpl/package/thimsy-cog")
        self.assertEqual(self.check()[0], 0)
        self.write("gpl/package/Config.in", line % "gpl/package/thimsy-cog" + line % "gpl/package/gone")
        self.assertIn("gpl/package/Config.in:2 sources a missing file: gpl/package/gone/Config.in", self.check()[2])

    def test_libthimsy_packages_sit_in_the_thimsy_menu(self):
        # CU-SHADER-PKG-9: libthimsy, libthimsy-* and thimsy-* under "Thimsy"; libretro-*
        # under the cores; anything else after the cores.
        for name in ("libthimsy", "libthimsy-plane", "thimsy-x", "libretro-y", "zz-other"):
            self.write("package/%s/Config.in" % name,
                       'config BR2_PACKAGE_%s\n\tbool "%s"\n' % (name.upper().replace("-", "_"), name))
        self.build(generate=False)
        lines = defconfig.Tree(self.dir).render_config_in().splitlines()

        def at(name):
            return lines.index('\tsource "$BR2_EXTERNAL_THIMSY_PATH/package/%s/Config.in"' % name)

        first_menu = lines.index('menu "Thimsy"')
        first_end = lines.index("endmenu")
        for name in ("libthimsy", "libthimsy-plane", "thimsy-foo", "thimsy-x"):
            self.assertTrue(first_menu < at(name) < first_end, name)
        cores = lines.index('\tmenu "libretro cores"')
        self.assertTrue(first_end < cores < at("libretro-y"), "libretro-y")
        self.assertTrue(at("libretro-y") < at("zz-other"), "zz-other")

    def test_paths_missing_pending_and_stale(self):
        self.fragments["pkgs"] += 'BR2_ROOTFS_POST_BUILD_SCRIPT="$(BR2_EXTERNAL_THIMSY_PATH)/board/post-build.sh"\n'
        self.build()
        code, _, err = self.check()
        self.assertIn("names board/post-build.sh, which does not exist", err)
        self.pending = {"board/post-build.sh": "G2e", "board/gone.sh": "nobody"}
        self.build()
        code, _, err = self.check("-v")
        self.assertNotIn("names board/post-build.sh", err)
        self.assertIn("board/post-build.sh does not exist yet (pending: G2e)", err)
        self.assertIn("pending_paths lists board/gone.sh, which no fragment or target names", err)
        self.assertEqual(code, 1)

    def test_pending_fragment_is_skipped_and_reported(self):
        self.targets["t_dev"]["fragments"].append("generated/x/defconfig.fragment")
        self.pending = {"generated/x/defconfig.fragment": "Phase 2a"}
        code, err = self.build()
        self.assertEqual(code, 0, err)
        text = (self.dir / "configs" / "t_dev_defconfig").read_text(encoding="utf-8")
        self.assertIn("# Not merged until they exist (pending_paths): generated/x/defconfig.fragment", text)
        code, out, _ = run_main("--linux", str(self.dir), "--info", "t_dev")
        self.assertIn("missing=generated/x/defconfig.fragment\n", out)
        del self.pending["generated/x/defconfig.fragment"]
        self.build(generate=False)
        self.assertEqual(self.check()[0], 1)
        # Written at last: still named by its target, and the entry can go.
        self.pending = {"generated/x/defconfig.fragment": "Phase 2a"}
        self.write("generated/x/defconfig.fragment", "BR2_SOMETHING=y\n")
        self.build()
        code, _, err = self.check("-v")
        self.assertEqual(code, 0, err)
        self.assertIn("generated/x/defconfig.fragment exists now; drop it from pending_paths", err)

    def test_check_finds_stale_and_orphan_defconfigs(self):
        self.build()
        path = self.dir / "configs" / "t_dev_defconfig"
        path.write_text(path.read_text(encoding="utf-8") + "BR2_EXTRA=y\n", encoding="utf-8")
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("configs/t_dev_defconfig is stale", err)
        self.build()
        self.write("configs/thimsy_old_defconfig", "BR2_aarch64=y\n")
        code, _, err = self.check()
        self.assertIn("thimsy_old_defconfig has no target", err)

    def test_hw_toolchain_must_match_its_sdk(self):
        self.fragments["hw"] = """
            # override: no toolchain of its own
            # BR2_GCC_VERSION_14_X is not set
            # override: no toolchain of its own
            # BR2_KERNEL_HEADERS_6_12 is not set
            BR2_TOOLCHAIN_EXTERNAL=y
            BR2_TOOLCHAIN_EXTERNAL_GCC_13=y
            BR2_TOOLCHAIN_EXTERNAL_HEADERS_6_12=y
            """
        self.targets["t_hw"] = {"kind": "hw", "publish": True, "sdk_from": "t_release",
                                "fragments": ["base", "hw"]}
        code, err = self.build()
        self.assertEqual(code, 1)
        self.assertIn("t_hw states GCC 13 for its SDK, but t_release builds 14", err)
        self.assertNotIn("kernel headers", err)
        self.targets["t_hw"]["sdk_from"] = "t_dev"
        self.build()
        code, _, err = self.check()
        self.assertIn("t_hw is published but its SDK comes from t_dev", err)
        # Neither side naming a version is no agreement.
        self.fragments["base"] = self.fragments["base"].replace("BR2_GCC_VERSION_14_X=y\n", "\n")
        self.fragments["hw"] = self.fragments["hw"].replace("BR2_TOOLCHAIN_EXTERNAL_GCC_13=y\n", "\n").replace(
            "# override: no toolchain of its own\n            # BR2_GCC_VERSION_14_X is not set\n", "\n")
        self.build()
        self.assertIn("t_hw states GCC None for its SDK", self.check()[2])

    # -- CU-REG-BUILD: package-owned fragments --------------------------------

    def feature(self, name, text):
        self.write("configs/fragments/features/%s.fragment" % name, textwrap.dedent(text).lstrip("\n"))

    def build_text(self, target):
        code, out, err = run_main("--linux", str(self.dir), "--build", target)
        self.assertEqual(code, 0, err)
        return out

    def hw_target(self, kernel_line):
        self.fragments["hw"] = textwrap.dedent("""
            # override: no toolchain of its own
            # BR2_GCC_VERSION_14_X is not set
            # override: no toolchain of its own
            # BR2_KERNEL_HEADERS_6_12 is not set
            BR2_TOOLCHAIN_EXTERNAL=y
            BR2_TOOLCHAIN_EXTERNAL_GCC_14=y
            BR2_TOOLCHAIN_EXTERNAL_HEADERS_6_12=y
            """) + kernel_line
        self.targets["t_hw"] = {"kind": "hw", "sdk_from": "t_dev", "fragments": ["base", "hw"]}

    def test_features_join_every_tier_at_build_time_only(self):
        self.write("package/thimsy-bar/Config.in", 'config BR2_PACKAGE_THIMSY_BAR\n\tbool "bar"\n')
        self.write("package/Config.in",
                   'source "$BR2_EXTERNAL_THIMSY_PATH/package/thimsy-foo/Config.in"\n'
                   'source "$BR2_EXTERNAL_THIMSY_PATH/package/thimsy-bar/Config.in"\n')
        self.feature("bar", "# The bar feature.\nBR2_PACKAGE_THIMSY_BAR=y\n")
        code, err = self.build()
        self.assertEqual(code, 0, err)
        self.assertEqual(self.check()[0], 0)
        # The committed defconfigs do not change when a features fragment is added.
        committed = (self.dir / "configs" / "t_dev_defconfig").read_text(encoding="utf-8")
        self.assertNotIn("BR2_PACKAGE_THIMSY_BAR", committed)
        for target in ("t_dev", "t_release"):
            text = self.build_text(target)
            self.assertIn("# Features: bar.fragment\n", text)
            self.assertIn("# --- configs/fragments/features/bar.fragment\nBR2_PACKAGE_THIMSY_BAR=y\n", text)
            # The build-time defconfig ends with the features, after the target's own fragments.
            self.assertLess(text.index("fragments/pkgs.fragment"), text.index("features/bar.fragment"))
        code, out, _ = run_main("--linux", str(self.dir), "--info", "t_dev")
        self.assertIn("features=bar.fragment\n", out)
        self.assertIn("errors=0\n", out)

    def test_tiers_line_limits_a_feature(self):
        self.targets["t_dev"]["fragments"].insert(1, "tier-a")
        self.targets["t_release"]["fragments"].insert(1, "tier-b")
        self.fragments["tier-a"] = "BR2_ARM_FPU_VFPV4=y\n"
        self.fragments["tier-b"] = "BR2_ARM_FPU_NEON=y\n"
        self.feature("only_a", "# tiers: a\nBR2_PACKAGE_THIMSY_FOO=y\n")
        self.feature("only_dev", "# Only the dev images.\n# tiers: dev\nBR2_SOMETHING_DEV=y\n")
        self.feature("by_name", "# tiers: t_release\nBR2_SOMETHING_REL=y\n")
        code, err = self.build()
        self.assertEqual(code, 0, err)
        dev, rel = self.build_text("t_dev"), self.build_text("t_release")
        self.assertIn("only_a.fragment", dev)
        self.assertIn("BR2_SOMETHING_DEV=y", dev)
        self.assertNotIn("BR2_SOMETHING_REL", dev)
        self.assertNotIn("only_a.fragment", rel)
        self.assertNotIn("BR2_SOMETHING_DEV", rel)
        self.assertIn("BR2_SOMETHING_REL=y", rel)
        self.feature("typo", "# tiers: v9_9\nBR2_SOMETHING_ELSE=y\n")
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("'# tiers:' names v9_9", err)

    def test_tiers_line_that_is_not_read(self):
        # Below a setting the line is a plain comment: a dev tool would go into the release.
        for text, message in (("BR2_SOMETHING=y\n# tiers: dev\n", "late.fragment:2: one '# tiers:' line"),
                              ("# tiers: dev\n# tiers: t_release\nBR2_SOMETHING=y\n",
                               "late.fragment:2: one '# tiers:' line"),
                              ("# tiers:\nBR2_SOMETHING=y\n", "late.fragment:1: '# tiers:' names nothing")):
            with self.subTest(text=text):
                self.feature("late", text)
                self.build()
                code, _, err = self.check()
                self.assertEqual(code, 1)
                self.assertIn(message, err)

    def test_tiers_line_written_wrong(self):
        # It is only a comment then: the dev tool would go into every release.
        for line in ("# tier: dev", "# Tiers: dev", "# tiers = dev", "# tiers : dev", "## tiers: dev", "# tiers dev"):
            with self.subTest(line=line):
                self.feature("tool", line + "\nBR2_SOMETHING=y\n")
                self.build()
                code, _, err = self.check()
                self.assertEqual(code, 1)
                self.assertIn("tool.fragment:1: write '# tiers: dev'", err)
        self.feature("tool", "# For every\n# tier the dev and release images are built from.\nBR2_SOMETHING=y\n")
        self.build()
        self.assertEqual(self.check()[0], 0)

    def test_feature_changing_a_value_needs_override(self):
        self.feature("bad", "# BR2_aarch64 is not set\n")
        self.build()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("mark the later line '# override: <why>'", err)
        code, _, err = run_main("--linux", str(self.dir), "--build", "t_dev")
        self.assertEqual(code, 1)
        code, out, _ = run_main("--linux", str(self.dir), "--info", "t_dev")
        self.assertNotIn("errors=0\n", out)

    def test_feature_cannot_break_the_release_policy(self):
        self.feature("console", "BR2_TARGET_GENERIC_GETTY=y\n")
        self.build()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("a serial getty is enabled", err)
        self.feature("console", "# tiers: dev\nBR2_TARGET_GENERIC_GETTY=y\n")
        self.build()
        self.assertEqual(self.check()[0], 0)

    def test_debuggers_stay_in_the_dev_images(self):
        for sym in ("BR2_PACKAGE_GDB_SERVER", "BR2_PACKAGE_STRACE", "BR2_PACKAGE_EVTEST"):
            with self.subTest(sym=sym):
                self.feature("console", sym + "=y\n")
                self.build()
                code, _, err = self.check()
                self.assertEqual(code, 1)
                self.assertIn("(%s=y)" % sym, err)
        self.feature("console", "# tiers: dev\nBR2_PACKAGE_STRACE=y\n")
        self.build()
        self.assertEqual(self.check()[0], 0)

    def test_what_dev_fragment_turns_on_stays_in_the_dev_images(self):
        self.fragments["dev"] = (textwrap.dedent(self.fragments["dev"])
                                 + "BR2_PACKAGE_LIBDRM_INSTALL_TESTS=y\nBR2_PACKAGE_ANDROID_TOOLS=y\n")
        self.feature("gpu", "BR2_PACKAGE_LIBDRM_INSTALL_TESTS=y\n")
        self.build()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("t_release (marked publish): BR2_PACKAGE_LIBDRM_INSTALL_TESTS=y "
                      "(configs/fragments/features/gpu.fragment:1) is for development images", err)
        self.assertNotIn("t_dev (", err)
        self.feature("gpu", "# tiers: dev\nBR2_PACKAGE_LIBDRM_INSTALL_TESTS=y\n")
        # USB Debugging's own fragment needs the package adbd is in.
        self.feature("adbd", "BR2_PACKAGE_ANDROID_TOOLS=y\nBR2_PACKAGE_ANDROID_TOOLS_ADBD=y\n")
        self.assertEqual(self.check()[0], 0)

    def test_adbd_only_from_the_usb_debugging_fragment(self):
        # The catch-up plan's OQ-ADB (decided, critic 27: USB Debugging only, off by default;
        # MTP-B): USB Debugging puts adbd in every image, off by default (MTP-B's adbd.fragment);
        # I37 still refuses adbd from anywhere else, and adb itself, in a release.
        self.feature("tools", "BR2_PACKAGE_ANDROID_TOOLS_ADBD=y\n")
        self.build()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("adbd is enabled", err)
        (self.dir / "configs/fragments/features/tools.fragment").unlink()
        self.feature("adbd", "BR2_PACKAGE_ANDROID_TOOLS_ADBD=y\n")
        self.build()
        self.assertEqual(self.check()[0], 0)
        self.feature("adbd", "BR2_PACKAGE_ANDROID_TOOLS_ADBD=y\nBR2_PACKAGE_ANDROID_TOOLS_ADB=y\n")
        self.build()
        code, _, err = self.check()
        self.assertIn("adb is enabled", err)

    def test_bluetooth_pack_packages_stay_out_of_features(self):
        self.feature("audio", "BR2_PACKAGE_BLUEZ_ALSA=y\nBR2_PACKAGE_DBUS=y\n")
        self.build()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("BR2_PACKAGE_BLUEZ_ALSA belongs in configs/fragments/bluetooth.fragment", err)
        self.assertIn("BR2_PACKAGE_DBUS belongs in configs/fragments/bluetooth.fragment", err)

    def test_hardware_packs_take_no_features(self):
        self.hw_target('BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES="$(BR2_EXTERNAL_THIMSY_PATH)/board/fam/linux.d '
                       '$(BR2_EXTERNAL_THIMSY_PATH)/board/fam/extra.fragment"\n')
        self.write("board/fam/linux.d/00-base.fragment", "CONFIG_A=y\n")
        self.write("board/fam/linux.d/50-feature.fragment", "CONFIG_B=y\n")
        self.write("board/fam/linux.d/README.md", "not a fragment\n")
        self.write("board/fam/extra.fragment", "CONFIG_C=y\n")
        self.feature("bar", "BR2_PACKAGE_THIMSY_FOO=y\n")
        code, err = self.build()
        self.assertEqual(code, 0, err)
        self.assertEqual(self.check()[0], 0)
        text = self.build_text("t_hw")
        self.assertIn("# Features: none\n", text)
        ext = "$(BR2_EXTERNAL_THIMSY_PATH)"
        self.assertIn('BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES="%s/board/fam/linux.d/00-base.fragment '
                      '%s/board/fam/linux.d/50-feature.fragment %s/board/fam/extra.fragment"\n'
                      % (ext, ext, ext), text)
        # The committed defconfig keeps the directory: adding a kernel fragment changes no file.
        committed = (self.dir / "configs" / "t_hw_defconfig").read_text(encoding="utf-8")
        self.assertIn("board/fam/linux.d $(BR2", committed)

    def test_empty_linux_d_is_an_error(self):
        self.hw_target('BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES="$(BR2_EXTERNAL_THIMSY_PATH)/board/fam/linux.d"\n')
        self.write("board/fam/linux.d/README.md", "no fragment yet\n")
        self.build()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("board/fam/linux.d has no *.fragment file", err)

    def kernel_errors(self, **fragments):
        """The lint of board/fam/linux.d made of FRAGMENTS (name -> text)."""
        shutil.rmtree(str(self.dir / "board/fam/linux.d"), True)
        for name, text in fragments.items():
            self.write("board/fam/linux.d/%s.fragment" % name, text)
        return defconfig.kernel_fragment_problems(self.dir)

    def test_kernel_fragment_lines(self):
        # merge_config.sh skips a line it does not know without a word.
        self.assertEqual(self.kernel_errors(
            a='# A comment.\nCONFIG_A=y\nCONFIG_B=m\n\nCONFIG_S="a b"\nCONFIG_N=0x10\n# CONFIG_C is not set\n',
            b="CONFIG_A=y\nCONFIG_C=n\n"), [])
        for line in ("CONFIG_A", "CONFIG_A = y", "CONFIG_A=yes", "CONFIG_A=y ", "CONFG_A=y", "A=y"):
            with self.subTest(line=line):
                self.assertEqual(self.kernel_errors(a="CONFIG_Z=y\n%s\n" % line),
                                 ["board/fam/linux.d/a.fragment:2: not a kernel option or a comment, so it would "
                                  "be skipped: " + line])
        self.assertIn("a.fragment:1: write '# CONFIG_X is not set' exactly",
                      "".join(self.kernel_errors(a="#CONFIG_A is not set\n")))
        self.assertEqual(self.kernel_errors(a="CONFIG_A=y\n", b="CONFIG_B=y\n# CONFIG_A is not set\n"),
                         ["board/fam/linux.d/b.fragment:2: CONFIG_A is n here and y at "
                          "board/fam/linux.d/a.fragment:1"])

    def test_common_kernel_fragments_are_held_to_every_family(self):
        self.write("board/common/linux.d/swap.fragment", "CONFIG_ZRAM=m\nCONFIG_NEW=m\nbad\n")
        self.write("board/two/linux.d/a.fragment", "CONFIG_ZRAM=m\n")
        self.write("gpl/generated/fam/linux/config", "# CONFIG_ZRAM is not set\n")
        errors = self.kernel_errors(a="CONFIG_ZRAM=y\n")
        self.assertEqual(errors[0], "board/common/linux.d/swap.fragment:3: not a kernel option or a comment, "
                                    "so it would be skipped: bad")
        self.assertIn("board/fam/linux.d/a.fragment:1: CONFIG_ZRAM is y here and m at "
                      "board/common/linux.d/swap.fragment:1", errors)
        self.assertTrue(any(e.startswith("board/common/linux.d/swap.fragment:2: gpl/generated/fam/linux/config "
                                         "does not name CONFIG_NEW") for e in errors), errors)
        self.assertEqual(len(errors), 3)   # each once, though two families read the folder

    def test_kernel_fragment_nobody_reads(self):
        # Buildroot gets linux.d's *.fragment only: the driver would be missing.
        for name in ("wifi.config", "wifi/a.fragment"):
            with self.subTest(name=name):
                self.write("board/fam/linux.d/README.md", "Not a fragment.\n")
                self.write("board/fam/linux.d/" + name, "CONFIG_A=y\n")
                self.assertEqual(defconfig.kernel_fragment_problems(self.dir),
                                 ["board/fam/linux.d/%s: not read: a kernel fragment is "
                                  "board/fam/linux.d/<name>.fragment" % name])
                (self.dir / "board/fam/linux.d" / name).unlink()

    def test_kernel_option_the_kernel_does_not_offer(self):
        # ROCKNIX's RK3566 config has SND_DRIVERS off, so SND_ALOOP=m was dropped and Bluetooth
        # headphones had no card to play through.
        self.write("gpl/generated/fam/linux/config",
                   "CONFIG_SND=y\n# CONFIG_SND_DRIVERS is not set\n# CONFIG_EROFS_FS is not set\n")
        self.write("gpl/board/fam/linux/patches/0001-own.patch", "+config OWN_DRIVER\n+\tbool \"own\"\n")
        self.assertEqual(self.kernel_errors(a="CONFIG_EROFS_FS=y\nCONFIG_OWN_DRIVER=y\n# CONFIG_GONE is not set\n"),
                         [])
        errors = self.kernel_errors(a="CONFIG_SND_ALOOP=m\n")
        self.assertEqual(len(errors), 1)
        self.assertIn("a.fragment:1: gpl/generated/fam/linux/config does not name CONFIG_SND_ALOOP", errors[0])
        self.build()
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn(errors[0], err)
        self.assertEqual(self.kernel_errors(a="# needs: CONFIG_SND_DRIVERS\nCONFIG_SND_ALOOP=m\n"),
                         ["board/fam/linux.d/a.fragment:2: CONFIG_SND_ALOOP needs CONFIG_SND_DRIVERS, which is off"])
        self.assertEqual(self.kernel_errors(a="# needs: CONFIG_SND_DRIVERS\nCONFIG_SND_ALOOP=m\n",
                                            b="CONFIG_SND_DRIVERS=y\n"), [])

    def test_generated_config_in_follows_the_packages(self):
        self.write("package/Config.in", defconfig.GENERATED_CONFIG_IN + " (old)\n")
        self.write("package/thimsy-bar/Config.in", 'config BR2_PACKAGE_THIMSY_BAR\n\tbool "bar"\n')
        self.write("package/libretro-x/Config.in", 'config BR2_PACKAGE_LIBRETRO_X\n\tbool "x"\n')
        self.write("package/zz-emu/Config.in", 'config BR2_PACKAGE_ZZ_EMU\n\tbool "zz"\n')
        code, err = self.build()
        self.assertEqual(code, 0, err)
        self.assertEqual(self.check()[0], 0)
        text = (self.dir / "package" / "Config.in").read_text(encoding="utf-8")
        self.assertTrue(text.startswith(defconfig.GENERATED_CONFIG_IN))
        src = 'source "$BR2_EXTERNAL_THIMSY_PATH/package/%s/Config.in"'
        for n in ("thimsy-bar", "thimsy-foo", "libretro-x", "zz-emu"):
            self.assertIn(src % n, text)
        self.assertLess(text.index(src % "thimsy-bar"), text.index(src % "thimsy-foo"))
        self.assertLess(text.index('menu "libretro cores"'), text.index(src % "libretro-x"))
        self.assertLess(text.index(src % "libretro-x"), text.index(src % "zz-emu"))
        # A new package directory: --check says the file is stale, writing fixes it.
        self.write("package/thimsy-baz/Config.in", 'config BR2_PACKAGE_THIMSY_BAZ\n\tbool "baz"\n')
        code, _, err = self.check()
        self.assertEqual(code, 1)
        self.assertIn("package/Config.in is stale", err)
        self.build()
        self.assertEqual(self.check()[0], 0)
        self.assertIn(src % "thimsy-baz", (self.dir / "package" / "Config.in").read_text(encoding="utf-8"))

    def test_buildroot_symbols(self):
        self.build()
        br = self.dir / "buildroot"
        upstream = ["BR2_aarch64", "BR2_GCC_VERSION_14_X", "BR2_TARGET_ENABLE_ROOT_LOGIN",
                    "BR2_ROOTFS_OVERLAY"]
        (br / "package" / "thimsy-foo").mkdir(parents=True)
        (br / "Config.in").write_text("".join("config %s\n\tbool\n" % s for s in upstream))
        (br / "Config.in.legacy").write_text("config BR2_KERNEL_HEADERS_6_12\n\tbool\n")
        code, _, err = self.check("--buildroot", str(br))
        self.assertEqual(code, 1)
        self.assertIn("BR2_KERNEL_HEADERS_6_12 is a legacy symbol", err)
        self.assertIn("package thimsy-foo clashes with Buildroot's package/thimsy-foo", err)
        self.assertNotIn("BR2_aarch64", err)
        self.assertNotIn("BR2_PACKAGE_THIMSY_FOO is not", err)
        empty = self.dir / "empty"
        empty.mkdir()
        self.assertIn("does not look like a Buildroot tree", self.check("--buildroot", str(empty))[2])

    def test_buildroot_symbols_of_config_in_references(self):
        # BUILD-6: thimsy-gpu-pack's option depended on a Mesa symbol Buildroot does not have,
        # and the fragments' check never read Config.in files.
        self.write("package/thimsy-foo/Config.in", textwrap.dedent("""\
            config BR2_PACKAGE_THIMSY_FOO
            \tbool "foo"
            \tdepends on BR2_PACKAGE_MESA3D && !BR2_STATIC_LIBS # BR2_IN_A_COMMENT
            \tselect BR2_PACKAGE_GONE
            \thelp
            \t  Names BR2_PACKAGE_IN_HELP, which is prose.

            if BR2_PACKAGE_THIMSY_FOO
            config BR2_PACKAGE_THIMSY_FOO_SOFT
            \tbool "soft" if BR2_PACKAGE_PROMPT_GONE
            \tdefault y if BR2_PACKAGE_MESA3D_GALLIUM_DRIVER_SWRAST
            \tdepends on BR2_PACKAGE_THIMSY_FOO # ours
            comment "needs BR2_PACKAGE_IN_A_STRING"
            endif
            """))
        self.build()
        refs = {s for _, _, s in defconfig.Tree(self.dir).config_references()}
        self.assertEqual(refs, {"BR2_PACKAGE_MESA3D", "BR2_STATIC_LIBS", "BR2_PACKAGE_GONE",
                                "BR2_PACKAGE_THIMSY_FOO", "BR2_PACKAGE_PROMPT_GONE",
                                "BR2_PACKAGE_MESA3D_GALLIUM_DRIVER_SWRAST"})
        br = self.dir / "buildroot"
        upstream = ["BR2_aarch64", "BR2_GCC_VERSION_14_X", "BR2_KERNEL_HEADERS_6_12",
                    "BR2_TARGET_ENABLE_ROOT_LOGIN", "BR2_ROOTFS_OVERLAY", "BR2_PACKAGE_MESA3D",
                    "BR2_STATIC_LIBS", "BR2_PACKAGE_MESA3D_GALLIUM_DRIVER_SOFTPIPE"]
        br.mkdir()
        (br / "Config.in").write_text("".join("config %s\n\tbool\n" % s for s in upstream))
        (br / "Config.in.legacy").write_text("config BR2_PACKAGE_GONE\n\tbool\n")
        code, _, err = self.check("--buildroot", str(br))
        self.assertEqual(code, 1)
        self.assertIn("package/thimsy-foo/Config.in:4: BR2_PACKAGE_GONE is a legacy symbol", err)
        self.assertIn("package/thimsy-foo/Config.in:10: BR2_PACKAGE_PROMPT_GONE is not a symbol", err)
        self.assertIn("package/thimsy-foo/Config.in:11: BR2_PACKAGE_MESA3D_GALLIUM_DRIVER_SWRAST is not a "
                      "symbol of this Buildroot", err)
        for fine in ("BR2_PACKAGE_MESA3D ", "BR2_STATIC_LIBS", "IN_HELP", "IN_A_COMMENT", "IN_A_STRING",
                     "BR2_PACKAGE_THIMSY_FOO is"):
            self.assertNotIn(fine, err)


class VerifyConfig(unittest.TestCase):
    """--verify-config: the values make defconfig dropped stop the build (BUILD-7)."""

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="thimsy-verify-"))
        self.addCleanup(shutil.rmtree, str(self.dir), True)

    def files(self, defconfig_text, config_text):
        d, c = self.dir / "defconfig", self.dir / ".config"
        d.write_text(textwrap.dedent(defconfig_text), encoding="utf-8")
        c.write_text(textwrap.dedent(config_text), encoding="utf-8")
        return d, c

    def verify(self, defconfig_text, config_text):
        return run_main("--verify-config", *map(str, self.files(defconfig_text, config_text)))

    DEFCONFIG = """\
        BR2_aarch64=y
        BR2_PACKAGE_MESA3D=y
        BR2_PACKAGE_MESA3D_GALLIUM_DRIVER_SWRAST=y
        BR2_PACKAGE_THIMSY_GPU_PACK_SWRAST=y
        BR2_JLEVEL=8
        BR2_GLOBAL_PATCH_DIR="$(BR2_EXTERNAL_THIMSY_PATH)/gpl/patches"
        # BR2_PACKAGE_MESA3D_LLVM is not set
        BR2_GLOBAL_PATCH_DIR="$(BR2_EXTERNAL_THIMSY_PATH)/gpl/patches /dl/thimsy-src/hash"
        """

    def test_the_old_swrast_lines_are_caught(self):
        code, _, err = self.verify(self.DEFCONFIG, """\
            BR2_aarch64=y
            BR2_PACKAGE_MESA3D=y
            # BR2_PACKAGE_MESA3D_GALLIUM_DRIVER_SOFTPIPE is not set
            BR2_JLEVEL=17
            BR2_GLOBAL_PATCH_DIR="$(BR2_EXTERNAL_THIMSY_PATH)/gpl/patches /dl/thimsy-src/hash"
            BR2_PACKAGE_MESA3D_LLVM=y
            """)
        self.assertEqual(code, 1, err)
        self.assertIn("defconfig:3: BR2_PACKAGE_MESA3D_GALLIUM_DRIVER_SWRAST=y was dropped: the .config has "
                      "no BR2_PACKAGE_MESA3D_GALLIUM_DRIVER_SWRAST, so it is not a symbol of this Buildroot",
                      err)
        self.assertIn("defconfig:4: BR2_PACKAGE_THIMSY_GPU_PACK_SWRAST=y was dropped", err)
        self.assertIn("defconfig:5: BR2_JLEVEL=8 became BR2_JLEVEL=17 in the .config", err)
        self.assertIn("warning: defconfig:7: BR2_PACKAGE_MESA3D_LLVM is not set there, but the .config "
                      "has BR2_PACKAGE_MESA3D_LLVM=y", err)
        # The last BR2_GLOBAL_PATCH_DIR wins, as in Kconfig: the first one is no error.
        self.assertNotIn("GLOBAL_PATCH_DIR", err)
        self.assertIn("3 value(s)", err)

    def test_a_value_turned_off_by_a_dependency(self):
        code, _, err = self.verify("BR2_PACKAGE_FOO=y\n", "# BR2_PACKAGE_FOO is not set\n")
        self.assertEqual(code, 1)
        self.assertIn("BR2_PACKAGE_FOO=y was dropped: the .config says it is not set", err)

    def test_every_value_kept_passes(self):
        config = self.DEFCONFIG.replace("SWRAST", "SOFTPIPE") + "BR2_EXTRA_DEFAULT=y\n"
        code, _, err = self.verify(self.DEFCONFIG.replace("SWRAST", "SOFTPIPE"),
                                   config.replace("# BR2_PACKAGE_MESA3D_LLVM is not set\n", ""))
        self.assertEqual((code, err), (0, ""))

    def test_missing_file_is_a_usage_error(self):
        self.assertEqual(run_main("--verify-config", str(self.dir / "no"), str(self.dir / "none"))[0], 2)

    def test_build_sh_runs_it_and_shows_the_warnings(self):
        text = (LINUX / "build.sh").read_text(encoding="utf-8")
        self.assertNotIn("defconfig >/dev/null", text)
        self.assertIn('python3 /thimsy/tools/defconfig.py --verify-config /tmp/defconfig "$O/.config" || exit 1',
                      text)
        self.assertIn('grep -i "warning" /tmp/defconfig.log >&2', text)
        # The finished settings are shown, and stop nothing.
        self.assertIn('python3 /thimsy/tools/defconfig.py --compare-settings "$O" || true', text)
        # A real build keeps every download's hash check (G2d-7).
        self.assertIn('grep -qx "BR2_DOWNLOAD_FORCE_CHECK_HASHES=y" "$O/.config" ||', text)


class CompareSettings(unittest.TestCase):
    """--compare-settings: what the finished kernel, BusyBox and U-Boot lack of our fragments."""

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp(prefix="thimsy-compare-"))
        self.addCleanup(shutil.rmtree, str(self.dir), True)
        self.put("linux/board/soc/linux.d/a.fragment", "CONFIG_CIFS=y\nCONFIG_NFS_V4_1=y\nCONFIG_ALOOP=m\n")
        self.put("linux/board/soc/linux.d/b.fragment", '# CONFIG_XPAD is not set\nCONFIG_NAME="a b"\n')
        self.put("linux/board/common/busybox.fragment", "CONFIG_SLEEP=y\nCONFIG_FEATURE_FLOAT_SLEEP=y\n")
        ext = "$(BR2_EXTERNAL_THIMSY_PATH)/board/"
        self.put("out/.config", 'BR2_LINUX_KERNEL_CONFIG_FRAGMENT_FILES="%ssoc/linux.d/a.fragment '
                 '%ssoc/linux.d/b.fragment"\nBR2_PACKAGE_BUSYBOX_CONFIG_FRAGMENT_FILES="%scommon/busybox.fragment"\n'
                 'BR2_TARGET_UBOOT_CONFIG_FRAGMENT_FILES=""\n' % (ext, ext, ext))
        self.put("out/build/busybox-1.38.0/.config", "CONFIG_SLEEP=y\nCONFIG_FLOAT_DURATION=y\n")

    def put(self, name, text):
        p = self.dir / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding="utf-8")
        return p

    def compare(self):
        code, out, err = run_main("--linux", str(self.dir / "linux"), "--compare-settings", str(self.dir / "out"))
        self.assertEqual((code, out), (0, ""))
        return err

    def test_what_was_dropped_or_changed_is_named(self):
        self.put("out/build/linux-7.3.5/.config",
                 'CONFIG_CIFS=y\n# CONFIG_ALOOP is not set\nCONFIG_XPAD=m\nCONFIG_NAME="a b"\n')
        # Neither is the kernel's: other packages, and a version that was built before.
        self.put("out/build/linux-headers-7.3.5/.config", "CONFIG_NFS_V4_1=y\n")
        os.utime(self.put("out/build/linux-6.12.1/.config", "CONFIG_NFS_V4_1=y\n"), (1, 1))
        self.assertEqual(self.compare().splitlines(), [
            "defconfig: warning: the kernel: board/soc/linux.d/a.fragment:2 asks for CONFIG_NFS_V4_1=y, "
            "the finished .config has no such line",
            "defconfig: warning: the kernel: board/soc/linux.d/a.fragment:3 asks for CONFIG_ALOOP=m, "
            "the finished .config has it off",
            "defconfig: warning: the kernel: board/soc/linux.d/b.fragment:1 asks for CONFIG_XPAD=n, "
            "the finished .config has CONFIG_XPAD=m",
            "defconfig: warning: BusyBox: board/common/busybox.fragment:2 asks for CONFIG_FEATURE_FLOAT_SLEEP=y, "
            "the finished .config has no such line"])

    def test_everything_kept_says_nothing(self):
        self.put("out/build/linux-7.3.5/.config",
                 'CONFIG_CIFS=y\nCONFIG_NFS_V4_1=y\nCONFIG_ALOOP=m\nCONFIG_NAME="a b"\n')
        self.put("linux/board/common/busybox.fragment", "CONFIG_SLEEP=y\nCONFIG_FLOAT_DURATION=y\n")
        self.assertEqual(self.compare(), "")

    def test_a_tree_it_cannot_read_stops_no_build(self):
        self.assertIn("the kernel: no .config in", self.compare())
        (self.dir / "linux/board/common/busybox.fragment").unlink()
        self.assertIn("were not compared", self.compare())
        shutil.rmtree(str(self.dir / "out"))
        self.assertIn("were not compared", self.compare())


if __name__ == "__main__":
    unittest.main()
