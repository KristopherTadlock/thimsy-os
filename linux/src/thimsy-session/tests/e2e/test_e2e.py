#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
"""thimsy-session end to end, on fake hardware (IMPLEMENTATION F.1, "Host E2E").

The real binary runs as `thimsy-session --root R --fake-hw --tooldir T` against a tree that stands
in for /sys, /dev, /run, /etc, /usr and /storage: sysfs block and input entries, disk images as
/dev nodes (a GPT per card, exFAT, FAT32 and ext4 superblocks), FIFOs for the input nodes and for
uevents, and programs in T (Nano, padd, the scraper, mount, umount, fsck, amixer, poweroff) that
only log their arguments. The tests send keys and uevents, write config-store keys, and check the
files the session writes (mem_sleep, state, brightness, volumes.json, the keys) and the commands it
ran. No root is needed.

Run by `make e2e` (THIMSY_SESSION_BIN names the binary). Python 3.8+, standard library only.
"""

from __future__ import annotations

import errno
import fcntl
import json
import os
import re
import shutil
import signal
import stat
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zlib

BIN = os.environ.get("THIMSY_SESSION_BIN", "")

BASIC_DATA = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"
LINUX_HOME = "933AC7E1-2EB4-4F13-B844-0E14E2AEF915"
LINUX_RESERVED = "8DA63339-0007-60C0-C436-083AC8230908"
LINUX_ROOT_ARM64 = "B921B045-1DF0-41C3-AF44-4C6F280D3FAE"

# OA-27: FAT's files look owned by nano, and group library may write them (VolumePolicy fatOwnerOptions).
FAT_OWNER = "uid=1000,gid=1003,fmask=0002,dmask=0002"
VFAT_OPTS = "utf8,shortname=mixed,dirsync,noatime,nodev,nosuid,noexec,flush," + FAT_OWNER
EXFAT_OPTS = "dirsync,noatime,nodev,nosuid,noexec," + FAT_OWNER
NTFS_OPTS = ("errors=remount-ro,windows_names,nocase,iocharset=utf8,dirsync,noatime,nodev,nosuid,noexec,nosymfollow," +
             FAT_OWNER)


# --- images ---------------------------------------------------------------------------------------

def guid_bytes(text: str) -> bytes:
    h = text.replace("-", "")
    b = bytes.fromhex(h)
    return b[3::-1] + b[5:3:-1] + b[7:5:-1] + b[8:]


def gpt_image(entries) -> bytes:
    """entries: list of (index, type, name)."""
    img = bytearray(64 * 512)
    struct.pack_into("<B", img, 446 + 4, 0xEE)
    struct.pack_into("<II", img, 446 + 8, 1, 0xFFFFFFFF)
    img[510:512] = b"\x55\xaa"
    arr = bytearray(128 * 128)
    for index, typ, name in entries:
        e = (index - 1) * 128
        arr[e:e + 16] = guid_bytes(typ)
        arr[e + 16:e + 32] = bytes([index]) * 16
        struct.pack_into("<QQ", arr, e + 32, 2048 * index, 2048 * index + 2047)
        n = name.encode("utf-16-le")
        arr[e + 56:e + 56 + len(n)] = n
    img[1024:1024 + len(arr)] = arr
    hdr = bytearray(92)
    hdr[0:8] = b"EFI PART"
    struct.pack_into("<IIIIQQQQ", hdr, 8, 0x00010000, 92, 0, 0, 1, 0, 34, 0)
    hdr[56:72] = b"\x01" * 16
    struct.pack_into("<QIII", hdr, 72, 2, 128, 128, zlib.crc32(bytes(arr)) & 0xFFFFFFFF)
    struct.pack_into("<I", hdr, 16, zlib.crc32(bytes(hdr)) & 0xFFFFFFFF)
    img[512:512 + 92] = hdr
    return bytes(img)


def exfat_image(serial: int, label: str, dirty: bool = False) -> bytes:
    img = bytearray(64 * 512 + 8 * 4096)
    img[0] = 0xEB
    img[3:11] = b"EXFAT   "
    struct.pack_into("<I", img, 88, 64)
    struct.pack_into("<I", img, 96, 4)
    struct.pack_into("<I", img, 100, serial)
    struct.pack_into("<H", img, 106, 0x0002 if dirty else 0)   # VolumeFlags: VolumeDirty
    img[108] = 9
    img[109] = 3
    img[510:512] = b"\x55\xaa"
    root = 64 * 512 + 2 * 4096
    img[root] = 0x81
    img[root + 32] = 0x83
    img[root + 33] = len(label)
    n = label.encode("utf-16-le")
    img[root + 34:root + 34 + len(n)] = n
    return bytes(img)


def fat32_image(serial: int, label: str) -> bytes:
    img = bytearray(1024 * 1024)
    img[0:3] = b"\xeb\x58\x90"
    img[3:11] = b"MSWIN4.1"
    struct.pack_into("<HBHBHHBH", img, 11, 512, 1, 32, 2, 0, 0, 0xF8, 0)
    struct.pack_into("<II", img, 32, 70000, 600)
    struct.pack_into("<I", img, 44, 2)
    img[66] = 0x29
    struct.pack_into("<I", img, 67, serial)
    img[71:82] = label.ljust(11).encode()
    img[82:90] = b"FAT32   "
    img[510:512] = b"\x55\xaa"
    struct.pack_into("<II", img, 32 * 512, 0x0FFFFFF8, 0x0FFFFFFF)  # FAT[1]: cleanly unmounted
    return bytes(img)


def ntfs_image(serial: int, label: str, dirty: bool = False) -> bytes:
    """512-byte sectors, 4 KiB clusters, 1 KiB records; an emptied journal (blkid_test has the others)."""
    img = bytearray(24 * 4096)
    img[0] = 0xEB
    img[3:11] = b"NTFS    "
    struct.pack_into("<HB", img, 11, 512, 8)
    struct.pack_into("<QQQ", img, 40, 24 * 8, 4, 12)
    img[64] = 0xF6
    img[68] = 1
    struct.pack_into("<Q", img, 72, serial)
    img[510:512] = b"\x55\xaa"

    def record(number: int, attrs: bytes) -> None:
        rec = bytearray(1024)
        rec[0:4] = b"FILE"
        struct.pack_into("<HH", rec, 4, 48, 3)
        struct.pack_into("<HHII", rec, 20, 56, 1, 56 + len(attrs) + 8, 1024)
        rec[56:56 + len(attrs)] = attrs
        struct.pack_into("<I", rec, 56 + len(attrs), 0xFFFFFFFF)
        rec[48:50] = rec[510:512] = rec[1022:1024] = b"\x07\x00"   # the block-end marks
        at = 4 * 4096 + number * 1024
        img[at:at + 1024] = rec

    def value(kind: int, data: bytes) -> bytes:
        length = (24 + len(data) + 7) // 8 * 8
        head = struct.pack("<IIBBHHHIHH", kind, length, 0, 0, 0, 0, 0, len(data), 24, 0)
        return (head + data).ljust(length, b"\0")

    record(3, value(0x60, label.encode("utf-16-le")) +
           value(0x70, struct.pack("<QBBH", 0, 3, 1, 0x0001 if dirty else 0)))
    log = struct.pack("<IIBBHHHQQHHIQQQ", 0x80, 72, 1, 0, 0, 0, 0, 0, 3, 64, 0, 0, 16384, 16384, 16384)
    record(2, log + b"\x11\x04\x10".ljust(8, b"\0"))
    img[16 * 4096:20 * 4096] = b"\xff" * (4 * 4096)
    return bytes(img)


def ext4_image() -> bytes:
    img = bytearray(4096)
    struct.pack_into("<HH", img, 1024 + 56, 0xEF53, 1)
    img[1024 + 104:1024 + 120] = bytes(range(0x10, 0x20))
    img[1024 + 120:1024 + 127] = b"storage"
    return bytes(img)


# --- the fake root --------------------------------------------------------------------------------

TOOL = """#!/bin/sh
echo "$(basename "$0") $*" >> "$THIMSY_ROOT/commands.log"
"""

LONG_RUNNING = TOOL + "exec sleep 1000\n"

# Nano also records the GPU pack's environment it was given (gpu.json's "env"), its sound card and,
# on a line of its own, the route mode (AUDIO-ROUTE's AudioCard module).
NANO = TOOL + 'echo "nano-env GALLIUM_DRIVER=${GALLIUM_DRIVER-unset} LIBGL_ALWAYS_SOFTWARE=${LIBGL_ALWAYS_SOFTWARE-unset} ALSA_CARD=${ALSA_CARD-unset}" ' + \
    '>> "$THIMSY_ROOT/commands.log"\n' + \
    'echo "nano-route THIMSY_AUDIO_ROUTE=${THIMSY_AUDIO_ROUTE-unset}" >> "$THIMSY_ROOT/commands.log"\n' + \
    'echo "nano-home $HOME $XDG_CACHE_HOME" >> "$THIMSY_ROOT/commands.log"\n' + \
    "exec sleep 1000\n"

# As thimsy-gpu-pack writes it for the swrast pack.
GPU_JSON = {"driver": "swrast", "env": {"GALLIUM_DRIVER": "softpipe", "LIBGL_ALWAYS_SOFTWARE": "1"}, "files": ["usr/lib/libEGL.so.1"]}

DEVICE_JSON = {
    "id": "anbernic-rg-arc-d",
    "family": "rk3566",
    "power": {"mem_sleep": "deep"},
    "pad": {"hotkey": {"button": "BTN_MODE", "quit_combo": ["BTN_MODE", "BTN_START"]}},
    "audio": {"card": "rk817_ext", "card_index": 1},
}


class Root:
    def __init__(self, base: str):
        self.base = base
        self.root = os.path.join(base, "root")
        self.tools = os.path.join(base, "tools")
        os.makedirs(self.root)
        os.makedirs(self.tools)

    def p(self, rel: str) -> str:
        return self.root + rel

    def write(self, rel: str, data, mode: int = 0o644) -> None:
        path = self.p(rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb" if isinstance(data, bytes) else "w") as f:
            f.write(data)
        os.chmod(path, mode)

    def read(self, rel: str, default: str = "") -> str:
        try:
            with open(self.p(rel)) as f:
                return f.read()
        except OSError:
            return default

    def link(self, rel: str, target: str) -> None:
        path = self.p(rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        os.symlink(target, path)

    def fifo(self, rel: str) -> None:
        path = self.p(rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        os.mkfifo(path, 0o600)

    def tool(self, name: str, body: str = TOOL) -> None:
        path = os.path.join(self.tools, name)
        with open(path, "w") as f:
            f.write(body)
        os.chmod(path, 0o755)

    # sysfs, as the kernel lays it out
    def disk(self, parent: str, name: str, mmc_type: str, parts) -> None:
        d = "/sys/devices/%s/block/%s" % (parent, name)
        self.write(d + "/dev", "179:0\n")
        self.write(d + "/size", "62333952\n")
        self.write(d + "/ro", "0\n")
        self.write(d + "/uevent", "MAJOR=179\nMINOR=0\nDEVNAME=%s\nDEVTYPE=disk\n" % name)
        self.write("/sys/devices/%s/type" % parent, mmc_type + "\n")
        self.link(d + "/device", "../..")
        self.link("/sys/class/block/" + name, self.p(d))
        for n, pname in parts:
            self.partition(parent, name, n, pname)

    def partition(self, parent: str, disk: str, n: int, pname: str) -> None:
        name = "%sp%d" % (disk, n)
        d = "/sys/devices/%s/block/%s/%s" % (parent, disk, name)
        self.write(d + "/dev", "179:%d\n" % n)
        self.write(d + "/partition", "%d\n" % n)
        self.write(d + "/size", "2048000\n")
        self.write(d + "/ro", "0\n")
        self.write(d + "/uevent", "DEVNAME=%s\nDEVTYPE=partition\nPARTN=%d\nPARTNAME=%s\n" % (name, n, pname))
        self.link("/sys/class/block/" + name, self.p(d))

    def input(self, node: str, name: str, key: str = "", sw: str = "") -> None:
        d = "/sys/class/input/%s/device" % node
        self.write(d + "/name", name + "\n")
        if key:
            self.write(d + "/capabilities/key", key + "\n")
        if sw:
            self.write(d + "/capabilities/sw", sw + "\n")
        self.fifo("/dev/input/" + node)

    # persist.props, as libthimsy's store writes it: sorted key=value lines, replaced atomically,
    # under the flock on persist.lock beside it. The session's own store does read-modify-writes
    # of the file under that lock (the volume mirror after an output change, a module's flags);
    # a test write takes the same lock so neither write loses the other's.
    PERSIST_DIR = "/storage/.config/thimsy"

    def _persist_locked(self, edit) -> None:
        d = self.p(self.PERSIST_DIR)
        lk = os.open(os.path.join(d, "persist.lock"), os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW, 0o600)
        try:
            fcntl.flock(lk, fcntl.LOCK_EX)
            text = edit(self.read(self.PERSIST_DIR + "/persist.props"))
            tmp = os.path.join(d, ".persist.props.test")
            with open(tmp, "w") as f:
                f.write(text)
            os.chmod(tmp, 0o600)
            os.rename(tmp, os.path.join(d, "persist.props"))
        finally:
            os.close(lk)   # releases the flock

    def persist_replace(self, text: str) -> None:
        """Replaces persist.props with text, under the store's lock."""
        self._persist_locked(lambda _old: text)

    def persist_edit(self, values: dict) -> None:
        """Sets the keys in values (an empty value removes the key), keeping the other keys there,
        in one read-modify-write under the store's lock."""
        def edit(old: str) -> str:
            keys = parse_persist(old)
            for k, v in values.items():
                if v:
                    keys[k] = v
                else:
                    keys.pop(k, None)
            return "".join("%s=%s\n" % kv for kv in sorted(keys.items()))
        self._persist_locked(edit)


def parse_persist(text: str) -> dict:
    out = {}
    for line in text.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            out[k] = v
    return out


EMMC = "platform/fe310000.mmc/mmc_host/mmc0/mmc0:0001"
SLOT1 = "platform/fe2b0000.mmc/mmc_host/mmc1/mmc1:aaaa"
SLOT2 = "platform/fe2c0000.mmc/mmc_host/mmc2/mmc2:bbbb"

CARD1_TABLE = [(1, LINUX_RESERVED, "uboot"), (2, LINUX_RESERVED, "boot"), (3, LINUX_ROOT_ARM64, "root"),
               (4, LINUX_HOME, "data")]


def build_root(base: str) -> Root:
    r = Root(base)
    # The eMMC with Android's userdata (basic data: never a drive), the boot card, a second card.
    r.disk(EMMC, "mmcblk0", "MMC", [(1, "userdata")])
    r.write("/sys/devices/%s/block/mmcblk0boot0/dev" % EMMC, "179:8\n")
    r.write("/sys/devices/%s/block/mmcblk0boot0/size" % EMMC, "8192\n")
    r.link("/sys/devices/%s/block/mmcblk0boot0/device" % EMMC, "../..")
    r.link("/sys/class/block/mmcblk0boot0", r.p("/sys/devices/%s/block/mmcblk0boot0" % EMMC))
    r.disk(SLOT1, "mmcblk1", "SD", [(1, "uboot"), (2, "boot"), (3, "root"), (4, "data")])
    r.disk(SLOT2, "mmcblk2", "SD", [(1, ""), (4, "data")])
    r.write("/dev/mmcblk0", gpt_image([(1, BASIC_DATA, "userdata")]))
    r.write("/dev/mmcblk0p1", exfat_image(0x0E3C0E3C, "EMMC"))
    r.write("/dev/mmcblk0boot0", b"\0" * 4096)
    r.write("/dev/mmcblk1", gpt_image(CARD1_TABLE))
    for n in (1, 2, 3):
        r.write("/dev/mmcblk1p%d" % n, b"\0" * 4096)
    r.write("/dev/mmcblk1p4", ext4_image())
    r.write("/dev/mmcblk2", gpt_image([(1, BASIC_DATA, ""), (4, LINUX_HOME, "data")]))
    r.write("/dev/mmcblk2p1", fat32_image(0x1234ABCD, "CARD2"))
    r.write("/dev/mmcblk2p4", ext4_image())
    r.write("/dev/kmsg", "")
    r.write("/dev/null", "")

    r.write("/sys/power/state", "freeze mem\n")
    r.write("/sys/power/mem_sleep", "[s2idle] deep\n")
    r.write("/sys/class/backlight/backlight/brightness", "100\n")
    r.write("/sys/class/backlight/backlight/max_brightness", "255\n")
    # KEY_POWER (116) and the volume keys (114, 115) sit in the second 64-bit word.
    r.input("event0", "rk805 pwrkey", key="10000000000000 0")
    r.input("event1", "gpio-keys-vol", key="c000000000000 0")
    r.input("event2", "lid-switch", sw="1")
    r.input("event3", "Thimsy Gamepad", key="7fff000000000000 0 0 0 0")

    r.write("/run/thimsy/bootdisk",
            "BOOT_DISK=mmcblk1\nROOT_PART=mmcblk1p3\nDATA_PART=mmcblk1p4\nBOOT_HOW=mountinfo\nBOOT_EMMC=0\n")
    r.write("/run/thimsy/family", "rk3566\n")
    os.makedirs(r.p("/run/thimsy/props/ro"), exist_ok=True)
    os.makedirs(r.p("/storage/.config/thimsy"), exist_ok=True)
    os.makedirs(r.p("/storage/.config/thimsy/root"), mode=0o700, exist_ok=True)   # root's own (S00base)
    # The Wi-Fi network's proxy (NET-WIFI writes it): the scraper is started with it (CU-W40-D15-1).
    r.write("/storage/.config/thimsy/persist.props", "persist.thimsy.net.proxy=proxy.lan:3128\n", 0o600)
    r.write("/usr/share/thimsy/device.json", json.dumps(DEVICE_JSON))
    r.write("/usr/share/thimsy/gpu.json", json.dumps(GPU_JSON, indent=1))
    r.write("/usr/share/thimsy/family/rk3566/hook", TOOL.replace("$(basename \"$0\")", "hook"), 0o755)
    r.write("/etc/init.d/rcD", TOOL.replace("$(basename \"$0\")", "rcD"), 0o755)
    r.write("/etc/init.d/deferred/D30net", TOOL.replace("$(basename \"$0\")", "D30net"), 0o755)

    for name in ("mount", "umount", "fsck.exfat", "fsck.fat", "e2fsck", "amixer", "poweroff", "reboot"):
        r.tool(name)
    r.tool("thimsy-nano", NANO)
    r.tool("thimsy-padd", LONG_RUNNING)
    # The scraper records the service state Nano would read while it runs (init.svc.gammaos-nano-scrape).
    # It waits for the service state the session publishes after forking it (running while it
    # runs), then records what it found: no fixed delay for the session to get there first.
    # Bounded, so a session that never publishes it fails the assertion instead of hanging.
    r.tool("thimsy-nano-scrape", TOOL +
           'i=0; while [ "$(cat "$THIMSY_ROOT/run/thimsy/props/init.svc.gammaos-nano-scrape" 2>/dev/null)" != running ] '
           '&& [ $i -lt 600 ]; do i=$((i + 1)); sleep 0.05; done\n' +
           'echo "scrape-svc $(cat "$THIMSY_ROOT/run/thimsy/props/init.svc.gammaos-nano-scrape" 2>/dev/null)" '
           '>> "$THIMSY_ROOT/commands.log"\n'
           'echo "scrape-home $HOME $XDG_CACHE_HOME" >> "$THIMSY_ROOT/commands.log"\n'
           'echo "scrape-proxy $http_proxy $https_proxy $no_proxy" >> "$THIMSY_ROOT/commands.log"\n')
    return r


# --- driving the session --------------------------------------------------------------------------

def wait_for(pred, timeout: float = 30.0, what: str = "condition"):
    """Wait for an event, however long the machine takes to deliver it. The timeout is only the
    failure bound, never the synchronisation: under load a condition that is coming may take
    far longer than it does on an idle machine, so the bound is generous and the polling backs
    off instead of rereading the log files every 20 ms and adding to the load."""
    end = time.monotonic() + timeout
    delay = 0.005
    while True:
        v = pred()
        if v:
            return v
        if time.monotonic() > end:
            raise AssertionError("timed out waiting for " + what + SessionCase.report())
        time.sleep(delay)
        delay = min(delay * 2, 0.1)


def sleep_until(deadline: float) -> None:
    """The few waits that really are for time to pass (a product timing window, such as the
    1 s in which a wake's own Power press is ignored), anchored at the moment the event that
    started the window was observed, so load before that observation cannot shorten them."""
    delay = deadline - time.monotonic()
    if delay > 0:
        time.sleep(delay)


# What the session, and through it every child, gets of the caller's environment. A proxy, a sound
# card or a THIMSY_ variable of the machine running the tests would otherwise stand in for one the
# session failed to set.
ENV_KEPT = ("PATH", "HOME", "TMPDIR", "LANG", "LC_ALL", "LD_LIBRARY_PATH", "ASAN_OPTIONS", "LSAN_OPTIONS",
            "UBSAN_OPTIONS")


def kill_leftovers(root: str) -> None:
    """Ends every process a session of this root left running (padd outlives it, as do the other
    stand-ins it does not stop). They are found by the THIMSY_ROOT the session gives each child, a
    folder of this test alone, and never by a pid file: one that is empty, or names a pid used again,
    would aim the kill at the test runner's own group or at a stranger."""
    mark = ("THIMSY_ROOT=" + root).encode()
    for _ in range(100):
        left = []
        for name in os.listdir("/proc"):
            if not name.isdigit():
                continue
            try:
                with open("/proc/%s/environ" % name, "rb") as f:
                    if mark in f.read().split(b"\0"):
                        left.append(int(name))
            except OSError:
                pass   # gone meanwhile, or another user's
        if not left:   # one that has died shows no environment any more
            return
        for pid in left:
            try:
                os.kill(pid, signal.SIGKILL)
            except OSError:
                pass
        time.sleep(0.02)


class SessionCase(unittest.TestCase):
    proc = None
    tmp = None
    r = None
    stderr = None
    running = None   # the class whose session runs now

    @staticmethod
    def report() -> str:
        """What the running session did, for a wait that timed out: its log, the tools it ran, and
        the last request with its answer. A fault seen once on a runner is read from this."""
        case = SessionCase.running
        if case is None:
            return ""
        out = ["", "--- %s: the session %s" % (
            case.__name__, "runs" if case.proc.poll() is None else "exited %s" % case.proc.returncode)]
        for key in ("sys.thimsy.session.request", "sys.thimsy.session.done"):
            out.append("%s=%s" % (key, case.r.read("/run/thimsy/props/" + key)))
        for name in ("/run/thimsy/log/session.log", "/commands.log"):
            lines = case.r.read(name).splitlines()
            out.append("--- %s (the last %d of %d lines)" % (name, min(len(lines), 150), len(lines)))
            out += lines[-150:]
        return "\n".join(out + ["---"])

    @classmethod
    def prepare(cls, r: Root) -> None:
        pass

    @classmethod
    def setUpClass(cls) -> None:
        if not BIN:
            raise unittest.SkipTest("THIMSY_SESSION_BIN is not set (run through make e2e)")
        cls.tmp = tempfile.TemporaryDirectory(prefix="thimsy-session-e2e-")
        cls.addClassCleanup(cls.clean_up)   # also when the lines below raise: no tearDownClass then
        cls.r = build_root(cls.tmp.name)
        cls.prepare(cls.r)
        env = {k: v for k, v in os.environ.items() if k in ENV_KEPT}
        cls.stderr = open(os.path.join(cls.tmp.name, "stderr.log"), "w")
        cls.proc = subprocess.Popen([BIN, "--root", cls.r.root, "--fake-hw", "--tooldir", cls.r.tools],
                                    stdin=subprocess.DEVNULL, stdout=cls.stderr, stderr=cls.stderr, env=env)
        SessionCase.running = cls
        wait_for(lambda: "thimsy-session: started" in cls.r.read("/dev/kmsg") or cls.proc.poll() is not None,
                 what="start")
        if cls.proc.poll() is not None:
            raise AssertionError("thimsy-session exited at start:\n" + cls.r.read("/run/thimsy/log/session.log"))

    @classmethod
    def tearDownClass(cls) -> None:
        """Stops the session as init does, and fails the class when it had died before, does not
        stop, ends with an error or left a sanitizer report. clean_up runs after this."""
        SessionCase.running = None
        if not cls.proc:
            return
        ended = cls.proc.poll()
        trouble = "" if ended is None else "had ended before the tests did (%d)" % ended
        if ended is None:
            cls.proc.send_signal(signal.SIGTERM)
            try:
                code = cls.proc.wait(timeout=30)
                if code != 0:
                    trouble = "ended with %d after SIGTERM" % code
            except subprocess.TimeoutExpired:
                cls.proc.kill()
                cls.proc.wait()
                trouble = "did not stop within 30 s of SIGTERM"
        # Sanitizer reports land on stderr.
        with open(os.path.join(cls.tmp.name, "stderr.log"), errors="replace") as f:
            err = f.read()
        if "ERROR: AddressSanitizer" in err or "runtime error" in err or "LeakSanitizer" in err:
            sys.stderr.write(err)
            raise AssertionError("sanitizer report from thimsy-session")
        if trouble:
            sys.stderr.write(err)
            raise AssertionError("thimsy-session %s; its log ends:\n%s" % (
                trouble, "\n".join(cls.r.read("/run/thimsy/log/session.log").splitlines()[-20:])))

    @classmethod
    def clean_up(cls) -> None:
        if cls.proc and cls.proc.poll() is None:   # only when setUpClass failed
            cls.proc.kill()
            cls.proc.wait()
        if cls.r:
            kill_leftovers(cls.r.root)
        if cls.stderr:
            cls.stderr.close()
        cls.tmp.cleanup()

    # helpers
    def commands(self):
        return self.r.read("/commands.log").splitlines()

    def ran(self, prefix: str):
        return [c for c in self.commands() if c.startswith(prefix)]

    def log(self) -> str:
        return self.r.read("/run/thimsy/log/session.log")

    def logs(self, text: str) -> None:
        """The session logs `text`. For a line about a key: the session writes the key first and the
        line after it, so a test that has just seen the key may read the log between the two."""
        wait_for(lambda: text in self.log(), what="the log line: " + text)

    def prop(self, key: str) -> str:
        return self.r.read("/run/thimsy/props/" + key)

    def set_prop(self, key: str, value: str) -> None:
        d = self.r.p("/run/thimsy/props")
        tmp = os.path.join(d, ".%s.tmp.test" % key)
        with open(tmp, "w") as f:
            f.write(value)
        os.rename(tmp, os.path.join(d, key))

    def keys(self, node: str, text: str) -> None:
        fd = os.open(self.r.p("/dev/input/" + node), os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, text.encode())
        os.close(fd)

    def uevent(self, action: str, name: str, devtype: str, extra: str = "") -> None:
        msg = "%s@/devices/fake/%s\nACTION=%s\nSUBSYSTEM=block\nDEVNAME=%s\nDEVTYPE=%s\n%s\n" % (
            action, name, action, name, devtype, extra)
        fd = os.open(self.r.p("/run/fake-hw/uevent"), os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, msg.encode())
        os.close(fd)

    def volumes(self):
        text = self.r.read("/run/thimsy/volumes.json")
        return json.loads(text) if text else None

    def volume(self, vid: str):
        v = self.volumes()
        for x in (v or {}).get("volumes", []):
            if x["id"] == vid:
                return x
        return None

    # Counts of what the session itself logged as it acted, in the same turn that decided it.
    # commands.log is written by the fake tools, so a count there also waits for a child to be
    # scheduled: exact counts (above all "it did not start again") read these instead.
    def nano_starts(self) -> int:
        return self.log().count("nano started (")

    def nano_exits(self) -> int:
        return self.log().count("nano exited (")

    def deferred_starts(self) -> int:
        return self.log().count("deferred services starting")

    def logged_at(self, text: str) -> float:
        """The session's own clock (seconds) on the first log line holding text."""
        return float([x for x in self.log().splitlines() if text in x][0].split(" ", 1)[0])

    _barrier_seq = 900000

    def sync(self) -> None:
        """Prove the session has processed everything queued before this call, and has ticked
        since: three barrier requests (ejecting a volume that does not exist changes nothing),
        each answered in turn. The first may be read in a batch epoll returned before the event
        under test was there. The next batch holds that event, but the second request can be
        read in it too, before the event's own descriptor. The third is only read on a later
        turn of the loop, after that batch and a tick, so by its answer the event has been
        handled and any restart it made due has been spawned.
        This is what a negative assertion ("nothing happened") waits for, never a sleep."""
        for _ in range(3):
            SessionCase._barrier_seq += 1
            seq = SessionCase._barrier_seq
            self.set_prop("sys.thimsy.session.request", "%d:eject:FFFF-FFFF" % seq)
            wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("%d:error:" % seq)
                     or self.proc.poll() is not None,
                     what="the session to answer a barrier request")
            if not self.prop("sys.thimsy.session.done").startswith("%d:error:" % seq):
                raise AssertionError("thimsy-session exited before answering a barrier:\n" + self.log())

    def uevent_barrier(self) -> None:
        """The same proof on the uevent channel alone: a removal of a device that does not
        exist, sent after the uevents under test, is logged only once they have all been
        handled in order (mounts among them run to completion inside their handling)."""
        before = self.log().count("removed mmcblk9")
        self.uevent("remove", "mmcblk9", "disk")
        wait_for(lambda: self.log().count("removed mmcblk9") > before or self.proc.poll() is not None,
                 what="the uevent barrier")
        if self.log().count("removed mmcblk9") <= before:
            raise AssertionError("thimsy-session exited before the uevent barrier:\n" + self.log())


class BootDrivesKeysAndRequests(SessionCase):
    """One session from boot: the steps run in order (their names sort that way)."""

    def test_01_nano_starts_in_its_jail_and_padd_is_started(self):
        wait_for(lambda: self.ran("thimsy-nano"), what="Nano")
        wait_for(lambda: self.ran("thimsy-padd"), what="padd")
        self.assertEqual(self.r.read("/run/thimsy/session/jail.plan").split(),
                         ["/dev/mmcblk0", "/dev/mmcblk0boot0", "/dev/mmcblk0p1"])
        # Android's USB-C role flipper must not find a port (NanoJail.h, audit defect 4).
        self.assertEqual(self.r.read("/run/thimsy/session/jail.dirs").split(), ["/sys/class/typec", "/sys/kernel/config"])
        self.assertIn("thimsy-session: nano started", self.r.read("/dev/kmsg"))
        v = self.volumes()
        self.assertEqual(v, {"version": 1, "volumes": []})
        self.assertGreaterEqual(int(self.prop("sys.thimsy.volumes.serial")), 1)
        self.assertTrue(os.path.exists(self.r.p("/run/thimsy/nano.pid")))
        self.assertTrue(os.path.exists(self.r.p("/run/thimsy/padd.pid")))

    def test_01b_nano_gets_the_gpu_environment(self):
        wait_for(lambda: self.ran("nano-env"), what="Nano's environment")
        # and the card /etc/alsa/conf.d/10-thimsy-default.conf mixes on: device.json's audio.card_index
        self.assertEqual(self.ran("nano-env"), ["nano-env GALLIUM_DRIVER=softpipe LIBGL_ALWAYS_SOFTWARE=1 ALSA_CARD=1"])
        self.assertIn("GPU environment for Nano: GALLIUM_DRIVER=softpipe LIBGL_ALWAYS_SOFTWARE=1", self.log())

    def test_01ba_nanos_home_is_storage(self):
        # Init's HOME is "/", read-only: Mesa kept no shader cache and "~" was "//".
        wait_for(lambda: self.ran("nano-home"), what="Nano's home")
        self.assertEqual(self.ran("nano-home")[0],
                         "nano-home %s %s" % (self.r.p("/storage"), self.r.p("/storage/.cache/thimsy")))

    def test_01c_dev_nano_links_the_heartbeat_folder(self):
        # overlay.md 8.1 (D13c): the overlay's heartbeat keeps Android's /dev/nano path.
        self.assertEqual(os.readlink(self.r.p("/dev/nano")), "/run/thimsy/nano")
        self.assertTrue(os.path.isdir(self.r.p("/run/thimsy/nano")))

    def test_02_first_frame_runs_the_deferred_services_once(self):
        self.assertEqual(self.ran("rcD"), [])
        self.set_prop("sys.thimsy.nano.first_frame", "1")
        wait_for(lambda: self.ran("rcD start"), what="rcD start")
        self.set_prop("sys.thimsy.nano.first_frame", "1")
        self.sync()   # the second first frame handled: the deferred services still ran once
        self.assertEqual(self.deferred_starts(), 1)
        self.assertEqual(self.ran("rcD"), ["rcD start"])
        # By the first frame, and not by the fallback 30 s after Nano's start (Supervisor.h).
        self.assertLess(self.logged_at("deferred services starting") - self.logged_at("nano started ("), 29.5)
        self.assertTrue(os.path.exists(self.r.p("/run/thimsy/session/deferred-started")))
        # Nano's control keys set sys.boot_completed at its first frame (G9-11); the session never.
        self.assertFalse(os.path.exists(self.r.p("/run/thimsy/props/sys.boot_completed")))

    def test_03_coldplug_mounts_only_the_second_cards_data_drive(self):
        for name, devtype in (("mmcblk0", "disk"), ("mmcblk0p1", "partition"), ("mmcblk0boot0", "disk"),
                              ("mmcblk1", "disk"), ("mmcblk1p1", "partition"), ("mmcblk1p2", "partition"),
                              ("mmcblk1p3", "partition"), ("mmcblk1p4", "partition"), ("mmcblk2", "disk"),
                              ("mmcblk2p1", "partition"), ("mmcblk2p4", "partition")):
            self.uevent("add", name, devtype)
        wait_for(lambda: self.ran("mount "), what="a mount")
        self.uevent_barrier()   # every coldplug uevent handled, not just the one that mounted
        mounts = self.ran("mount ")
        self.assertEqual(mounts, ["mount -t vfat -o %s %s %s" % (VFAT_OPTS, self.r.p("/dev/mmcblk2p1"),
                                                                 self.r.p("/storage/1234-ABCD"))])
        self.assertNotIn("checking ", self.log())  # no check was even started
        self.assertEqual(self.ran("fsck"), [])  # a clean FAT card is not checked
        self.assertEqual(self.ran("e2fsck"), [])
        v = self.volumes()["volumes"]
        self.assertEqual(len(v), 1)
        self.assertEqual(v[0]["id"], "1234-ABCD")
        self.assertEqual(v[0]["state"], "mounted")
        self.assertEqual(v[0]["label"], "CARD2")
        self.assertEqual(v[0]["kind"], "sd")
        self.assertFalse(v[0]["boot_disk"])
        self.assertEqual(os.readlink(self.r.p("/run/thimsy/media_rw/1234-ABCD")), "/storage/1234-ABCD")
        self.assertTrue(os.path.isdir(self.r.p("/storage/1234-ABCD")))
        self.assertIn("eMMC", self.log())

    def test_04_the_games_partition_is_used_once_it_is_basic_data(self):
        r = self.r
        # D60firstboot: entry 5 made, typed Linux reserved; the kernel adds the partition.
        r.write("/dev/mmcblk1", gpt_image(CARD1_TABLE + [(5, LINUX_RESERVED, "games")]))
        r.write("/dev/mmcblk1p5", exfat_image(0x9602C755, "THIMSY"))
        r.partition(SLOT1, "mmcblk1", 5, "games")
        self.uevent("add", "mmcblk1p5", "partition", "PARTN=5\nPARTNAME=games\n")
        self.uevent_barrier()   # the add handled (and refused: reserved), before judging it
        self.assertNotIn("checking mmcblk1p5", self.log())
        self.assertEqual(self.ran("fsck.exfat"), [])
        self.assertIsNone(self.volume("9602-C755"))
        # Formatted and retyped basic data; D60firstboot writes "change". Marked as not cleanly
        # unmounted here, so it is checked first (OA-13).
        r.write("/dev/mmcblk1p5", exfat_image(0x9602C755, "THIMSY", dirty=True))
        r.write("/dev/mmcblk1", gpt_image(CARD1_TABLE + [(5, BASIC_DATA, "games")]))
        self.uevent("change", "mmcblk1p5", "partition", "PARTN=5\nPARTNAME=games\n")
        wait_for(lambda: (self.volume("9602-C755") or {}).get("state") == "mounted", what="games mounted")
        self.assertEqual(self.ran("fsck.exfat"), ["fsck.exfat -p " + r.p("/dev/mmcblk1p5")])
        self.assertIn("mount -t exfat -o %s %s %s" % (EXFAT_OPTS, r.p("/dev/mmcblk1p5"), r.p("/storage/9602-C755")),
                      self.commands())
        g = self.volume("9602-C755")
        self.assertTrue(g["boot_disk"])
        self.assertEqual(g["label"], "THIMSY")
        self.assertEqual(g["partition"], 5)

    def test_05_a_short_power_press_sleeps_and_wakes(self):
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake")
        self.assertEqual(self.r.read("/sys/power/mem_sleep"), "deep")
        self.assertEqual(self.r.read("/sys/power/state"), "mem")
        self.assertEqual(self.r.read("/sys/class/backlight/backlight/brightness").strip(), "100")
        log = self.log()
        self.assertIn("sleep: backlight off", log)
        self.assertIn("wake: backlight restore", log)
        # The press is answered at once: the steps after it take seconds.
        steps = [l.split("sleep: ", 1)[1] for l in log.splitlines() if " sleep: " in l]
        self.assertEqual(steps[:2], ["set sys.thimsy.power.state=sleeping", "backlight off"])
        self.assertIn("hook sleep-pre", self.commands())
        self.assertIn("hook sleep-post", self.commands())
        self.assertEqual(self.ran("D30net"), [])  # Wi-Fi was off

    def test_06_closing_the_lid_during_a_game_stops_and_continues_it(self):
        self.r.write("/run/wpa_supplicant.pid", "999999\n")
        game = subprocess.Popen(["sleep", "60"], start_new_session=True)
        try:
            self.set_prop("sys.thimsy.game.pid", str(game.pid))
            before = self.log().count("sleep: suspend")
            self.keys("event2", "SW_LID 1\n")
            wait_for(lambda: self.log().count("sleep: suspend") > before, what="the lid's sleep")
            wait_for(lambda: "wake: set sys.thimsy.power.state=awake" in self.log().split("sleep: suspend")[-1],
                     what="the wake")
            log = self.log()
            self.assertIn("sleep: signal group %d STOP" % game.pid, log)
            self.assertIn("wake: signal group %d CONT" % game.pid, log)
            stop = log.rindex("sleep: signal group %d STOP" % game.pid)
            self.assertLess(stop, log.rindex("sleep: suspend /sys/power/state mem"))
            self.assertIn("D30net stop", self.commands())
            self.assertIn("D30net follow", self.commands())
            self.assertIsNone(game.poll())
            with open("/proc/%d/stat" % game.pid) as f:
                self.assertNotEqual(f.read().split(") ")[1][0], "T")  # running, not stopped
            self.keys("event2", "SW_LID 0\n")

            # The quit-game request ends the game (the MODE + Start combo went with STAGE-2: padd's
            # 3 s hold quits now, W40-D1).
            self.set_prop("sys.thimsy.session.request", "60:quit-game")
            game.wait(timeout=30)
        finally:
            if game.poll() is None:
                game.kill()
                game.wait()
            os.unlink(self.r.p("/run/wpa_supplicant.pid"))

    def test_07_volume_keys(self):
        self.keys("event1", "KEY_VOLUMEUP 1\nKEY_VOLUMEUP 0\n")
        wait_for(lambda: self.prop("sys.thimsy.hud.volume") == "65", what="hud volume")
        wait_for(lambda: self.ran("amixer"), what="amixer")
        self.assertEqual(self.ran("amixer"), ["amixer -q -c 1 -M sset Master playback 65%"])
        wait_for(lambda: "persist.thimsy.audio.volume=65" in self.r.read("/storage/.config/thimsy/persist.props"),
                 what="persisted volume")

    def test_08_a_long_power_press_goes_to_nano(self):
        # PhoneWindowManager's 0.5 s (parity plan item 5): a 600 ms hold is the long press, and
        # a 300 ms press still sleeps.
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 600\n")
        wait_for(lambda: self.prop("sys.thimsy.key.power_long") == "1", what="long press")
        self.assertNotIn("poweroff requested", self.r.read("/dev/kmsg"))
        before = self.log().count("sleep: suspend")
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 300\n")
        wait_for(lambda: self.log().count("sleep: suspend") > before, what="the short press's sleep")
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake")

    def test_09_requests(self):
        self.set_prop("sys.thimsy.session.request", "1:brightness:50")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "1:ok", what="brightness done")
        self.assertEqual(self.r.read("/sys/class/backlight/backlight/brightness"), "128")

        self.set_prop("sys.thimsy.session.request", "2:eject:1234-ABCD")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "2:ok", what="eject done")
        self.assertIn("umount " + self.r.p("/storage/1234-ABCD"), self.commands())
        self.assertEqual(self.volume("1234-ABCD")["state"], "ejected")
        self.assertFalse(os.path.lexists(self.r.p("/run/thimsy/media_rw/1234-ABCD")))

        self.set_prop("sys.thimsy.session.request", "3:eject:FFFF-FFFF")
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("3:error:"), what="eject error")
        self.set_prop("sys.thimsy.session.request", "4:dance")
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("4:error:unknown"), what="bad verb")

        self.set_prop("sys.gammaos.nano.scrape_run", "token-1")
        wait_for(lambda: self.ran("thimsy-nano-scrape"), what="scraper")
        # The session keeps Android init's service state for Nano: running while it runs, then stopped.
        wait_for(lambda: self.ran("scrape-svc"), what="the scraper's state check")
        self.assertEqual(self.ran("scrape-svc"), ["scrape-svc running"])
        # The network's proxy, from persist.thimsy.net.proxy as NanoProxyKey.h reads it.
        wait_for(lambda: self.ran("scrape-proxy"), what="the scraper's proxy")
        self.assertEqual(self.ran("scrape-proxy"),
                         ["scrape-proxy http://proxy.lan:3128 http://proxy.lan:3128 localhost,127.0.0.1,::1"])
        self.assertEqual(self.ran("scrape-home"),
                         ["scrape-home %s %s" % (self.r.p("/storage"), self.r.p("/storage/.cache/thimsy"))])
        wait_for(lambda: self.prop("init.svc.gammaos-nano-scrape") == "stopped", what="scraper stopped")

    def test_09b_a_number_seen_again_after_an_unnumbered_request_is_a_new_request(self):
        # Nano numbers from the key's value, so after padd's unnumbered request its next one has a
        # number the session has handled already.
        self.set_prop("sys.thimsy.session.request", "5:brightness:40")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "5:ok", what="brightness 40 done")
        self.assertEqual(self.r.read("/sys/class/backlight/backlight/brightness"), "102")
        self.set_prop("sys.thimsy.session.request", "quit-game")
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("quit-game:"), what="quit-game answered")
        self.set_prop("sys.thimsy.session.request", "5:brightness:60")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "5:ok", what="brightness 60 done")
        self.assertEqual(self.r.read("/sys/class/backlight/backlight/brightness"), "153")
        # The same text again, as Nano writes it after a second unnumbered request.
        self.set_prop("sys.thimsy.session.request", "quit-game")
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("quit-game:"), what="quit-game answered")
        self.set_prop("sys.thimsy.session.request", "5:brightness:60")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "5:ok", what="brightness 60 done again")

    def test_09c_requests_that_waited_together_are_all_carried_out(self):
        # Nano keeps what the session has not read yet in front of its next request (ControlKeys.cpp).
        self.set_prop("sys.thimsy.session.request", "90:brightness:40\n91:volume:30")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "91:ok", what="both done")
        self.assertEqual(self.r.read("/sys/class/backlight/backlight/brightness"), "102")
        self.assertEqual(self.prop("sys.thimsy.session.taken"), "91")
        # A line read before is not carried out again.
        self.r.write("/sys/class/backlight/backlight/brightness", "7")
        self.set_prop("sys.thimsy.session.request", "90:brightness:40\n92:volume:35")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "92:ok", what="the new one done")
        self.assertEqual(self.r.read("/sys/class/backlight/backlight/brightness"), "7")

    def test_10_a_card_pulled_while_mounted_is_detached(self):
        self.uevent("remove", "mmcblk1p5", "partition")
        wait_for(lambda: self.volume("9602-C755") is None, what="volume gone")
        self.assertIn("umount -l " + self.r.p("/storage/9602-C755"), self.commands())
        self.assertFalse(os.path.lexists(self.r.p("/run/thimsy/media_rw/9602-C755")))

    def test_11_padd_is_started_again_when_it_dies(self):
        pid = int(self.r.read("/run/thimsy/padd.pid").strip())
        self.assertGreater(pid, 1)
        os.kill(pid, signal.SIGKILL)
        wait_for(lambda: len(self.ran("thimsy-padd")) == 2, what="padd restart")
        self.assertNotEqual(int(self.r.read("/run/thimsy/padd.pid").strip()), pid)

    def test_12_shutdown_through_sys_powerctl(self):
        os.makedirs(self.r.p("/run/thimsy/boot"), exist_ok=True)   # rcS's
        self.set_prop("sys.powerctl", "shutdown,userrequested")
        wait_for(lambda: self.ran("poweroff"), what="poweroff")
        self.assertIn("thimsy-session: poweroff requested", self.r.read("/dev/kmsg"))
        self.assertRegex(self.r.read("/run/thimsy/boot/shutdown"), r"^poweroff \d+\.\d\d \d+\.\d\d\n$")   # rcK's


