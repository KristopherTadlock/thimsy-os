# SPDX-License-Identifier: MIT
"""SESSION-SYS outside thimsy-session's own tests (linux/docs/session.md "System modules",
docs/init.md). The scripts run against test_rcs.py's fake root and fake tools:

  * the rk3566 hook's profiles (perf-stock, perf-max, perf-powersave: governors and clock limits,
    the highest OPP under the powersave caps), its actions line, and D05family leaving the
    boot's full clock for thimsy-session's Perf module to end;
  * S00base's factory reset: the data partition's settings and state erased, the card's thimsy/
    folder kept, the tree made again, the flag removed last; nothing erased while a drive is mounted
    under /storage;
  * D15swap: compressed memory at every start, whatever the setting; an older image's swap file goes;
    stop leaves the end to rcK (test_rcs.py);
  * D40time: sync (one bounded exchange, its exit codes, a bound shorter than Nano's wait) and a start
    that does not make a second ntpd.

And device.json's fan block (schema/device.d/fan.schema.json), which the Fan module reads.

    py -3.12 -I -m unittest discover -s linux/tests -t linux -p test_session_sys.py
"""
from __future__ import annotations

import json
import os
import re
import shutil
import sys
import time
import unittest
from pathlib import Path
from typing import List

HERE = Path(__file__).resolve().parent
LINUX = HERE.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(LINUX / "tools" / "thimsy-import"))

# Before test_rcs, which puts this folder (and its own thimsy_import tests) first on the path.
from thimsy_import import devicejson  # noqa: E402
from test_rcs import INITD, World, WorldCase, needs_links, needs_sh, write_lf  # noqa: E402

HOOK = "usr/share/thimsy/family/rk3566/hook"
CPU = "sys/devices/system/cpu/cpufreq/policy0"
GPU = "sys/class/devfreq/fde60000.gpu"
DMC = "sys/class/devfreq/dmc"


def fake_tool(w: World, name: str, body: str = "") -> None:
    """A tool in THIMSY_TOOLDIR that logs its call as the others do (test_rcs.World.calls)."""
    text = ("#!/bin/sh\n"
            "call=$(printf '%s\\t' " + name + "; for a in \"$@\"; do printf '\\t%s' \"$a\"; done)\n"   # one write
            "printf '%s\\n' \"$call\" >> \"$THIMSY_FAKE_LOG\"\n"
            "R=${THIMSY_ROOT:-}\n" + body)
    p = w.bin / name
    write_lf(p, text)
    os.chmod(str(p), 0o755)


def calls_of(w: World, tool: str) -> List[List[str]]:
    return [c["args"] for c in w.calls() if c["tool"] == tool]


# --- the rk3566 hook's profiles ---------------------------------------------------------------------

