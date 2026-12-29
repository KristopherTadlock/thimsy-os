# SPDX-License-Identifier: MIT
"""SESSION-SYS outside thimsy-session's own tests (linux/docs/session.md "System modules",
docs/init.md). The scripts run against test_rcs.py's fake root and fake tools:

  * the rk3566 hook's profiles (perf-stock, perf-max, perf-powersave: governors and clock limits,
    the highest OPP under the powersave caps), its actions line, and D05family leaving the
    boot's full clock for thimsy-session's Perf module to end;
  * S00base's factory reset: the data partition's settings and state erased, the card's thimsy/
    folder kept, the tree made again, the flag removed last; nothing erased while a drive is mounted
    under /storage;
  * D15swap: the swap file sized to the request or to the room the partition can spare, kept when
    unchanged, removed for 0, the state published, errors for no space, no swap in the kernel and a
    data partition that is not ext4; stop turns it off;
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
            "{ printf '%s\\t' " + name + "; for a in \"$@\"; do printf '\\t%s' \"$a\"; done; printf '\\n'; }"
            " >> \"$THIMSY_FAKE_LOG\"\n"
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

ORDER = "erase-2\n"   # S00base's RESET_ORDER, the session's kOrder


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
        header = (LINUX / "src/thimsy-session/src/modules/FactoryReset.h").read_text(encoding="utf-8")
        script = (LINUX / "board/common/rootfs-overlay" / (INITD + "/S00base")).read_text(encoding="utf-8")
        self.assertIn('kOrder = "%s";' % ORDER.replace("\n", "\\n"), header)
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
    def setUp(self) -> None:
        super().setUp()
        for d in ("run/thimsy/props", "run/thimsy/log", "storage/.config/thimsy"):
            (self.w.root / d).mkdir(parents=True, exist_ok=True)
        self.w.write("proc/mounts", "/dev/root / erofs ro 0 0\n/dev/mmcblk1p4 /storage ext4 rw,noatime 0 0\n")
        self.w.write("proc/swaps", "Filename\tType\tSize\tUsed\tPriority\n")
        self.size_kb(262144, 200000)
        fake_tool(self.w, "fallocate", 'printf "%s\\n" "$2" > "$3"\n')
        fake_tool(self.w, "mkswap")
        fake_tool(self.w, "swapon", 'printf "%s file 1 0 -2\\n" "$1" >> "$R/proc/swaps"\n')
        fake_tool(self.w, "swapoff", 'grep -v "^$1 " "$R/proc/swaps" > "$R/proc/swaps.new"; '
                                     'mv "$R/proc/swaps.new" "$R/proc/swaps"\n')
        self.swapfile = self.w.root.as_posix() + "/storage/.config/thimsy/root/swapfile"

    def size_kb(self, total: int, avail: int) -> None:
        """The partition: total and free KiB before any swap file; the fake fallocate's file (its
        length in it) takes its size from the free space, as a real one does."""
        fake_tool(self.w, "df",
                  'avail=%d\n'
                  'f="$R/storage/.config/thimsy/root/swapfile"\n'
                  'if [ -f "$f" ]; then read -r len < "$f"; avail=$((avail - len / 1024)); fi\n'
                  'echo "Filesystem 1024-blocks Used Available Capacity Mounted on"\n'
                  'echo "/dev/mmcblk1p4 %d $((%d - avail)) $avail 10%% /storage"\n' % (avail, total, total))

    def want(self, mb: str) -> None:
        self.w.write("storage/.config/thimsy/persist.props", "persist.gammaos.swap.size_mb=%s\n" % mb)

    def keys(self) -> tuple:
        props = self.w.root / "run/thimsy/props"
        return tuple((props / k).read_text(encoding="utf-8") if (props / k).exists() else None
                     for k in ("sys.thimsy.swap.state", "sys.thimsy.swap.size_mb"))

    def run_start(self) -> None:
        self.w.clear_calls()
        self.w.run(INITD + "/deferred/D15swap", "start")

    def test_room_decides_the_size(self) -> None:
        # 256 MiB partition, 195 MiB free: 64 MiB stays free, 131 MiB of room, 128 MiB of swap.
        self.want("512")
        self.run_start()
        self.assertEqual(calls_of(self.w, "fallocate"), [["-l", str(128 * 1048576), "/storage/.config/thimsy/root/swapfile"]])
        self.assertEqual(calls_of(self.w, "mkswap"), [["/storage/.config/thimsy/root/swapfile"]])
        self.assertEqual(calls_of(self.w, "swapon"), [["/storage/.config/thimsy/root/swapfile"]])
        self.assertEqual(self.keys(), ("on", "128"))
        self.assertEqual(self.w.read("storage/.config/thimsy/root/swapfile.mb").strip(), "128")
        self.assertIn("asked for 512 MB, room for 131 MB: 128 MB", self.w.boot_log())
        # Unchanged: nothing is made again.
        self.run_start()
        self.assertEqual(calls_of(self.w, "fallocate"), [])
        self.assertEqual(calls_of(self.w, "swapon"), [])
        self.assertEqual(self.keys(), ("on", "128"))

    def test_the_request_when_it_fits_and_a_new_size(self) -> None:
        self.size_kb(4194304, 3000000)   # 4 GiB, a quarter kept free
        self.want("0256")                # leading zeros are not octal
        self.run_start()
        self.assertEqual(self.keys(), ("on", "256"))
        self.want("512")
        self.run_start()
        self.assertEqual(calls_of(self.w, "swapoff"), [["/storage/.config/thimsy/root/swapfile"]])
        self.assertEqual(calls_of(self.w, "fallocate"), [["-l", str(512 * 1048576), "/storage/.config/thimsy/root/swapfile"]])
        self.assertEqual(self.keys(), ("on", "512"))

    def test_a_quarter_of_a_large_partition_stays_free(self) -> None:
        # 8 GiB with 3 free, and 16 GiB with 4.5 and 12 free (8 digits in df's KiB).
        for total, avail, state in ((8388608, 3145728, "1024"), (16777216, 4718592, "512"),
                                    (16777216, 12582912, "4096")):
            with self.subTest(total=total, avail=avail):
                self.size_kb(total, avail)
                self.want("4096")
                self.run_start()
                self.assertEqual(self.keys(), ("on", state))
        self.want("10000000")   # no size
        self.run_start()
        self.assertEqual(self.keys(), ("off", "0"))

    def test_the_file_gives_its_room_back_at_the_next_start(self) -> None:
        # The partition filled up since: a smaller file, then none.
        self.size_kb(1048576, 1000000)
        self.want("512")
        self.run_start()
        self.assertEqual(self.keys(), ("on", "512"))
        self.size_kb(1048576, 600000)     # free without the swap file
        self.run_start()
        self.assertEqual(self.keys(), ("on", "320"))
        self.size_kb(1048576, 327680)     # nothing free beside it
        self.run_start()
        self.assertEqual(self.keys(), ("on", "64"))
        self.size_kb(1048576, 100000)
        self.run_start()
        self.assertEqual(self.keys(), ("error:not enough space", "0"))
        self.assertFalse((self.w.root / "storage/.config/thimsy/root/swapfile").exists())
        self.assertNotIn("swapfile", self.w.read("proc/swaps"))

    def test_a_step_that_fails_leaves_no_file(self) -> None:
        self.want("512")
        for tool in ("fallocate", "mkswap", "swapon"):
            with self.subTest(tool=tool):
                kept = (self.w.bin / tool).read_text(encoding="utf-8")
                fake_tool(self.w, tool, "exit 1\n")
                self.run_start()
                write_lf(self.w.bin / tool, kept)
                self.assertEqual(self.keys(), ("error:%s failed" % tool, "0"))
                self.assertFalse((self.w.root / "storage/.config/thimsy/root/swapfile").exists())
                self.assertFalse((self.w.root / "storage/.config/thimsy/root/swapfile.mb").exists())

    def test_off_removes_the_file(self) -> None:
        self.size_kb(4194304, 3000000)
        self.want("512")
        self.run_start()
        self.want("0")
        self.run_start()
        self.assertEqual(calls_of(self.w, "swapoff"), [["/storage/.config/thimsy/root/swapfile"]])
        self.assertFalse((self.w.root / "storage/.config/thimsy/root/swapfile").exists())
        self.assertFalse((self.w.root / "storage/.config/thimsy/root/swapfile.mb").exists())
        self.assertEqual(self.keys(), ("off", "0"))
        # Unset or not a number is off too.
        self.w.write("storage/.config/thimsy/persist.props", "")
        self.run_start()
        self.assertEqual(self.keys(), ("off", "0"))

    def test_not_enough_space(self) -> None:
        self.size_kb(262144, 100000)
        self.want("512")
        self.run_start()
        self.assertEqual(calls_of(self.w, "fallocate"), [])
        self.assertEqual(self.keys(), ("error:not enough space", "0"))

    def test_no_swap_in_the_kernel(self) -> None:
        (self.w.root / "proc/swaps").unlink()
        self.want("512")
        self.run_start()
        self.assertEqual(self.keys(), ("error:the kernel has no swap", "0"))
        self.want("0")
        self.run_start()
        self.assertEqual(self.keys(), ("off", "0"))

    def test_not_on_a_tmpfs(self) -> None:
        self.w.write("proc/mounts", "tmpfs /storage tmpfs rw 0 0\n")
        self.want("512")
        self.run_start()
        self.assertEqual(calls_of(self.w, "fallocate"), [])
        self.assertEqual(self.keys(), ("error:the data partition is not mounted", "0"))

    # CU-REVIEW-48: swapfile and swapfile.mb are in root/, root's folder in the config
    # folder, since D15swap makes them again while Nano runs and a link to a FIFO planted in
    # the config folder would block a noclobber create there. Links planted under both names
    # in root/ and at the old config-folder places (the size one naming this size, so the kept
    # file would have been turned on as it was) are not followed: fallocate, mkswap and
    # swapon get root's own new file, 0600, and the files the links named are untouched. The
    # run keys go through thimsy-prop, whose store replaces them atomically, never through a
    # temporary name of this script's in the props folder (2770, not sticky), where nano
    # could plant a link: the fake thimsy-prop writes the key file directly, so the calls
    # themselves are what is checked, and no temporary name is left in the folder.
    @needs_links
    def test_planted_links_are_not_followed(self) -> None:
        cfg = self.w.root / "storage/.config/thimsy"
        victim = self.w.root / "victim"
        write_lf(victim, "12345\n")     # a number: the fake df reads a swap file's length from it
        size_victim = self.w.root / "size-victim"
        write_lf(size_victim, "128\n")
        (cfg / "root").mkdir()
        os.symlink(str(victim), str(cfg / "root/swapfile"))
        os.symlink(str(size_victim), str(cfg / "root/swapfile.mb"))
        os.symlink(str(victim), str(cfg / "swapfile"))
        os.symlink(str(size_victim), str(cfg / "swapfile.mb"))
        self.want("512")        # room for 128, as in test_room_decides_the_size
        self.run_start()
        self.assertEqual(victim.read_text(encoding="utf-8"), "12345\n")
        self.assertEqual(size_victim.read_text(encoding="utf-8"), "128\n")
        self.assertTrue((cfg / "root/swapfile").is_file()
                        and not (cfg / "root/swapfile").is_symlink())
        self.assertEqual((cfg / "root/swapfile").stat().st_mode & 0o777, 0o600)
        self.assertTrue((cfg / "root/swapfile.mb").is_file()
                        and not (cfg / "root/swapfile.mb").is_symlink())
        self.assertEqual((cfg / "root/swapfile.mb").stat().st_mode & 0o777, 0o600)
        self.assertFalse((cfg / "swapfile").exists())
        self.assertFalse((cfg / "swapfile.mb").exists())
        self.assertEqual(self.w.read("storage/.config/thimsy/root/swapfile.mb").strip(), "128")
        self.assertEqual(calls_of(self.w, "fallocate"),
                         [["-l", str(128 * 1048576), "/storage/.config/thimsy/root/swapfile"]])
        self.assertEqual(calls_of(self.w, "mkswap"), [["/storage/.config/thimsy/root/swapfile"]])
        self.assertEqual(calls_of(self.w, "swapon"), [["/storage/.config/thimsy/root/swapfile"]])
        self.assertEqual(self.keys(), ("on", "128"))
        sets = calls_of(self.w, "thimsy-prop")
        self.assertIn(["set", "sys.thimsy.swap.state", "on"], sets)
        self.assertIn(["set", "sys.thimsy.swap.size_mb", "128"], sets)
        self.assertEqual([n for n in os.listdir(str(self.w.root / "run/thimsy/props"))
                          if n.startswith(".")], [])

    # A folder under the swap file's name and a FIFO under the size's, in root/ and at the
    # old config-folder places: neither is read or kept, and both root/ names are made
    # again as root's own files (a blocked read or create on a FIFO would time the test
    # out). At the old places the removal is never recursive, since this runs again
    # while Nano is up and a planted folder with a component swapped for a link could
    # walk root's rm out of the config folder: the FIFO is unlinked, the folder with
    # a file in it is left with a warning (S00base's old_names removes it before Nano at
    # the next boot: test_rcs.TestS00Base.test_roots_config_names_are_made_before_nano_runs).
    def test_a_planted_folder_and_fifo_are_made_again(self) -> None:
        if not hasattr(os, "mkfifo"):
            self.skipTest("no FIFOs here")
        cfg = self.w.root / "storage/.config/thimsy"
        (cfg / "root/swapfile" / "inside").mkdir(parents=True)
        os.mkfifo(str(cfg / "root/swapfile.mb"), 0o600)
        (cfg / "swapfile" / "inside").mkdir(parents=True)
        os.mkfifo(str(cfg / "swapfile.mb"), 0o600)
        self.want("512")
        self.run_start()
        self.assertTrue((cfg / "root/swapfile").is_file()
                        and not (cfg / "root/swapfile").is_symlink())
        self.assertTrue((cfg / "root/swapfile.mb").is_file()
                        and not (cfg / "root/swapfile.mb").is_symlink())
        self.assertEqual(self.keys(), ("on", "128"))
        self.assertTrue((cfg / "swapfile" / "inside").is_dir())
        self.assertFalse((cfg / "swapfile.mb").exists())
        self.assertIn("swapfile is a folder with files in it: left where it is",
                      self.w.boot_log())

    # root/ that is not root's own folder (a link here; only when S00base's config_names could
    # not make it) is never walked: remove's rm -rf in root/ runs only while root/ is root's
    # own, so neither a failure (the folder is refused) nor Virtual Memory off removes
    # anything behind the link.
    @needs_links
    def test_a_root_folder_that_is_a_link_is_not_removed_through(self) -> None:
        cfg = self.w.root / "storage/.config/thimsy"
        elsewhere = self.w.root / "elsewhere"
        (elsewhere / "swapfile" / "inside").mkdir(parents=True)
        write_lf(elsewhere / "swapfile.mb", "128\n")
        os.symlink(str(elsewhere), str(cfg / "root"))
        self.want("512")
        self.run_start()
        self.assertEqual(self.keys(), ("error:the swap folder is not root's own", "0"))
        self.assertEqual(calls_of(self.w, "fallocate"), [])
        self.assertTrue((elsewhere / "swapfile" / "inside").is_dir())
        self.assertEqual((elsewhere / "swapfile.mb").read_text(encoding="utf-8"), "128\n")
        self.want("0")
        self.run_start()
        self.assertEqual(self.keys(), ("off", "0"))
        self.assertTrue((elsewhere / "swapfile" / "inside").is_dir())
        self.assertEqual((elsewhere / "swapfile.mb").read_text(encoding="utf-8"), "128\n")

    def test_stop_turns_it_off_and_keeps_the_file(self) -> None:
        self.size_kb(4194304, 3000000)
        self.want("512")
        self.run_start()
        self.w.clear_calls()
        self.w.run(INITD + "/deferred/D15swap", "stop")
        self.assertEqual(calls_of(self.w, "swapoff"), [["/storage/.config/thimsy/root/swapfile"]])
        self.assertTrue((self.w.root / "storage/.config/thimsy/root/swapfile").exists())

    def test_a_kept_file_in_the_config_folder_is_not_adopted(self) -> None:
        # swapfile and swapfile.mb in the config folder itself are not moved
        # into root/, however root's they look: hard links nano planted to a
        # root:nano file there (persist.lock) pass thimsy_own_file, and
        # adopting that inode would swapon a file nano still holds. A new
        # file is made in root/; the planted names are dropped with the old
        # ones and the file they named keeps its contents and mode.
        cfg = self.w.root / "storage/.config/thimsy"
        write_lf(cfg / "persist.lock", "128\n")
        os.chmod(str(cfg / "persist.lock"), 0o660)
        os.link(str(cfg / "persist.lock"), str(cfg / "swapfile"))
        os.link(str(cfg / "persist.lock"), str(cfg / "swapfile.mb"))
        self.want("512")        # room for 128, as in test_room_decides_the_size
        self.run_start()
        self.assertEqual(calls_of(self.w, "fallocate"),
                         [["-l", str(128 * 1048576), "/storage/.config/thimsy/root/swapfile"]])
        self.assertEqual(calls_of(self.w, "swapon"), [["/storage/.config/thimsy/root/swapfile"]])
        self.assertEqual((cfg / "persist.lock").read_text(encoding="utf-8"), "128\n")
        self.assertEqual((cfg / "persist.lock").stat().st_mode & 0o777, 0o660)
        self.assertEqual((cfg / "persist.lock").stat().st_nlink, 1)
        self.assertFalse((cfg / "swapfile").exists())
        self.assertFalse((cfg / "swapfile.mb").exists())
        self.assertTrue((cfg / "root/swapfile").is_file())
        self.assertEqual(self.keys(), ("on", "128"))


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