class CardWithAnOldTable(SessionCase):
    """A card another system's MBR image was written over, with the partitions of the GPT before it still
    shown by the kernel (REFACTORING-197): none is mounted, and Nano's banner says why, once."""

    SLOT3 = "platform/fe000000.mmc/mmc_host/mmc3/mmc3:dddd"

    @classmethod
    def prepare(cls, r: Root) -> None:
        mbr = bytearray(64 * 512)
        mbr[446 + 4] = 0x0C
        struct.pack_into("<II", mbr, 446 + 8, 8192, 100000)
        mbr[510:512] = b"\x55\xaa"
        r.disk(cls.SLOT3, "mmcblk3", "SD", [(5, "data"), (6, "games")])
        r.write("/dev/mmcblk3", bytes(mbr))
        r.write("/dev/mmcblk3p6", exfat_image(0x9602C755, "THIMSY"))

    def test_nano_is_told_once(self):
        for name in ("mmcblk3p5", "mmcblk3p6"):
            self.uevent("add", name, "partition")
        wait_for(lambda: self.prop("sys.gammaos.prompt.toast") == "1", what="the notice")
        toast = json.loads(self.r.read("/storage/.config/thimsy/data/system/nano_prompt/toast.json"))
        self.assertEqual(toast, {"v": 1, "gen": 1, "kind": "notice", "key": "wrong_table", "arg": "",
                                 "duration_ms": 10000})
        self.assertEqual(self.volumes()["wrong_table"], ["mmcblk3"])
        self.assertEqual(self.volumes()["volumes"], [])
        self.assertEqual(self.ran("mount "), [])
        for name in ("mmcblk3p5", "mmcblk3p6"):
            self.uevent("remove", name, "partition")
        wait_for(lambda: "wrong_table" not in self.volumes(), what="the card forgotten")
        # No Nano has shown it (the fake one does not): the next home must not.
        wait_for(lambda: self.prop("sys.gammaos.prompt.toast") == "1|hide", what="the notice taken back")


class NtfsDrives(SessionCase):
    """Cards and drives from a Windows computer (CU-DRIVERS-4): the driver is loaded for the first one, a clean one
    can be written, and of one that cannot Nano's banner says why, once. BitLocker's are left alone."""

    SLOT3 = "platform/fe000000.mmc/mmc_host/mmc3/mmc3:eeee"
    CLEAN, DIRTY, ASLEEP = "01D7A5B2C3E4F506", "02D7A5B2C3E4F506", "03D7A5B2C3E4F506"

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.tool("modprobe", TOOL + 'mkdir -p "$THIMSY_ROOT/proc"; '
                                  'printf "nodev\\tsysfs\\n\\tntfs\\n" > "$THIMSY_ROOT/proc/filesystems"\n')
        r.disk(cls.SLOT3, "mmcblk3", "SD", [])
        r.write("/dev/mmcblk3", gpt_image([(n, BASIC_DATA, "") for n in (1, 2, 3, 4)]))
        r.write("/dev/mmcblk3p1", ntfs_image(int(cls.CLEAN, 16), "GAMES"))
        r.write("/dev/mmcblk3p2", ntfs_image(int(cls.DIRTY, 16), "OLD PC", dirty=True))
        r.write("/dev/mmcblk3p3", ntfs_image(int(cls.ASLEEP, 16), "WINDOWS"))
        locked = bytearray(ntfs_image(int(cls.CLEAN, 16), "LOCKED"))
        locked[3:11] = b"-FVE-FS-"
        r.write("/dev/mmcblk3p4", bytes(locked))

    def put(self, n: int) -> None:
        self.r.partition(self.SLOT3, "mmcblk3", n, "")
        self.uevent("add", "mmcblk3p%d" % n, "partition", "PARTN=%d\nPARTNAME=\n" % n)

    def mounted(self, volume: str) -> dict:
        wait_for(lambda: (self.volume(volume) or {}).get("state") == "mounted", what=volume + " mounted")
        return self.volume(volume)

    def toast(self, gen: str) -> str:
        wait_for(lambda: self.prop("sys.gammaos.prompt.toast") == gen, what="notice " + gen)
        return json.loads(self.r.read("/storage/.config/thimsy/data/system/nano_prompt/toast.json"))["key"]

    def test_1_a_clean_drive_can_be_written(self):
        self.assertEqual(self.ran("modprobe"), [])   # not before there is such a drive
        self.put(1)
        v = self.mounted(self.CLEAN)
        self.assertEqual((v["fs"], v["label"], v["read_only"]), ("ntfs", "GAMES", False))
        self.assertNotIn("read_only_why", v)
        self.assertEqual(self.ran("modprobe"), ["modprobe ntfs"])
        self.assertIn("mount -t ntfs -o %s %s %s" % (NTFS_OPTS, self.r.p("/dev/mmcblk3p1"), self.r.p("/storage/" + self.CLEAN)),
                      self.commands())

    def test_2_a_dirty_drive_is_read_only_and_says_so(self):
        # What the kernel lists for a mount asked for as read-only.
        at = "/storage/" + self.DIRTY
        self.r.write("/proc/self/mountinfo", "40 22 8:2 / %s ro,nosuid,nodev - ntfs /dev/mmcblk3p2 ro\n" % at)
        self.put(2)
        v = self.mounted(self.DIRTY)
        self.assertEqual((v["read_only"], v["read_only_why"]), (True, "unclean"))
        self.assertIn("mount -t ntfs -o ro,%s %s %s" % (NTFS_OPTS, self.r.p("/dev/mmcblk3p2"), self.r.p(at)), self.commands())
        self.assertEqual(self.toast("1"), "drive_unclean")

    def test_3_a_hibernated_windows_is_read_only_and_says_so(self):
        at = "/storage/" + self.ASLEEP
        self.r.write(at + "/hiberfil.sys", "HIBR" + "\0" * 8192)
        self.r.write("/proc/self/mountinfo", "41 22 8:3 / %s rw,nosuid,nodev - ntfs /dev/mmcblk3p3 ro\n" % at)
        self.put(3)
        v = self.mounted(self.ASLEEP)
        self.assertEqual((v["read_only"], v["read_only_why"]), (True, "hibernated"))
        self.assertEqual(self.toast("2"), "drive_hibernated")
        self.assertEqual(self.ran("modprobe"), ["modprobe ntfs"])   # once is enough

    def test_4_a_bitlocker_drive_is_not_mounted(self):
        self.put(4)
        wait_for(lambda: [v for v in self.volumes()["volumes"] if v["state"] == "unsupported"], what="mmcblk3p4 listed")
        self.assertFalse([c for c in self.ran("mount ") if "mmcblk3p4" in c])


class NtfsMountThatTakesLong(SessionCase):
    """The driver empties a drive's journal before the mount returns, and a bad drive can keep it at that: the
    session goes on meanwhile, and a mount that ends after its drive was pulled is undone (CU-DRIVERS-4)."""

    SLOT3 = "platform/fe000000.mmc/mmc_host/mmc3/mmc3:abab"
    SLOW, OTHER = "01D7A5B2C3E4F506", "02D7A5B2C3E4F506"

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.tool("modprobe")
        # The first partition's mount ends when the test says so ("go"), 120 s at most.
        r.tool("mount", TOOL + 'case "$*" in *mmcblk3p1*) i=0; while [ ! -e "$THIMSY_ROOT/go" ] && [ $i -lt 1200 ]; '
                               'do i=$((i + 1)); sleep 0.1; done; rm -f "$THIMSY_ROOT/go";; esac\n')
        r.disk(cls.SLOT3, "mmcblk3", "SD", [])
        r.write("/dev/mmcblk3", gpt_image([(n, BASIC_DATA, "") for n in (1, 2)]))
        r.write("/dev/mmcblk3p1", ntfs_image(int(cls.SLOW, 16), "SLOW"))
        r.write("/dev/mmcblk3p2", ntfs_image(int(cls.OTHER, 16), "OTHER"))

    def put(self, n: int) -> None:
        self.r.partition(self.SLOT3, "mmcblk3", n, "")
        self.uevent("add", "mmcblk3p%d" % n, "partition", "PARTN=%d\nPARTNAME=\n" % n)

    def slow_mounts(self) -> list:
        return [c for c in self.ran("mount ") if "mmcblk3p1" in c]

    def test_the_session_goes_on_and_a_late_mount_is_undone(self):
        at = self.r.p("/storage/" + self.SLOW)
        self.put(1)
        wait_for(lambda: len(self.slow_mounts()) == 1, what="the slow mount begun")
        self.assertEqual(self.volume(self.SLOW)["state"], "checking")
        # Another drive is mounted meanwhile.
        self.put(2)
        wait_for(lambda: (self.volume(self.OTHER) or {}).get("state") == "mounted", what="the other drive mounted")
        self.assertEqual(self.volume(self.SLOW)["state"], "checking")
        # Pulled and put in again: the second mount waits until the first one has ended and is undone.
        self.uevent("remove", "mmcblk3p1", "partition")
        wait_for(lambda: self.volume(self.SLOW) is None, what="the slow drive forgotten")
        self.uevent("add", "mmcblk3p1", "partition", "PARTN=1\nPARTNAME=\n")
        wait_for(lambda: (self.volume(self.SLOW) or {}).get("state") == "checking", what="the slow drive back")
        self.assertEqual(len(self.slow_mounts()), 1)
        self.r.write("/go", "")
        wait_for(lambda: len(self.slow_mounts()) == 2, what="the second mount")
        order = [c.split()[0] for c in self.commands() if c.endswith(at)]
        self.assertEqual(order, ["mount", "umount", "mount"])
        self.assertEqual(self.volume(self.SLOW)["state"], "checking")
        self.r.write("/go", "")
        wait_for(lambda: self.volume(self.SLOW)["state"] == "mounted", what="the slow drive mounted")
        self.assertEqual(os.readlink(self.r.p("/run/thimsy/media_rw/" + self.SLOW)), "/storage/" + self.SLOW)


class NtfsWithoutItsDriver(SessionCase):
    """The NTFS driver does not load: nothing is mounted, and volumes.json says so (CU-DRIVERS-4)."""

    SLOT3 = "platform/fe000000.mmc/mmc_host/mmc3/mmc3:ffff"

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.tool("modprobe", TOOL + "exit 1\n")
        r.disk(cls.SLOT3, "mmcblk3", "SD", [(1, "")])
        r.write("/dev/mmcblk3", gpt_image([(1, BASIC_DATA, "")]))
        r.write("/dev/mmcblk3p1", ntfs_image(0x01D7A5B2C3E4F506, "GAMES"))

    def test_the_drive_is_listed_as_not_mounted(self):
        self.uevent("add", "mmcblk3p1", "partition")
        wait_for(lambda: (self.volume("01D7A5B2C3E4F506") or {}).get("state") == "mount_failed", what="the failed mount")
        self.assertIn("NTFS driver", self.volume("01D7A5B2C3E4F506")["error"])
        self.assertFalse([c for c in self.ran("mount ") if "ntfs" in c])


class TwoClones(SessionCase):
    """A card and a copy of it, both in: the one attached first is used (OA-64 A54). Its name sorts
    after its copy's here, and an eject by the id they share still acts on the one in use and
    answers for it."""

    SLOT3 = "platform/fe000000.mmc/mmc_host/mmc3/mmc3:cccc"

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.disk(cls.SLOT3, "mmcblk3", "SD", [(1, "")])
        r.write("/dev/mmcblk3", gpt_image([(1, BASIC_DATA, "")]))
        r.write("/dev/mmcblk3p1", fat32_image(0x1234ABCD, "CARD2"))

    def states(self) -> dict:
        return {v["dev"]: v["state"] for v in (self.volumes() or {}).get("volumes", [])}

    def test_an_eject_answers_for_the_one_in_use(self):
        self.uevent("add", "mmcblk3p1", "partition")
        wait_for(lambda: self.states() == {"/dev/mmcblk3p1": "mounted"}, what="the first card mounted")
        self.uevent("add", "mmcblk2p1", "partition")
        wait_for(lambda: self.states() == {"/dev/mmcblk2p1": "duplicate", "/dev/mmcblk3p1": "mounted"},
                 what="its copy left waiting")
        self.set_prop("sys.thimsy.session.request", "1:eject:1234-ABCD")
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("1:"), what="the eject answered")
        self.assertEqual(self.prop("sys.thimsy.session.done"), "1:ok")
        self.assertEqual(self.states(), {"/dev/mmcblk2p1": "duplicate", "/dev/mmcblk3p1": "ejected"})
        self.assertEqual(len(self.ran("mount ")), 1)


class LateEmmc(SessionCase):
    """An eMMC whose nodes appear after Nano started (a host controller that probes late), the disk
    first and its partitions later: Nano is started again each time, and its new plan masks them
    (security-3)."""

    saved = {}

    @classmethod
    def prepare(cls, r: Root) -> None:
        for n in ("mmcblk0", "mmcblk0boot0", "mmcblk0p1"):
            p = r.p("/dev/" + n)
            if os.path.lexists(p):
                with open(p, "rb") as f:
                    cls.saved[n] = f.read()
                os.remove(p)

    def test_nano_is_started_again_with_the_nodes_masked(self):
        wait_for(lambda: self.ran("thimsy-nano"), what="Nano")
        wait_for(lambda: os.path.exists(self.r.p("/run/thimsy/session/jail.plan")), what="the first plan")
        self.assertEqual(self.r.read("/run/thimsy/session/jail.plan").split(), [])
        self.assertEqual(self.r.read("/run/thimsy/session/jail.dirs").split(), ["/sys/class/typec", "/sys/kernel/config"])
        self.sync()
        self.assertEqual(self.nano_starts(), 1)
        def appear(*names):
            for n in names:
                with open(self.r.p("/dev/" + n), "wb") as f:
                    f.write(self.saved[n])

        appear("mmcblk0")
        self.uevent("add", "mmcblk0", "disk")
        wait_for(lambda: self.nano_starts() == 2, what="Nano started again")
        self.assertEqual(self.r.read("/run/thimsy/session/jail.plan").split(), ["/dev/mmcblk0"])
        self.assertIn("eMMC nodes appeared after Nano started", self.log())
        # The partitions a moment later: a second restart, or Android's data would stay reachable.
        appear("mmcblk0boot0", "mmcblk0p1")
        self.uevent("add", "mmcblk0p1", "partition")
        wait_for(lambda: self.nano_starts() == 3, what="Nano started for the partitions")
        self.assertEqual(self.r.read("/run/thimsy/session/jail.plan").split(),
                         ["/dev/mmcblk0", "/dev/mmcblk0boot0", "/dev/mmcblk0p1"])
        self.uevent("add", "mmcblk0p1", "partition")   # already masked: no fourth start
        self.uevent_barrier()
        self.sync()
        self.assertEqual(self.nano_exits(), 2)
        self.assertEqual(self.nano_starts(), 3)


class RespawnedSession(SessionCase):
    """A session started again by init later in the boot: Nano from the old session is stopped
    (this one ignores SIGTERM, so by SIGKILL), so is a check (fsck) it left running, padd is taken
    over, the deferred services are not run again, and a drive still mounted is adopted, not
    remounted."""

    orphan = None
    orphan_fsck = None
    padd = None

    @classmethod
    def prepare(cls, r: Root) -> None:
        cls.orphan = subprocess.Popen(["thimsy-nano-left-over", "600"], executable="/bin/sleep",
                                      start_new_session=True,
                                      preexec_fn=lambda: signal.signal(signal.SIGTERM, signal.SIG_IGN))
        r.write("/run/thimsy/nano.pid", "%d\n" % cls.orphan.pid)
        cls.padd = subprocess.Popen(["thimsy-padd-left-over", "600"], executable="/bin/sleep",
                                    start_new_session=True)
        r.write("/run/thimsy/padd.pid", "%d\n" % cls.padd.pid)
        cls.orphan_fsck = subprocess.Popen(["fsck.exfat-left-over", "60"], executable="/bin/sleep",
                                           start_new_session=True)
        r.write("/run/thimsy/session/fsck/mmcblk3p1.pid", "%d\n" % cls.orphan_fsck.pid)
        r.write("/run/thimsy/session/deferred-started", "1\n")
        r.write("/run/thimsy/props/sys.thimsy.nano.first_frame", "1")
        r.write("/run/thimsy/props/sys.thimsy.padd.request", "7:wake\n8:quit-game")
        r.write("/proc/mounts", "/dev/mmcblk1p3 / erofs ro 0 0\n/dev/mmcblk1p4 /storage ext4 rw 0 0\n"
                                "/dev/mmcblk2p1 /storage/1234-ABCD vfat rw 0 0\n")
        # The session adopts drives from mountinfo (its superblock options, W8-IDMAP-16).
        r.write("/proc/self/mountinfo",
                "22 1 179:3 / / ro,relatime shared:1 - erofs /dev/mmcblk1p3 ro\n"
                "23 22 179:4 / /storage rw,relatime shared:2 - ext4 /dev/mmcblk1p4 rw\n"
                "40 23 179:33 / /storage/1234-ABCD rw,nosuid,nodev,noexec,noatime shared:9 - "
                "vfat /dev/mmcblk2p1 rw\n")

    @classmethod
    def tearDownClass(cls) -> None:
        if cls.orphan and cls.orphan.poll() is None:
            cls.orphan.kill()
        if cls.orphan:
            cls.orphan.wait()
        if cls.orphan_fsck and cls.orphan_fsck.poll() is None:
            cls.orphan_fsck.kill()
        if cls.orphan_fsck:
            cls.orphan_fsck.wait()
        if cls.padd and cls.padd.poll() is None:
            cls.padd.kill()
        if cls.padd:
            cls.padd.wait()
        super().tearDownClass()

    def test_a_quit_from_before_this_session_is_not_run(self):
        self.set_prop("sys.thimsy.padd.request", "7:wake\n8:quit-game\n9:wake")
        self.logs("request: wake (#9)")
        self.assertNotIn("request: quit-game", self.log())

    def test_respawn(self):
        self.assertEqual(self.orphan.wait(timeout=30), -signal.SIGKILL)  # stopped by the new session
        self.assertEqual(self.orphan_fsck.wait(timeout=30), -signal.SIGTERM)   # and its check (device-safety-4)
        self.assertFalse(os.path.exists(self.r.p("/run/thimsy/session/fsck/mmcblk3p1.pid")))
        self.assertIn("left by an earlier session", self.log())
        wait_for(lambda: self.ran("thimsy-nano"), what="Nano")
        wait_for(lambda: (self.volume("1234-ABCD") or {}).get("state") == "mounted", what="adopted drive")
        self.sync()
        self.assertEqual(self.ran("mount"), [])  # adopted, not mounted again
        self.assertEqual(self.deferred_starts(), 0)
        self.assertEqual(self.ran("rcD"), [])
        self.assertIn("deferred services ran before this session", self.log())
        # The marker only says an earlier session started rcD: with no deferred-done
        # breadcrumb yet it may still be running (on a first boot D60firstboot has not
        # made the games drive), so the first-scan key stays 0 until rcD finishes.
        self.assertEqual(self.prop("sys.thimsy.boot.deferred_done"), "0")
        self.r.write("/run/thimsy/boot/deferred-done", "19.75\n")
        wait_for(lambda: self.prop("sys.thimsy.boot.deferred_done") == "1",
                 what="deferred_done once rcD's breadcrumb lands")
        self.assertIn("deferred services finished before this session", self.log())
        # The padd it found is kept, and its end is heard: one of the session's own follows.
        self.assertIn("thimsy-padd runs as %d" % self.padd.pid, self.log())
        self.assertNotIn("thimsy-padd started", self.log())
        self.padd.kill()
        self.padd.wait()
        wait_for(lambda: self.log().count("thimsy-padd started") == 1, what="padd started after the kept one's end")