@needs_sh
class TestPerfProfiles(WorldCase):
    def setUp(self) -> None:
        super().setUp()
        for d in ("run/thimsy/props/ro", "run/thimsy/log", "run/thimsy/boot"):
            (self.w.root / d).mkdir(parents=True, exist_ok=True)
        self.w.write(CPU + "/scaling_governor", "schedutil\n")
        self.w.write(CPU + "/scaling_max_freq", "1800000\n")
        self.w.write(CPU + "/cpuinfo_max_freq", "1800000\n")
        self.w.write(CPU + "/scaling_available_frequencies",
                     "408000 600000 816000 1104000 1416000 1608000 1800000 \n")
        self.w.write(GPU + "/governor", "simple_ondemand\n")
        self.w.write(GPU + "/max_freq", "800000000\n")
        self.w.write(GPU + "/available_frequencies",
                     "200000000 300000000 400000000 600000000 700000000 800000000\n")
        self.w.write(DMC + "/governor", "dmc_ondemand\n")
        self.w.write(DMC + "/max_freq", "1056000000\n")
        self.w.write(DMC + "/available_frequencies", "324000000 528000000 780000000 1056000000\n")

    def state(self) -> tuple:
        return tuple(self.w.read(p).strip() for p in (
            CPU + "/scaling_governor", CPU + "/scaling_max_freq", GPU + "/governor", GPU + "/max_freq",
            DMC + "/max_freq"))

    def test_actions_line(self) -> None:
        lines = self.w.read(HOOK).splitlines()
        tagged = [l for l in lines[:64] if l.startswith("# thimsy-hook-actions:")]
        self.assertEqual(len(tagged), 1)
        actions = tagged[0].split(":", 1)[1].split()
        for a in ("boot", "deferred", "fixedperf-on", "fixedperf-off", "perf-stock", "perf-max", "perf-powersave"):
            self.assertIn(a, actions)

    def test_profiles(self) -> None:
        self.w.run(HOOK, "perf-powersave")
        self.assertEqual(self.state(), ("schedutil", "1104000", "simple_ondemand", "400000000", "1056000000"))
        self.w.run(HOOK, "perf-max")
        self.assertEqual(self.state(), ("performance", "1800000", "performance", "800000000", "1056000000"))
        self.w.run(HOOK, "perf-powersave")
        self.w.run(HOOK, "perf-stock")
        self.assertEqual(self.state(), ("schedutil", "1800000", "simple_ondemand", "800000000", "1056000000"))
        # The fixed mode lifts a powersave cap too; its end leaves the limits to the session's next profile.
        self.w.run(HOOK, "perf-powersave")
        self.w.run(HOOK, "fixedperf-on")
        self.assertEqual(self.state(), ("performance", "1800000", "performance", "800000000", "1056000000"))
        self.w.run(HOOK, "fixedperf-off")
        self.assertEqual(self.state()[0], "schedutil")

    def test_caps_without_frequency_lists(self) -> None:
        for p in (CPU + "/scaling_available_frequencies", GPU + "/available_frequencies",
                  DMC + "/available_frequencies"):
            (self.w.root / p).unlink()
        r = self.w.run(HOOK, "perf-powersave")
        self.assertEqual(r.stderr, b"")
        # The cap itself (the kernel rounds it); a device with no list and no top keeps its limit.
        self.assertEqual(self.state(), ("schedutil", "1104000", "simple_ondemand", "400000000", "1056000000"))
        self.w.run(HOOK, "perf-stock")
        self.assertEqual(self.w.read(CPU + "/scaling_max_freq").strip(), "1800000")   # cpuinfo_max_freq

    def test_deferred_leaves_the_boot_clocks(self) -> None:
        # Nano's splash starts D05family; the menu comes later, and the session's Perf module applies
        # the profile then, whatever is published.
        self.w.write("run/thimsy/family", "rk3566\n")
        for action in ("perf-powersave", "perf-stock", None):
            with self.subTest(action=action):
                key = self.w.root / "run/thimsy/props/sys.thimsy.perf.action"
                if action is not None:
                    self.w.write("run/thimsy/props/sys.thimsy.perf.action", action)   # no newline, as the store
                elif key.exists():
                    key.unlink()
                self.w.run(HOOK, "boot")
                self.w.run(INITD + "/deferred/D05family", "start")
                self.assertEqual(self.state()[:3], ("performance", "1800000", "performance"))


# --- S00base's factory reset --------------------------------------------------------------------------

ORDER = "erase-2\n"   # S00base's RESET_ORDER, the session's ORDER


@needs_sh
@needs_links
class TestFactoryReset(WorldCase):
    def setUp(self) -> None:
        super().setUp()
        self.w.standard()
        self.w.mounted_root("179:19")
        self.w.run(INITD + "/S00base", "start")   # the first boot's tree

    def fill(self) -> None:
        self.w.write("storage/.config/thimsy/persist.props", "persist.thimsy.wifi.enabled=1\n")
        self.w.write("storage/.config/thimsy/wpa_supplicant.conf", "network={}\n")
        self.w.write("storage/.config/thimsy/data/system/nano_state.txt", "state\n")
        self.w.write("storage/.config/retroarch/retroarch.cfg", "video_driver = \"gl\"\n")
        self.w.write("storage/emulated/0/Pictures/shot.png", "png\n")
        self.w.write("storage/thimsy/install.json", "{}\n")
        self.w.write("storage/lost+found/x", "x\n")
        self.w.write("storage/.hidden-by-user", "x\n")
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n/dev/mmcblk1p4 /storage ext4 rw 0 0\n")

    def test_erases_settings_and_state_and_keeps_the_rest(self) -> None:
        self.fill()
        self.w.write("storage/.factory-reset", ORDER)
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        root = self.w.root
        # The settings are gone: the store's file is made again, empty, for Nano
        # (S00base nano_owner, CU-W40-D14-3).
        self.assertEqual((root / "storage/.config/thimsy/persist.props").read_text(), "")
        for gone in ("storage/.config/thimsy/wpa_supplicant.conf",
                     "storage/.config/thimsy/data/system/nano_state.txt",
                     "storage/.config/retroarch/retroarch.cfg", "storage/emulated/0/Pictures",
                     "storage/.hidden-by-user", "storage/.factory-reset"):
            self.assertFalse((root / gone).exists(), gone)
        for kept in ("storage/thimsy/install.json", "storage/lost+found/x"):
            self.assertTrue((root / kept).exists(), kept)
        # The tree is made again, as on a first boot.
        for d in ("storage/.config/thimsy/data/system", "storage/.config/retroarch", "storage/emulated/0"):
            self.assertTrue((root / d).is_dir(), d)
        self.assertTrue((root / "storage/.config/thimsy/.tree-v3").exists())
        self.assertTrue((root / "storage/.config/thimsy/.owner").exists())
        self.assertIn("factory reset: erasing", self.w.boot_log())
        self.assertIn("factory reset done", self.w.read("dev/kmsg"))

    def test_no_flag_no_erase(self) -> None:
        self.fill()
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertTrue((self.w.root / "storage/.config/thimsy/persist.props").exists())
        self.assertNotIn("factory reset", self.w.boot_log())

    def test_nothing_erased_while_a_drive_is_mounted(self) -> None:
        self.fill()
        self.w.write("storage/.factory-reset", ORDER)
        self.w.reboot()
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n"
                                    "/dev/mmcblk1p4 /storage ext4 rw 0 0\n"
                                    "/dev/mmcblk1p6 /storage/9602-C755 exfat rw 0 0\n")
        self.w.run(INITD + "/S00base", "start")
        self.assertTrue((self.w.root / "storage/.config/thimsy/persist.props").exists())
        self.assertFalse((self.w.root / "storage/.factory-reset").exists())   # not kept armed
        self.assertIn("a drive is mounted under /storage: nothing erased", self.w.boot_log())

    def test_nothing_erased_while_the_mounts_cannot_be_read(self) -> None:
        self.fill()
        self.w.write("storage/.factory-reset", ORDER)
        self.w.reboot()
        text = (self.w.root / (INITD + "/S00base")).read_text(encoding="utf-8")
        # The kernel's mounts gone after /storage is mounted: only factory_reset reads them again.
        self.w.write(INITD + "/S00base", text.replace(
            "\nfactory_reset() {\n", "\nfactory_reset() {\n\trm -f \"$R/proc/mounts\"\n", 1))
        self.w.run(INITD + "/S00base", "start")
        self.assertTrue((self.w.root / "storage/.config/thimsy/persist.props").read_text())
        self.assertFalse((self.w.root / "storage/.factory-reset").exists())
        self.assertIn("the mounts cannot be read: nothing erased", self.w.boot_log())

    def test_the_order_is_the_session_s(self) -> None:
        module = (LINUX.parent / "rust/crates/thimsy-session/src/modules/factory_reset.rs").read_text(encoding="utf-8")
        script = (LINUX / "board/common/rootfs-overlay" / (INITD + "/S00base")).read_text(encoding="utf-8")
        self.assertIn('pub const ORDER: &str = "%s";' % ORDER.strip(), module)
        self.assertIn('atomic_file::write(path, format!("{ORDER}\\n").as_bytes(), &options)', module)
        self.assertIn("\nRESET_ORDER=%s\n" % ORDER.strip(), script)

    @unittest.skipIf(not hasattr(os, "geteuid") or os.geteuid() == 0, "root writes in a folder without w")
    def test_an_immutable_mount_point_is_erased_with_the_rest(self) -> None:
        """The session's mount points are immutable: rm fails on them. Before, the first one (its name sorts
        before every dot name) ended the erase with the settings still there."""
        self.fill()
        point = self.w.root / "storage/9602-C755"
        self.w.write("storage/9602-C755/x", "x\n")
        os.chmod(str(point), 0o555)   # as an immutable folder: nothing in it can go
        self.w.write("storage/.factory-reset", ORDER)
        self.w.reboot()
        self.w.clear_calls()
        self.w.run(INITD + "/S00base", "start")
        self.assertFalse(point.exists())
        self.assertFalse((self.w.root / "storage/.config/retroarch/retroarch.cfg").exists())
        self.assertFalse((self.w.root / "storage/.factory-reset").exists())
        self.assertIn(["-i", "/storage/9602-C755"], [c["args"] for c in self.w.calls() if c["tool"] == "chattr"])
        self.assertIn("factory reset done\n", self.w.read("dev/kmsg"))

    @unittest.skipIf(not hasattr(os, "geteuid") or os.geteuid() == 0, "root writes in a folder without w")
    def test_a_name_that_stays_does_not_stop_the_rest(self) -> None:
        self.fill()
        self.w.write("storage/0-stuck/deep/x", "x\n")
        os.chmod(str(self.w.root / "storage/0-stuck/deep"), 0o555)   # chattr reaches only the first level
        self.w.write("storage/.factory-reset", ORDER)
        self.w.reboot()
        try:
            self.w.run(INITD + "/S00base", "start")
            self.assertTrue((self.w.root / "storage/0-stuck").exists())
            self.assertFalse((self.w.root / "storage/.config/retroarch/retroarch.cfg").exists())
            self.assertFalse((self.w.root / "storage/.hidden-by-user").exists())
            # Said, and not tried again: the next boot would erase the new settings.
            self.assertFalse((self.w.root / "storage/.factory-reset").exists())
            self.assertIn("factory reset: /storage/0-stuck was not erased", self.w.boot_log())
            self.assertIn("factory reset done, but not erased: /storage/0-stuck", self.w.read("dev/kmsg"))
        finally:
            os.chmod(str(self.w.root / "storage/0-stuck/deep"), 0o755)

    def test_an_order_from_an_earlier_image_is_dropped(self) -> None:
        for old in ("1\n", "", "erase-1\n"):
            with self.subTest(order=old):
                self.fill()
                self.w.write("storage/.factory-reset", old)
                self.w.reboot()
                self.w.run(INITD + "/S00base", "start")
                self.assertTrue((self.w.root / "storage/.config/thimsy/persist.props").read_text())
                self.assertFalse((self.w.root / "storage/.factory-reset").exists())
                self.assertIn("Restore Default Settings asks again", self.w.boot_log())

    def test_an_order_kept_as_a_link_erases_too(self) -> None:
        """The session's order on a full data partition, which has no room for a file's text."""
        for target, erased in ((ORDER.strip(), True), ("erase-1", False), (".config/thimsy/persist.props", False)):
            with self.subTest(target=target):
                self.fill()
                os.symlink(target, str(self.w.root / "storage/.factory-reset"))
                self.w.reboot()
                self.w.run(INITD + "/S00base", "start")
                self.assertEqual((self.w.root / "storage/.config/retroarch/retroarch.cfg").exists(), not erased)
                self.assertFalse(os.path.lexists(str(self.w.root / "storage/.factory-reset")))

    def test_a_power_cut_erases_again(self) -> None:
        """Cut anywhere before the order goes: what is left is a store in part erased and the order."""
        self.fill()
        shutil.rmtree(str(self.w.root / "storage/.config/thimsy"))   # the first names were erased
        self.w.write("storage/.factory-reset", ORDER)
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertFalse((self.w.root / "storage/.config/retroarch/retroarch.cfg").exists())
        self.assertTrue((self.w.root / "storage/.config/thimsy/.tree-v3").exists())
        # A second boot erases nothing more.
        self.w.write("storage/.config/thimsy/persist.props", "persist.thimsy.wifi.enabled=1\n")
        self.w.reboot()
        self.w.run(INITD + "/S00base", "start")
        self.assertIn("wifi", self.w.read("storage/.config/thimsy/persist.props"))