class PidFilesNameAStranger(SessionCase):
    """A session respawned over pid files whose processes are gone and whose number another process
    has now: it is neither stopped as an old Nano or an old check, nor taken for padd (the pad would
    stay dead for the boot, with no padd running and none started)."""

    stranger = None

    @classmethod
    def prepare(cls, r: Root) -> None:
        cls.stranger = subprocess.Popen(["sleep", "600"], start_new_session=True)
        for rel in ("nano.pid", "padd.pid", "session/fsck/mmcblk3p1.pid"):
            r.write("/run/thimsy/" + rel, "%d\n" % cls.stranger.pid)

    @classmethod
    def tearDownClass(cls) -> None:
        if cls.stranger:
            cls.stranger.kill()
            cls.stranger.wait()
        super().tearDownClass()

    def test_the_stranger_is_left_alone_and_padd_is_started(self):
        # All three decided before "started" (SessionCase.setUpClass).
        self.assertIsNone(self.stranger.poll())
        self.assertNotIn("left by an earlier session", self.log())
        self.assertNotIn("thimsy-padd runs as", self.log())
        self.assertEqual(self.log().count("thimsy-padd started"), 1)
        self.assertNotEqual(int(self.r.read("/run/thimsy/padd.pid").strip()), self.stranger.pid)
        self.assertEqual(self.nano_starts(), 1)


class RespawnedAfterRcD(SessionCase):
    """A session respawned after the earlier session's rcD had finished (its deferred-done
    breadcrumb is there): nothing to wait for, so the first-scan key is "1" from the start."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/run/thimsy/session/deferred-started", "1\n")
        r.write("/run/thimsy/boot/deferred-start", "12.50\n")
        r.write("/run/thimsy/boot/deferred-done", "19.75\n")
        r.write("/run/thimsy/props/sys.thimsy.nano.first_frame", "1")

    def test_deferred_done_at_once(self):
        # Set in the session's start, before it says "started" (SessionCase.setUpClass).
        self.assertEqual(self.prop("sys.thimsy.boot.deferred_done"), "1")
        self.assertIn("deferred services ran before this session", self.log())
        self.assertNotIn("waiting for rcD to finish", self.log())
        self.assertEqual(self.ran("rcD"), [])


class DrivesScannedBeforeRcDEnds(SessionCase):
    """rcD holds most of its scripts back until Nano's menu shows (BOOT-1500), so the session says that the
    drives are listed when it has read D10cards' announcements, for a boot card that has its games drive."""

    GAMES = True

    @classmethod
    def prepare(cls, r: Root) -> None:
        # An rcD that still runs until the test lets it end.
        r.write("/etc/init.d/rcD", '#!/bin/sh\nn=0\nwhile [ ! -e "$THIMSY_ROOT/run/rcd-end" ] && [ $n -lt 1200 ]; do\n'
                                   "sleep 0.05; n=$((n + 1)); done\n", 0o755)
        if cls.GAMES:
            r.partition(SLOT1, "mmcblk1", 6, "games")
            r.write("/dev/mmcblk1", gpt_image(CARD1_TABLE + [(6, BASIC_DATA, "games")]))
            r.write("/dev/mmcblk1p6", exfat_image(0xAAAA0001, "THIMSY"))

    def announce(self) -> None:
        self.assertEqual(self.prop("sys.thimsy.boot.drives_scanned"), "0")
        self.set_prop("sys.thimsy.nano.first_frame", "1")
        wait_for(lambda: self.deferred_starts() == 1, what="rcD")
        for n in (1, 2, 3, 4) + ((6,) if self.GAMES else ()):
            self.uevent("add", "mmcblk1p%d" % n, "partition")
        self.set_prop("sys.thimsy.boot.cards_sent", "1")   # D10cards' last line, right behind them

    def end(self) -> None:
        self.r.write("/run/rcd-end", "")
        wait_for(lambda: self.prop("sys.thimsy.boot.deferred_done") == "1", what="rcD's end")

    def test_the_games_drive_is_there(self):
        self.announce()
        wait_for(lambda: self.prop("sys.thimsy.boot.drives_scanned") == "1", what="drives_scanned")
        self.assertIsNotNone(self.volume("AAAA-0001"))   # the list held it before the key said so
        self.assertEqual(self.prop("sys.thimsy.boot.deferred_done"), "0")
        self.end()
        self.assertEqual(self.prop("sys.thimsy.boot.drives_scanned"), "1")


class FirstStartHasNoGamesDriveYet(DrivesScannedBeforeRcDEnds):
    """D60firstboot, rcD's last but one, is still to make the games drive: nothing is said before its end."""

    GAMES = False

    def test_the_games_drive_is_there(self):
        self.announce()
        self.logs("no games drive on the boot card yet")
        self.sync()
        self.assertEqual(self.prop("sys.thimsy.boot.drives_scanned"), "0")
        self.end()
        self.assertEqual(self.prop("sys.thimsy.boot.drives_scanned"), "1")


def boot_seconds() -> float:
    """The host's CLOCK_BOOTTIME in seconds, as thimsy_mark stamps its breadcrumbs."""
    with open("/proc/uptime") as f:
        return float(f.read().split()[0])


class RespawnedPastGiveUp(SessionCase):
    """A session respawned while rcD has not written deferred-done, its deferred-start stamped
    almost 300 s ago: the watch gives up when Nano's own give-up does, 300 s after that stamp
    (core/DeferredWatch.h), not 300 s after the respawn, and the key turns "1"."""

    @classmethod
    def setUpClass(cls) -> None:
        if BIN and boot_seconds() < 300:
            raise unittest.SkipTest("the host has been up under 300 s: no stamp 300 s back to write")
        super().setUpClass()

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/run/thimsy/session/deferred-started", "1\n")
        r.write("/run/thimsy/boot/deferred-start", "%.2f\n" % (boot_seconds() - 299.5))
        r.write("/run/thimsy/props/sys.thimsy.nano.first_frame", "1")

    def test_gives_up_by_the_stamp(self):
        self.assertIn("waiting for rcD to finish", self.log())
        # The respawn's own 300 s would far outlast wait_for's bound: only the stamp ends it.
        wait_for(lambda: self.prop("sys.thimsy.boot.deferred_done") == "1",
                 what="deferred_done at the stamp's give-up")
        self.assertIn("deferred services did not finish", self.log())
        self.assertNotIn("deferred services finished before this session", self.log())
        self.assertEqual(self.ran("rcD"), [])


# A Nano that launches, as thimsy-nano does since linux-host-impls-1: its first run starts a game in
# its own session, writes sys.thimsy.game.pid and exits 0; its second exits 0 with no game (a launch
# that could not start); later runs stay. Each run notes when it started (ms) and the app_launched
# and app_drawn it found, and each launch sets app_launched=1 as Nano's launcher does (the first
# app_drawn=1 too, as Android's framework would).
NANO_SETS = r"""set_prop() {
	printf '%s' "$2" > "$R/run/thimsy/props/.$1.tmp"
	mv "$R/run/thimsy/props/.$1.tmp" "$R/run/thimsy/props/$1"
}
"""
NANO_LAUNCHES = TOOL + r"""R=$THIMSY_ROOT
""" + NANO_SETS + r"""n=$(cat "$R/nano.runs" 2>/dev/null || echo 0)
n=$((n + 1))
echo "$n" > "$R/nano.runs"
echo "$(($(date +%s%N) / 1000000))" >> "$R/nano.starts"
echo "$(cat "$R/run/thimsy/props/sys.gammaos.nano.app_launched" 2>/dev/null)/$(cat "$R/run/thimsy/props/sys.gammaos.nano.app_drawn" 2>/dev/null)" >> "$R/nano.app_state"
case $n in
1)
	set_prop sys.gammaos.nano.app_launched 1
	set_prop sys.gammaos.nano.app_drawn 1
	setsid sleep 60 > /dev/null 2>&1 &
	set_prop sys.thimsy.game.pid "$!"
	exit 0 ;;
2)
	set_prop sys.gammaos.nano.app_launched 1
	exit 0 ;;
esac
exec sleep 1000
"""


class NanoLeavesAGameRunning(SessionCase):
    """linux-host-impls-1, -2, -6: Nano exits after a launch, leaving the game running. The session
    does not start Nano while the game runs, sees the game through sys.thimsy.game.pid (and clears
    it when the game ends), and starts Nano at once after the game and after a launch that did not
    start, not after a crash's back-off."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.tool("thimsy-nano", NANO_LAUNCHES)
        # Left by an earlier session of this boot (a Nano that crashed in front of its game).
        r.write("/run/thimsy/props/sys.gammaos.nano.app_launched", "1")

    def test_a_long_power_press_over_the_game_goes_to_the_overlay(self):
        # Parity plan item 5: the home Nano has exited for the launch, so only the game is in
        # front; the long press still bumps the count, for the overlay to toggle the Quick Menu.
        # (Sorts before the test below, which quits the game.)
        wait_for(lambda: "Nano left game" in self.log(), what="the game watched")
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 600\n")
        wait_for(lambda: self.prop("sys.thimsy.key.power_long") == "1", what="long press over a game")
        self.assertIn("key: power long press for overlay", self.log())
        self.assertEqual(self.ran("poweroff"), [])
        self.assertEqual(len(self.ran("thimsy-nano")), 1)  # the press starts no Nano over the game

    def test_nano_comes_back_after_the_game_and_after_a_failed_launch(self):
        wait_for(lambda: "Nano left game" in self.log(), what="the game watched")
        game = int(self.prop("sys.thimsy.game.pid"))
        self.sync()
        self.assertEqual(self.nano_starts(), 1)  # not while the game runs
        # The session reaches the game's group through the key: quit-game ends it.
        self.set_prop("sys.thimsy.session.request", "1:quit-game")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "1:ok", what="quit-game done")
        self.assertIn("signal 15 to group %d" % game, self.log())
        wait_for(lambda: "the game Nano left running ended" in self.log(), what="the game's end")
        # Run 2 exits 0 at once with no game: run 3 follows with no back-off. Proved by the
        # event, not by a gap under a bound (load stretches any gap): once run 2's exit has
        # been handled and the loop has ticked, a restart that was due at once has spawned.
        # (If the sync itself took over the 1 s back-off, this passes either way: it can
        # miss a wrong back-off under that load, but it never flakes on a right one.)
        wait_for(lambda: self.nano_exits() >= 2, what="run 2's exit")
        self.sync()
        self.assertEqual(self.nano_starts(), 3)
        wait_for(lambda: len(self.ran("thimsy-nano")) == 3, what="Nano started twice more")
        self.assertEqual(self.prop("sys.thimsy.game.pid"), "")  # the session cleared it
        # The tool's record comes before the run's own note: under load the third may lag.
        wait_for(lambda: len(self.r.read("/nano.starts").split()) == 3, what="run 3's start noted")
        starts = [int(x) for x in self.r.read("/nano.starts").split()]
        self.assertEqual(len(starts), 3)
        # Every Nano starts with no app in front of it: the stale 1 at the session's start, the
        # game's (cleared when it ended) and the failed launch's (cleared before run 3).
        wait_for(lambda: len(self.r.read("/nano.app_state").split()) == 3, what="run 3's app state")
        self.assertEqual(self.r.read("/nano.app_state").split(), ["0/", "0/0", "0/0"])
        self.assertIn("sys.gammaos.nano.app_launched cleared (the game ended)", self.log())
        self.assertIn("sys.gammaos.nano.app_drawn cleared (the game ended)", self.log())


# A Nano that leaves for a game with music playing: it notes the media state it found, publishes
# "playing, music" as nanoPublishMediaState does, starts a game and exits 0 (its way out publishes
# nothing). Its second run stays.
NANO_MEDIA = TOOL + r"""R=$THIMSY_ROOT
""" + NANO_SETS + r"""n=$(cat "$R/nano.runs" 2>/dev/null || echo 0)
n=$((n + 1))
echo "$n" > "$R/nano.runs"
echo "$(cat "$R/run/thimsy/props/sys.gammaos.nano.media.state" 2>/dev/null)/$(cat "$R/run/thimsy/props/sys.gammaos.nano.media.kind" 2>/dev/null)" >> "$R/nano.media_state"
case $n in
1)
	set_prop sys.gammaos.nano.media.state playing
	set_prop sys.gammaos.nano.media.kind music
	setsid sleep 60 > /dev/null 2>&1 &
	set_prop sys.thimsy.game.pid "$!"
	exit 0 ;;
esac
exec sleep 1000
"""


class MediaStateDoesNotOutliveNano(SessionCase):
    """Nano's now-playing keys (sys.gammaos.nano.media.state and .kind, which thimsy-btagent shows a
    Bluetooth remote) are Nano's own players' state. With no Nano process nothing plays: the session
    resets them to an idle Nano's values when Nano exits, and before it starts one (a value an
    earlier session's Nano left)."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.tool("thimsy-nano", NANO_MEDIA)
        r.write("/run/thimsy/props/sys.gammaos.nano.media.state", "paused")
        r.write("/run/thimsy/props/sys.gammaos.nano.media.kind", "radio")

    def test_the_keys_are_reset_when_nano_is_gone(self):
        wait_for(lambda: "Nano left game" in self.log(), what="the game watched")
        wait_for(lambda: self.prop("sys.gammaos.nano.media.kind") == "none", what="the kind reset")
        self.assertEqual(self.prop("sys.gammaos.nano.media.state"), "stopped")
        self.assertIn("sys.gammaos.nano.media.state reset (before Nano starts)", self.log())
        self.assertIn("sys.gammaos.nano.media.kind reset (Nano exited)", self.log())
        # The first Nano found the idle state, not what the earlier session's Nano left.
        self.assertEqual(self.r.read("/nano.media_state").split()[0], "stopped/none")
        # While the game runs there is no Nano, and the keys stay idle.
        self.sync()
        self.assertEqual(self.nano_starts(), 1)
        self.assertEqual(self.prop("sys.gammaos.nano.media.kind"), "none")
        self.set_prop("sys.thimsy.session.request", "1:quit-game")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "1:ok", what="quit-game done")
        wait_for(lambda: len(self.ran("thimsy-nano")) == 2, what="Nano started again")


# A Nano whose launch fails at its start on every run (an auto-launch of a broken game, say): exit 0
# with no game each time, at once.
NANO_LAUNCH_LOOP = TOOL + r"""R=$THIMSY_ROOT
echo "$(($(date +%s%N) / 1000000))" >> "$R/nano.starts"
exit 0
"""


# A Nano that dies inside its own sleep loop on its first run: it has set screenoff, as enterDrmSleep
# does, and nothing clears the key after it. Its second run stays.
NANO_DIES_ASLEEP = TOOL + r"""R=$THIMSY_ROOT
""" + NANO_SETS + r"""n=$(cat "$R/nano.runs" 2>/dev/null || echo 0)
n=$((n + 1))
echo "$n" > "$R/nano.runs"
echo "$(cat "$R/run/thimsy/props/sys.gammaos.nano.screenoff" 2>/dev/null)" >> "$R/nano.screenoff"
case $n in
1)
	set_prop sys.gammaos.nano.screenoff 1
	kill -KILL $$ ;;
esac
exec sleep 1000
"""


class ScreenOffDoesNotOutliveNano(SessionCase):
    """sys.gammaos.nano.screenoff is "1" only while Nano is in its own sleep loop at the home, where the
    loop reads the buttons itself and padd stays out (DockWake.h). A Nano that died in it, now or under
    an earlier session, has no loop: the session resets the key, so padd arms for the next docked sleep."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.tool("thimsy-nano", NANO_DIES_ASLEEP)
        r.write("/run/thimsy/props/sys.gammaos.nano.screenoff", "1")

    def test_the_key_is_reset_when_nano_is_gone(self):
        wait_for(lambda: len(self.ran("thimsy-nano")) == 2, what="Nano started again")
        wait_for(lambda: len(self.r.read("/nano.screenoff").splitlines()) == 2, what="the second Nano's first look")
        # Neither Nano starts with the key at "1": an earlier session's, then the killed Nano's own.
        self.assertEqual(self.r.read("/nano.screenoff").splitlines(), ["0", "0"])
        self.assertEqual(self.prop("sys.gammaos.nano.screenoff"), "0")
        self.assertIn("sys.gammaos.nano.screenoff reset (before Nano starts)", self.log())
        self.assertIn("sys.gammaos.nano.screenoff reset (Nano exited)", self.log())


class ALaunchLoopBacksOff(SessionCase):
    """REV4-2 restarts Nano at once after a launch with no game; a launch that fails at Nano's start
    every time would then spin. After three quick launch cycles in a row the crash back-off applies."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.tool("thimsy-nano", NANO_LAUNCH_LOOP)

    def test_the_fourth_quick_restart_waits(self):
        # The three free restarts, by event, each one: once an exit has been handled and
        # the loop has ticked, the next start has spawned (a back-off would still be
        # holding it, unless the sync itself took over that 1 s, in which case this
        # passes either way). No upper bound on a gap: load stretches one past any bound
        # chosen, so each restart is proved as it comes due, not only the third.
        for k in (1, 2, 3):
            wait_for(lambda k=k: self.nano_exits() >= k, what="quick exit %d" % k)
            self.sync()
            self.assertGreaterEqual(self.nano_starts(), k + 1,
                                    "restart %d was backed off" % k)
        wait_for(lambda: len(self.r.read("/nano.starts").split()) >= 6, what="six Nano starts")
        starts = [int(x) for x in self.r.read("/nano.starts").split()]
        gaps = [b - a for a, b in zip(starts, starts[1:])]
        # Then the back-off: lower bounds only, which load can only widen.
        self.assertGreaterEqual(gaps[3], 950, gaps)            # 1 s
        self.assertGreaterEqual(gaps[4], 1950, gaps)           # and 2 s


class AudioOutput(SessionCase):
    """External Display > Audio Output (FEATURE-GAPS D-8, DECISIONS.md W38-audio): at each start the
    session gives Nano the HDMI card when persist.gammaos.display.audio is not "speakers", an HDMI
    connector reads connected, Nano shows its picture there (sys.thimsy.display.docked, which D-2's
    Docked sets) and device.json's HDMI card is there; else the built-in card. The volume keys keep
    the built-in card's mixer."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        dj = json.loads(json.dumps(DEVICE_JSON))
        dj["audio"]["hdmi_card_index"] = 0   # as the ARCs' device.json files
        r.write("/usr/share/thimsy/device.json", json.dumps(dj))
        r.write("/proc/asound/card0/id", "hdmisound\n")
        r.write("/proc/asound/card1/id", "rk817ext\n")
        r.write("/sys/class/drm/card0/dev", "226:0\n")
        r.write("/sys/class/drm/card0-DSI-1/status", "connected\n")   # the panel is no monitor
        r.write("/sys/class/drm/card0-HDMI-A-1/status", "connected\n")

    def set_persist(self, key: str, value: str) -> None:
        # The file becomes this one key. Sync first, so the session has handled what the test did
        # before; the session's store does read-modify-writes of persist.props under persist.lock
        # (the volume mirror after an output change), and Root takes the same lock so neither
        # write loses the other's.
        self.sync()
        self.r.persist_replace("%s=%s\n" % (key, value))

    def nano_card(self, seq: int) -> str:
        """Starts Nano again (restart-nano) and returns the ALSA_CARD it got."""
        n = len(self.ran("nano-env"))
        self.set_prop("sys.thimsy.session.request", "%d:restart-nano" % seq)
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "%d:ok" % seq, what="restart-nano done")
        wait_for(lambda: len(self.ran("nano-env")) == n + 1, what="Nano started again")
        return self.ran("nano-env")[-1].split("ALSA_CARD=")[1]

    def test_the_card_follows_the_key_and_the_connector(self):
        # HDMI connected, but Nano shows no picture there (no Docked yet, D-2): the built-in card.
        wait_for(lambda: self.ran("nano-env"), what="Nano's environment")
        self.assertEqual(self.ran("nano-env")[0].split("ALSA_CARD=")[1], "1")
        self.assertIn("sound for Nano: card 1 (the HDMI monitor shows no picture from Nano (Docked, D-2))",
                      self.log())
        # Docked: unset is Monitor, HDMI is connected and card 0 is there.
        self.set_prop("sys.thimsy.display.docked", "1")
        self.assertEqual(self.nano_card(1), "0")
        self.assertIn("sound for Nano: card 0 (Audio Output is Monitor and Nano is docked on HDMI)", self.log())
        self.set_persist("persist.gammaos.display.audio", "speakers")
        self.assertEqual(self.nano_card(2), "1")
        self.assertIn("sound for Nano: card 1 (Audio Output is Built-in Speakers)", self.log())
        self.set_persist("persist.gammaos.display.audio", " speakers")   # trimmed, as on Android
        self.assertEqual(self.nano_card(3), "1")
        self.set_persist("persist.gammaos.display.audio", "monitor")
        self.assertEqual(self.nano_card(4), "0")
        self.set_persist("persist.gammaos.display.audio", "something-else")   # counts as Monitor
        self.assertEqual(self.nano_card(5), "0")
        # The monitor unplugged: the built-in card, whatever the key says.
        self.r.write("/sys/class/drm/card0-HDMI-A-1/status", "disconnected\n")
        self.set_persist("persist.gammaos.display.audio", "monitor")
        self.assertEqual(self.nano_card(6), "1")
        self.assertIn("sound for Nano: card 1 (no HDMI connector is connected)", self.log())
        # Plugged in again, but the HDMI card has not registered: the built-in card.
        self.r.write("/sys/class/drm/card0-HDMI-A-1/status", "connected\n")
        os.remove(self.r.p("/proc/asound/card0/id"))
        os.rmdir(self.r.p("/proc/asound/card0"))
        self.assertEqual(self.nano_card(7), "1")
        self.assertIn("sound for Nano: card 1 (HDMI sound card 0 is not there)", self.log())
        # The volume keys stay on the built-in card's mixer while Nano plays on HDMI.
        self.r.write("/proc/asound/card0/id", "hdmisound\n")
        self.assertEqual(self.nano_card(8), "0")
        self.keys("event1", "KEY_VOLUMEUP 1\nKEY_VOLUMEUP 0\n")
        wait_for(lambda: self.ran("amixer"), what="amixer")
        self.assertEqual(self.ran("amixer"), ["amixer -q -c 1 -M sset Master playback 65%"])


class AudioCardFollows(SessionCase):
    """AUDIO-ROUTE's AudioCard module (DECISIONS.md CU-AUDIO-ROUTE): the card the session chooses is
    published as sys.thimsy.audio.card at once on each change of Audio Output, of the dock and of the
    HDMI connector (a drm uevent, read once the burst settles), with no Nano restart. Nano gets the
    route mode: "live" while the routing plugin is on the image."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        AudioOutput.prepare.__func__(cls, r)
        r.write("/usr/lib/alsa-lib/libasound_module_pcm_thimsy_route.so", "")

    def set_persist(self, key: str, value: str) -> None:
        AudioOutput.set_persist(self, key, value)

    def drm_uevent(self) -> None:
        msg = "change@/devices/fake/drm/card0\nACTION=change\nSUBSYSTEM=drm\nHOTPLUG=1\n\n"
        fd = os.open(self.r.p("/run/fake-hw/uevent"), os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, msg.encode())
        os.close(fd)

    def card_becomes(self, card: str, what: str) -> None:
        wait_for(lambda: self.prop("sys.thimsy.audio.card") == card, what=what)

    def test_the_card_key_follows_without_a_nano_restart(self):
        wait_for(lambda: self.ran("nano-route"), what="Nano's route mode")
        self.assertEqual(self.ran("nano-route")[0], "nano-route THIMSY_AUDIO_ROUTE=live")
        self.card_becomes("1", "the built-in card at start (not docked)")
        starts = self.nano_starts()
        self.set_prop("sys.thimsy.display.docked", "1")
        self.card_becomes("0", "the HDMI card once docked")
        self.logs("AudioCard: card 0 (Audio Output is Monitor and Nano is docked on HDMI), after "
                  "sys.thimsy.display.docked changed")
        self.set_persist("persist.gammaos.display.audio", "speakers")
        self.card_becomes("1", "the built-in card for Built-in Speakers")
        self.set_persist("persist.gammaos.display.audio", "monitor")
        self.card_becomes("0", "the HDMI card for Monitor")
        # The monitor unplugged while docked (before Docked's own key follows): the drm uevent.
        self.r.write("/sys/class/drm/card0-HDMI-A-1/status", "disconnected\n")
        self.drm_uevent()
        self.card_becomes("1", "the built-in card after the unplug")
        self.logs("AudioCard: card 1 (no HDMI connector is connected), after a drm or sound uevent")
        self.r.write("/sys/class/drm/card0-HDMI-A-1/status", "connected\n")
        self.drm_uevent()
        self.card_becomes("0", "the HDMI card after the plug-in")
        # All of it without starting Nano again.
        self.sync()
        self.assertEqual(self.nano_starts(), starts)