class TestRestoreDefaultsKeepsWhatItSays(unittest.TestCase):
    """The confirm says that saves on the games drive or a card are kept, and names no emulator whose saves go:
    so every emulator with a folder of its own on the data partition has its saves on the card (CU-CARD-FILES)."""

    # Told the card's folder itself (joey-linux), so it needs no list.
    TOLD = {"joey64"}

    def test_every_emulators_saves_are_on_the_card(self) -> None:
        header = (LINUX.parent / "nano/NanoMenuSysRules.h").read_text(encoding="utf-8")
        body = header[header.index("inline const char* restoreDefaultsText("):]
        said = "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', body[:body.index("\n}\n")]))
        self.assertIn("Games, saves and ports on the games drive or a card are kept", said)
        emulators = {}
        for f in sorted((LINUX.parent / "mods/emulators").glob("*.json")):
            d = json.loads(f.read_text(encoding="utf-8"))
            if d.get("kind") in ("standalone", "retroarch") and \
                    str(d.get("config", {}).get("home", "")).startswith("/storage/."):
                emulators[d["id"]] = d
        self.assertIn("flycast", emulators)
        shared_home = {d["config"]["home"] for d in emulators.values() if "files" in d}
        for i, d in emulators.items():
            with self.subTest(emulator=i):
                self.assertNotIn(d["name"], said)
                if i in self.TOLD:
                    self.assertIn("card_folder", d["storage"])
                elif d["config"]["home"] not in shared_home:
                    self.fail(i + " keeps its saves on the data partition")
                elif "files" in d:
                    self.assertTrue({"saves", "drive"} & {x["class"] for x in d["files"]["shared"]})