class BluetoothCardFollows(SessionCase):
    """AUDIO-BT's card rule in the AudioCard module (DECISIONS.md CU-AUDIO-BT-5): a connected sink
    (sys.thimsy.audio.a2dp is "1", a running thimsy-btaudio, card 7 is ThimsyBt) takes the card. A
    forwarder that dies leaves the key at "1": the 5 s check, armed only while the key says "1",
    sends the sound back to the wired card, and a restarted forwarder takes it again."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        dj = json.loads(json.dumps(DEVICE_JSON))
        dj["bluetooth"] = True
        r.write("/usr/share/thimsy/device.json", json.dumps(dj))
        r.write("/proc/asound/card1/id", "rk817ext\n")
        r.write("/proc/asound/card7/id", "ThimsyBt\n")
        r.write("/run/thimsy-btaudio.pid", "4343\n")
        r.write("/proc/4343/comm", "thimsy-btaudio\n")

    def card_becomes(self, card: str, what: str, timeout: float = 30.0) -> None:
        wait_for(lambda: self.prop("sys.thimsy.audio.card") == card, timeout=timeout, what=what)

    def test_a_dead_forwarder_gives_the_sound_back(self):
        self.card_becomes("1", "the built-in card at start")
        # The session hears its own start's keys (sys.thimsy.display.docked) after it began: one of them
        # would choose the card in place of the sink's key. An answer comes after what was there before it.
        self.set_prop("sys.thimsy.session.request", "1:dance")
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("1:error:unknown"), what="an answer")
        self.set_prop("sys.thimsy.audio.a2dp", "1")
        self.card_becomes("7", "the Bluetooth card once a sink is connected")
        self.logs("AudioCard: card 7 (a Bluetooth sink is connected), after sys.thimsy.audio.a2dp changed")
        # A second pair of headphones takes the sound: the forwarder writes the same "1" again, the card
        # stays, and the level is set once more, on the control of the sink connected last.
        level = "amixer -q -D bluealsa:DEV=00:00:00:00:00:00 sset A2DP 60%"
        wait_for(lambda: self.ran("amixer") == [level], what="the level on the first sink")
        self.set_prop("sys.thimsy.audio.a2dp", "1")
        wait_for(lambda: self.ran("amixer") == [level, level], what="the level on the second sink")
        self.assertEqual(self.prop("sys.thimsy.audio.card"), "7")
        # The forwarder dies; its key stays "1". The 5 s check's phase is wherever the
        # last publish armed it, so no lower bound on the wait can be asserted (the
        # death may land just before a check); the timeout is only a failure bound.
        os.remove(self.r.p("/proc/4343/comm"))
        self.card_becomes("1", "the built-in card after the forwarder check", timeout=30.0)
        self.logs("Bluetooth sink not used (thimsy-btaudio is not running)")
        self.logs("after the Bluetooth forwarder check")
        # Started again (D35bluetooth): the check takes the sink again.
        self.r.write("/proc/4343/comm", "thimsy-btaudio\n")
        self.card_becomes("7", "the Bluetooth card after the forwarder's restart", timeout=30.0)
        self.assertIsNone(self.proc.poll())


class DockedOutput(SessionCase):
    """Docked output (FEATURE-GAPS D-2, DECISIONS.md CU-DISP-OUT, session.md "Docked output"): the
    DisplayRoute module publishes the display keys at start and docks on a drm hotplug once it
    settles; Nano moves itself (CU-W40-D7-3), so it is never started again for it, and the sound card
    follows the dock (Audio Output's default, D-8). The Nano stub writes no display keys, so the test writes what Nano's Linux
    Display would (sys.gammaos.nano.drm_active, sys.thimsy.display.shown)."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        dj = json.loads(json.dumps(DEVICE_JSON))
        dj["audio"]["hdmi_card_index"] = 0   # as the ARCs' device.json files
        dj["outputs"] = {"external": [{"connector": "HDMI-A-1", "kind": "hdmi"}], "settle_ms": 200}
        r.write("/usr/share/thimsy/device.json", json.dumps(dj))
        r.write("/proc/asound/card0/id", "hdmisound\n")
        r.write("/proc/asound/card1/id", "rk817ext\n")
        r.write("/sys/class/drm/card0/dev", "226:0\n")
        r.write("/sys/class/drm/card0-DSI-1/status", "connected\n")
        r.write("/sys/class/drm/card0-HDMI-A-1/status", "disconnected\n")

    def hotplug(self) -> None:
        msg = ("change@/devices/platform/display-subsystem/drm/card0\nACTION=change\nSUBSYSTEM=drm\n"
               "DEVNAME=dri/card0\nHOTPLUG=1\n\n")
        fd = os.open(self.r.p("/run/fake-hw/uevent"), os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, msg.encode())
        os.close(fd)

    def nano_shows(self, where: str) -> None:
        """What Nano's Linux Display writes at its start (Display.h): shown cleared, its display up, shown."""
        self.set_prop("sys.thimsy.display.shown", "")
        self.set_prop("sys.gammaos.nano.drm_active", "1")
        self.set_prop("sys.thimsy.display.shown", where)

    def test_plug_in_and_out(self):
        wait_for(lambda: self.prop("sys.thimsy.display.external") == "1", what="the display keys at start")
        self.assertEqual(self.prop("sys.thimsy.display.output"), "panel")
        self.assertEqual(self.prop("sys.thimsy.display.docked"), "0")
        self.assertEqual(self.prop("sys.thimsy.display.hdmi"), "0")
        wait_for(lambda: self.ran("nano-env"), what="Nano's first start")
        self.assertEqual(self.ran("nano-env")[0].split("ALSA_CARD=")[1], "1")
        self.nano_shows("panel")

        # A TV plugged in: after the settle time the session docks. Nano moves to the TV in place
        # (CU-W40-D7-3), so it is not started again; the sound follows the dock (Audio Output is
        # Monitor by default) through sys.thimsy.audio.card.
        n = self.nano_starts()
        self.r.write("/sys/class/drm/card0-HDMI-A-1/status", "connected\n")
        self.hotplug()
        wait_for(lambda: self.prop("sys.thimsy.display.docked") == "1", what="docked")
        self.assertEqual(self.prop("sys.thimsy.display.output"), "HDMI-A-1")
        self.assertEqual(self.prop("sys.thimsy.display.hdmi"), "1")
        wait_for(lambda: self.prop("sys.thimsy.audio.card") == "0", what="the HDMI card")
        self.assertIn("docked on HDMI-A-1", self.log())
        self.nano_shows("HDMI-A-1")

        # During the first-run setup an unplug moves Nano at once too: nothing waits for the setup.
        self.set_prop("sys.gammaos.nano.setup_active", "1")
        self.r.write("/sys/class/drm/card0-HDMI-A-1/status", "disconnected\n")
        self.hotplug()
        wait_for(lambda: self.prop("sys.thimsy.display.docked") == "0", what="undocked")
        self.assertEqual(self.prop("sys.thimsy.display.output"), "panel")
        self.assertEqual(self.prop("sys.thimsy.display.hdmi"), "0")
        wait_for(lambda: self.prop("sys.thimsy.audio.card") == "1", what="the built-in card")
        self.nano_shows("panel")
        self.sync()   # the undock settled and handled (docked is 0 above): no restart for it
        self.assertEqual(self.nano_starts(), n)   # never started again for the screen
        self.assertNotIn("starting Nano again", self.log())
        self.assertIsNone(self.proc.poll())


class DockedDozeWake(SessionCase):
    """Dock wake (DECISIONS.md CU-W40-D7-4): docked on outside power a sleep dozes. Power wakes it;
    Nano's home wakes its own sleep loop on the same press and asks for "wake"
    (sys.gammaos.nano.dowake, controlkeys.d/dock-wake.inc) before the release. That release must not
    doze the device again. The test writes the display key DisplayRoute would."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/sys/class/power_supply/ac/type", "Mains\n")
        r.write("/sys/class/power_supply/ac/online", "1\n")

    def test_a_power_press_nano_already_woke_on_does_not_doze_again(self):
        self.set_prop("sys.thimsy.display.hdmi", "1")
        wait_for(lambda: "docked on outside power: a sleep dozes" in self.log(), what="the doze reason")
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")
        wait_for(lambda: self.prop("sys.thimsy.dock.idle") == "1", what="the docked doze")
        doze_seen = time.monotonic()
        self.assertEqual(self.prop("sys.thimsy.power.state"), "sleeping")
        self.assertEqual(self.r.read("/sys/power/state"), "freeze mem\n")   # as made: no suspend
        # Past the 1 s in which the press that began the doze is ignored, counted from when
        # the doze was seen (it began no later than that), so load cannot shorten the wait.
        sleep_until(doze_seen + 1.2)
        dozes = self.log().count("the screen is off and the device sleeps")

        self.keys("event0", "KEY_POWER 1\n")
        self.set_prop("sys.thimsy.session.request", "70:wake")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "70:ok", what="wake done")
        wake_seen = time.monotonic()   # the wake, and its ignore window, began no later
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake")
        self.keys("event0", "KEY_POWER 0\n")
        self.sync()   # the release handled: it did not doze the device again
        self.assertEqual(self.prop("sys.thimsy.power.state"), "awake")
        self.assertEqual(self.prop("sys.thimsy.dock.idle"), "0")
        self.assertEqual(self.log().count("the screen is off and the device sleeps"), dozes)

        # The next Power press is a sleep again, once the wake's 1 s ignore window is past.
        sleep_until(wake_seen + 1.2)
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")
        wait_for(lambda: self.prop("sys.thimsy.dock.idle") == "1", what="the next doze")


class DockedDozeKeys(SessionCase):
    """The keys while the device dozes, as it also does for a running scrape: a volume key pressed in a
    bag changes nothing, and Power held long enough for a menu wakes it like a tap. A monitor is plugged in:
    the DisplayRoute module reads its connector again as a game starts."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        DockedOutput.prepare.__func__(cls, r)
        r.write("/sys/class/power_supply/ac/type", "Mains\n")
        r.write("/sys/class/power_supply/ac/online", "1\n")

    def light(self) -> str:
        return self.r.read("/sys/class/backlight/backlight/brightness").strip()

    def doze(self) -> None:
        if self.prop("sys.thimsy.display.docked") != "1":
            wait_for(lambda: self.prop("sys.thimsy.display.external") == "1", what="the display keys at start")
            self.r.write("/sys/class/drm/card0-HDMI-A-1/status", "connected\n")
            DockedOutput.hotplug(self)
            wait_for(lambda: "docked on outside power: a sleep dozes" in self.log(), what="the doze reason")
            wait_for(lambda: self.prop("sys.thimsy.display.docked") == "1", what="docked")
        if self.prop("sys.thimsy.dock.idle") != "1":
            self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")
            wait_for(lambda: self.prop("sys.thimsy.dock.idle") == "1", what="the docked doze")
        self.sync()
        self.assertEqual(self.prop("sys.thimsy.power.state"), "sleeping")
        self.assertEqual(self.light(), "0")

    def test_01_the_volume_and_brightness_keys_change_nothing(self):
        self.doze()
        steps = self.prop("sys.thimsy.hud.volume.n")
        self.keys("event1", "KEY_VOLUMEUP 1\nKEY_VOLUMEUP 2\nKEY_VOLUMEUP 0\n")
        self.sync()
        self.assertEqual(self.prop("sys.thimsy.hud.volume.n"), steps)
        # Function held since before the doze, over a game: the brightness chord.
        game = subprocess.Popen(["sleep", "60"], start_new_session=True)
        try:
            self.set_prop("sys.thimsy.game.pid", str(game.pid))
            self.set_prop("sys.thimsy.padd.fn", "1")
            self.keys("event1", "KEY_VOLUMEUP 1\nKEY_VOLUMEUP 0\n")
            self.sync()
            self.assertIn("key: brightness-up", self.log())
            self.assertEqual(self.light(), "0")
        finally:
            self.set_prop("sys.thimsy.padd.fn", "0")
            self.set_prop("sys.thimsy.game.pid", "")
            game.kill()
            game.wait()

    def test_02_music_that_plays_on_keeps_its_volume_keys(self):
        self.doze()
        steps = self.prop("sys.thimsy.hud.volume.n")
        self.set_prop("sys.gammaos.nano.media.state", "playing")
        self.keys("event1", "KEY_VOLUMEDOWN 1\nKEY_VOLUMEDOWN 0\n")
        wait_for(lambda: self.prop("sys.thimsy.hud.volume.n") != steps, what="the volume step")
        self.set_prop("sys.gammaos.nano.media.state", "stopped")
        self.sync()
        self.assertEqual(self.prop("sys.thimsy.power.state"), "sleeping")
        self.assertEqual(self.light(), "0")

    def test_03_a_long_press_wakes_it_and_asks_for_no_menu(self):
        self.doze()
        menus = self.prop("sys.thimsy.key.power_long")
        self.keys("event0", "KEY_POWER 1\n")
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake")   # the key still down
        self.keys("event0", "KEY_POWER 0\n")
        self.sync()
        self.assertEqual(self.prop("sys.thimsy.power.state"), "awake")   # the release is no new sleep
        self.assertEqual(self.light(), "100")
        self.assertEqual(self.prop("sys.thimsy.key.power_long"), menus)
        # The next hold is Nano's again.
        self.keys("event0", "KEY_POWER 1\n")
        wait_for(lambda: self.prop("sys.thimsy.key.power_long") != menus, what="the Power menu")
        self.keys("event0", "KEY_POWER 0\n")
        self.sync()
        self.assertEqual(self.prop("sys.thimsy.power.state"), "awake")


class DockedDozeUnplugged(SessionCase):
    """The power pulled while the device dozes docked: Doze lets the doze go and PlugWake, which hears
    the same uevent after it, holds it for 10 s and then lights the screen (OWNER_DECISIONS_43
    fix-plugwake-2). The session must not suspend between the two."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/sys/class/power_supply/ac/type", "Mains\n")
        r.write("/sys/class/power_supply/ac/online", "1\n")

    def test_the_screen_comes_on_when_the_power_stays_out(self):
        self.set_prop("sys.thimsy.display.hdmi", "1")
        wait_for(lambda: "docked on outside power: a sleep dozes" in self.log(), what="the doze reason")
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")
        wait_for(lambda: self.prop("sys.thimsy.dock.idle") == "1", what="the docked doze")
        # An unplug counts only once the power was in for 20 s, here since the session's start.
        sleep_until(time.monotonic() + 20.2)

        self.r.write("/sys/class/power_supply/ac/online", "0\n")
        fd = os.open(self.r.p("/run/fake-hw/uevent"), os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, b"change@/devices/fake/ac\nACTION=change\nSUBSYSTEM=power_supply\n\n")
        os.close(fd)
        self.logs("PlugWake: unplug: the screen comes on if the power is still out in 10 s")
        self.assertEqual(self.prop("sys.thimsy.power.state"), "sleeping")
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="the screen on")
        self.assertIn("the power is still out 10 s after the unplug", self.log())
        self.assertNotIn("nothing holds the device up any more", self.log())
        self.assertEqual(self.r.read("/sys/power/state"), "freeze mem\n")   # as made: no suspend


class ChargerWakes(SessionCase):
    """A charger's interrupt ends the suspend. The count the session reads before and after each suspend
    (PlugWake) is a FIFO here, so the session waits at both reads and the test moves the cable and the
    power key while the device "sleeps"."""

    AC = "/sys/class/power_supply/ac"
    PERCENT = "98"

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/sys/class/power_supply/battery/type", "Battery\n")
        r.write("/sys/class/power_supply/battery/capacity", cls.PERCENT + "\n")
        r.write("/sys/class/power_supply/battery/status", "Charging\n")
        r.write(cls.AC + "/type", "Mains\n")
        r.write(cls.AC + "/online", "1\n")
        r.write(cls.AC + "/power/wakeup", "enabled\n")
        r.fifo(cls.AC + "/power/wakeup_active_count")

    def count(self, value: int) -> None:
        """Answers the session's next read of the charger's count, however long it takes to come."""
        def reader():
            try:
                return os.open(self.r.p(self.AC + "/power/wakeup_active_count"), os.O_WRONLY | os.O_NONBLOCK)
            except OSError as e:
                if e.errno != errno.ENXIO:   # no reader yet
                    raise
                return None
        fd = wait_for(reader, what="a read of the charger's count")
        os.write(fd, b"%d\n" % value)
        os.close(fd)

    def power_event(self) -> None:
        fd = os.open(self.r.p("/run/fake-hw/uevent"), os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, b"change@/devices/fake/ac\nACTION=change\nSUBSYSTEM=power_supply\n\n")
        os.close(fd)

    def suspends(self) -> int:
        return self.log().count("sleep: suspend ")

    def sleep(self) -> None:
        """Power, then the count's first read answered with 3: the device sleeps."""
        before = self.suspends()
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")
        self.count(3)
        wait_for(lambda: self.suspends() > before, what="the suspend")

    def level(self) -> str:
        return self.r.read("/sys/class/backlight/backlight/brightness").strip()

    def wait_lit(self) -> None:
        wait_for(lambda: self.level() == "100", what="the screen on")
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake")


class FullBatteryUnplugged(ChargerWakes):
    """At 95 % or more an unplug never lights the screen (OWNER_DECISIONS_43 fix-plugwake-2); Power
    always does, whenever it is pressed."""

    def test_01_the_screen_stays_dark_and_the_device_sleeps_again(self):
        self.sleep()
        self.r.write(self.AC + "/online", "0\n")
        self.count(4)   # the charger woke it
        self.logs("PlugWake: unplug: the screen stays off")
        self.count(4)   # before the second suspend
        wait_for(lambda: self.suspends() == 2, what="the second suspend")
        self.assertEqual(self.level(), "0")
        self.count(4)   # something else woke it: Power
        self.wait_lit()

    def test_02_power_pressed_in_the_dark_wake_lights_the_screen(self):
        self.r.write(self.AC + "/online", "1\n")
        sleep_until(time.monotonic() + 1.2)   # a press within 1 s of the last wake is that wake's own
        self.sleep()
        before = self.suspends()
        self.r.write(self.AC + "/online", "0\n")
        self.count(4)
        wait_for(lambda: self.log().count("sleeping again after a wake kept dark") == 2, what="the dark wake")
        self.keys("event0", "KEY_POWER 1\nKEY_POWER 0\n")
        self.count(4)   # on the way into the second suspend, which the press ends
        self.logs("Power was pressed while the screen was kept dark; no suspend")
        self.count(4)
        self.wait_lit()
        self.sync()     # the press is that wake's own: it does not send the device to sleep
        self.assertEqual(self.level(), "100")
        self.assertEqual(self.suspends(), before)

    def test_03_power_pressed_with_the_unplug_lights_the_screen(self):
        self.r.write(self.AC + "/online", "1\n")
        sleep_until(time.monotonic() + 1.2)
        self.sleep()
        before = self.suspends()
        self.r.write(self.AC + "/online", "0\n")
        self.keys("event0", "KEY_POWER 1\nKEY_POWER 0\n")
        self.count(4)
        self.wait_lit()
        self.logs("PlugWake: unplugged while asleep; Power was pressed too")
        self.sync()
        self.assertEqual(self.level(), "100")
        self.assertEqual(self.suspends(), before)


# A family hook that holds a wake's last steps while /hold is there, and says so with /held.
HOLD_THE_WAKE = ('[ "$1" = sleep-post ] && [ -e "$THIMSY_ROOT/hold" ] || exit 0\n'
                 ': > "$THIMSY_ROOT/held"\n'
                 'while [ -e "$THIMSY_ROOT/hold" ]; do sleep 0.05; done\n')


class HeldDarkWake(ChargerWakes):
    """No test of its own: the second session of UnplugCheckedInTheDark, whose power is in for the same
    20 s. Its family hook holds a wake's last steps while /hold is there."""

    PERCENT = "60"
    started = 0.0

    @classmethod
    def prepare(cls, r: Root) -> None:
        super().prepare(r)
        r.write("/usr/share/thimsy/family/rk3566/hook", HOLD_THE_WAKE, 0o755)

    @classmethod
    def setUpClass(cls) -> None:
        super().setUpClass()
        cls.started = time.monotonic()


class UnplugCheckedInTheDark(ChargerWakes):
    """Below 95 % the screen stays dark for the 10 s look at an unplug. Power lights it at once, also in
    the first second, when a press after a lit wake is ignored."""

    PERCENT = "60"

    @classmethod
    def setUpClass(cls) -> None:
        super().setUpClass()
        cls.addClassCleanup(HeldDarkWake.doClassCleanups)   # also when its start fails
        HeldDarkWake.setUpClass()
        SessionCase.running = cls

    @classmethod
    def tearDownClass(cls) -> None:
        try:
            HeldDarkWake.tearDownClass()
        finally:
            super().tearDownClass()

    def test_01_power_lights_the_screen_during_the_look(self):
        # An unplug counts only once the power was in for 20 s, here since the session's start.
        sleep_until(time.monotonic() + 20.2)
        self.sleep()
        self.r.write(self.AC + "/online", "0\n")
        self.count(4)
        self.logs("doze: PlugWake: an unplug is being checked")
        self.sync()   # the doze has begun: the tap comes through the loop, and the next one is no wake's own
        self.assertEqual(self.level(), "0")
        self.keys("event0", "KEY_POWER 1\nKEY_POWER 0\n")
        self.wait_lit()
        # Seen: the look is over, and the next tap suspends at once instead of dozing for it.
        self.logs("PlugWake: the screen came on: the unplug is not checked any more")
        self.sleep()
        self.count(3)   # something else woke it: Power
        self.wait_lit()
        self.assertEqual(self.log().count("doze: PlugWake: an unplug is being checked"), 1)
        self.assertNotIn("the power is still out 10 s after the unplug", self.log())

    def test_02_a_tap_as_the_cable_goes_back_in_lights_the_screen(self):
        # The loop takes the press, and the plug-in ends the look before the release: the device is on its
        # way to sleep with nothing but that release in the key's device.
        self.r.write(self.AC + "/online", "1\n")
        self.power_event()
        self.uevent_barrier()
        sleep_until(time.monotonic() + 20.2)
        self.sleep()
        before = self.suspends()
        self.r.write(self.AC + "/online", "0\n")
        self.count(4)
        wait_for(lambda: self.log().count("doze: PlugWake: an unplug is being checked") == 2, what="the look")
        self.sync()
        self.assertEqual(self.level(), "0")
        self.r.write(self.AC + "/online", "1\n")
        self.keys("event0", "KEY_POWER 1\n")
        self.power_event()
        self.logs("doze: nothing holds the device up any more; sleeping")
        self.keys("event0", "KEY_POWER 0\n")
        self.count(5)   # before the suspend, which the press ends
        self.logs("Power was pressed while the screen was kept dark; no suspend")
        self.count(6)   # the charger's count rose as well: the press still decides
        self.wait_lit()
        self.sync()
        self.assertEqual(self.level(), "100")
        self.assertEqual(self.suspends(), before)

    def test_03_a_tap_in_the_dark_wakes_last_steps_ends_the_look(self):
        # The wake says "awake", the doze "sleeping" and the tap "awake" again in one turn of the loop.
        # The earlier sleep and wake matter: the modules have heard "awake" before.
        s = HeldDarkWake()
        SessionCase.running = HeldDarkWake   # a wait that times out shows this session's log
        self.addCleanup(setattr, SessionCase, "running", type(self))
        s.sleep()
        s.count(3)   # something else woke it: Power
        s.wait_lit()
        s.sync()
        sleep_until(max(HeldDarkWake.started + 20.2, time.monotonic() + 1.2))
        s.r.write("/hold", "")
        s.sleep()
        s.r.write(s.AC + "/online", "0\n")
        s.count(4)   # the charger woke it
        wait_for(lambda: os.path.exists(s.r.p("/held")), what="the wake's last steps")
        s.keys("event0", "KEY_POWER 1\nKEY_POWER 0\n")
        os.unlink(s.r.p("/hold"))
        s.logs("Power, pressed while the screen was kept dark, wakes the screen")
        s.logs("PlugWake: the screen came on: the unplug is not checked any more")
        s.wait_lit()
        # The next tap suspends at once instead of dozing for the look.
        sleep_until(time.monotonic() + 1.2)
        s.sleep()
        s.count(3)   # something else woke it: Power
        s.wait_lit()
        self.assertEqual(s.log().count("doze: PlugWake: an unplug is being checked"), 1)
        self.assertNotIn("the power is still out 10 s after the unplug", s.log())


class PowerAfterASecondDarkWake(ChargerWakes):
    """A press in the last steps of a dark wake that followed another one: the loop reads it before the
    device sleeps again, within the second in which a wake's own press is ignored."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        super().prepare(r)
        r.write("/usr/share/thimsy/family/rk3566/hook", HOLD_THE_WAKE, 0o755)

    def test_the_press_lights_the_screen(self):
        self.sleep()
        self.r.write(self.AC + "/online", "0\n")
        self.count(4)   # the unplug at a full battery: dark
        self.logs("PlugWake: unplug: the screen stays off")   # that read is over: the next count is another
        self.count(4)
        wait_for(lambda: self.suspends() == 2, what="the second suspend")
        self.r.write(self.AC + "/online", "1\n")
        self.r.write("/hold", "")
        self.count(5)   # back within 20 s: dark again
        wait_for(lambda: os.path.exists(self.r.p("/held")), what="the wake's last steps")
        self.keys("event0", "KEY_POWER 1\nKEY_POWER 0\n")
        os.unlink(self.r.p("/hold"))
        self.count(5)   # on the way into the third suspend, which the press ends
        self.logs("Power was pressed while the screen was kept dark; no suspend")
        self.count(5)
        self.wait_lit()
        self.sync()
        self.assertEqual(self.level(), "100")
        self.assertEqual(self.suspends(), 2)


class TwoBacklights(SessionCase):
    """A device with two panels has two backlights (the RG DS: backlight and backlight1). The session
    sets, blanks and lights them together, each on its own scale, as nano-144's NanoBacklight.h
    drives every node (review of #82: only the first was driven)."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/sys/class/backlight/backlight1/brightness", "40\n")
        r.write("/sys/class/backlight/backlight1/max_brightness", "100\n")
        r.write("/sys/class/power_supply/ac/type", "Mains\n")
        r.write("/sys/class/power_supply/ac/online", "1\n")

    def levels(self):
        return [self.r.read("/sys/class/backlight/%s/brightness" % n).strip() for n in ("backlight", "backlight1")]

    def test_01_a_sleep_blanks_both_and_the_wake_lights_both(self):
        # A docked doze keeps the device up with the screen off, so the blanked levels can be read.
        self.set_prop("sys.thimsy.display.hdmi", "1")
        wait_for(lambda: "docked on outside power: a sleep dozes" in self.log(), what="the doze reason")
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")
        wait_for(lambda: self.prop("sys.thimsy.dock.idle") == "1", what="the docked doze")
        self.assertEqual(self.levels(), ["0", "0"])
        self.set_prop("sys.thimsy.session.request", "80:wake")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "80:ok", what="wake done")
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake")
        self.assertEqual(self.levels(), ["100", "40"])

    def test_02_the_brightness_request_sets_both_on_their_own_scale(self):
        self.set_prop("sys.thimsy.session.request", "81:brightness:50")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "81:ok", what="brightness done")
        self.assertEqual(self.levels(), ["128", "50"])
        self.assertIn("brightness 50% (128, 50)", self.log())


class S2idleOnATestCard(SessionCase):
    """device.json's s2idle against a family hook that asks for deep, and the lines a development
    image keeps on the card about each sleep (io/SleepLog.h)."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        dj = json.loads(json.dumps(DEVICE_JSON))
        dj["power"]["mem_sleep"] = "s2idle"
        r.write("/usr/share/thimsy/device.json", json.dumps(dj))
        r.write("/usr/share/thimsy/family/rk3566/hook",
                '[ "$1" = sleep-pre ] && echo deep > "$THIMSY_ROOT/sys/power/mem_sleep"\n:\n', 0o755)
        r.write("/run/thimsy/props/ro/ro.thimsy.build.type", "dev")
        r.write("/storage/.bootlog/last", "1\n")
        r.write("/sys/power/pm_wakeup_irq", "35\n")
        r.write("/sys/kernel/irq/35/actions", "rk817\n")

    def sleep_once(self) -> None:
        before = self.log().count("wake: set sys.thimsy.power.state=awake")
        self.r.write("/sys/power/mem_sleep", "[deep] s2idle\n")
        self.set_prop("sys.thimsy.session.request", "%d:sleep" % (90 + before))
        wait_for(lambda: self.log().count("wake: set sys.thimsy.power.state=awake") > before, what="the wake")
        self.sync()

    def marks(self):
        return [l.split(" ", 1)[1] for l in self.r.read("/storage/.bootlog/sleep.txt").splitlines()]

    def test_01_the_sessions_mode_wins_and_the_sleep_is_on_the_card(self):
        self.sleep_once()
        self.assertEqual(self.r.read("/sys/power/mem_sleep"), "s2idle")
        m = self.marks()
        self.assertEqual(len(m), 3, m)
        self.assertEqual(m[0], "suspend: mem, mem_sleep s2idle")
        self.assertRegex(m[1], r"^resumed after [0-9.]+ s: woken by irq 35 \(rk817\)$")
        self.assertEqual(m[2], "screen: backlight at 100")
        self.assertIn("woken by irq 35 (rk817)", self.log())
        log = self.log()
        self.assertLess(log.index("wake: backlight restore"), log.index("wake: hook sleep-post"))

    def test_02_the_test_key_chooses_deep_without_a_new_image(self):
        self.r.persist_edit({"persist.thimsy.power.mem_sleep": "deep"})
        self.sleep_once()
        self.assertEqual(self.r.read("/sys/power/mem_sleep"), "deep")
        self.r.persist_edit({"persist.thimsy.power.mem_sleep": ""})

    def test_03_a_hook_that_hangs_keeps_neither_the_screen_nor_the_wake(self):
        self.r.write("/usr/share/thimsy/family/rk3566/hook",
                     '[ "$1" = sleep-post ] || exit 0\n'
                     'cat "$THIMSY_ROOT/sys/class/backlight/backlight/brightness" > "$THIMSY_ROOT/light-at-hook"\n'
                     'exec sleep 1000\n', 0o755)
        level = self.r.read("/sys/class/backlight/backlight/brightness").strip()
        self.assertNotEqual(level, "0")
        self.sleep_once()   # ends: the hook is killed after its 5 s
        self.assertEqual(self.r.read("/light-at-hook").strip(), level)
        self.assertIn("hook sleep-post: timed out", self.log())
        self.assertEqual(self.marks()[-1], "screen: backlight at " + level)


class DeepSleepNote(SessionCase):
    """The way back from a deep sleep that does not wake (io/DeepSleepGuard.h, CU-ARCD-SLEEP-12): the note
    is on the card while the device is in deep and gone after the wake, and without it there is no deep."""

    NOTE = "/storage/.config/thimsy/root/deep-sleep"
    IMAGE = "v0.3-12-gabc 1700000000"

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/run/thimsy/props/ro/ro.thimsy.build.version", cls.IMAGE.split()[0])
        r.write("/run/thimsy/props/ro/ro.thimsy.build.date.utc", cls.IMAGE.split()[1])
        r.write("/proc/sys/kernel/random/boot_id", "boot-2\n")
        r.write("/sys/class/rtc/rtc0/since_epoch", "2000\n")
        # The first step after the suspend that a test can see: what the card says then.
        r.write("/usr/share/thimsy/family/rk3566/hook",
                '[ "$1" = sleep-pre ] && echo deep > "$THIMSY_ROOT/sys/power/mem_sleep"\n'
                '[ "$1" = sleep-post ] && cp "$THIMSY_ROOT%s" "$THIMSY_ROOT/note-in-deep"\n:\n' % cls.NOTE, 0o755)

    def sleep_once(self) -> None:
        before = self.log().count("wake: set sys.thimsy.power.state=awake")
        self.r.write("/note-in-deep", "none")
        self.r.write("/sys/power/mem_sleep", "[s2idle] deep\n")
        self.set_prop("sys.thimsy.session.request", "%d:sleep" % (90 + before))
        wait_for(lambda: self.log().count("wake: set sys.thimsy.power.state=awake") > before, what="the wake")
        self.sync()

    def test_01_the_note_is_there_in_deep_and_gone_after_the_wake(self):
        self.sleep_once()
        self.assertEqual(self.r.read("/sys/power/mem_sleep"), "deep")
        self.assertEqual(self.r.read("/note-in-deep"), "asleep -1 2000 0 boot-2 %s\n" % self.IMAGE)
        wait_for(lambda: not os.path.lexists(self.r.p(self.NOTE)), what="the note taken away")
        wait_for(lambda: os.path.exists(self.r.p(self.NOTE + "-woke")), what="the proof that deep wakes")
        self.assertEqual(self.r.read(self.NOTE + "-woke"), self.IMAGE + "\n")

    def test_02_no_note_no_deep(self):
        os.mkdir(self.r.p(self.NOTE + ".new"))   # the card takes no note
        self.sleep_once()
        self.assertEqual(self.r.read("/sys/power/mem_sleep"), "s2idle")
        self.logs("no note for the next start (the card does not take it): s2idle, not deep")
        os.rmdir(self.r.p(self.NOTE + ".new"))
        self.sleep_once()
        self.assertEqual(self.r.read("/sys/power/mem_sleep"), "deep")


class ARefusedSuspend(DeepSleepNote):
    """The kernel refuses the suspend (here: /sys/power/state takes no write; on a device a busy driver):
    tried again in the dark, in s2idle at last, and ended by a press of Power or the lid."""

    REFUSED = "sleep: refused; trying again"

    def setUp(self) -> None:
        if os.geteuid() == 0:
            self.skipTest("root may write a read-only file")
        self.before = self.log()
        self.r.write("/sys/power/mem_sleep", "[s2idle] deep\n")
        self.r.write("/sys/power/state", "freeze mem\n", 0o444)
        self.addCleanup(os.chmod, self.r.p("/sys/power/state"), 0o644)

    def since(self) -> str:
        return self.log()[len(self.before):]

    def ask(self) -> None:
        self.set_prop("sys.thimsy.session.request", "%d:sleep" % (90 + self.before.count("request: sleep")))
        wait_for(lambda: self.REFUSED in self.since(), what="the first refusal")
        self.assertEqual(self.r.read("/sys/class/backlight/backlight/brightness").strip(), "0")

    def wait_awake(self) -> None:
        wait_for(lambda: "wake: set sys.thimsy.power.state=awake" in self.since(), what="the wake")
        self.sync()
        self.assertEqual(self.r.read("/sys/class/backlight/backlight/brightness").strip(), "100")

    def test_01_the_note_is_there_in_deep_and_gone_after_the_wake(self):
        self.ask()
        os.chmod(self.r.p("/sys/power/state"), 0o644)   # the driver has let go
        self.wait_awake()
        self.assertEqual(self.r.read("/sys/power/state"), "mem")
        self.assertEqual(self.r.read("/sys/power/mem_sleep"), "deep")
        self.assertNotIn("the device stays up", self.since())
        wait_for(lambda: not os.path.lexists(self.r.p(self.NOTE)), what="the note taken away")

    def test_02_no_note_no_deep(self):
        # Refused to the end: the last try is an s2idle, and the screen stays dark until a tap.
        game = subprocess.Popen(["sleep", "60"], start_new_session=True)
        try:
            self.set_prop("sys.thimsy.game.pid", str(game.pid))
            self.ask()
            wait_for(lambda: self.prop("sys.thimsy.power.held") == "1", what="the sleep without a suspend")
            self.sync()
            self.assertEqual(self.since().count(self.REFUSED), 4)
            self.assertEqual(self.since().count(self.REFUSED + " in s2idle"), 1)
            self.assertIn("refused 5 time(s), given up; the device stays up", self.since())
            self.assertEqual(self.r.read("/sys/power/mem_sleep"), "s2idle")
            wait_for(lambda: not os.path.lexists(self.r.p(self.NOTE)), what="the note taken away")
            self.assertEqual(self.r.read("/sys/class/backlight/backlight/brightness").strip(), "0")
            self.assertEqual(self.prop("sys.thimsy.power.state"), "sleeping")
            with open("/proc/%d/stat" % game.pid) as f:
                self.assertEqual(f.read().split(") ")[1][0], "T")
            self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")
            self.wait_awake()
            self.assertEqual(self.prop("sys.thimsy.power.held"), "0")
            with open("/proc/%d/stat" % game.pid) as f:
                self.assertNotEqual(f.read().split(") ")[1][0], "T")
            self.set_prop("sys.thimsy.game.pid", "")
        finally:
            game.kill()
            game.wait()

    def test_03_a_press_of_power_ends_it(self):
        self.ask()
        self.keys("event0", "KEY_POWER 1\nKEY_POWER 0\n")
        self.wait_awake()
        self.assertIn("Power was pressed; the device stays up", self.since())
        self.assertLess(self.since().count(self.REFUSED), 4)
        self.assertEqual(self.r.read("/sys/power/state"), "freeze mem\n")

    def test_04_the_lid_opened_ends_it(self):
        self.ask()
        self.keys("event2", "SW_LID 1\nSW_LID 0\n")
        self.wait_awake()
        self.assertIn("the lid was opened; the device stays up", self.since())
        self.assertLess(self.since().count(self.REFUSED), 4)
        self.assertEqual(self.since().count("sleep: backlight off"), 1)   # the closing is no new sleep
        self.assertEqual(self.prop("sys.thimsy.power.state"), "awake")


class PowerWhileTheDeviceFallsAsleep(SessionCase):
    """The screen is dark at once, the suspend seconds later: a press in between wakes the device instead
    of being lost in the sleep. The family hook holds the sleep's steps."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/usr/share/thimsy/family/rk3566/hook", HOLD_THE_WAKE.replace("sleep-post", "sleep-pre"), 0o755)

    def test_the_press_ends_the_sleep_and_its_release_is_no_new_one(self):
        self.r.write("/hold", "")
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")
        wait_for(lambda: os.path.exists(self.r.p("/held")), what="the hook")
        self.assertEqual(self.r.read("/sys/class/backlight/backlight/brightness").strip(), "0")
        time.sleep(0.3)   # past the first tap's release, 200 ms after its press
        self.keys("event0", "KEY_POWER 1\nKEY_POWER 0\n")
        os.unlink(self.r.p("/hold"))
        self.logs("sleep: Power was pressed; no suspend")
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake")
        self.sync()
        self.assertEqual(self.r.read("/sys/class/backlight/backlight/brightness").strip(), "100")
        self.assertEqual(self.r.read("/sys/power/state"), "freeze mem\n")   # never asked
        self.assertEqual(self.log().count("sleep: backlight off"), 1)