# --- D15swap ----------------------------------------------------------------------------------------

@needs_sh
class TestD15Swap(WorldCase):
    """CU-MEMORY: compressed memory at every start; thimsy-swap has tests of its own (rust/crates/thimsy-swap)."""
    TOOL = "usr/libexec/thimsy/swap"

    def setUp(self) -> None:
        super().setUp()
        for d in ("run/thimsy/props", "run/thimsy/log", "storage/.config/thimsy/root"):
            (self.w.root / d).mkdir(parents=True, exist_ok=True)
        self.cpu("fp asimd evtstrm aes pmull")
        self.swap("echo 'ok state=memory backing=1 size=1 file=0 used=0 stored=0 mem=0 wrote=0'\n")

    def cpu(self, features: str) -> None:
        self.w.write("proc/cpuinfo", "processor\t: 0\nFeatures\t: %s\nCPU part\t: 0xd05\n" % features)

    def swap(self, body: str) -> None:
        write_lf(self.w.root / self.TOOL,
                 "#!/bin/sh\nprintf 'thimsy-swap\\t\\t%s\\n' \"$*\" >> \"$THIMSY_FAKE_LOG\"\n" + body)
        os.chmod(str(self.w.root / self.TOOL), 0o755)

    def key(self, name: str):
        p = self.w.root / "run/thimsy/props" / ("sys.thimsy.swap." + name)
        return p.read_text(encoding="utf-8") if p.exists() else None

    def run_it(self, verb: str = "start") -> None:
        self.w.clear_calls()
        self.w.run(INITD + "/deferred/D15swap", verb)

    def test_the_modules_then_the_area_whatever_the_setting(self) -> None:
        for size in ("", "0", "512", "auto"):
            with self.subTest(size=size):
                self.w.write("storage/.config/thimsy/persist.props", "persist.gammaos.swap.size_mb=%s\n" % size)
                self.run_it()
                order = [(c["tool"], c["args"]) for c in self.w.calls() if c["tool"] in ("modprobe", "thimsy-swap")]
                self.assertEqual(order, [("modprobe", ["zram"]), ("modprobe", ["dm_mod"]), ("modprobe", ["dm_crypt"]),
                                         ("thimsy-swap", ["start"])])
                self.assertEqual((self.key("state"), self.key("size_mb"), self.key("ready")), ("memory", "0", "1"))

    def test_a_cpu_without_aes_gets_adiantums_modules(self) -> None:
        # The kernel does not load them itself: ROCKNIX's config has STATIC_USERMODEHELPER, whose
        # program is not in the image. crypto-* are the modules' aliases (MODULE_ALIAS_CRYPTO).
        more = ["crypto-aes", "crypto-xchacha12", "adiantum"]
        for features, want in (("fp asimd evtstrm aes", []), ("aes", []), ("fp asimd evtstrm crc32", more),
                               ("fp paes aesx", more)):
            with self.subTest(features=features):
                self.cpu(features)
                self.run_it()
                self.assertEqual([c["args"][0] for c in self.w.calls() if c["tool"] == "modprobe"],
                                 ["zram", "dm_mod", "dm_crypt"] + want)
                self.assertEqual(self.w.calls()[-1]["tool"], "thimsy-prop")

    def test_without_a_card_the_reason_is_in_the_log(self) -> None:
        self.swap("echo 'ok state=memory backing=0 size=1 file=0 used=0 stored=0 mem=0 wrote=0 why=the key: x=y'\n")
        self.run_it()
        self.assertEqual((self.key("state"), self.key("ready")), ("memory", "1"))
        self.assertIn("no card: the key: x=y", self.w.boot_log())

    def test_a_kernel_without_zram(self) -> None:
        self.swap("echo 'error state=off backing=0 why=this system has no compressed memory (zram)'\nexit 1\n")
        self.run_it()
        self.assertEqual(self.key("state"), "error:this system has no compressed memory (zram)")
        self.assertIsNone(self.key("ready"))

    def test_an_image_without_the_program(self) -> None:
        (self.w.root / self.TOOL).unlink()
        self.run_it()
        self.assertEqual(self.key("state"), "error:thimsy-swap is missing")
        self.assertIsNone(self.key("ready"))

    def test_an_older_images_swap_file_goes(self) -> None:
        cfg = self.w.root / "storage/.config/thimsy"
        write_lf(cfg / "root/swapfile", "x\n")
        write_lf(cfg / "root/swapfile.mb", "128\n")
        write_lf(cfg / "root/asound.state", "kept\n")
        self.run_it()
        self.assertEqual(sorted(p.name for p in (cfg / "root").iterdir()), ["asound.state"])

    @needs_links
    def test_a_root_folder_that_is_a_link_is_not_removed_through(self) -> None:
        cfg = self.w.root / "storage/.config/thimsy"
        elsewhere = self.w.root / "elsewhere"
        elsewhere.mkdir()
        write_lf(elsewhere / "swapfile", "keep\n")
        (cfg / "root").rmdir()
        os.symlink(str(elsewhere), str(cfg / "root"))
        self.run_it()
        self.assertTrue((elsewhere / "swapfile").exists())

    def test_stop_leaves_it_to_rck(self) -> None:
        self.run_it("stop")
        self.assertEqual(self.w.calls(), [])