class TheStartAfterADeepSleepThatDidNotWake(DeepSleepNote):
    """device.json says deep, and so does the hook; the note is still there from the last start."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        super().prepare(r)
        r.write("/run/thimsy/props/ro/ro.thimsy.build.type", "dev")
        r.write(cls.NOTE, "asleep 80 1000 0 boot-1 %s\n" % cls.IMAGE, 0o600)

    def test_01_the_note_is_there_in_deep_and_gone_after_the_wake(self):
        self.logs("deep sleep: the last one did not end in a wake: s2idle until another image is installed")
        for _ in range(2):
            self.sleep_once()
            self.assertEqual(self.r.read("/sys/power/mem_sleep"), "s2idle")
            self.assertEqual(self.r.read(self.NOTE), "off %s\n" % self.IMAGE)
        # And the player is told, once, before the home's first look.
        toast = json.loads(self.r.read("/storage/.config/thimsy/data/system/nano_prompt/toast.json"))
        self.assertEqual((toast["key"], toast["duration_ms"]), ("deep_sleep_failed", 10000))
        self.assertEqual(self.prop("sys.thimsy.power.deep_failed"), "1")
        self.set_prop("sys.gammaos.prompt.toast_start", self.prop("sys.gammaos.prompt.toast"))   # Nano shows it
        wait_for(lambda: self.prop("sys.thimsy.power.deep_failed") == "told", what="told")

    def test_02_no_note_no_deep(self):
        # The development images' test key does not get past it either.
        self.r.persist_edit({"persist.thimsy.power.mem_sleep": "deep"})
        self.sleep_once()
        self.assertEqual(self.r.read("/sys/power/mem_sleep"), "s2idle")


class TheSameOnAReleaseImage(TheStartAfterADeepSleepThatDidNotWake):
    """Nothing of the way back hangs on a development image."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        super().prepare(r)
        r.write("/run/thimsy/props/ro/ro.thimsy.build.type", "release")


class SessionBackWithTheScreenOff(SessionCase):
    """The session was started again while the device slept without a suspend: the levels to give back
    went with the old one, and the panel would stay dark."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/run/thimsy/props/sys.thimsy.power.state", "sleeping")
        r.write("/run/thimsy/props/sys.thimsy.power.held", "1")
        r.write("/sys/class/backlight/backlight/brightness", "0\n")
        r.write("/storage/.config/thimsy/persist.props", "persist.gammaos.nano.brightness=128\n", 0o600)

    def test_it_lights_the_screen(self):
        self.assertEqual(self.prop("sys.thimsy.power.held"), "0")
        self.assertEqual(self.prop("sys.thimsy.power.state"), "awake")
        self.assertEqual(self.r.read("/sys/class/backlight/backlight/brightness").strip(), "128")


class SleepWithoutASuspend(SessionCase):
    """device.json's power.mem_sleep "none" (the ARCs, CU-ARCD-SLEEP-1): everything off, the kernel
    never asked to suspend, and Power wakes it from the session's own loop."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        dj = json.loads(json.dumps(DEVICE_JSON))
        dj["power"]["mem_sleep"] = "none"
        r.write("/usr/share/thimsy/device.json", json.dumps(dj))
        r.write("/usr/share/thimsy/family/rk3566/hook",
                TOOL.replace("$(basename \"$0\")", "hook").replace(
                    "\n", "\n# thimsy-hook-actions: boot sleep-pre sleep-post perf-stock perf-powersave\n", 1), 0o755)

    woke = 0.0

    def light(self) -> str:
        return self.r.read("/sys/class/backlight/backlight/brightness").strip()

    def tap(self) -> None:
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")

    def fall_asleep(self) -> None:
        sleep_until(type(self).woke + 1.2)   # past the wake's 1 s in which a tap is no sleep
        n = self.log().count("the screen is off and the kernel stays up")
        self.tap()
        wait_for(lambda: self.log().count("the screen is off and the kernel stays up") > n, what="the sleep")
        self.sync()
        self.assertEqual(self.prop("sys.thimsy.power.state"), "sleeping")
        self.assertEqual(self.prop("sys.thimsy.power.held"), "1")   # Nano stops taking input
        self.assertEqual(self.light(), "0")

    def awake(self) -> None:
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake")
        type(self).woke = time.monotonic()
        self.sync()
        self.assertEqual(self.prop("sys.thimsy.power.held"), "0")
        self.assertEqual(self.light(), "100")

    def test_01_everything_off_and_a_tap_wakes_it(self):
        self.r.write("/run/wpa_supplicant.pid", "999999\n")
        game = subprocess.Popen(["sleep", "60"], start_new_session=True)
        try:
            self.set_prop("sys.thimsy.game.pid", str(game.pid))
            self.fall_asleep()
            with open("/proc/%d/stat" % game.pid) as f:
                self.assertEqual(f.read().split(") ")[1][0], "T")
            self.assertEqual(self.r.read("/sys/power/state"), "freeze mem\n")          # as made
            self.assertEqual(self.r.read("/sys/power/mem_sleep"), "[s2idle] deep\n")   # as made
            self.assertIn("hook perf-powersave", self.commands())
            self.assertNotIn("hook sleep-pre", self.commands())
            self.assertIn("D30net stop", self.commands())
            self.assertEqual(self.prop("sys.thimsy.game.woken"), "0")
            self.tap()   # at once: no wait for the press that began it
            self.awake()
            self.assertIn("hook sleep-post", self.commands())
            self.assertIn("D30net follow", self.commands())

            def last(line: str) -> int:
                return self.r.read("/commands.log").rfind(line)
            wait_for(lambda: last("hook perf-stock") > last("hook perf-powersave"), what="the user's clocks again")
            self.assertEqual(self.prop("sys.thimsy.game.woken"), "1")
            with open("/proc/%d/stat" % game.pid) as f:
                self.assertNotEqual(f.read().split(") ")[1][0], "T")
            self.set_prop("sys.thimsy.game.pid", "")
        finally:
            game.kill()
            game.wait()
            os.unlink(self.r.p("/run/wpa_supplicant.pid"))

    def test_02_nanos_request_on_the_press_and_a_late_release(self):
        # Nano's home asks for the sleep on Power's press; the release must not wake it.
        sleep_until(type(self).woke + 1.2)
        self.keys("event0", "KEY_POWER 1\n")
        self.sync()
        self.set_prop("sys.thimsy.session.request", "95:sleep")
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "sleeping", what="the sleep")
        self.keys("event0", "KEY_POWER 0\n")
        self.sync()
        self.assertEqual(self.prop("sys.thimsy.power.state"), "sleeping")
        self.tap()
        self.awake()

    def test_03_a_long_press_wakes_it_and_the_volume_keys_do_not(self):
        self.fall_asleep()
        volume = self.prop("sys.thimsy.hud.volume")
        self.keys("event1", "KEY_VOLUMEUP 1\nKEY_VOLUMEUP 0\n")
        self.sync()
        self.assertEqual(self.prop("sys.thimsy.hud.volume"), volume)
        self.assertEqual(self.light(), "0")
        presses = self.prop("sys.thimsy.key.power_long")
        self.keys("event0", "KEY_POWER 1\n")
        self.awake()   # while the key is still down
        self.keys("event0", "KEY_POWER 0\n")
        self.sync()
        self.assertEqual(self.prop("sys.thimsy.power.state"), "awake")
        self.assertEqual(self.prop("sys.thimsy.key.power_long"), presses)   # no menu asked for


class Leds(SessionCase):
    """The RGB stick LEDs (RGB-LED; modules/Leds.h, DECISIONS.md CU-RGB-LED): on a device whose
    device.json has a multicolor leds block, the Leds module marks effects 1-5 offered, shows Solid
    Colour from the keys Nano's RGB rows write, turns the LED controller's power node on and off,
    goes dark while the screen is off and answers its verb."""

    LEDS = {"backend": "multicolor", "power": "/sys/class/leds/rgb:kbd_backlight",
            "zones": [{"name": "left", "nodes": ["/sys/class/leds/l"]},
                      {"name": "right", "nodes": ["/sys/class/leds/r"]}]}

    @classmethod
    def prepare(cls, r: Root) -> None:
        dj = json.loads(json.dumps(DEVICE_JSON))
        dj["leds"] = cls.LEDS
        r.write("/usr/share/thimsy/device.json", json.dumps(dj))
        for node in ("l", "r"):
            r.write("/sys/class/leds/%s/max_brightness" % node, "255\n")
            r.write("/sys/class/leds/%s/multi_index" % node, "red green blue\n")
            r.write("/sys/class/leds/%s/multi_intensity" % node, "0 0 0\n")
            r.write("/sys/class/leds/%s/brightness" % node, "0\n")
        r.write("/sys/class/leds/rgb:kbd_backlight/max_brightness", "1\n")
        r.write("/sys/class/leds/rgb:kbd_backlight/brightness", "0\n")

    def set_persist(self, values: dict) -> None:
        # Keys already there (the module's own effect flags) are kept.
        self.r.persist_edit(values)

    def node(self, rel: str) -> str:
        return self.r.read("/sys/class/leds/" + rel).strip()

    def test_solid_colour_power_and_the_screen(self):
        wait_for(lambda: "Leds: 2 LEDs in 2 zone(s), multicolor" in self.log(), what="the Leds module")
        wait_for(lambda: "persist.gammaos.rgb.effect5.supported=1" in
                 self.r.read("/storage/.config/thimsy/persist.props"), what="the effect flags")
        # Follow Screen (the unset effect) with no sampler yet: dark.
        self.assertEqual(self.node("l/brightness"), "0")
        # Effect > Solid Colour and LED Colour, as Nano's rows write them.
        self.set_persist({"persist.gammaos.rgb.effect": "none", "persist.gammaos.primary.rgb_hex_custom": "#FF0000",
                          "persist.gammaos.rgb.scale_with_brightness": "0", "persist.gammaos.rgb.fade.enable": "0"})
        wait_for(lambda: self.node("l/multi_intensity") == "255 0 0", what="red on the left LED")
        # The module writes the nodes one after the other: each is waited for.
        wait_for(lambda: self.node("r/multi_intensity") == "255 0 0", what="red on the right LED")
        wait_for(lambda: self.node("l/brightness") == "255", what="the left LED lit")
        wait_for(lambda: self.node("rgb:kbd_backlight/brightness") == "1", what="the controller's power on")
        # The screen off (a sleep or a doze tells Nano so): dark, and the controller's power off.
        self.set_prop("sys.thimsy.power.state", "sleeping")
        wait_for(lambda: self.node("l/brightness") == "0", what="dark while the screen is off")
        wait_for(lambda: self.node("rgb:kbd_backlight/brightness") == "0", what="the power node off")
        self.set_prop("sys.thimsy.power.state", "awake")
        wait_for(lambda: self.node("l/brightness") == "255", what="lit again")
        # Effect > Off.
        self.set_persist({"persist.gammargb.control": "off", "persist.gammaos.rgb.enable": "0"})
        wait_for(lambda: self.node("r/brightness") == "0", what="Effect Off")
        # The verb.
        self.set_prop("sys.thimsy.session.request", "1:leds:refresh")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "1:ok", what="leds:refresh answered")
        self.set_prop("sys.thimsy.session.request", "2:leds:dance")
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("2:error:"), what="a bad leds verb")
        self.assertIsNone(self.proc.poll())


class UsbTransfer(SessionCase):
    """USB file transfer (W40-D8c; modules/Usb.h, mtp_plan.md M4): on a device whose device.json has
    a usb.gadget block and whose UDC exists, the Usb module makes the configfs gadget at start, and
    after Nano's first frame a computer on the cable gets a config, umtprd (the tool directory's, on
    fake hardware) and the UDC's bind; the UDC's state makes it connected, and unplugging ends it.
    On fake hardware the binds and the queue's messages are lines in /run/fake-hw/usb.log."""

    GADGET = "/sys/kernel/config/usb_gadget/thimsy"

    @classmethod
    def prepare(cls, r: Root) -> None:
        dj = json.loads(json.dumps(DEVICE_JSON))
        dj["model"] = "Anbernic RG ARC-D"
        dj["usb"] = {"gadget": {"udc": "fcc00000.usb", "role": "peripheral", "cable": "extcon",
                                "max_speed": "high-speed"}}
        r.write("/usr/share/thimsy/device.json", json.dumps(dj))
        r.write("/sys/class/udc/fcc00000.usb/state", "not attached\n")
        r.write("/sys/class/extcon/extcon0/state", "USB=0\nUSB-HOST=0\nSDP=0\nCDP=0\nDCP=0\n")
        r.write("/run/thimsy/unit-serial", "c3d9b8674f4b94f6\n")
        r.write("/run/thimsy/props/sys.thimsy.nano.first_frame", "1")
        r.write("/proc/sys/fs/mqueue/msg_max", "10\n")
        r.tool("umtprd", LONG_RUNNING)

    def cable(self, state: str) -> None:
        self.r.write("/sys/class/extcon/extcon0/state", state)
        msg = "change@/devices/fake/extcon0\nACTION=change\nSUBSYSTEM=extcon\n\n"
        fd = os.open(self.r.p("/run/fake-hw/uevent"), os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, msg.encode())
        os.close(fd)

    def usb_log(self) -> str:
        return self.r.read("/run/fake-hw/usb.log")

    def umtprd_log(self) -> str:
        """The session's own lines about the responder: written as it acts, unlike the tool's."""
        return "\n".join(x for x in self.log().splitlines() if " Usb: umtprd " in x)

    def gadget(self, rel: str) -> str:
        return self.r.read(self.GADGET + "/" + rel).strip()

    def test_a_computer_connects_and_unplugs(self):
        wait_for(lambda: self.prop("sys.thimsy.usb.supported") == "1", what="file transfer supported")
        wait_for(lambda: self.prop("sys.thimsy.usb.state") == "unplugged", what="unplugged")
        self.assertEqual(self.gadget("idVendor"), "0x1d6b")
        self.assertEqual(self.gadget("idProduct"), "0x0100")
        self.assertEqual(self.gadget("strings/0x409/manufacturer"), "Thimsy")
        self.assertEqual(self.gadget("strings/0x409/product"), "Anbernic RG ARC-D")
        self.assertRegex(self.gadget("strings/0x409/serialnumber"), r"^[0-9A-F]{16}$")
        self.assertEqual(self.gadget("max_speed"), "high-speed")
        self.assertTrue(os.path.islink(self.r.p(self.GADGET + "/configs/c.1/ffs.mtp")))
        self.assertNotIn("started", self.umtprd_log())
        # A charger is not a computer.
        self.cable("USB=0\nDCP=1\n")
        wait_for(lambda: self.prop("sys.thimsy.usb.state") == "charger", what="a charger")
        self.sync()
        self.assertNotIn("started", self.umtprd_log())
        # A computer: a config, the responder and the UDC's bind.
        self.cable("USB=1\nSDP=1\n")
        wait_for(lambda: self.ran("umtprd"), what="umtprd started")
        self.assertEqual(self.ran("umtprd")[0], "umtprd -conf " + self.r.p("/run/thimsy/usb/umtprd.conf"))
        # umtprd's queue is of 20 messages and it is not root: the kernel's 10 refuses it (EINVAL).
        self.assertEqual(self.r.read("/proc/sys/fs/mqueue/msg_max").strip(), "20")
        conf = self.r.read("/run/thimsy/usb/umtprd.conf")
        self.assertIn("loop_on_disconnect 0\n", conf)
        self.assertIn('manufacturer "Thimsy"\n', conf)
        self.assertIn("usb_max_packet_size 0x200\n", conf)
        self.assertNotIn("sync_when_close", conf)
        self.assertEqual(conf.count("storage "), 16)
        wait_for(lambda: self.gadget("UDC") == "fcc00000.usb", what="the UDC bound")
        pid = int(self.r.read("/run/thimsy/usb/umtprd.pid").strip())
        wait_for(lambda: self.prop("sys.thimsy.usb.responder") == str(pid), what="the responder named")
        wait_for(lambda: self.prop("sys.thimsy.usb.state") == "connecting", what="connecting")
        # The host configures the device.
        self.r.write("/sys/class/udc/fcc00000.usb/state", "configured\n")
        wait_for(lambda: self.prop("sys.thimsy.usb.state") == "connected", what="connected")
        self.set_prop("sys.thimsy.session.request", "1:usb:transfer:on")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "1:ok", what="usb:transfer:on answered")
        # A connection that is up is kept.
        self.assertEqual(self.umtprd_log().count("started"), 1)
        self.assertEqual(self.prop("sys.thimsy.usb.responder"), str(pid))
        # Eject (W40-D8d): the computer is told first, then the slot's bind goes. While the
        # responder has a file of the card open (the fake's usb-busy), the eject is refused and
        # the computer gets the card back.
        self.uevent("add", "mmcblk2", "disk")
        self.uevent("add", "mmcblk2p1", "partition")
        wait_for(lambda: (self.volume("1234-ABCD") or {}).get("state") == "mounted", what="the card mounted")
        wait_for(lambda: re.search(r"^bind \S*/storage/1234-ABCD (\S+) ", self.usb_log(), re.M), what="the card in its slot")
        slot = re.search(r"^bind \S*/storage/1234-ABCD (\S+) ", self.usb_log(), re.M).group(1)
        self.r.write("/run/fake-hw/usb-busy", "")
        self.set_prop("sys.thimsy.session.request", "3:eject:1234-ABCD")
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("3:"), what="a busy eject answered")
        self.assertEqual(self.prop("sys.thimsy.session.done"), "3:error:busy: a computer is copying a file on it")
        self.assertEqual(self.volume("1234-ABCD")["state"], "mounted")
        log = self.usb_log()
        self.assertLess(log.rindex("mq unmount:SD card"), log.rindex("mq mount:SD card"))
        os.unlink(self.r.p("/run/fake-hw/usb-busy"))
        self.set_prop("sys.thimsy.session.request", "4:eject:1234-ABCD")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "4:ok", what="the eject")
        self.assertEqual(self.volume("1234-ABCD")["state"], "ejected")
        log = self.usb_log()
        self.assertLess(log.rindex("mq unmount:SD card"), log.rindex("release " + slot))
        self.assertGreater(log.rindex("mq unmount:SD card"), log.rindex("mq mount:SD card"))
        # Pulled and put in again: offered again.
        self.uevent("remove", "mmcblk2p1", "partition")
        wait_for(lambda: self.volume("1234-ABCD") is None, what="the card gone")
        self.uevent("add", "mmcblk2p1", "partition")
        wait_for(lambda: self.usb_log().count("mq mount:SD card") > log.count("mq mount:SD card"),
                 what="the card offered again")
        self.assertNotIn("writeout", self.usb_log())
        # Unplugged: unbound, the responder stopped, and the next connection gets a new serial.
        self.r.write("/sys/class/udc/fcc00000.usb/state", "not attached\n")
        self.cable("USB=0\nSDP=0\n")
        wait_for(lambda: self.prop("sys.thimsy.usb.state") == "unplugged", what="unplugged again")
        self.assertEqual(self.prop("sys.thimsy.usb.responder"), "")
        self.assertEqual(self.gadget("UDC"), "")
        self.assertEqual(self.prop("sys.thimsy.usb.serial"), "1")
        wait_for(lambda: not os.path.exists(self.r.p("/run/thimsy/usb/umtprd.pid")), what="the pid file gone")
        # What the computer copied is written out by a child.
        wait_for(lambda: "writeout /dev/mmcblk2p1" in self.usb_log(), what="the card written out")
        self.set_prop("sys.thimsy.session.request", "2:usb:transfer:off")
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("2:error:"), what="a bad usb verb")
        self.assertIsNone(self.proc.poll())


class ComputerHoldsTheDevice(SessionCase):
    """A sleep with a computer connected over USB (modules/Usb.h): the screen goes off and the device
    dozes with the connection up and Nano parked; the computer gone, it suspends."""

    cable = UsbTransfer.cable
    TIMEOUT = 5.0   # the Screen Timeout these tests set

    @classmethod
    def prepare(cls, r: Root) -> None:
        UsbTransfer.prepare.__func__(cls, r)
        r.write("/storage/.config/thimsy/persist.props", "persist.thimsy.system.screen_off_timeout=5000\n", 0o600)

    def pull(self) -> None:
        self.r.write("/sys/class/udc/fcc00000.usb/state", "not attached\n")
        self.cable("USB=0\nSDP=0\n")

    def suspends(self) -> int:
        return self.log().count("sleep: suspend ")

    def power(self) -> None:
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")

    def screen_off(self) -> None:
        self.power()
        wait_for(lambda: self.prop("sys.thimsy.power.held") == "1" and self.prop("sys.thimsy.power.state") == "sleeping",
                 what="the screen off, Nano parked")

    def connect(self) -> None:
        self.cable("USB=1\nSDP=1\n")
        wait_for(lambda: self.prop("sys.thimsy.usb.responder"), what="the responder")
        wait_for(lambda: self.prop("sys.thimsy.usb.state") == "connecting", what="bound")
        self.r.write("/sys/class/udc/fcc00000.usb/state", "configured\n")
        wait_for(lambda: self.prop("sys.thimsy.usb.state") == "connected", what="connected")

    def held(self) -> None:
        # held comes first, then the doze's steps.
        wait_for(lambda: self.prop("sys.thimsy.power.held") == "1" and self.prop("sys.thimsy.power.state") == "sleeping",
                 what="the screen off, Nano parked")
        self.assertEqual(self.prop("sys.thimsy.usb.state"), "connected")
        self.assertNotIn("sleep: suspend ", self.log())

    def test_01_power_and_the_lid_turn_the_screen_off_and_on_without_a_suspend(self):
        self.connect()
        pid = self.prop("sys.thimsy.usb.responder")
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")
        self.held()
        time.sleep(1.2)   # past the press that began it
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake")
        self.assertEqual(self.prop("sys.thimsy.power.held"), "0")
        # Nano's own screen timeout asks for the same sleep.
        self.set_prop("sys.thimsy.session.request", "1:sleep")
        self.held()
        self.set_prop("sys.thimsy.session.request", "2:sleep")   # asked again: nothing changes
        time.sleep(1.2)
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake again")
        self.keys("event2", "SW_LID 1\n")
        self.held()
        self.keys("event2", "SW_LID 0\n")
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="the lid opened")
        self.set_prop("sys.thimsy.session.request", "3:sleep")
        self.held()
        self.assertEqual(self.prop("sys.thimsy.usb.responder"), pid)

    def test_02_the_cable_pulled_completes_the_sleep_after_the_screen_timeout(self):
        pulled = time.monotonic()
        self.pull()
        time.sleep(3.0)   # past the hold's 2 s: still up, the screen still off
        self.assertEqual(self.suspends(), 0)
        self.assertEqual(self.prop("sys.thimsy.power.state"), "sleeping")
        wait_for(lambda: self.suspends() == 1, what="the suspend")
        self.assertGreaterEqual(time.monotonic() - pulled, self.TIMEOUT - 0.2)
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="the wake")
        self.assertEqual(self.prop("sys.thimsy.power.held"), "0")

    def test_03_back_on_the_cable_inside_the_wait_holds_and_power_inside_it_wakes(self):
        before = self.suspends()
        self.connect()
        self.screen_off()
        self.pull()
        time.sleep(3.0)
        self.connect()
        time.sleep(self.TIMEOUT)
        self.assertEqual(self.suspends(), before)
        self.assertEqual(self.prop("sys.thimsy.power.state"), "sleeping")
        self.pull()
        time.sleep(3.0)
        self.power()
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake")
        self.assertEqual(self.prop("sys.thimsy.power.held"), "0")
        time.sleep(self.TIMEOUT)
        self.assertEqual(self.suspends(), before)

    def test_04_a_closed_lid_does_not_wait(self):
        before = self.suspends()
        self.connect()
        self.keys("event2", "SW_LID 1\n")
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "sleeping", what="the screen off")
        pulled = time.monotonic()
        self.pull()
        wait_for(lambda: self.suspends() == before + 1, what="the suspend")
        self.assertLess(time.monotonic() - pulled, self.TIMEOUT - 0.5)
        self.keys("event2", "SW_LID 0\n")
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake")
        # Closed during the wait: it ends there.
        self.connect()
        time.sleep(1.2)
        self.screen_off()
        self.pull()
        time.sleep(2.5)
        self.assertEqual(self.suspends(), before + 1)
        closed = time.monotonic()
        self.keys("event2", "SW_LID 1\n")
        wait_for(lambda: self.suspends() == before + 2, what="the lid's suspend")
        self.assertLess(time.monotonic() - closed, 1.5)
        self.keys("event2", "SW_LID 0\n")


    def test_05_power_after_the_pull_does_not_wait(self):
        before = self.suspends()
        self.connect()
        time.sleep(1.2)
        pulled = time.monotonic()
        self.pull()
        wait_for(lambda: self.prop("sys.thimsy.usb.state") != "connected", what="the pull seen")
        self.power()
        wait_for(lambda: self.suspends() == before + 1, what="the suspend")
        self.assertLess(time.monotonic() - pulled, self.TIMEOUT - 0.5)
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake")

    def test_06_a_port_that_never_answered_is_not_waited_for(self):
        before = self.suspends()
        self.cable("USB=1\nSDP=1\n")
        wait_for(lambda: self.prop("sys.thimsy.usb.state") == "connecting", what="bound")
        began = time.monotonic()
        time.sleep(1.2)   # past the wake before
        self.screen_off()
        wait_for(lambda: self.suspends() == before + 1, timeout=20.0, what="the suspend")
        self.assertLess(time.monotonic() - began, 10.0 + self.TIMEOUT - 1.0)   # the hold alone
        self.pull()


class KeepReadOnlyIsAFifo(SessionCase):
    """/storage/.config/thimsy is a folder Nano's user can make names in. A FIFO where the list of
    drives kept read-only belongs is not waited on: the session starts (a plain open of it, with no
    writer, held the start for good) and says the list was not read."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.fifo("/storage/.config/thimsy/keep-read-only")

    def test_the_session_starts(self):
        wait_for(lambda: "keep-read-only not read: " in self.log(), what="the refusal")
        self.assertIn("is not a regular file", self.log())
        self.assertIsNone(self.proc.poll())


class KeepReadOnlyIsALink(SessionCase):
    """A link there is not followed, whatever it names."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/elsewhere/list", "1234-ABCD\n")
        r.link("/storage/.config/thimsy/keep-read-only", r.p("/elsewhere/list"))

    def test_the_link_is_not_read(self):
        wait_for(lambda: "keep-read-only not read: " in self.log(), what="the refusal")
        self.assertIsNone(self.proc.poll())


class KeepReadOnlyIsAFile(SessionCase):
    """The usual case stays quiet: a regular file is read, with no line in the log."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/keep-read-only", "1234-ABCD\n")

    def test_nothing_is_logged(self):
        self.assertNotIn("keep-read-only not read", self.log())


# A Nano that says which run it is on its standard output, which the session sends to nano.log.
NANO_SAYS = TOOL + r"""n=$(($(cat "$THIMSY_ROOT/nano.runs" 2>/dev/null || echo 0) + 1))
echo "$n" > "$THIMSY_ROOT/nano.runs"
echo "nano run $n"
exec sleep 1000
"""


class NanoLogIsRemadeBeforeEachStart(SessionCase):
    """Nano's output goes to log/nano/nano.log, which root opens for it in Nano's own folder (nano's
    0700 on a device, the test's user's here). Nano, or a game as nano, can remove that name at any
    time. Before each start the session makes it again as the folder owner's (giveFileIn) and opens
    it without O_CREAT, so root never makes a file of its own in Nano's folder: a root-owned
    nano.log would shut Nano's log ring out of it (PR #98 review)."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.tool("thimsy-nano", NANO_SAYS)

    def test_a_removed_nano_log_is_remade_for_the_next_nano(self):
        rel = "/run/thimsy/log/nano/nano.log"
        wait_for(lambda: "nano run 1" in self.r.read(rel), what="the first Nano's line in nano.log")
        st = os.stat(self.r.p("/run/thimsy/log/nano"))
        self.assertEqual(stat.S_IMODE(st.st_mode), 0o700)
        self.assertEqual(st.st_uid, os.geteuid())
        for name in ("overlay.log", "rescue.log", "game.log"):
            self.assertTrue(os.path.isfile(self.r.p("/run/thimsy/log/nano/" + name)), name)
        os.remove(self.r.p(rel))
        os.kill(int(self.r.read("/run/thimsy/nano.pid").strip()), signal.SIGKILL)
        wait_for(lambda: "nano run 2" in self.r.read(rel), what="the next Nano's line in a remade nano.log")
        st = os.lstat(self.r.p(rel))
        self.assertTrue(stat.S_ISREG(st.st_mode))
        self.assertEqual(st.st_uid, os.geteuid())
        self.assertEqual(stat.S_IMODE(st.st_mode), 0o644)
        self.assertNotIn("nano run 1", self.r.read(rel))