# --- D40time ------------------------------------------------------------------------------------------

class TestSyncWait(unittest.TestCase):
    def test_nano_waits_longer_than_the_sync_may_take(self) -> None:
        # Nano gave up after 15 s, the script after 20: with slow name lookups the page said that the clock
        # could not be set, and it was set a moment later.
        etc = LINUX / "board/common/rootfs-overlay"
        script = (etc / INITD.lstrip("/") / "deferred/D40time").read_text(encoding="utf-8")
        bounds = [int(s) for s in re.findall(r'^: "\$\{THIMSY_NTP_SYNC_S:=(\d+)\}"$', script, re.M)]
        self.assertEqual(len(bounds), 1)
        # init.conf, sourced before that line, would win over it.
        conf = (etc / "etc/thimsy/init.conf").read_text(encoding="utf-8")
        bounds += [int(s) for s in re.findall(r"^\s*THIMSY_NTP_SYNC_S=(\d+)", conf, re.M)]
        header = (LINUX.parent / "nano/platform/seams/Clock.h").read_text(encoding="utf-8")
        waits = re.findall(r"^constexpr int kSyncWaitMs = (\d+);$", header, re.M)
        self.assertEqual(len(waits), 1)
        # A second for the script's loop, which looks once a second, and its start.
        self.assertGreater(int(waits[0]), (max(bounds) + 1) * 1000)


@needs_sh
class TestD40Time(WorldCase):
    def setUp(self) -> None:
        super().setUp()
        for d in ("run/thimsy/props", "run/thimsy/log", "storage/.config/thimsy"):
            (self.w.root / d).mkdir(parents=True, exist_ok=True)
        fake_tool(self.w, "ntpd", 'case ${THIMSY_FAKE_NTPD:-ok} in\n'
                                  'fail) exit 1 ;;\n'
                                  'hang) exec sleep 30 ;;\n'
                                  'deaf) trap "" TERM; exec sleep 30 ;;\n'   # as in a name lookup
                                  'run) trap "echo ended > \\"$R/run/ended\\"; exit 0" TERM; echo > "$R/run/ready"\n'
                                  '     i=0; while [ $i -lt 200 ]; do sleep 0.1; i=$((i + 1)); done ;;\n'
                                  'esac\nexit 0\n')

    def test_sync_exit_codes(self) -> None:
        r = self.w.run(INITD + "/deferred/D40time", "sync")
        self.assertEqual(r.returncode, 0)
        args = calls_of(self.w, "ntpd")[0]
        self.assertEqual(args[:2], ["-n", "-q"])
        self.assertIn("-p", args)
        self.assertIn("sync: the clock is set", self.w.boot_log())
        r = self.w.run(INITD + "/deferred/D40time", "sync", env={"THIMSY_FAKE_NTPD": "fail"}, check=False)
        self.assertEqual(r.returncode, 1)

    def test_sync_is_bounded(self) -> None:
        for ntpd in ("hang", "deaf"):
            with self.subTest(ntpd=ntpd):
                t0 = time.monotonic()
                r = self.w.run(INITD + "/deferred/D40time", "sync",
                               env={"THIMSY_FAKE_NTPD": ntpd, "THIMSY_NTP_SYNC_S": "1"}, check=False)
                self.assertEqual(r.returncode, 1)
                self.assertLess(time.monotonic() - t0, 15)
                self.assertIn("sync: no answer in 1 s", self.w.boot_log())

    def test_start_makes_no_second_ntpd(self) -> None:
        self.w.write("run/ntpd.pid", "%d\n" % os.getpid())
        self.w.write("proc/%d/comm" % os.getpid(), "ntpd\n")
        self.w.run(INITD + "/deferred/D40time", "start")
        self.assertEqual(calls_of(self.w, "ntpd"), [])
        self.assertIn("ntpd runs already", self.w.boot_log())
        # A pid file whose process is something else: a new ntpd (in the background: wait for its log).
        self.w.write("proc/%d/comm" % os.getpid(), "python3\n")
        self.w.run(INITD + "/deferred/D40time", "start")
        end = time.monotonic() + 10
        while not calls_of(self.w, "ntpd") and time.monotonic() < end:
            time.sleep(0.05)
        self.assertEqual(len(calls_of(self.w, "ntpd")), 1)
        self.assertIn("ntpd started", self.w.boot_log())

    def wait_for(self, name: str) -> bool:
        end = time.monotonic() + 10
        while not (self.w.root / name).exists() and time.monotonic() < end:
            time.sleep(0.05)
        return (self.w.root / name).exists()

    def test_stop_ends_the_ntpd_start_made(self) -> None:
        # Set Manually turns network time off first: an ntpd left running would undo the player's time.
        self.w.run(INITD + "/deferred/D40time", "start", env={"THIMSY_FAKE_NTPD": "run"})
        self.assertTrue(self.wait_for("run/ready"))
        self.w.run(INITD + "/deferred/D40time", "stop")
        self.assertTrue(self.wait_for("run/ended"))
        self.assertFalse((self.w.root / "run/ntpd.pid").exists())

    def test_off_starts_nothing(self) -> None:
        self.w.write("storage/.config/thimsy/persist.props", "persist.thimsy.time.ntp=0\n")
        self.w.run(INITD + "/deferred/D40time", "start")
        self.assertEqual(calls_of(self.w, "ntpd"), [])