def usb_serial_for(unit_serial: str) -> str:
    """core/UsbGadget.cpp serialFor: FNV-1a 64 over "thimsy-usb:" and the unit's serial."""
    h = 1469598103934665603
    for c in ("thimsy-usb:" + unit_serial).encode():
        h = ((h ^ c) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return "%016X" % h


class UsbSlotRootIsALink(SessionCase):
    """The slots' root is a name in /run/thimsy, where Nano's user can make one first. A link there
    is refused before anything is mounted or made through it: no file transfer, and the folder the
    link names stays empty (the session used to make the slot folders, and mount, through the name)."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        UsbTransfer.prepare(r)
        os.makedirs(r.p("/victim"))
        r.link("/run/thimsy/mtp", r.p("/victim"))

    def test_no_transfer_and_nothing_is_made_through_the_link(self):
        wait_for(lambda: self.prop("sys.thimsy.usb.supported") == "0", what="file transfer refused")
        self.assertIn("no file transfer: ", self.log())
        self.assertIn("no link followed", self.log())
        self.assertEqual(os.listdir(self.r.p("/victim")), [])
        self.assertTrue(os.path.islink(self.r.p("/run/thimsy/mtp")))
        self.assertIsNone(self.proc.poll())


class UsbSerialIsALink(SessionCase):
    """/run/thimsy/unit-serial is read only as the session's own regular file: a link there (Nano's
    user can make one) is not read through, and the device tree's serial is used."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        UsbTransfer.prepare(r)
        os.unlink(r.p("/run/thimsy/unit-serial"))
        r.write("/elsewhere/serial", "someone-elses\n")
        r.link("/run/thimsy/unit-serial", r.p("/elsewhere/serial"))
        r.write("/proc/device-tree/serial-number", b"0123456789abcdef\0")

    def test_the_device_trees_serial_is_used(self):
        wait_for(lambda: self.prop("sys.thimsy.usb.supported") == "1", what="file transfer supported")
        serial = self.r.read("/sys/kernel/config/usb_gadget/thimsy/strings/0x409/serialnumber").strip()
        self.assertEqual(serial, usb_serial_for("0123456789abcdef"))
        self.assertNotEqual(serial, usb_serial_for("someone-elses"))
        self.assertIn("unit serial not read: ", self.log())


class UsbSerialIsAFifo(SessionCase):
    """A FIFO at /run/thimsy/unit-serial is not waited on: the session starts, and the gadget is made
    with the device tree's serial (a plain open of the FIFO held the session's start for good)."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        UsbTransfer.prepare(r)
        os.unlink(r.p("/run/thimsy/unit-serial"))
        r.fifo("/run/thimsy/unit-serial")
        r.write("/proc/device-tree/serial-number", b"0123456789abcdef\0")

    def test_the_session_starts_and_uses_the_device_trees_serial(self):
        wait_for(lambda: self.prop("sys.thimsy.usb.supported") == "1", what="file transfer supported")
        serial = self.r.read("/sys/kernel/config/usb_gadget/thimsy/strings/0x409/serialnumber").strip()
        self.assertEqual(serial, usb_serial_for("0123456789abcdef"))
        self.assertIn("unit serial not read: ", self.log())


class UsbAdopt(SessionCase):
    """A session that restarts with a computer connected (W40-D8d; mtp_plan.md 4.2): the gadget's
    UDC file names the UDC and the pid file a live umtprd, so the Usb module takes the connection
    over (no gadget made again, no new umtprd) with the slots the last session kept, and hears of
    that umtprd's end through a pidfd: a fresh connection follows, from the tool directory."""

    leftover = None

    @classmethod
    def prepare(cls, r: Root) -> None:
        UsbTransfer.prepare(r)
        r.write("/sys/class/extcon/extcon0/state", "USB=1\nSDP=1\n")
        r.write("/sys/class/udc/fcc00000.usb/state", "configured\n")
        r.write(UsbTransfer.GADGET + "/UDC", "fcc00000.usb\n")
        cls.leftover = subprocess.Popen(["umtprd-left-over", "60"], executable="/bin/sleep", start_new_session=True)
        r.write("/run/thimsy/usb/umtprd.pid", "%d\n" % cls.leftover.pid)
        r.write("/run/thimsy/usb/slots", "0\t1\tsame\t0\tGONE-0001\t/storage/GONE-0001\n")

    @classmethod
    def tearDownClass(cls) -> None:
        super().tearDownClass()
        if cls.leftover and cls.leftover.poll() is None:
            cls.leftover.kill()
        if cls.leftover:
            cls.leftover.wait()

    def test_the_connection_is_taken_over(self):
        pid = self.leftover.pid
        wait_for(lambda: "Usb: adopted umtprd %d" % pid in self.log(), what="the connection adopted")
        wait_for(lambda: self.prop("sys.thimsy.usb.state") == "connected", what="connected")
        self.assertEqual(self.prop("sys.thimsy.usb.responder"), str(pid))
        self.assertEqual(self.ran("umtprd"), [])
        self.assertFalse(os.path.exists(self.r.p(UsbTransfer.GADGET + "/idVendor")))   # not made again
        # The kept slot's drive is not mounted now: the computer is told it went.
        wait_for(lambda: "mq unmount:Game card" in self.r.read("/run/fake-hw/usb.log"), what="unmount:Game card")
        # The adopted umtprd ends: heard through its pidfd, and a fresh connection follows.
        self.leftover.kill()
        self.leftover.wait()
        wait_for(lambda: self.ran("umtprd"), what="a fresh umtprd")
        self.assertIn("umtprd %d ended" % pid, self.log())
        wait_for(lambda: self.prop("sys.thimsy.usb.responder") not in ("", str(pid)), what="the new responder")
        self.assertIsNone(self.proc.poll())


class ModuleRegistry(SessionCase):
    """The session's module registry (core/Module.h, session.md "Modules"): the log lists every module
    of src/modules, unclaimed verbs keep the built-in errors, and uevents of subsystems nobody
    declared are dropped. The modules' own E2E steps come with them."""

    def uevent_of(self, subsystem: str, extra: str = "") -> None:
        # A record ends at a blank line (parseTextUevents), whatever extra ends with.
        if extra and not extra.endswith("\n"):
            extra += "\n"
        msg ="change@/devices/fake/x\nACTION=change\nSUBSYSTEM=%s\n%s\n" % (subsystem, extra)
        fd = os.open(self.r.p("/run/fake-hw/uevent"), os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, msg.encode())
        os.close(fd)

    def test_the_registry_with_this_builds_modules(self):
        wait_for(lambda: " modules:" in self.log(), what="the module list in the log")
        line = [x for x in self.log().splitlines() if " modules:" in x][0]
        names = line.split("modules:", 1)[1].split()
        # Every module of the source runs (the Makefile finds them by the same names), so none drops
        # out of the build, or fails to start, unseen. Leds has nothing to drive here and says so.
        folder = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "src", "modules")
        source = {f[:-4] for f in os.listdir(folder) if f.endswith(".cpp")} - {"ModuleList"}
        self.assertEqual(names, sorted(source - {"Leds"}))
        self.assertIn("Leds: no RGB LEDs to drive", self.log())
        claimed = [x.split("module verb ", 1)[1] for x in self.log().splitlines() if " module verb " in x]

        # Nano's environment: the GPU pack's, and with no module the session's own card as before.
        wait_for(lambda: self.ran("nano-env"), what="Nano's environment")
        self.assertEqual(self.ran("nano-env")[0], "nano-env GALLIUM_DRIVER=softpipe LIBGL_ALWAYS_SOFTWARE=1 ALSA_CARD=1")

        # A verb no module claims keeps the built-in table's answer.
        self.assertNotIn("poweroff:", claimed)
        self.set_prop("sys.thimsy.session.request", "1:poweroff:now")
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("1:"), what="poweroff:now answered")
        self.assertEqual(self.prop("sys.thimsy.session.done"), "1:error:poweroff takes no argument")
        self.assertNotIn("poweroff requested", self.r.read("/dev/kmsg"))
        self.set_prop("sys.thimsy.session.request", "2:no-such-module-verb:x")
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("2:"), what="unknown verb answered")
        self.assertEqual(self.prop("sys.thimsy.session.done"), "2:error:unknown request 'no-such-module-verb'")

        # Events of a subsystem nobody declared are dropped unread; the session goes on. A block
        # event right after it shows the dropped record was read first.
        self.uevent_of("thimsy_test_nobody", "X=1")
        self.uevent("remove", "mmcblk9", "disk")
        wait_for(lambda: "removed mmcblk9" in self.log(), what="the block event after the dropped one")
        self.set_prop("sys.thimsy.session.request", "3:brightness:20")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "3:ok", what="the session still answers")
        self.assertIsNone(self.proc.poll())


# --- SESSION-SYS's modules (linux/docs/session.md, "System modules") -----------------------------

# A family hook that lists the profiles, as the rk3566 hook does, and logs each action.
HOOK_WITH_PROFILES = ("#!/bin/sh\n"
                      "# thimsy-hook-actions: boot deferred sleep-pre sleep-post fixedperf-on fixedperf-off "
                      "perf-stock perf-max perf-powersave\n"
                      'echo "hook $*" >> "$THIMSY_ROOT/commands.log"\n')

# thimsy-swap's stand-in: compressed memory of 1 GB with nothing in it, and its answer.
SWAP = TOOL.replace('$(basename "$0")', "thimsy-swap") + (
    'mkdir -p "$THIMSY_ROOT/run/thimsy-swap"\n'
    'echo "ok state=memory backing=1 size=1073741824 file=0 used=0 stored=0 mem=0 wrote=0" '
    '> "$THIMSY_ROOT/run/thimsy-swap/result"\n')

FAN_DEVICE = dict(DEVICE_JSON, fan={"hwmon": "pwmfan", "auto_enable": 2, "min": 60, "max": 255,
                                    "thermal_zone": "soc-thermal"})


class PersistKeys:
    """Writes persist.props as libthimsy's store does (sorted key=value lines, replaced atomically),
    keeping the keys already there (the session's modules write some)."""

    def persist(self) -> dict:
        return parse_persist(self.r.read("/storage/.config/thimsy/persist.props"))

    def set_persist(self, key: str, value: str) -> None:
        self.r.persist_edit({key: value})

    def ask(self, seq: int, body: str, timeout: float = 30.0) -> str:
        self.set_prop("sys.thimsy.session.request", "%d:%s" % (seq, body))
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("%d:" % seq), timeout,
                 what="%s answered" % body)
        return self.prop("sys.thimsy.session.done").split(":", 1)[1]


class SystemModules(PersistKeys, SessionCase):
    """SESSION-SYS's session modules on the real binary: Performance Mode, the fixed mode and Battery
    Saver through the family hook (a charger turns the saver off), the clocks (set-time, sync-time
    through D40time, Set via Internet), compressed memory through thimsy-swap, Fan Speed on a fake hwmon,
    the host name from System Name, and last Restore Default Settings, which reboots."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/usr/share/thimsy/family/rk3566/hook", HOOK_WITH_PROFILES, 0o755)
        r.write("/etc/init.d/deferred/D40time", TOOL.replace('$(basename "$0")', "D40time"), 0o755)
        r.write("/usr/libexec/thimsy/swap", SWAP, 0o755)
        r.write("/proc/meminfo", "MemTotal:        1048576 kB\nMemAvailable:     900000 kB\n")
        r.write("/usr/share/thimsy/device.json", json.dumps(FAN_DEVICE))
        r.write("/sys/class/hwmon/hwmon0/name", "pwmfan\n")
        r.write("/sys/class/hwmon/hwmon0/pwm1", "0\n")
        r.write("/sys/class/hwmon/hwmon0/pwm1_enable", "2\n")
        r.write("/sys/class/thermal/thermal_zone0/type", "soc-thermal\n")
        r.write("/sys/class/thermal/thermal_zone0/temp", "45000\n")
        r.write("/sys/class/power_supply/battery/type", "Battery\n")
        r.write("/sys/class/power_supply/usb/type", "USB\n")
        r.write("/sys/class/power_supply/usb/online", "0\n")

    def supply_event(self) -> None:
        msg = "change@/devices/fake/usb\nACTION=change\nSUBSYSTEM=power_supply\nPOWER_SUPPLY_NAME=usb\n\n"
        fd = os.open(self.r.p("/run/fake-hw/uevent"), os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, msg.encode())
        os.close(fd)

    def test_01_performance_mode_and_battery_saver(self):
        wait_for(lambda: "Perf: started" in self.log(), what="the Perf module")
        self.assertEqual(self.ran("hook perf-"), [])   # the boot keeps its clocks until the menu shows
        self.assertEqual(self.ask(1, "perf:max"), "ok")
        wait_for(lambda: self.ran("hook perf-max"), what="the hook's perf-max")
        self.assertEqual(self.prop("sys.thimsy.perf.action"), "perf-max")
        self.assertEqual(self.ask(2, "perf:fixed-on"), "ok")
        wait_for(lambda: self.ran("hook fixedperf-on"), what="fixedperf-on")
        self.assertEqual(self.ask(3, "perf:fixed-off"), "ok")
        wait_for(lambda: len(self.ran("hook perf-max")) == 2, what="the mode again after fixedperf-off")
        self.assertIn("hook fixedperf-off", self.commands())
        self.assertTrue(self.ask(4, "perf:turbo").startswith("error:unknown performance mode"))
        # Battery Saver: powersave whatever the mode; a charger coming online turns it off.
        self.set_persist("persist.thimsy.power.saver", "1")
        wait_for(lambda: self.ran("hook perf-powersave"), what="the saver's powersave")
        self.r.write("/sys/class/power_supply/usb/online", "1\n")
        self.supply_event()
        wait_for(lambda: self.persist().get("persist.thimsy.power.saver") == "0", what="the saver off")
        wait_for(lambda: len(self.ran("hook perf-max")) == 3, what="the mode back")
        self.assertIn("Battery Saver off: a charger came online", self.log())

    def test_02_the_clocks(self):
        self.assertEqual(self.ask(5, "set-time:1767268800000"), "ok")
        self.assertEqual(self.r.read("/run/fake-hw/clock"), "1767268800000\n")
        self.assertEqual(self.r.read("/run/fake-hw/rtc"), "2026-01-01 12:00:00\n")
        self.assertTrue(self.ask(6, "set-time:soon").startswith("error:bad time"))
        self.assertEqual(self.ask(7, "sync-time"), "ok")
        self.assertIn("D40time sync", self.commands())
        self.set_persist("persist.thimsy.time.ntp", "0")
        wait_for(lambda: self.ran("D40time stop"), what="Set via Internet off")
        self.set_persist("persist.thimsy.time.ntp", "1")
        wait_for(lambda: self.ran("D40time start"), what="Set via Internet on")

    def test_03_compressed_memory(self):
        self.assertEqual(self.ran("thimsy-swap"), [])   # not before D15swap says it is there
        self.set_prop("sys.thimsy.swap.ready", "1")
        wait_for(lambda: self.ran("thimsy-swap status"), what="thimsy-swap")
        wait_for(lambda: self.prop("sys.thimsy.swap.state") == "memory", what="the state")
        # Nothing on the card. Set after the state: a busy machine reads it before it is there.
        wait_for(lambda: self.prop("sys.thimsy.swap.size_mb") == "0", what="the size")
        self.set_persist("persist.gammaos.swap.size_mb", "0")
        wait_for(lambda: "Swap: Virtual Memory Off" in self.log(), what="the setting")

    def test_04_fan_speed(self):
        # Auto (unset) at start: the kernel's control.
        self.assertEqual(self.r.read("/sys/class/hwmon/hwmon0/pwm1_enable"), "2")
        self.set_persist("persist.gammaos.fan_mode", "max")
        wait_for(lambda: self.r.read("/sys/class/hwmon/hwmon0/pwm1") == "255", what="the fan at max")
        self.assertEqual(self.r.read("/sys/class/hwmon/hwmon0/pwm1_enable"), "1")
        # Cool with the built-in curve: 40 % at 45 C, 60 + 195 * 40 %.
        self.set_persist("persist.gammaos.fan_mode", "cool")
        wait_for(lambda: self.r.read("/sys/class/hwmon/hwmon0/pwm1") == "138", what="the cool curve at 45 C")

    def test_05_system_name(self):
        # W40-C9: the session sets the host name from Nano's System Name (the fake hardware's file).
        wait_for(lambda: self.r.read("/run/fake-hw/hostname") != "", what="the host name at start")
        self.set_persist("persist.gammaos.nano.system_name", "Kris's Pad")
        wait_for(lambda: self.r.read("/run/fake-hw/hostname") == "kris-s-pad\n", what="the new host name")
        self.logs("SystemName: host name kris-s-pad")

    def test_09_restore_default_settings_reboots(self):
        self.assertEqual(self.ask(9, "factory-reset"), "ok")
        self.assertEqual(self.r.read("/storage/.factory-reset"), "erase-2\n")
        wait_for(lambda: self.ran("reboot"), what="the reboot")
        # Nano says "Restarting...", not "Shutting down..." (CU-SHUTDOWN-4).
        self.assertEqual(self.prop("sys.thimsy.shutdown_started"), "1")
        self.assertEqual(self.prop("sys.thimsy.shutdown_restart"), "1")


# --- what Nano's user can ask of root ------------------------------------------------------------
#
# On a device Nano and the pad daemon run as ordinary users and write requests and keys the session
# acts on as root. These classes send each through the real binary: the accepted ones run exactly
# their program, the malformed ones run nothing. Dropping to nano's user and the cgroup's limits need
# root and a kernel, which --fake-hw has not: tests/privileges_test.cpp and shader_compile_test.cpp.

# D35bluetooth on a unit without a controller: start exits 3 (RadioVerbs.h kBtNoneStatus).
D35BLUETOOTH = TOOL.replace('$(basename "$0")', "D35bluetooth") + '[ "$1" = start ] && exit 3\nexit 0\n'

# The shell gate: notes how many arguments it got (one: the command, unsplit) and the command.
PAD_SHELL = """#!/bin/sh
echo "pad-shell $# [$1]" >> "$THIMSY_ROOT/commands.log"
case $1 in refuse*) exit 127 ;; esac
"""

# thimsy-ssh-passwd: the password comes on its standard input and becomes the stored hash.
# "public" stands for the published default, which it refuses with status 3.
SSH_PASSWD = TOOL + """read -r pw
[ "$pw" != public ] || exit 3
[ "$pw" = "Sesame 12" ] && echo "thimsy-ssh-passwd read the password" >> "$THIMSY_ROOT/commands.log"
mkdir -p "$THIMSY_ROOT/storage/.config/thimsy/ssh"
echo '$5$salt$hash' > "$THIMSY_ROOT/storage/.config/thimsy/ssh/root.hash"
"""


class RequestsRunAsRoot(PersistKeys, SessionCase):
    """The Radios, PadShell, Debug, WriteBuffer and ShaderCompile modules, and the built-in sleep,
    scrape, quit-game and reboot requests, on the real binary. The steps run in order; the last one
    reboots."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/etc/init.d/deferred/D35bluetooth", D35BLUETOOTH, 0o755)
        r.write("/etc/init.d/deferred/D50ssh", TOOL.replace('$(basename "$0")', "D50ssh"), 0o755)
        r.write("/usr/share/thimsy/net/wpa-action", TOOL.replace('$(basename "$0")', "wpa-action"), 0o755)
        os.makedirs(r.p("/sys/class/net/wlan0/wireless"))
        os.makedirs(r.p("/sys/class/net/eth0"))
        r.write("/proc/sys/vm/dirty_bytes", "33554432\n")
        r.write("/proc/sys/vm/dirty_background_bytes", "16777216\n")
        r.tool("thimsy-pad-shell", PAD_SHELL)
        r.tool("thimsy-ssh-passwd", SSH_PASSWD)
        r.tool("thimsy-shaderc")

    def test_01_wifi_and_bluetooth(self):
        scripts = lambda: [c for c in self.commands() if c.startswith(("D30net ", "D35bluetooth ", "wpa-action "))]
        self.assertEqual(self.ask(1, "wifi:on"), "ok")
        for seq, body, why in ((2, "wifi:apply:../wlan0:0a", "bad interface name"),
                               (3, "wifi:apply:-a:0a", "bad interface name"),
                               (4, "wifi:apply:wlan0:0a;reboot", "bad network id"),
                               (5, "wifi:apply:wlan0:", "bad network id"),
                               (6, "wifi:apply:eth0:0a", "not a wireless interface"),
                               (7, "wifi:reload", "wifi takes on, off or apply")):
            self.assertEqual(self.ask(seq, body), "error:" + why, body)
        self.assertEqual(self.ask(8, "wifi:apply:wlan0:0a1b"), "ok")
        self.assertEqual(self.ask(9, "bt:on"), "error:none")
        self.assertEqual(self.ask(10, "bt:off"), "ok")
        self.assertEqual(self.ask(11, "wifi:off"), "ok")
        # One script at a time and each answered at its end, so this list is whole.
        self.assertEqual(scripts(), ["D30net start", "wpa-action wlan0 APPLY 0a1b", "D35bluetooth start",
                                     "D35bluetooth stop", "D30net stop"])

    def test_02_a_button_actions_command(self):
        key = lambda number: "sys.thimsy.padd.shell.%d" % (number % 8)
        self.assertEqual(self.ask(20, "pad-shell"), "error:no command")
        self.assertEqual(self.ask(21, "pad-shell:reboot"), "error:pad-shell takes no argument")
        self.set_prop(key(22), "x" * 92)
        self.assertEqual(self.ask(22, "pad-shell"), "error:bad command")
        self.set_prop(key(23), "echo one; echo 'two  three'")
        self.assertEqual(self.ask(23, "pad-shell"), "ok")
        self.assertEqual(self.prop(key(23)), "")   # taken: the next press does not run it again
        self.logs("button action's command ended: exit 0")
        self.set_prop(key(24), "refuse this")
        self.assertEqual(self.ask(24, "pad-shell"), "ok")
        self.logs("button action's command ended: refused by the shell gate or not found (127)")
        # Handed over whole, as one argument, and never written to the log.
        self.assertEqual(self.ran("pad-shell"), ["pad-shell 1 [echo one; echo 'two  three']", "pad-shell 1 [refuse this]"])
        self.assertNotIn("echo one", self.log())

        # As padd asks: in its own key, here two presses the session was away for, behind a request of
        # Nano's. All three are carried out, and Nano's answer stays.
        self.set_prop("sys.thimsy.session.request", "25:dance")
        self.set_prop(key(1), "echo first")
        self.set_prop(key(2), "echo second")
        self.set_prop("sys.thimsy.padd.request", "1:pad-shell\n2:pad-shell")
        wait_for(lambda: len(self.ran("pad-shell")) == 4, what="both commands")
        self.assertEqual(self.ran("pad-shell")[2:], ["pad-shell 1 [echo first]", "pad-shell 1 [echo second]"])
        wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("25:error:unknown"), what="Nano's answer")
        # Those it has read stay in the key, and do not run again.
        self.set_prop("sys.thimsy.padd.request", "1:pad-shell\n2:pad-shell\n3:quit-game")
        self.logs("request: quit-game (#3)")
        self.logs("not done: error:no game")
        self.assertEqual(self.log().count("request: pad-shell (#1)"), 1)
        self.assertTrue(self.prop("sys.thimsy.session.done").startswith("25:error:unknown"))

    def test_03_ssh_only_with_a_password_of_the_users_own(self):
        wait_for(lambda: self.ran("D50ssh"), what="SSH stopped at the start")
        self.assertEqual(self.ran("D50ssh"), ["D50ssh stop"])
        # No password yet: USB debugging does not switch on.
        self.set_persist("persist.thimsy.usb.debug", "1")
        wait_for(lambda: self.persist().get("persist.thimsy.usb.debug") == "0", what="the switch put back")
        self.logs("debugging on with no password or key of the user's own: refusing")
        self.assertEqual(self.ask(30, "debug:password-set"), "error:no")

        nonce, rel = "0123456789abcdef", "/run/thimsy/nano/sshpw."
        self.assertEqual(self.ask(31, "debug:set-password:../../passwd"), "error:bad nonce")
        self.assertEqual(self.ask(32, "debug:set-password:" + nonce), "error:no password file")
        # A link in the file's place is not followed; it goes, and what it names stays.
        self.r.write("/elsewhere/secret", "Sesame 12\n", 0o600)
        self.r.link(rel + nonce, self.r.p("/elsewhere/secret"))
        self.assertEqual(self.ask(33, "debug:set-password:" + nonce), "error:no password file")
        self.assertFalse(os.path.lexists(self.r.p(rel + nonce)))
        self.assertEqual(self.r.read("/elsewhere/secret"), "Sesame 12\n")
        self.assertEqual(self.ran("thimsy-ssh-passwd"), [])

        self.r.write(rel + nonce, "Sesame 12\n", 0o600)
        self.assertEqual(self.ask(34, "debug:set-password:" + nonce), "ok")
        self.assertFalse(os.path.lexists(self.r.p(rel + nonce)))
        self.assertEqual(self.ran("thimsy-ssh-passwd"),
                         ["thimsy-ssh-passwd --stdin", "thimsy-ssh-passwd read the password"])
        for text in (self.log(), self.r.read("/run/thimsy/log/deferred.log"), self.r.read("/commands.log")):
            self.assertNotIn("Sesame", text)
        self.assertEqual(self.prop("sys.thimsy.ssh.credential"), "1")
        self.assertEqual(self.prop("sys.thimsy.ssh.password"), "1")
        self.r.write(rel + nonce, "public\n", 0o600)
        self.assertEqual(self.ask(35, "debug:set-password:" + nonce), "error:public password")
        self.assertEqual(self.prop("sys.thimsy.ssh.password"), "1")
        self.set_persist("persist.thimsy.usb.debug", "1")
        wait_for(lambda: "D50ssh start" in self.commands(), what="SSH started")
        self.set_persist("persist.thimsy.usb.debug", "0")
        wait_for(lambda: len(self.ran("D50ssh stop")) == 2, what="SSH stopped")

    def test_04_the_write_buffers_size(self):
        vm = lambda: (self.r.read("/proc/sys/vm/dirty_bytes").strip(),
                      self.r.read("/proc/sys/vm/dirty_background_bytes").strip())
        self.set_prop("sys.thimsy.wbuf.cap", "8388608")
        wait_for(lambda: self.prop("sys.thimsy.wbuf.applied") == "8388608", what="8 MiB applied")
        self.assertEqual(vm(), ("8388608", "4194304"))
        for bad in ("0", "1073741824", "8388608;reboot"):
            self.set_prop("sys.thimsy.wbuf.cap", bad)
            self.logs('write buffer: refused "%s"' % bad)
        self.assertEqual(vm(), ("8388608", "4194304"))
        self.assertEqual(self.prop("sys.thimsy.wbuf.applied"), "8388608")

    def test_05_a_shader_compile(self):
        job = "/run/thimsy/shaderc/job"
        self.assertEqual(self.ask(50, "shaderc"), "error:no job")
        self.r.write("/elsewhere/job", "id 5\npreset /p.slangp\n")
        self.r.link(job, self.r.p("/elsewhere/job"))
        self.assertEqual(self.ask(51, "shaderc"), "error:no job")   # a link is not followed
        os.unlink(self.r.p(job))
        self.r.write(job, "id 6\npreset /p.slangp\nbinary /bin/sh\n")   # only what Nano may choose
        self.assertEqual(self.ask(52, "shaderc"), "error:unknown line: binary")
        self.r.write(job, "id 7\npreset /storage/s/crt.slangp\nroot /storage/s\n")
        self.assertEqual(self.ask(53, "shaderc"), "ok")
        wait_for(lambda: self.prop("sys.thimsy.shaderc.result") == "7 exited 0", what="the compile's result")
        runs = self.ran("thimsy-shaderc")
        self.assertEqual(len(runs), 1)
        self.assertTrue(runs[0].startswith("thimsy-shaderc --preset /storage/s/crt.slangp --cache %s --meta " %
                                           self.r.p("/storage/.cache/thimsy/shaders")), runs[0])
        self.assertIn(" --root /storage/s --max-mem ", runs[0])

    def test_06_quit_game_never_reaches_nano_padd_or_the_session(self):
        # sys.thimsy.game.pid is a key other programs write: a stale one can name any process.
        nano = int(self.r.read("/run/thimsy/nano.pid").strip())
        padd = int(self.r.read("/run/thimsy/padd.pid").strip())
        for seq, pid in ((60, nano), (61, padd), (62, self.proc.pid), (63, 1), (64, 0)):
            self.set_prop("sys.thimsy.game.pid", str(pid))
            self.assertEqual(self.ask(seq, "quit-game"), "error:no game", pid)
        self.set_prop("sys.thimsy.game.pid", "")
        self.assertNotIn("signal 15 to group", self.log())
        self.assertEqual(self.nano_exits(), 0)

    def test_07_sleep_and_scrape(self):
        self.assertEqual(self.ask(70, "sleep"), "ok")   # answered before the device sleeps
        self.logs("sleep: suspend /sys/power/state mem")
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake")
        self.assertEqual(self.ask(71, "scrape"), "ok")
        wait_for(lambda: self.ran("thimsy-nano-scrape"), what="the scraper")
        self.logs("scraper exited (exit 0)")

    def test_08_reboot(self):
        os.makedirs(self.r.p("/run/thimsy/boot"), exist_ok=True)   # rcS's
        self.assertEqual(self.ask(80, "reboot"), "ok")
        wait_for(lambda: self.ran("reboot"), what="reboot")
        self.assertIn("thimsy-session: reboot requested", self.r.read("/dev/kmsg"))
        self.assertRegex(self.r.read("/run/thimsy/boot/shutdown"), r"^reboot \d+\.\d\d \d+\.\d\d\n$")   # rcK's
        self.assertEqual(self.ran("poweroff"), [])


class AnExt4DriveWaitsForADecision(PersistKeys, SessionCase):
    """An ext4 drive whose files are another user's is mounted read-only until the user decides
    (OA-29): a respawned session finds it so in mountinfo, keep-read-only:<id> is remembered in the
    list, take-ownership:<id> reaches the mounter, and neither touches a drive with nothing to
    decide. Last, the power-off request."""

    ID = "10111213-1415-1617-1819-1a1b1c1d1e1f"   # ext4_image's UUID
    LIST = "/storage/.config/thimsy/keep-read-only"

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/dev/mmcblk2", gpt_image([(1, BASIC_DATA, ""), (5, BASIC_DATA, "ext")]))
        r.partition(SLOT2, "mmcblk2", 5, "ext")
        r.write("/dev/mmcblk2p5", ext4_image())
        # The deferred services ran under the session before this one, which had already said they
        # were done; their breadcrumb is not there (rcD could not write it).
        r.write("/run/thimsy/session/deferred-started", "1\n")
        r.write("/run/thimsy/props/sys.thimsy.boot.deferred_done", "1")
        r.write("/run/thimsy/props/sys.thimsy.nano.first_frame", "1")
        r.write("/proc/self/mountinfo",
                "22 1 179:3 / / ro,relatime shared:1 - erofs /dev/mmcblk1p3 ro\n"
                "40 22 179:33 / /storage/1234-ABCD rw,noatime shared:9 - vfat /dev/mmcblk2p1 rw\n"
                "41 22 179:37 / /storage/%s ro,noatime shared:10 - ext4 /dev/mmcblk2p5 rw\n" % cls.ID)

    def test_01_the_drive_is_found_undecided(self):
        self.assertEqual(self.volume(self.ID)["state"], "mounted")
        self.assertEqual(self.volume(self.ID)["ownership"], "needs_decision")
        self.assertEqual(self.volume("1234-ABCD")["state"], "mounted")
        self.assertNotIn("ownership", self.volume("1234-ABCD"))
        self.assertEqual(self.ran("mount "), [])
        self.assertEqual(self.prop("sys.thimsy.boot.deferred_done"), "1")
        self.assertNotIn("waiting for rcD to finish", self.log())

    def test_02_the_requests(self):
        self.assertEqual(self.ask(1, "keep-read-only:../x"), "error:bad volume id")
        self.assertEqual(self.ask(2, "keep-read-only:AAAA-BBBB"), "error:no mounted drive AAAA-BBBB")
        self.assertEqual(self.ask(3, "take-ownership:1234-ABCD"),
                         "error:drive 1234-ABCD has no ownership decision pending")
        self.assertFalse(os.path.exists(self.r.p(self.LIST)))
        self.assertEqual(self.ask(4, "keep-read-only:" + self.ID), "ok")
        self.assertEqual(self.r.read(self.LIST), self.ID + "\n")
        self.assertEqual(self.volume(self.ID)["ownership"], "declined")
        # Fake hardware has no owners to change: the mounter's own refusal is what comes back, and
        # the drive and the choice stay as they were.
        self.assertEqual(self.ask(5, "take-ownership:" + self.ID),
                         "error:taking ownership failed: not with fake hardware")
        self.assertEqual(self.volume(self.ID)["state"], "mounted")
        self.assertEqual(self.volume(self.ID)["ownership"], "declined")
        self.assertEqual(self.r.read(self.LIST), self.ID + "\n")

    def test_03_poweroff(self):
        self.assertEqual(self.ask(6, "poweroff"), "ok")
        wait_for(lambda: self.ran("poweroff"), what="poweroff")
        self.assertEqual(self.prop("sys.thimsy.shutdown_started"), "1")
        self.assertEqual(self.prop("sys.thimsy.shutdown_restart"), "0")
        self.assertEqual(self.ran("reboot"), [])
        # Until init stops the session: nothing else is taken, a sleep above all.
        self.assertEqual(self.ask(7, "sleep"), "error:shutting down")
        self.assertEqual(self.ask(8, "scrape"), "error:shutting down")
        self.assertNotIn("thimsy-session: sleep", self.r.read("/dev/kmsg"))