# --- device.json's fan block ------------------------------------------------------------------------

class TestFanBlock(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.schema = devicejson.load_schema(LINUX / "schema" / "device.schema.json")
        cls.doc = json.loads((LINUX / "board/rk3566/devices/anbernic-rg-arc-d.json").read_text(encoding="utf-8"))

    def check(self, fan) -> list:
        doc = json.loads(json.dumps(self.doc))
        doc["fan"] = fan
        return devicejson.check(doc, self.schema)

    def test_a_full_block(self) -> None:
        self.assertEqual(self.check({"hwmon": "pwmfan", "pwm": "pwm1", "pwm_enable": "pwm1_enable",
                                     "manual_enable": 1, "auto_enable": 2, "min": 60, "max": 255,
                                     "thermal_zone": "soc-thermal",
                                     "curves": {"cool": [[40, 30], [70, 100]], "auto": [[50, 0], [80, 100]]}}), [])
        self.assertEqual(self.check({"pwm": "/sys/class/hwmon/hwmon0/pwm1",
                                     "sensor": "/sys/class/thermal/thermal_zone0/temp"}), [])

    def test_what_it_refuses(self) -> None:
        for bad in ({"anything": 1},                      # a field it does not know
                    {"min": 300},                         # a PWM is 0 to 255
                    {"max": 0},
                    {"auto_enable": "2"},
                    {"sensor": "thermal_zone0"},          # not a /sys path
                    {"curves": {"turbo": [[40, 50]]}},    # no such mode
                    {"curves": {"cool": [[40]]}},         # a point is [temperature, percent]
                    {"curves": {"cool": []}},
                    "pwmfan"):
            with self.subTest(fan=bad):
                self.assertTrue(self.check(bad))

    def test_no_shipped_device_has_one_yet(self) -> None:
        # The Fan module's facts are guesses until a device with a fan is described (Phase 0).
        for f in sorted(LINUX.glob("board/*/devices/*.json")):
            self.assertNotIn("fan", json.loads(f.read_text(encoding="utf-8")), f.name)


if __name__ == "__main__":
    unittest.main(verbosity=2)