class APowerOffThatFails(PersistKeys, SessionCase):
    """BusyBox's poweroff ends with an error: the session says so and asks init itself (on the device:
    fake hardware signals no init). A shutdown an earlier session left marked is not this one's."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.tool("poweroff", TOOL + "exit 1\n")
        r.write("/run/thimsy/props/sys.thimsy.shutdown_started", "1")

    def test_the_failure_is_seen(self):
        self.assertNotEqual(self.prop("sys.thimsy.shutdown_started"), "1")
        self.assertEqual(self.ask(1, "poweroff"), "ok")
        wait_for(lambda: "poweroff failed (exit 1): asking init itself" in self.r.read("/dev/kmsg"),
                 what="the failure in the kernel log")
        self.assertEqual(self.prop("sys.thimsy.shutdown_started"), "1")


class SafeModeBoot(PersistKeys, SessionCase):
    """The boot after reboot:safe: sys.thimsy.safe_mode=1 for this boot only (the flag is cleared),
    and reboot:safe sets the flag again and reboots."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props", "persist.thimsy.safe_mode_next=1\n", 0o600)

    def test_safe_mode_lasts_one_boot(self):
        wait_for(lambda: self.prop("sys.thimsy.safe_mode") == "1", what="safe mode")
        self.assertNotIn("persist.thimsy.safe_mode_next", self.persist())
        self.assertIn("thimsy-session: SafeMode: safe mode", self.r.read("/dev/kmsg"))
        self.assertEqual(self.ask(1, "reboot:safe"), "ok")
        self.assertEqual(self.persist().get("persist.thimsy.safe_mode_next"), "1")
        wait_for(lambda: self.ran("reboot"), what="the reboot")


class SessionPower(SessionCase):
    """SESSION-POWER (DECISIONS.md CU-SESSION-POWER): the low-battery notice for Nano's banner, the
    volume mirror Nano's bar reads (Y-2b), function + Volume stepping the brightness over a game
    (C-9b), and the 7 s Power hold's orderly shutdown with the game closed first (OA-17). The steps
    run in order; the last one shuts the session down."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        # A battery at 15 %, discharging: the Battery module warns once at its start.
        d = "/sys/class/power_supply/battery"
        r.write(d + "/type", "Battery\n")
        r.write(d + "/present", "1\n")
        r.write(d + "/capacity", "15\n")
        r.write(d + "/status", "Discharging\n")
        r.write("/sys/class/power_supply/ac/type", "Mains\n")
        r.write("/sys/class/power_supply/ac/online", "0\n")

    def test_01_a_low_battery_is_a_notice_for_nanos_banner(self):
        wait_for(lambda: self.prop("sys.gammaos.prompt.toast") == "1", what="the banner generation")
        toast = json.loads(self.r.read("/storage/.config/thimsy/data/system/nano_prompt/toast.json"))
        self.assertEqual(toast, {"v": 1, "gen": 1, "kind": "notice", "key": "battery_low", "arg": "15",
                                 "duration_ms": 4000})
        self.assertIn("Battery: notice battery_low 15", self.log())

    def test_02_the_volume_mirror_follows_the_keys(self):
        persist = lambda: self.r.read("/storage/.config/thimsy/persist.props")
        # At start: the session's level (60 by default) as Nano's index out of 20.
        wait_for(lambda: "persist.gammaos.nano.volume=12" in persist(), what="the mirror at start")
        self.assertIn("persist.gammaos.nano.volmax=20", persist())
        steps = self.prop("sys.thimsy.hud.volume.n")
        self.keys("event1", "KEY_VOLUMEUP 1\nKEY_VOLUMEUP 0\n")
        wait_for(lambda: "persist.gammaos.nano.volume=13" in persist(), what="the mirror after a key")
        # Parity-08: each step counts after its level, so Nano's bar sees a step at the limit too.
        self.assertEqual(self.prop("sys.thimsy.hud.volume"), "65")
        self.assertEqual(int(self.prop("sys.thimsy.hud.volume.n")), int(steps or "0") + 1)
        self.keys("event1", "KEY_VOLUMEUP 1\nKEY_VOLUMEUP 0\n" * 7)   # 65 -> 100
        wait_for(lambda: self.prop("sys.thimsy.hud.volume") == "100", what="the volume at 100")
        wait_for(lambda: "persist.gammaos.nano.volume=20" in persist(), what="the mirror at 100")
        at_limit = int(self.prop("sys.thimsy.hud.volume.n"))
        self.keys("event1", "KEY_VOLUMEUP 1\nKEY_VOLUMEUP 0\n")   # Volume Up at 100: the same level
        wait_for(lambda: int(self.prop("sys.thimsy.hud.volume.n")) == at_limit + 1, what="a step at the limit")
        self.assertEqual(self.prop("sys.thimsy.hud.volume"), "100")

    def test_02a_the_volume_request_sets_a_level(self):
        # The Control Center's slider (DUAL-PANEL-b2, CU-DUAL-PANEL-6): a level, with no volume bar.
        persist = lambda: self.r.read("/storage/.config/thimsy/persist.props")
        hud = self.prop("sys.thimsy.hud.volume")
        self.set_prop("sys.thimsy.session.request", "70:volume:40")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "70:ok", what="the volume request")
        wait_for(lambda: any(c.endswith(" 40%") for c in self.ran("amixer")), what="amixer at 40 %")
        wait_for(lambda: "persist.gammaos.nano.volume=8" in persist(), what="the mirror after the request")
        self.assertEqual(self.prop("sys.thimsy.hud.volume"), hud)   # no bar for the slider (parity-08)
        self.assertEqual(self.prop("sys.thimsy.hud.brightness"), "")
        self.assertEqual(self.prop("sys.thimsy.hud.brightness.n"), "")

    def test_03_function_and_volume_step_the_brightness_over_a_game(self):
        game = subprocess.Popen(["sleep", "60"], start_new_session=True)
        try:
            self.set_prop("sys.thimsy.game.pid", str(game.pid))
            self.set_prop("sys.thimsy.padd.fn", "1")
            amixer = len(self.ran("amixer"))
            steps = self.prop("sys.thimsy.hud.volume.n")
            used = self.prop("sys.thimsy.padd.fn_used")
            self.keys("event1", "KEY_VOLUMEUP 1\nKEY_VOLUMEUP 0\n")
            # 100 of 255 is level 100; one step of 26 is 126, 49 %, 125 of 255.
            wait_for(lambda: self.r.read("/sys/class/backlight/backlight/brightness").strip() == "125",
                     what="the brightness step")
            # The step tells padd the function button was used in a chord (CU-PADD-CHORDS-4).
            wait_for(lambda: self.prop("sys.thimsy.padd.fn_used") not in ("", used), what="fn_used written")
            wait_for(lambda: "persist.gammaos.nano.brightness=126" in
                     self.r.read("/storage/.config/thimsy/persist.props"), what="Nano's brightness record")
            # Parity-08: the step's level for the parked overlay's bar over the game.
            self.assertEqual(self.prop("sys.thimsy.hud.brightness"), "126")
            self.assertEqual(self.prop("sys.thimsy.hud.brightness.n"), "1")
            self.assertEqual(self.prop("sys.thimsy.hud.volume.n"), steps)   # the volume did not move
            self.set_prop("sys.thimsy.padd.fn", "0")
            self.keys("event1", "KEY_VOLUMEDOWN 1\nKEY_VOLUMEDOWN 0\n")
            wait_for(lambda: len(self.ran("amixer")) == amixer + 1, what="the volume again")
        finally:
            self.set_prop("sys.thimsy.padd.fn", "0")
            if game.poll() is None:
                game.kill()
                game.wait()

    def test_04_holding_power_seven_seconds_shuts_down_in_order(self):
        game = subprocess.Popen(["sleep", "60"], start_new_session=True)
        try:
            self.set_prop("sys.thimsy.game.pid", str(game.pid))
            pressed = time.monotonic()
            self.keys("event0", "KEY_POWER 1\n")
            wait_for(lambda: "power hold: orderly" in self.log(), what="the 7 s hold")
            # The hold really was 7 s: a lower bound only, which load can only widen
            # (the press is stamped before it is sent, the line seen after it is
            # written), so it cannot flake; the wait's timeout is just a failure bound.
            self.assertGreaterEqual(time.monotonic() - pressed, 6.9)
            self.assertEqual(self.prop("sys.thimsy.shutdown_started"), "1")
            # The game is closed first, then the power-off.
            game.wait(timeout=30)
            wait_for(lambda: self.ran("poweroff"), what="poweroff")
            log = self.log()
            self.assertLess(log.index("closing the game"), log.index("going on with the shutdown"))
            self.assertIn("thimsy-session: poweroff requested (power held 7 s)", self.r.read("/dev/kmsg"))
            wait_for(lambda: "power hold: guard" in self.log(), what="the 60 s guard")
            self.keys("event0", "KEY_POWER 0\n")
        finally:
            if game.poll() is None:
                game.kill()
                game.wait()


class JackSense(SessionCase):
    """EQ's Jack module (modules/Jack.h, DECISIONS.md CU-EQ-3): sys.thimsy.audio.headphones follows
    the headphone jack. An extcon jack (Android's source) is read at each extcon uevent; an input
    switch (an ASoC jack: no uevent on a plug) is polled only while Enable EQ with Speaker Only
    needs it."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/sys/class/extcon/extcon0/state", "HEADPHONE=0\nMICROPHONE=0\n")
        r.write("/sys/class/extcon/extcon1/state", "USB=1\nUSB-HOST=0\n")   # not a jack
        # The switch node: SW_HEADPHONE_INSERT (bit 2) only, so the key reader leaves it alone; on
        # fake hardware its state is a plain file of switch lines.
        r.write("/sys/class/input/event6/device/name", "rk817_ext Headphones\n")
        r.write("/sys/class/input/event6/device/capabilities/sw", "4\n")
        r.write("/dev/input/event6", "SW_HEADPHONE_INSERT 0\n")

    def extcon_uevent(self) -> None:
        msg = "change@/devices/fake/extcon/extcon0\nACTION=change\nSUBSYSTEM=extcon\nNAME=jack\n\n"
        fd = os.open(self.r.p("/run/fake-hw/uevent"), os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, msg.encode())
        os.close(fd)

    def set_persist(self, key: str, value: str) -> None:
        AudioOutput.set_persist(self, key, value)

    def headphones_become(self, value: str, what: str) -> None:
        # Jack's publish() sets the key before it logs the change, so the log line that goes
        # with a change is waited for too, never read at once after the key moves.
        wait_for(lambda: self.prop("sys.thimsy.audio.headphones") == value, what=what)

    def test_the_key_follows_the_jack(self):
        self.headphones_become("0", "the key at start")
        log = self.log()
        self.assertIn("Jack: headphone jack from extcon extcon0 input event6 (switch, polled while needed)", log)
        self.assertNotIn("extcon1", log)
        # A plug in the extcon jack: heard through its uevent.
        self.r.write("/sys/class/extcon/extcon0/state", "HEADPHONE=1\nMICROPHONE=0\n")
        self.extcon_uevent()
        self.headphones_become("1", "headphones in by the extcon")
        wait_for(lambda: "Jack: headphones in (extcon extcon0), after an extcon uevent" in self.log(),
                 what="the extcon uevent's log line")
        self.r.write("/sys/class/extcon/extcon0/state", "HEADPHONE=0\nMICROPHONE=0\n")
        self.extcon_uevent()
        self.headphones_become("0", "headphones out by the extcon")
        # The switch: read once Enable EQ needs it (Speaker Only is on by default), then polled.
        self.r.write("/dev/input/event6", "SW_HEADPHONE_INSERT 1\n")
        self.set_persist("persist.sys.gammaeq.enable", "1")
        self.headphones_become("1", "headphones in by the switch")
        wait_for(lambda: "Jack: headphones in (input event6), after a reader needs it" in self.log(),
                 what="the switch read's log line")
        self.r.write("/dev/input/event6", "SW_HEADPHONE_INSERT 0\n")
        self.headphones_become("0", "headphones out by the poll")
        wait_for(lambda: "Jack: headphones out, after the poll" in self.log(), what="the poll's log line")
        self.assertIsNone(self.proc.poll())


class GpuDriverLoads(SessionCase):
    """BOOT-1S 1.5: S03modules loads the GPU's driver beside the session's start. Nano starts once the mark
    says that it is there."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/run/thimsy/boot/gpudriver", "1.40\n")
        cls.marked = 0.0

        def loaded() -> None:   # a moment after the session has come to wait
            wait_for(lambda: " modules: " in r.read("/run/thimsy/log/session.log"), what="the modules")
            time.sleep(0.5)
            cls.marked = time.time()
            r.write("/run/thimsy/boot/gpudriver-done", "1.60\n")

        t = threading.Thread(target=loaded)
        t.start()
        cls.addClassCleanup(t.join)

    def test_nano_waits_for_it(self):
        wait_for(lambda: "nano started" in self.r.read("/dev/kmsg"), what="Nano")
        self.assertRegex(self.log(), r"waited \d+ ms for the GPU's driver")
        self.assertGreater(os.stat(self.r.p("/run/thimsy/nano.pid")).st_mtime, self.marked - 0.05)


class GpuDriverHangs(SessionCase):
    """A driver whose load never ends holds Nano for 3 s, not for good."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/run/thimsy/boot/gpudriver", "1.40\n")

    def test_nano_starts_all_the_same(self):
        wait_for(lambda: "nano started" in self.r.read("/dev/kmsg"), what="Nano")
        self.assertIn("the GPU's driver is still loading after 3000 ms: going on", self.log())


class NanoEndsWithTheSession(SessionCase):
    """CU-SHUTDOWN-12: the session stops as soon as Nano has gone."""

    IGNORES = ""          # what Nano does with SIGTERM
    TAKES = (0.0, 2.0)    # seconds, from the session's SIGTERM to its end
    GIVES_UP = False

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.tool("thimsy-nano", TOOL + cls.IGNORES + 'echo "nano-up" >> "$THIMSY_ROOT/commands.log"\nexec sleep 600\n')

    @classmethod
    def tearDownClass(cls) -> None:
        if not cls.proc:
            return
        began = time.monotonic()
        super().tearDownClass()
        took = time.monotonic() - began
        log = cls.r.read("/run/thimsy/log/session.log")
        try:
            os.killpg(cls.nano, signal.SIGKILL)
        except ProcessLookupError:
            pass
        if not cls.TAKES[0] <= took < cls.TAKES[1]:
            raise AssertionError("the session took %.2f s to stop" % took)
        if ("Nano did not end within 2 s" in log) != cls.GIVES_UP or "thimsy-session stopped" not in log:
            raise AssertionError("its log ends:\n" + log[-2000:])

    def test_nano_runs(self):
        wait_for(lambda: self.ran("nano-up"), what="Nano")
        type(self).nano = int(self.r.read("/run/thimsy/nano.pid"))


class NanoThatIgnoresTheEnd(NanoEndsWithTheSession):
    """Two seconds, and the session stops without it: rcK's SIGKILL is for what is left."""

    IGNORES = "trap '' TERM\n"
    TAKES = (2.0, 6.0)
    GIVES_UP = True


class InputDevicesTold(SessionCase):
    """CU-ARCD-PAD-MENUS-4: a mouse that joins or leaves is told to the running programs (the udev
    group; on fake hardware a file), once its node may be opened, with what it can do."""

    CAPS = "PRODUCT=3/46d/c077/111\nNAME=\"A Mouse\"\nPROP=0\nEV=17\nKEY=70000 0 0 0 0\nREL=903\n"

    def input_uevent(self, action: str, devpath: str) -> None:
        node = devpath.rsplit("/", 1)[1]
        msg = "%s@%s\nACTION=%s\nDEVPATH=%s\nSUBSYSTEM=input\nDEVNAME=input/%s\nSEQNUM=9\n\n" % (
            action, devpath, action, devpath, node)
        fd = os.open(self.r.p("/run/fake-hw/uevent"), os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, msg.encode())
        os.close(fd)

    def plug(self, devpath: str, caps: str) -> None:
        node = devpath.rsplit("/", 1)[1]
        self.r.write("/sys" + devpath.rsplit("/", 1)[0] + "/uevent", caps)
        self.r.write("/sys" + devpath + "/dev", "13:71\n")
        os.makedirs(self.r.p("/sys/class/input"), exist_ok=True)
        os.symlink(self.r.p("/sys" + devpath), self.r.p("/sys/class/input/" + node))
        self.input_uevent("add", devpath)

    def told(self):
        text = self.r.read("/run/fake-hw/udev") or ""
        return [dict(l.split("=", 1) for l in rec.splitlines()[1:]) for rec in text.split("\n\n") if rec]

    def test_a_mouse_joins_and_leaves(self):
        usb = "/devices/platform/usb/input/input12/event12"
        self.plug(usb, self.CAPS)
        wait_for(lambda: len(self.told()) == 1, what="the mouse to be told")
        ev = self.told()[0]
        self.assertEqual((ev["ACTION"], ev["DEVNAME"], ev["SEQNUM"]), ("add", "input/event12", "9"))
        self.assertEqual((ev["KEY"], ev["REL"]), ("70000 0 0 0 0", "903"))
        # A controller is not told: padd hides its node.
        self.plug("/devices/platform/usb/input/input13/event13",
                  "EV=20000b\nKEY=7fff000000000000 0 0 0 0\nABS=3003f\n")
        # One made by a program waits until the session knows whose it is.
        self.plug("/devices/virtual/input/input14/event14", self.CAPS)
        self.uevent_barrier()
        self.assertEqual(len(self.told()), 1)
        wait_for(lambda: len(self.told()) == 2, what="the made mouse to be told")
        self.assertEqual(self.told()[1]["DEVNAME"], "input/event14")
        # Gone from sysfs before the removal is read, as with a real one.
        os.unlink(self.r.p("/sys/class/input/event12"))
        shutil.rmtree(self.r.p("/sys/devices/platform/usb/input/input12"))
        self.input_uevent("remove", usb)
        wait_for(lambda: len(self.told()) == 3, what="the removal to be told")
        ev = self.told()[2]
        self.assertEqual((ev["ACTION"], ev["DEVNAME"], ev["REL"]), ("remove", "input/event12", "903"))


class MultiVolume(PersistKeys, SessionCase):
    """AUDIO-BT's Multi-Volume (core/AudioRoute.h; DECISIONS.md CU-AUDIO-BT): while
    persist.gammaos.audio.multivolume is on, the speaker and the headphones keep a level each
    (persist.thimsy.audio.volume.<output>), and a plug puts the other output's level on the mixer at
    once. The shared level is where an output without its own starts."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props",
                "persist.gammaos.audio.multivolume=true\npersist.thimsy.audio.volume=50\n")
        r.write("/sys/class/extcon/extcon0/state", "HEADPHONE=0\nMICROPHONE=0\n")

    def plug(self, on: bool) -> None:
        self.r.write("/sys/class/extcon/extcon0/state", "HEADPHONE=%d\nMICROPHONE=0\n" % (1 if on else 0))
        msg = "change@/devices/fake/extcon/extcon0\nACTION=change\nSUBSYSTEM=extcon\nNAME=jack\n\n"
        fd = os.open(self.r.p("/run/fake-hw/uevent"), os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, msg.encode())
        os.close(fd)
        wait_for(lambda: self.prop("sys.thimsy.audio.headphones") == ("1" if on else "0"), what="the jack")

    def test_each_output_keeps_its_level(self):
        # Multi-Volume on: the Jack module publishes the jack.
        wait_for(lambda: self.prop("sys.thimsy.audio.headphones") == "0", what="the jack at start")
        self.keys("event1", "KEY_VOLUMEUP 1\nKEY_VOLUMEUP 0\n")
        wait_for(lambda: self.ran("amixer"), what="amixer")
        self.assertEqual(self.ran("amixer"), ["amixer -q -c 1 -M sset Master playback 55%"])
        wait_for(lambda: self.persist().get("persist.thimsy.audio.volume.speaker") == "55", what="the speaker's level")
        self.assertEqual(self.persist().get("persist.thimsy.audio.volume"), "50")   # left alone
        # Headphones in: their own level, the shared one the first time, on the mixer at once.
        self.plug(True)
        wait_for(lambda: len(self.ran("amixer")) == 2, what="the headphones' level")
        self.assertEqual(self.ran("amixer")[1], "amixer -q -c 1 -M sset Master playback 50%")
        self.assertIn("volume: output speaker -> headphones, level from persist.thimsy.audio.volume.headphones",
                      self.log())
        self.keys("event1", "KEY_VOLUMEDOWN 1\nKEY_VOLUMEDOWN 0\n")
        wait_for(lambda: len(self.ran("amixer")) == 3, what="a step on the headphones")
        self.assertEqual(self.ran("amixer")[2], "amixer -q -c 1 -M sset Master playback 45%")
        wait_for(lambda: self.persist().get("persist.thimsy.audio.volume.headphones") == "45",
                 what="the headphones' level kept")
        # Headphones out: the speaker's level again.
        self.plug(False)
        wait_for(lambda: len(self.ran("amixer")) == 4, what="the speaker's level back")
        self.assertEqual(self.ran("amixer")[3], "amixer -q -c 1 -M sset Master playback 55%")
        self.assertEqual(self.persist().get("persist.thimsy.audio.volume.speaker"), "55")
        self.assertIsNone(self.proc.poll())


class MultiVolumeSwitched(PersistKeys, SessionCase):
    """Multi-Volume turned off and on: the level that plays stays, the key that holds it from then on
    takes it, no amixer runs, and the next volume key steps from it. The headphone jack is an input
    switch, which the Jack module reads only while Multi-Volume is on."""

    SWITCH = "persist.gammaos.audio.multivolume"
    SHARED = "persist.thimsy.audio.volume"
    LEVEL = "amixer -q -c 1 -M sset Master playback %d%%"

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props",
                "persist.gammaos.audio.multivolume=true\npersist.thimsy.audio.volume=60\n"
                "persist.thimsy.audio.volume.headphones=90\npersist.thimsy.audio.volume.speaker=30\n")
        r.write("/sys/class/input/event6/device/name", "rk817_ext Headphones\n")
        r.write("/sys/class/input/event6/device/capabilities/sw", "4\n")
        r.write("/dev/input/event6", "SW_HEADPHONE_INSERT 0\n")

    def kept(self, key: str, level: int) -> None:
        wait_for(lambda: self.persist().get(key) == str(level), what="%s at %d" % (key, level))

    def test_the_level_that_plays_stays(self):
        wait_for(lambda: self.prop("sys.thimsy.audio.headphones") == "0", what="the jack at start")
        # Off, the speaker at 30 and the shared level 60: 30 stays, and Volume Up gives 35, not 65.
        self.set_persist(self.SWITCH, "false")
        self.kept(self.SHARED, 30)
        self.keys("event1", "KEY_VOLUMEUP 1\nKEY_VOLUMEUP 0\n")
        wait_for(lambda: self.ran("amixer"), what="a step with one level")
        self.assertEqual(self.ran("amixer"), [self.LEVEL % 35])
        self.kept(self.SHARED, 35)
        self.assertEqual(self.persist().get("persist.thimsy.audio.volume.speaker"), "30")
        # On, the speaker's own level still 30: 35 stays, and Volume Down gives 30, not 25.
        self.set_persist(self.SWITCH, "true")
        self.kept("persist.thimsy.audio.volume.speaker", 35)
        self.keys("event1", "KEY_VOLUMEDOWN 1\nKEY_VOLUMEDOWN 0\n")
        wait_for(lambda: len(self.ran("amixer")) == 2, what="a step on the speaker")
        self.assertEqual(self.ran("amixer")[1], self.LEVEL % 30)
        self.kept("persist.thimsy.audio.volume.speaker", 30)
        # Off, headphones put in unseen, and on: the plug is read only now. Their older 90 stays away.
        self.set_persist(self.SWITCH, "false")
        self.kept(self.SHARED, 30)
        self.r.write("/dev/input/event6", "SW_HEADPHONE_INSERT 1\n")
        self.assertEqual(self.prop("sys.thimsy.audio.headphones"), "0")
        self.set_persist(self.SWITCH, "true")
        self.kept("persist.thimsy.audio.volume.headphones", 30)
        self.assertEqual(self.prop("sys.thimsy.audio.headphones"), "1")
        self.keys("event1", "KEY_VOLUMEUP 1\nKEY_VOLUMEUP 0\n")
        wait_for(lambda: len(self.ran("amixer")) == 3, what="a step on the headphones")
        self.assertEqual(self.ran("amixer")[2], self.LEVEL % 35)
        self.kept("persist.thimsy.audio.volume.headphones", 35)
        # Again and again, the plug moved unseen each time: the switch goes on just as the session is busy with
        # its own write of the shared level, and it may see the switch before the Jack module has. The other
        # keys are set louder with the switch, so a level of 35 in one is the session's own.
        for n in range(8):
            for plug, own in (("0", "speaker"), ("1", "headphones")):
                self.r.persist_edit({self.SWITCH: "false", self.SHARED: "60"})
                self.kept(self.SHARED, 35)
                self.r.write("/dev/input/event6", "SW_HEADPHONE_INSERT %s\n" % plug)
                self.r.persist_edit({self.SWITCH: "true", "persist.thimsy.audio.volume.headphones": "90",
                                     "persist.thimsy.audio.volume.speaker": "90"})
                self.kept("persist.thimsy.audio.volume." + own, 35)
                self.assertEqual(self.prop("sys.thimsy.audio.headphones"), plug, "round %d" % n)
        self.assertEqual(len(self.ran("amixer")), 3, "a level was set with no volume key")
        self.assertIsNone(self.proc.poll())


class MultiVolumeAtStart(PersistKeys, SessionCase):
    """The device starts with Multi-Volume on, the speaker at 80 and the headphones at 20: D20sound leaves
    the volume at its lowest and says so in sys.thimsy.audio.restore, and the session then sets the level
    of the output that plays, whichever played at power-off."""

    RESTORE = "sys.thimsy.audio.restore"
    LEVEL = "amixer -q -c 1 -M sset Master playback %d%%"
    SWITCH = "true"
    JACK = 0

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props",
                "persist.gammaos.audio.multivolume=%s\npersist.thimsy.audio.volume=50\n"
                "persist.thimsy.audio.volume.headphones=20\npersist.thimsy.audio.volume.speaker=80\n" % cls.SWITCH)
        r.write("/sys/class/extcon/extcon0/state", "HEADPHONE=%d\nMICROPHONE=0\n" % cls.JACK)

    def jack_read(self) -> None:
        wait_for(lambda: self.prop("sys.thimsy.audio.headphones") == str(self.JACK), what="the jack at start")
        self.sync()

    def test_the_speakers_own_level(self):
        self.jack_read()
        self.assertEqual(self.prop(self.RESTORE), "own")
        self.assertEqual(self.ran("amixer"), [])   # D20sound would undo it
        self.set_prop(self.RESTORE, "lowest")
        wait_for(lambda: self.ran("amixer"), what="the speaker's level")
        self.sync()
        self.assertEqual(self.ran("amixer"), [self.LEVEL % 80])
        self.assertEqual(self.prop(self.RESTORE), "")
        self.keys("event1", "KEY_VOLUMEUP 1\nKEY_VOLUMEUP 0\n")
        wait_for(lambda: len(self.ran("amixer")) == 2, what="a step on the speaker")
        self.assertEqual(self.ran("amixer")[1], self.LEVEL % 85)


class MultiVolumeStartWithHeadphones(MultiVolumeAtStart):
    """The same with headphones put in while the device was off."""

    JACK = 1

    def test_the_speakers_own_level(self):
        self.jack_read()
        wait_for(lambda: self.ran("amixer"), what="the headphones' level as the jack is read")
        self.set_prop(self.RESTORE, "lowest")
        wait_for(lambda: len(self.ran("amixer")) == 2, what="the headphones' level after D20sound")
        self.sync()
        self.assertEqual(self.ran("amixer"), [self.LEVEL % 20] * 2)   # never the speaker's
        self.assertEqual(self.prop(self.RESTORE), "")


class MultiVolumeStartD20SoundSilent(MultiVolumeAtStart):
    """D20sound never says that it is done (it could not write the key): the level is set once rcD ends."""

    def test_the_speakers_own_level(self):
        self.jack_read()
        self.set_prop("sys.thimsy.nano.first_frame", "1")
        wait_for(lambda: self.ran("amixer"), what="the speaker's level at rcD's end")
        self.sync()
        self.assertEqual(self.ran("amixer"), [self.LEVEL % 80])
        self.assertEqual(self.prop(self.RESTORE), "")


class MultiVolumeOffAtStart(MultiVolumeAtStart):
    """Multi-Volume off: D20sound restores the level, and the session sets none."""

    SWITCH = "false"

    def test_the_speakers_own_level(self):
        self.jack_read()
        self.assertEqual(self.prop(self.RESTORE), "")
        self.set_prop("sys.thimsy.nano.first_frame", "1")
        wait_for(lambda: self.prop("sys.thimsy.boot.deferred_done") == "1", what="rcD's end")
        self.sync()
        self.assertEqual(self.ran("amixer"), [])


class MultiVolumeRespawned(MultiVolumeAtStart):
    """A session started again later in the boot does not touch the level that plays."""

    LEFT = ""   # the key as the earlier session left it

    @classmethod
    def prepare(cls, r: Root) -> None:
        super().prepare(r)
        r.write("/run/thimsy/session/deferred-started", "1\n")
        r.write("/run/thimsy/boot/deferred-start", "12.50\n")
        r.write("/run/thimsy/boot/deferred-done", "19.75\n")
        r.write("/run/thimsy/props/sys.thimsy.nano.first_frame", "1")
        r.write("/run/thimsy/props/sys.thimsy.audio.headphones", "0")
        r.write("/run/thimsy/props/" + cls.RESTORE, cls.LEFT)

    def test_the_speakers_own_level(self):
        self.jack_read()
        self.assertEqual(self.ran("amixer"), [])
        self.assertEqual(self.prop(self.RESTORE), "")


class MultiVolumeRespawnedBeforeTheLevel(MultiVolumeRespawned):
    """The earlier session ended before it had set the level D20sound asked for: this one does, once."""

    LEFT = "lowest"

    def test_the_speakers_own_level(self):
        self.jack_read()
        wait_for(lambda: self.ran("amixer"), what="the speaker's level")
        self.sync()
        self.assertEqual(self.ran("amixer"), [self.LEVEL % 80])
        self.assertEqual(self.prop(self.RESTORE), "")


class BluetoothAcrossASleep(SessionCase):
    """BtSleep (BT-AGENT): with Bluetooth on, the controller is powered off before the suspend and
    on after the wake; with the pairing agent running, the agent is asked instead
    (sys.thimsy.bt.resume)."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/run/thimsy/props/ro/ro.thimsy.device.bluetooth", "true")
        r.write("/storage/.config/thimsy/persist.props", "persist.thimsy.bluetooth.enabled=1\n")
        r.write("/run/bluetoothd.pid", "4242\n")
        r.write("/proc/4242/comm", "bluetoothd\n")
        r.tool("bluetoothctl")

    woke_at = 0.0

    def sleep_once(self, n: int) -> None:
        if n > 1:
            # A Power press within a second of a wake is the wake's own and is dropped
            # (KeyMachine's resumeIgnoreMs): wait the window out from when the previous
            # test saw the wake, however long ago that was.
            sleep_until(type(self).woke_at + 1.2)
        self.keys("event0", "KEY_POWER 1 0\nKEY_POWER 0 200\n")
        wait_for(lambda: self.log().count("sleep: suspend") >= n, what="sleep %d" % n)
        wait_for(lambda: self.prop("sys.thimsy.power.state") == "awake", what="awake %d" % n)
        type(self).woke_at = time.monotonic()

    def test_1_without_the_agent(self):
        self.sleep_once(1)
        self.assertEqual(self.ran("bluetoothctl power off"), ["bluetoothctl power off"])
        wait_for(lambda: self.ran("bluetoothctl power on"), what="power on")
        log = self.log()
        self.assertLess(log.index("module BtSleep bt-off"), log.index("sleep: suspend"))

    def test_2_with_the_agent(self):
        self.set_prop("sys.thimsy.btagent.ready", "1")
        self.r.write("/run/thimsy-btagent.pid", "4343\n")
        self.r.write("/proc/4343/comm", "thimsy-btagent\n")
        # The session's own line for its power on, not the tool's record, which could come late.
        before = self.log().count("Bluetooth controller on (")
        self.sleep_once(2)
        self.assertEqual(len(self.ran("bluetoothctl power off")), 2)
        wait_for(lambda: self.prop("sys.thimsy.bt.resume") != "", what="the agent asked")
        self.logs("Bluetooth: the pairing agent powers the controller on")
        self.assertEqual(self.log().count("Bluetooth controller on ("), before)


# --- network shares (SHARES) ------------------------------------------------------------------------

SHARE_PASS_HEX = "70772c31"   # "pw,1": Linux keeps a share's password as hex (ShareSecrets.cpp)
SMB_OPTS = ("vers=3,ip=192.168.1.10,port=445,uid=1000,forceuid,gid=1003,forcegid,file_mode=0664,"
            "dir_mode=0775,iocharset=utf8,username=kris,password=<redacted>")


def share_persist(enabled: str) -> str:
    """A persist file holding share 1, sorted as libthimsy's store writes it."""
    keys = {
        "persist.gammaos.share.1.enabled": enabled,
        "persist.gammaos.share.1.host": "192.168.1.10",
        "persist.gammaos.share.1.name": "NAS",
        "persist.gammaos.share.1.pass": SHARE_PASS_HEX,
        "persist.gammaos.share.1.path": "media",
        "persist.gammaos.share.1.type": "smb",
        "persist.gammaos.share.1.user": "kris",
    }
    return "".join("%s=%s\n" % (k, keys[k]) for k in sorted(keys))


class NetworkShares(SessionCase):
    """System Settings > Network Shares (FEATURE-GAPS N-1, DECISIONS.md CU-SHARES): the Shares module
    mounts an enabled SMB share with the fake hardware's mount (the password redacted; on a device,
    mount(2) from a child), under the root's /mnt/shares, and takes it down when Nano switches it off.
    No error is published while it works."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props", share_persist("1"), 0o600)

    def set_persist_text(self, text: str) -> None:
        self.r.persist_replace(text)

    def test_a_share_is_mounted_and_taken_down(self):
        target = self.r.p("/mnt/shares/NAS")
        want = "mount -t cifs -o %s //192.168.1.10/media %s" % (SMB_OPTS, target)
        wait_for(lambda: want in self.commands(), what="the share's mount")
        self.assertNotIn("pw,1", self.r.read("/commands.log"))
        self.assertNotIn("pw,,1", self.r.read("/commands.log"))
        self.assertTrue(os.path.isdir(target))
        wait_for(lambda: "share 1 mounted" in self.log(), what="the module's log")
        self.assertEqual(self.prop("sys.gammaos.share.1.error"), "")
        self.assertIn("SMB 3 //192.168.1.10/media mounted at /mnt/shares/NAS",
                      self.r.read("/run/thimsy/log/shares.log"))

        self.set_persist_text(share_persist("0"))
        wait_for(lambda: "umount -l " + target in self.commands(), what="the share taken down")
        # The umount tool logs its line before it exits; the module removes the folder after (ShareIo
        # unmount: rmdir once the tool is done), so the folder is waited for, not read at once.
        wait_for(lambda: not os.path.exists(target), what="the share's folder removed")
        self.assertEqual(self.prop("sys.gammaos.share.1.error"), "")
        self.assertIsNone(self.proc.poll())


class NetworkShareEdited(SessionCase):
    """The server of a connected share is edited in Nano, which writes the new keys between enabled 0
    and 1: read here as one change, with the share on before and after. The old server's mount goes and
    the new one's comes at once (CU-SHARES-7)."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props", share_persist("1"), 0o600)

    def test_the_new_server_is_mounted(self):
        target = self.r.p("/mnt/shares/NAS")
        self.logs("share 1 mounted")
        self.r.persist_replace(share_persist("1").replace("192.168.1.10", "192.168.1.11"))
        new = "mount -t cifs -o %s //192.168.1.11/media %s" % (SMB_OPTS.replace("192.168.1.10", "192.168.1.11"), target)
        wait_for(lambda: new in self.commands(), what="the new server's mount")
        ours = [c for c in self.commands() if c.startswith(("umount -l " + target, "mount -t cifs"))]
        self.assertEqual(ours, ["mount -t cifs -o %s //192.168.1.10/media %s" % (SMB_OPTS, target),
                                "umount -l " + target, new])
        self.assertEqual(self.prop("sys.gammaos.share.1.error"), "")


class NetworkShareOverAnOldMount(SessionCase):
    """Something is mounted at the share's folder already, here another server's (the table stays as it
    is, so the mount cannot be taken down for good): the session takes it down at its start, and the
    attempt again before its own mount. It is never kept as the share."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props", share_persist("1"), 0o600)
        r.write("/proc/self/mountinfo",
                "22 1 179:3 / / ro,relatime shared:1 - erofs /dev/mmcblk1p3 ro\n"
                "60 22 0:50 / /mnt/shares rw - tmpfs thimsy-shares rw\n"
                "61 60 0:51 / /mnt/shares/NAS rw - cifs //192.168.1.9/media rw\n")

    def test_the_old_mount_goes_first(self):
        target = self.r.p("/mnt/shares/NAS")
        self.logs("share 1 mounted")
        ours = [c for c in self.commands() if c.startswith(("umount -l " + target, "mount -t cifs"))]
        self.assertEqual(ours, ["umount -l " + target, "umount -l " + target,
                                "mount -t cifs -o %s //192.168.1.10/media %s" % (SMB_OPTS, target)])
        self.assertTrue(os.path.isdir(target))


class NetworkShareRefused(SessionCase):
    """A server that refuses the sign-in (the fake mount exits with EACCES, 13): Nano's list reads
    "signin" from sys.gammaos.share.1.error, and SMB 2.1 is not tried (only a protocol answer moves
    on to it)."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props", share_persist("1"), 0o600)
        r.tool("mount", TOOL + 'case "$*" in *"-t cifs"*) exit 13 ;; esac\n')

    def test_the_error_is_published(self):
        wait_for(lambda: self.prop("sys.gammaos.share.1.error") == "signin", what="the sign-in error")
        cifs = [c for c in self.commands() if c.startswith("mount -t cifs")]
        self.assertTrue(cifs)
        for c in cifs:   # more than one only when the module's own retry, seconds later, has come
            self.assertTrue(c.startswith("mount -t cifs -o vers=3,"), c)
        self.assertFalse(os.path.exists(self.r.p("/mnt/shares/NAS")))
        self.assertIn("not mounted: signin", self.log())


def share_keys(slot: int, **fields: str) -> str:
    """A persist file holding one switched-on share."""
    keys = {"persist.gammaos.share.%d.%s" % (slot, f): v for f, v in dict(fields, enabled="1").items()}
    return "".join("%s=%s\n" % (k, keys[k]) for k in sorted(keys))


class NfsShareOfAVersion4Server(SessionCase):
    """An NFS server without rpcbind (the fake mount of version 3 exits with ECONNREFUSED, 111): the
    same attempt goes on to version 4.1, and the share is mounted with no error."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props",
                share_keys(2, name="Exports", type="nfs", host="192.168.1.20", path="/volume1/media"), 0o600)
        r.tool("mount", TOOL + 'case "$*" in *"-t nfs "*) exit 111 ;; esac\n')

    def test_both_versions_are_tried_and_the_share_goes_down(self):
        target = self.r.p("/mnt/shares/Exports")
        self.logs("share 2 mounted")
        self.assertEqual(self.ran("mount -t nfs"), [
            "mount -t nfs -o vers=3,proto=tcp,mountproto=tcp,nolock,soft,timeo=100,retrans=2,addr=192.168.1.20,"
            "mountaddr=192.168.1.20 192.168.1.20:/volume1/media " + target,
            "mount -t nfs4 -o vers=4.1,proto=tcp,soft,timeo=100,retrans=2,addr=192.168.1.20 "
            "192.168.1.20:/volume1/media " + target])
        self.assertEqual(self.prop("sys.gammaos.share.2.error"), "")
        self.assertTrue(os.path.isdir(target))
        self.r.persist_replace("")   # Nano's Remove Share
        wait_for(lambda: "umount -l " + target in self.commands(), what="the share taken down")
        wait_for(lambda: not os.path.exists(target), what="the share's folder removed")


# --- SYNCTHING (linux/docs/session.md, "Syncthing") ----------------------------------------------

# The daemon's stand-in: logs its command line and the two variables the module adds, then runs.
SYNCTHING = TOOL + 'echo "syncthing-env HOME=$HOME STNODEFAULTFOLDER=${STNODEFAULTFOLDER-unset}" ' + \
    '>> "$THIMSY_ROOT/commands.log"\n' + "exec sleep 1000\n"


class Syncthing(PersistKeys, SessionCase):
    """Settings > Network Shares > Syncthing (FEATURE-GAPS N-7, DECISIONS.md CU-SYNCTHING): Nano's
    switch starts the daemon (on fake hardware the tool directory's syncthing, with no sandbox), its
    restart key restarts it and is reset to 0, and the switch stops it. Nothing runs while it is off."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/thimsy/packs/syncthing.erofs", b"\xe2\xe1\xf5\xe0 stands in for the pack")
        r.tool("syncthing", SYNCTHING)

    def serves(self):
        return [c for c in self.commands() if c.startswith("syncthing serve ")]

    def test_switch_on_restart_and_off(self):
        wait_for(lambda: self.prop("sys.thimsy.syncthing.state") == "off", what="the module's state")
        self.assertEqual(self.serves(), [])
        home = self.r.p("/storage/.config/thimsy/syncthing")

        self.set_persist("persist.gammaos.syncthing.enabled", "1")
        wait_for(lambda: self.serves(), what="the daemon started")
        self.assertEqual(self.serves()[0],
                         "syncthing serve --home=%s --no-browser --no-upgrade --no-port-probing --no-restart"
                         % home)
        wait_for(lambda: self.ran("syncthing-env"), what="the daemon's environment")
        self.assertEqual(self.ran("syncthing-env")[0], "syncthing-env HOME=%s STNODEFAULTFOLDER=1" % home)
        wait_for(lambda: self.prop("sys.thimsy.syncthing.state") == "running", what="running")
        self.assertEqual(self.prop("sys.thimsy.syncthing.error"), "")
        self.assertEqual(os.stat(home).st_mode & 0o777, 0o700)
        pid = int(self.r.read("/run/thimsy/syncthing/syncthing.pid").strip())
        self.assertTrue(pid > 0)

        self.set_prop("sys.gammaos.syncthing.restart", "1")
        wait_for(lambda: len(self.serves()) == 2, what="the daemon restarted")
        wait_for(lambda: self.prop("sys.gammaos.syncthing.restart") == "0", what="the restart key reset")
        wait_for(lambda: self.prop("sys.thimsy.syncthing.state") == "running", what="running again")
        self.assertFalse(os.path.exists("/proc/%d" % pid))   # never two daemons on one home
        pid = int(self.r.read("/run/thimsy/syncthing/syncthing.pid").strip())

        self.set_persist("persist.gammaos.syncthing.enabled", "0")
        wait_for(lambda: self.prop("sys.thimsy.syncthing.state") == "off", what="stopped")
        self.assertFalse(os.path.exists("/proc/%d" % pid))
        self.assertFalse(os.path.exists(self.r.p("/run/thimsy/syncthing/syncthing.pid")))
        self.assertEqual(len(self.serves()), 2)
        self.assertIn("Syncthing: started the daemon", self.log())
        self.assertIsNone(self.proc.poll())


class SyncthingWithoutPack(PersistKeys, SessionCase):
    """Switched on, but the card has no Syncthing pack (the installer's profile left it out): nothing
    starts, and the reason Nano's Status row shows is published."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props", "persist.gammaos.syncthing.enabled=1\n", 0o600)
        r.tool("syncthing", SYNCTHING)

    def test_the_reason_is_published(self):
        wait_for(lambda: self.prop("sys.thimsy.syncthing.state") == "failed", what="the failed state")
        self.assertIn("Syncthing pack is not on this card", self.prop("sys.thimsy.syncthing.error"))
        self.assertEqual([c for c in self.commands() if c.startswith("syncthing ")], [])


class SyncthingHomeIsALink(PersistKeys, SessionCase):
    """The daemon's home is a name in /storage/.config/thimsy, which Nano's user can replace once it
    owns it. A link there is refused: nothing is started, and the folder it names keeps its mode
    (the session used to chmod the name by path, as root)."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/thimsy/packs/syncthing.erofs", b"\xe2\xe1\xf5\xe0 stands in for the pack")
        r.write("/storage/.config/thimsy/persist.props", "persist.gammaos.syncthing.enabled=1\n", 0o600)
        r.tool("syncthing", SYNCTHING)
        os.makedirs(r.p("/victim"))
        os.chmod(r.p("/victim"), 0o755)
        r.link("/storage/.config/thimsy/syncthing", r.p("/victim"))

    def test_nothing_starts_and_the_links_target_is_untouched(self):
        wait_for(lambda: "Syncthing: not started: " in self.log(), what="the refusal")
        self.assertIn("no link followed", self.log())
        self.assertNotEqual(self.prop("sys.thimsy.syncthing.error"), "")
        self.assertEqual(os.stat(self.r.p("/victim")).st_mode & 0o777, 0o755)
        self.assertTrue(os.path.islink(self.r.p("/storage/.config/thimsy/syncthing")))
        self.assertEqual([c for c in self.commands() if c.startswith("syncthing ")], [])


# --- WebDAV and FTP shares (WEBDAV) ----------------------------------------------------------------

# A stand-in for thimsy-sharefs: logs its arguments and the password it read from descriptor 4 (only
# whether it was the right one), says "probed" on descriptor 5, waits for the session's "go" on 6,
# then serves until it is stopped. SHAREFS_EXIT makes it fail the way the real client does: an exit
# code of 20 + the error (22: the sign-in was refused).
SHAREFS = TOOL + """pw=$(cat <&4)
[ "$pw" = "pw,1" ] && echo "thimsy-sharefs read the password" >> "$THIMSY_ROOT/commands.log"
[ -n "$SHAREFS_EXIT" ] && exit "$SHAREFS_EXIT"
echo probed >&5
read go <&6 || exit 0
echo "thimsy-sharefs got $go" >> "$THIMSY_ROOT/commands.log"
exec sleep 1000
"""


def dav_persist(enabled: str) -> str:
    """A persist file holding share 3, a WebDAV share over TLS."""
    keys = {
        "persist.gammaos.share.3.enabled": enabled,
        "persist.gammaos.share.3.host": "192.168.1.10",
        "persist.gammaos.share.3.name": "Dav",
        "persist.gammaos.share.3.pass": SHARE_PASS_HEX,
        "persist.gammaos.share.3.path": "dav",
        "persist.gammaos.share.3.port": "5006",
        "persist.gammaos.share.3.tls": "1",
        "persist.gammaos.share.3.type": "webdav",
        "persist.gammaos.share.3.user": "kris",
    }
    return "".join("%s=%s\n" % (k, keys[k]) for k in sorted(keys))


class WebdavShare(NetworkShares):
    """A WebDAV share (WEBDAV, DECISIONS.md CU-WEBDAV): the Shares module starts thimsy-sharefs with
    the slot's settings and the password on a descriptor (never in its arguments), mounts its FUSE
    file system once it said "probed" (the fake hardware's mount, with the options for descriptor 3),
    then writes "go"; switching it off takes it down."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props", dav_persist("1"), 0o600)
        r.tool("thimsy-sharefs", SHAREFS)

    def test_a_share_is_mounted_and_taken_down(self):
        target = self.r.p("/mnt/shares/Dav")
        spool = self.r.p("/storage/.cache/thimsy-sharefs/3")
        client = ("thimsy-sharefs --slot 3 --name Dav --type webdav --host 192.168.1.10 --port 5006 --path dav "
                  "--user kris --fuse-fd 3 --password-fd 4 --status-fd 5 --go-fd 6 --spool-dir %s --gid 1003 --tls" % spool)
        wait_for(lambda: client in self.commands(), what="thimsy-sharefs started")
        wait_for(lambda: "thimsy-sharefs read the password" in self.commands(), what="the password on fd 4")
        self.assertNotIn("pw,1", " ".join(c for c in self.commands() if c.startswith("thimsy-sharefs --")))
        self.assertTrue(os.path.isdir(spool))
        want = ("mount -t fuse.thimsy-sharefs -o fd=3,rootmode=40000,user_id=1000,group_id=1003,allow_other,"
                "default_permissions https://192.168.1.10:5006/dav %s" % target)
        wait_for(lambda: want in self.commands(), what="the FUSE mount")
        wait_for(lambda: "thimsy-sharefs got go" in self.commands(), what="the go line")
        wait_for(lambda: "share 3 mounted" in self.log(), what="the module's log")
        self.assertEqual(self.prop("sys.gammaos.share.3.error"), "")
        self.assertIn("WebDAV over TLS https://192.168.1.10:5006/dav mounted at /mnt/shares/Dav",
                      self.r.read("/run/thimsy/log/shares.log"))

        self.set_persist_text(dav_persist("0"))
        wait_for(lambda: "umount -l " + target in self.commands(), what="the share taken down")
        # The umount tool logs its line before it exits; the module removes the folder after (ShareIo
        # unmount: rmdir once the tool is done), so the folder is waited for, not read at once.
        wait_for(lambda: not os.path.exists(target), what="the share's folder removed")
        self.assertEqual(self.prop("sys.gammaos.share.3.error"), "")
        self.assertIsNone(self.proc.poll())


class FtpsShare(SessionCase):
    """An FTP share over TLS goes to the same client, which is told the protocol and the encryption."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props",
                share_keys(4, name="Ftp", type="ftp", host="192.168.1.10", path="roms", user="kris",
                           **{"pass": SHARE_PASS_HEX, "tls": "1"}), 0o600)
        r.tool("thimsy-sharefs", SHAREFS)

    def test_a_share_is_mounted(self):
        self.logs("share 4 mounted")
        started = self.ran("thimsy-sharefs --slot")
        self.assertEqual(len(started), 1)
        self.assertTrue(started[0].startswith(
            "thimsy-sharefs --slot 4 --name Ftp --type ftp --host 192.168.1.10 --port 0 --path roms --user kris "),
            started[0])
        self.assertIn(" --tls", started[0])
        self.assertNotIn("pw,1", started[0])
        mounts = self.ran("mount -t fuse.thimsy-sharefs")
        self.assertEqual(len(mounts), 1)
        self.assertTrue(mounts[0].endswith(" ftps://192.168.1.10/roms " + self.r.p("/mnt/shares/Ftp")), mounts[0])


class WebdavShareClientEnds(SessionCase):
    """thimsy-sharefs ends while its share is mounted (here at once, with 21: the server went away): the
    dead mount is taken down, Nano reads why, and a new client is started after the 5 s back-off."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props", dav_persist("1"), 0o600)
        r.tool("thimsy-sharefs", SHAREFS.replace("exec sleep 1000\n", "exit 21\n"))

    def test_the_share_is_mounted_again(self):
        self.logs("thimsy-sharefs serving /mnt/shares/Dav ended (unreachable), mounting it again")
        wait_for(lambda: self.prop("sys.gammaos.share.3.error") == "unreachable", what="the reason")
        self.assertIn("umount -l " + self.r.p("/mnt/shares/Dav"), self.commands())
        wait_for(lambda: len(self.ran("thimsy-sharefs --slot 3")) >= 2, what="a new client")
        self.assertIsNone(self.proc.poll())


class WebdavShareRefused(SessionCase):
    """A WebDAV server that refuses the sign-in: thimsy-sharefs exits 22 (20 + Nano's sign-in error)
    before it says "probed", so nothing is mounted and Nano reads "signin"."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props", dav_persist("1"), 0o600)
        r.tool("thimsy-sharefs", "#!/bin/sh\nSHAREFS_EXIT=22\n" + SHAREFS[len("#!/bin/sh\n"):])

    def test_the_error_is_published(self):
        wait_for(lambda: self.prop("sys.gammaos.share.3.error") == "signin", what="the sign-in error")
        self.assertEqual([c for c in self.commands() if c.startswith("mount -t fuse")], [])
        self.assertFalse(os.path.exists(self.r.p("/mnt/shares/Dav")))
        self.assertIn("not mounted: signin", self.log())


class WebdavShareStillReaching(SessionCase):
    """A WebDAV server that has not answered yet: while thimsy-sharefs is still reaching it, there is
    no folder at /mnt/shares/Dav and nothing is mounted (CU-WEBDAV-13), so the File Explorer and the
    media libraries never show it as an empty share."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props", dav_persist("1"), 0o600)
        r.tool("thimsy-sharefs", SHAREFS.replace("echo probed >&5\n", "exec sleep 1000\n"))

    def test_no_folder_before_the_server_answers(self):
        wait_for(lambda: "thimsy-sharefs read the password" in self.commands(), what="thimsy-sharefs started")
        self.assertFalse(os.path.exists(self.r.p("/mnt/shares/Dav")))
        self.assertEqual([c for c in self.commands() if c.startswith("mount -t fuse")], [])


class WebdavWithoutTheClient(SessionCase):
    """An image without thimsy-sharefs (no such program in the tool directory or the root): a
    switched-on WebDAV share reports "failed" and nothing is started."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/storage/.config/thimsy/persist.props", dav_persist("1"), 0o600)

    def test_it_fails(self):
        wait_for(lambda: self.prop("sys.gammaos.share.3.error") == "failed", what="the failure")
        self.assertIn("need thimsy-sharefs", self.log())
        self.assertEqual([c for c in self.commands() if c.startswith("thimsy-sharefs")], [])


class SystemUpdate(SessionCase):
    """The Update module (src/modules/Update.h, CU-UPDATER, CU-ONE-COPY) with a fake thimsy-update: the update
    verb with Nano's package key, the tool run on the file under the root, its state as Nano reads
    it, a refused path, and Nano's first frame settling once (not a trial boot here)."""

    FILE = "/storage/THIMSY/thimsy-linux-0.2.0-anbernic-rg-arc-d.update.tar"

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write(cls.FILE, b"tar")
        r.write("/etc/other.update.tar", b"tar")   # a real file, outside /storage
        r.write("/proc/cmdline", "console=ttyS2 root=PARTUUID=abc\n")
        r.tool("thimsy-update", TOOL +
               'if [ "$1" = apply ]; then printf ready > "$THIMSY_ROOT/run/thimsy/props/sys.thimsy.update.state"; fi\n')

    def test_the_verb_and_the_menu_shown(self):
        self.set_prop("sys.thimsy.nano.menu_shown", "1")
        wait_for(lambda: self.ran("thimsy-update settle"), what="settle once the menu shows")
        self.set_prop("sys.gammaos.ota.package", self.FILE)
        self.set_prop("sys.thimsy.session.request", "1:update")
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "1:ok", what="update accepted")
        wait_for(lambda: self.ran("thimsy-update apply"), what="apply")
        self.assertEqual(self.ran("thimsy-update apply"), ["thimsy-update apply " + self.r.p(self.FILE)])
        wait_for(lambda: self.prop("sys.thimsy.update.state") == "ready", what="ready")
        self.logs("update written")   # the apply over: until then the next request is only "busy"
        for seq, path in ((2, "/etc/other.update.tar"), (3, "/storage/../etc/other.update.tar")):
            self.set_prop("sys.thimsy.update.state", "")
            self.set_prop("sys.thimsy.session.request", "%d:update:%s" % (seq, path))
            wait_for(lambda: self.prop("sys.thimsy.session.done").startswith("%d:" % seq), what="refused")
            # By its path: both files are there. The refusal says why at once, so Nano does not wait
            # out its queued timeout.
            self.assertEqual(self.prop("sys.thimsy.session.done"),
                             "%d:error:not an update file under /storage: %s" % (seq, path))
            self.assertEqual(self.prop("sys.thimsy.update.state"), "failed:nofile")
        self.assertEqual(self.log().count("writing the update "), 1)
        self.assertEqual(len(self.ran("thimsy-update settle")), 1)


class UpdateTrialSwitchOff(SessionCase):
    """BOOT-1S 1.8: a trial boot switched off once its services have started, before the ten seconds
    are over: the power-off waits until thimsy-update has kept the update."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/proc/cmdline", "console=ttyS2 root=PARTUUID=abc thimsy.slot=next\n")
        r.write("/run/thimsy/boot/deferred-done", "3.00\n")
        r.tool("thimsy-update", TOOL + 'sleep 1\necho "thimsy-update over" >> "$THIMSY_ROOT/commands.log"\n')

    def test_the_power_off_waits_for_the_commit(self):
        self.set_prop("sys.thimsy.nano.menu_shown", "1")
        self.logs("the services have started, it is kept in 10 s")
        self.assertEqual(self.ran("thimsy-update"), [])
        self.set_prop("sys.thimsy.session.request", "1:poweroff")
        wait_for(lambda: self.ran("poweroff"), what="poweroff")
        order = [c.strip() for c in self.commands() if c.startswith(("thimsy-update", "poweroff"))]
        self.assertEqual(order, ["thimsy-update commit", "thimsy-update over", "poweroff"])


class UpdateTrialMenuCrashes(SessionCase):
    """CU-ONE-COPY-5: a new version on trial whose Nano dies of a fault: nothing is kept, and the third
    crash restarts the device, which uses up one of the trial's starts."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/proc/cmdline", "console=ttyS2 root=PARTUUID=abc thimsy.slot=next\n")
        r.write("/run/thimsy/boot/deferred-done", "3.00\n")
        r.tool("thimsy-update", TOOL)
        r.tool("thimsy-nano", TOOL + 'printf 1 > "$THIMSY_ROOT/run/thimsy/props/sys.thimsy.nano.menu_shown"\n'
               "sleep 1\nkill -SEGV $$\n")

    def test_the_third_crash_restarts(self):
        wait_for(lambda: self.ran("reboot"), what="reboot")
        self.assertEqual(self.prop("sys.thimsy.nano.crashes"), "3")
        self.logs("the menu has crashed 3 times: restarting")
        self.assertEqual(self.ran("thimsy-update"), [])


# CHARGE-SCREEN: a stand-in for thimsy-charge that logs its arguments and exits with the code a test
# writes to /charge.exit (0: Power held, 3: the charger out 10 s).
CHARGE = TOOL + ('while [ ! -e "$THIMSY_ROOT/charge.exit" ]; do sleep 0.05; done\n'
                 'exit "$(cat "$THIMSY_ROOT/charge.exit")"\n')


class ChargeBoot(SessionCase):
    """The Charge module (src/modules/Charge.h, CU-CHARGE-SCREEN) on a boot a charger started
    (S00base's sys.thimsy.boot.reason=charger): the charge screen instead of Nano and the deferred
    services; Power held starts Nano without a restart, and its first frame runs rcD."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/usr/share/thimsy/device.json", json.dumps(dict(DEVICE_JSON, panel={"rotation": 270})))
        r.write("/run/thimsy/props/sys.thimsy.boot.reason", "charger")
        r.tool("thimsy-charge", CHARGE)

    def test_01_the_charge_screen_instead_of_nano(self):
        wait_for(lambda: self.ran("thimsy-charge"), what="thimsy-charge")
        wait_for(lambda: self.ran("thimsy-padd"), what="padd")
        wait_for(lambda: self.prop("sys.thimsy.charge.state") == "charging", what="charging")
        self.sync()
        self.assertEqual(self.nano_starts(), 0)
        self.assertEqual(self.deferred_starts(), 0)
        self.assertEqual(self.ran("thimsy-nano"), [])
        self.assertEqual(self.ran("rcD"), [])
        self.assertTrue(self.r.read("/run/thimsy/charge.pid").strip().isdigit())
        # A restart asked for meanwhile does not start Nano: the charge screen holds the panel.
        self.set_prop("sys.thimsy.session.request", "1:restart-nano")
        # Answered while the charge screen holds the panel (not left queued to land after it
        # ends), and a tick since: Nano still has not started.
        wait_for(lambda: self.prop("sys.thimsy.session.done") == "1:ok", what="restart-nano answered")
        self.sync()
        self.assertEqual(self.nano_starts(), 0)
        self.assertEqual(self.ran("thimsy-nano"), [])

    def test_02_power_held_starts_nano_then_the_deferred_services(self):
        # Whole at once: the stand-in looks for the file every 50 ms, and an empty one would end it
        # with an error, which boots on as well.
        self.r.write("/charge.exit.tmp", "0")
        os.rename(self.r.p("/charge.exit.tmp"), self.r.p("/charge.exit"))
        wait_for(lambda: self.ran("thimsy-nano"), what="Nano after the charge screen")
        self.assertEqual(self.prop("sys.thimsy.charge.state"), "boot")
        self.assertFalse(os.path.exists(self.r.p("/run/thimsy/charge.pid")))
        self.assertIn("charge screen over (Power held): starting Nano", self.r.read("/dev/kmsg"))
        self.assertEqual(self.ran("rcD"), [])
        self.set_prop("sys.thimsy.nano.first_frame", "1")
        wait_for(lambda: self.ran("rcD start"), what="rcD start")
        self.sync()
        self.assertEqual(self.nano_starts(), 1)   # test_01's restart-nano did not wait to land here
        self.assertEqual(self.deferred_starts(), 1)
        self.assertEqual(self.ran("thimsy-charge"), ["thimsy-charge --rotation 270"])
        self.assertNotIn("poweroff requested", self.r.read("/dev/kmsg"))


class ChargeUnplugged(SessionCase):
    """The charge screen ends because the charger stayed out: the orderly power-off, no Nano."""

    @classmethod
    def prepare(cls, r: Root) -> None:
        r.write("/run/thimsy/props/sys.thimsy.boot.reason", "charger")
        r.write("/charge.exit", "3")
        r.tool("thimsy-charge", CHARGE)

    def test_the_power_off(self):
        wait_for(lambda: self.ran("poweroff"), what="poweroff")
        self.assertEqual(self.prop("sys.thimsy.charge.state"), "poweroff")
        self.assertEqual(self.prop("sys.thimsy.shutdown_started"), "1")
        self.sync()
        self.assertEqual(self.nano_starts(), 0)
        self.assertEqual(self.deferred_starts(), 0)
        self.assertEqual(self.ran("thimsy-nano"), [])
        self.assertEqual(self.ran("rcD"), [])


if __name__ == "__main__":
    unittest.main(verbosity=2)
